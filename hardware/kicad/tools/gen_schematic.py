#!/usr/bin/env python3
"""Generator for the itlubs-bench v1.0 schematic (STM32H743VIT6 + CH32V305 reference device).

Writes itlubs-bench.kicad_sch (root) and its sub-sheets from the netlist
described below, embedding symbols copied from the KiCad 9 standard
libraries (/usr/share/kicad/symbols).  Every pin gets a short wire stub
ending in a net label, power symbol or no-connect flag, so connectivity
is explicit and ERC-checkable.

The schematic files are generated: change this script and rerun it, do not edit them in the
KiCad GUI (regenerating overwrites GUI edits).

usage: python3 gen_schematic.py [output_dir]   (default: ..)
"""
import math
import os
import re
import sys
import uuid

KICAD_SYM_DIR = os.environ.get("KICAD9_SYMBOL_DIR", "/usr/share/kicad/symbols")
KICAD_FP_DIR = os.environ.get("KICAD9_FOOTPRINT_DIR", "/usr/share/kicad/footprints")
PROJECT_FP_LIB = "itlubs"
PROJECT_FP_DIR = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), PROJECT_FP_LIB + ".pretty")
PROJECT = "itlubs-bench"
SCH_VERSION = "20250114"
NS = uuid.UUID("5d0f3c2e-8a51-4f7e-9b0e-1f2a3b4c5d6e")
STUB = 2.54
POWER_NETS = {"GND": "power:GND", "+3V3": "power:+3V3", "+5V": "power:+5V", "+12V": "power:+12V"}
DATE = "2026-12-23"
REV = "1.0"


def uid(*parts):
    return str(uuid.uuid5(NS, "/".join(str(p) for p in parts)))


# ---------------------------------------------------------------- s-expr
def parse(text):
    toks = re.findall(r'"(?:[^"\\]|\\.)*"|\(|\)|[^\s()"]+', text)
    stack = [[]]
    for t in toks:
        if t == "(":
            stack.append([])
        elif t == ")":
            node = stack.pop()
            stack[-1].append(node)
        else:
            stack[-1].append(t)
    return stack[0]


def ser(e, ind=1):
    if not isinstance(e, list):
        return e
    if all(not isinstance(x, list) for x in e):
        return "(" + " ".join(e) + ")"
    out = "(" + " ".join(x for x in e if not isinstance(x, list))
    for x in e:
        if isinstance(x, list):
            out += "\n" + "\t" * ind + ser(x, ind + 1)
    return out + ")"


def uq(t):
    return t[1:-1].replace('\\"', '"') if t.startswith('"') else t


def q(s):
    return '"' + str(s).replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


def fmt(v):
    v = round(v, 4)
    s = ("%.4f" % v).rstrip("0").rstrip(".")
    return "0" if s in ("-0", "") else s


_libcache = {}


def lib_tree(lib):
    if lib not in _libcache:
        with open(os.path.join(KICAD_SYM_DIR, lib + ".kicad_sym")) as f:
            _libcache[lib] = parse(f.read())[0]
    return _libcache[lib]


def lib_symbol(lib, name):
    for e in lib_tree(lib):
        if isinstance(e, list) and e[0] == "symbol" and uq(e[1]) == name:
            return e
    raise KeyError(f"{lib}:{name} not found in KiCad libraries")


def flatten(lib, name):
    """Return the symbol with any (extends ...) resolved, as KiCad embeds it."""
    sym = lib_symbol(lib, name)
    ext = [c for c in sym if isinstance(c, list) and c[0] == "extends"]
    if not ext:
        return [x for x in sym]
    parent_name = uq(ext[0][1])
    parent = flatten(lib, parent_name)
    child_props = {uq(c[1]): c for c in sym if isinstance(c, list) and c[0] == "property"}
    out = ["symbol", q(name)]
    for c in parent[2:]:
        if isinstance(c, list) and c[0] == "property" and uq(c[1]) in child_props:
            out.append(child_props.pop(uq(c[1])))
        elif isinstance(c, list) and c[0] == "symbol":
            sub = uq(c[1])
            out.append(["symbol", q(name + sub[len(parent_name):])] + c[2:])
        else:
            out.append(c)
    # child-only properties go before the unit sub-symbols
    idx = next(i for i, c in enumerate(out) if isinstance(c, list) and c[0] == "symbol")
    for c in child_props.values():
        out.insert(idx, c)
        idx += 1
    return out


def sym_pins(sym):
    pins = []

    def walk(e):
        for x in e:
            if isinstance(x, list):
                if x[0] == "pin":
                    at = next(c for c in x if isinstance(c, list) and c[0] == "at")
                    nm = next(c for c in x if isinstance(c, list) and c[0] == "name")
                    no = next(c for c in x if isinstance(c, list) and c[0] == "number")
                    pins.append(dict(number=uq(no[1]), name=uq(nm[1]), type=x[1],
                                     x=float(at[1]), y=float(at[2]), a=int(float(at[3]))))
                else:
                    walk(x)

    walk(sym)
    return pins


def prop(sym, key):
    for c in sym:
        if isinstance(c, list) and c[0] == "property" and uq(c[1]) == key:
            return uq(c[2])
    return ""


# ---------------------------------------------------------------- model
class Part:
    def __init__(self, sheet, lib_id, ref, value, at, rot, fp, nets, default_nc, dnp):
        self.sheet, self.lib_id, self.ref, self.value = sheet, lib_id, ref, value
        at = (round(round(at[0] / 1.27) * 1.27, 4), round(round(at[1] / 1.27) * 1.27, 4))  # 50 mil grid
        self.at, self.rot, self.nets, self.default_nc, self.dnp = at, rot, nets, default_nc, dnp
        lib, name = lib_id.split(":")
        self.sym = flatten(lib, name)
        self.pins = sym_pins(self.sym)
        self.fp = fp if fp is not None else prop(self.sym, "Footprint")
        self.datasheet = prop(self.sym, "Datasheet") or "~"
        self.description = prop(self.sym, "Description")
        self.resolve()

    def resolve(self):
        by_num = {p["number"]: p for p in self.pins}
        assign = {}
        for key, net in self.nets.items():
            key = str(key)
            if key in by_num:
                assign[key] = net
            else:
                hits = [p["number"] for p in self.pins if p["name"] == key]
                if not hits:
                    raise KeyError(f"{self.ref}: no pin '{key}'")
                for h in hits:
                    assign.setdefault(h, net)
        for p in self.pins:
            if p["number"] not in assign:
                if p["type"] == "no_connect":
                    continue
                if self.default_nc:
                    assign[p["number"]] = None
                else:
                    raise KeyError(f"{self.ref}: pin {p['number']} ({p['name']}) unassigned")
        self.assign = assign

    def xform(self, px, py):
        r = math.radians(self.rot)
        x = px * math.cos(r) - py * math.sin(r)
        y = px * math.sin(r) + py * math.cos(r)
        return (round(self.at[0] + x, 4), round(self.at[1] - y, 4))

    def endpoints(self):
        """Unique pin endpoints: (x, y, outward_dir_deg, net)."""
        seen = {}
        for p in self.pins:
            if p["number"] not in self.assign:
                continue
            pos = self.xform(p["x"], p["y"])
            d = (p["a"] + self.rot + 180) % 360
            net = self.assign[p["number"]]
            if pos in seen:
                if seen[pos][3] != net:
                    raise ValueError(f"{self.ref}: stacked pins at {pos} on different nets")
                continue
            seen[pos] = (pos[0], pos[1], d, net)
        return list(seen.values())


class Sheet:
    def __init__(self, name, file, title, paper="A3"):
        self.name, self.file, self.title, self.paper = name, file, title, paper
        self.parts, self.texts = [], []

    def part(self, lib_id, ref, value, at, rot=0, fp=None, nets=None, default_nc=False, dnp=False):
        if _GONE:
            return None
        p = Part(self, lib_id, ref, value, at, rot, fp, nets or {}, default_nc, dnp)
        self.parts.append(p)
        return p

    def text(self, s, at, size=1.27):
        if not _GONE:
            self.texts.append((s, at, size))


# Parts removed after the v0.8 board was routed (rev C: single closer channel, no HS HID
# port, no CONTACT / PC IN / SOL12V inputs) are still "built" inside `with removed():`: they
# take their reference numbers as before but are not written.  Every remaining part keeps its
# reference and its symbol UUID (uid("sym", path, ref)), so tools/rev_c.py can edit the
# routed board in place.  Parts added in rev C come last in build() for the same reason.
_GONE = False


class removed:
    def __enter__(self):
        global _GONE
        _GONE = True

    def __exit__(self, *exc):
        global _GONE
        _GONE = False


_refcount = {}


def ref(prefix):
    _refcount[prefix] = _refcount.get(prefix, 0) + 1
    return f"{prefix}{_refcount[prefix]}"


# ---------------------------------------------------------------- design
FP_R = "Resistor_SMD:R_0603_1608Metric"
FP_R0402 = "Resistor_SMD:R_0402_1005Metric"
FP_C = "Capacitor_SMD:C_0603_1608Metric"
FP_C0805 = "Capacitor_SMD:C_0805_2012Metric"
FP_LED = "LED_SMD:LED_0603_1608Metric"


def R(sh, value, at, n1, n2, rot=0, dnp=False, ref_=None):
    return sh.part("Device:R", ref_ or ref("R"), value, at, rot, FP_R, {"1": n1, "2": n2}, dnp=dnp)


def C(sh, value, at, n1="+3V3", n2="GND", fp=FP_C, rot=0):
    return sh.part("Device:C", ref("C"), value, at, rot, fp, {"1": n1, "2": n2})


def flag(sh, net, at):
    return sh.part("power:PWR_FLAG", ref("#FLG"), "PWR_FLAG", at, 0, "", {"1": net})


# v1.1: edge-mounted connectors use the edge-trimmed copies in the project library itlubs.pretty
# (tools/edge_footprints.py: KiCad footprint, silk stopped short of the board edge)
FP_TB2 = "itlubs:TerminalBlock_Phoenix_MKDS-1,5-2-5.08_1x02_P5.08mm_Horizontal_EdgeTrim"
FP_HDR3 = "Connector_PinHeader_2.54mm:PinHeader_1x03_P2.54mm_Vertical"
FP_HOLE = "MountingHole:MountingHole_3.2mm_M3"
FP_USBC = "itlubs:USB_C_Receptacle_HRO_TYPE-C-31-M-12_EdgeTrim"
FP_SJ = "Jumper:SolderJumper-2_P1.3mm_Open_RoundedPad1.0x1.5mm"

# STM32H743VIT6 (LQFP-100) pin map. Keep in sync with firmware/h743/include/board.h.
MCU_NETS = {
    "VDD": "+3V3", "VBAT": "+3V3", "VDDA": "VDDA", "VREF+": "VDDA", "VSS": "GND", "VSSA": "GND",
    "48": "VCAP1", "73": "VCAP2", "BOOT0": "BOOT0", "NRST": "NRST", "PH0": "HSE_IN", "PH1": "HSE_OUT",
    "PA13": "SWDIO", "PA14": "SWCLK", "PB3": "SWO",
    # OTG_FS device: CONTROL port (USB CDC, Web Serial)
    "PA11": "CTL_DM", "PA12": "CTL_DP",
    # OTG_HS via ULPI (USB3300): host of the device under test (USB-A DUT port)
    "PA5": "ULPI_CK", "PA3": "ULPI_D0", "PB0": "ULPI_D1", "PB1": "ULPI_D2", "PB10": "ULPI_D3",
    "PB11": "ULPI_D4", "PB12": "ULPI_D5", "PB13": "ULPI_D6", "PB5": "ULPI_D7",
    "PC0": "ULPI_STP", "PC2_C": "ULPI_DIR", "PC3_C": "ULPI_NXT", "PE2": "ULPI_RST",
    "PE3": "DUT_OC",
    # timestamp inputs: 32-bit input capture on TIM2
    "PA15": "SENSE1", "PA2": "MOTION",                       # TIM2_CH1/CH3 hardware capture
    "PA1": "SLIDE",                                          # v1.1: slide-start input, TIM2_CH2 capture
    # closer and marker
    "PE8": "CTRL1",
    "PD8": "MARKER",
    # EM H-bridge (TIM1_CH1/CH2 PWM), use on the jig unknown / optional
    "PE9": "EM_IN1", "PE11": "EM_IN2",
    # solenoid low-side driver: gate command (TIM1_CH3) and drain sense (TIM4_CH4, EXTI15 in the skeleton)
    "PE13": "SOL_IN", "PD15": "SOL_SENSE",
    "PE1": "LED_STAT",                                     # PC13 (v1.0 BTN): unused, no connect
    # v1.0: trigger for the built-in reference device (J18 5-6), plain GPIO like CTRL1
    "PB8": "REF_TRIG",
}


def sense_frontend(sh, sig, out, x, y, divide=True, vth="VTH"):
    """Comparator front end: node below threshold -> out HIGH (TLV3501, 4.5 ns, 1M hysteresis).
    divide=True: /2 divider (5 V-safe, 660k load) with VTH 0.42 V -> 0.84 V at the node.
    330k/330k (was 100k/100k): 200k on a 100k DUT pull-up held the idle node at 67 % VDD, under a
    CMOS VIH of 0.7 VDD (hardware/sim, closer study); 660k keeps it at 87 %, the divider RC adds
    ~0.3 us of fixed offset.
    divide=False: 1k series only, high impedance (sensor MOTION line), threshold VTHM 0.89 V."""
    if divide:
        R(sh, "330k", (x, y - 10), sig, f"{out}_D", rot=90)
        R(sh, "330k", (x + 10, y + 5), f"{out}_D", "GND")
    else:
        R(sh, "1k", (x, y - 10), sig, f"{out}_D", rot=90)
    R(sh, "10k", (x, y + 30), vth, f"{out}_TH", rot=90)
    sh.part("Comparator:TLV3501AIDBV", ref("U"), "TLV3501", (x + 35, y + 10), 0, None,
            {"-": f"{out}_D", "+": f"{out}_TH", "V+": "+3V3", "V-": "GND", "SHDN": "GND", "~": out})
    R(sh, "1M", (x + 55, y + 35), out, f"{out}_TH", rot=90)
    C(sh, "100nF", (x + 70, y + 10))


def closer_channel(sh, n, label, x, y):
    a, b = f"CH{n}_A", f"CH{n}_B"
    sh.text(f"Closer ({label}): the one direct-wiring channel (mouse left click, or one key at a time). Two leads:\n"
            f"A = DUT switch input (sensed node), B = switch GND / other side.\n"
            f"Fit TMUX1101 (default, ns, bidirectional) OR CPC1017N + 220R (isolated option, DNP).\n"
            f"JP{5 + n} (B=GND, open): bridge only for a DUT with no GND path to the board (battery wireless)\n"
            f"and B on the switch GND terminal ('gnd' wiring); never for 'vcc' / 'matrix'.", (x - 10, y - 36))
    sh.part("Connector_Generic:Conn_01x02", ref("J"), f"{label} (A,B)", (x, y), 0, FP_TB2,
            {"1": a, "2": b})
    sh.part("Jumper:SolderJumper_2_Open", f"JP{5 + n}", "B=GND", (x - 5, y + 25), 90, FP_SJ,
            {"1": b, "2": "GND"})
    sh.part("Diode:ESD9B5.0ST5G", ref("D"), "ESD9B5.0ST5G", (x + 20, y + 25), 90, None, {"1": a, "2": "GND"})
    sh.part("Diode:ESD9B5.0ST5G", ref("D"), "ESD9B5.0ST5G", (x + 32, y + 25), 90, None, {"1": b, "2": "GND"})
    sh.part("Analog_Switch:TMUX1101DBV", ref("U"), "TMUX1101", (x + 60, y - 5), 0, None,
            {"1": "CL1_S" if n == 1 else a, "2": b, "4": f"CTRL{n}", "5": "VSW", "3": "GND"})
    C(sh, "100nF", (x + 85, y - 5), "VSW", "GND")
    R(sh, "100k", (x + 50, y + 20), f"CTRL{n}", "GND")
    R(sh, "220 DNP", (x + 60, y + 40), f"CTRL{n}", f"PM{n}_A", rot=90, dnp=True)
    sh.part("Relay_SolidState:CPC1017N", ref("U"), "CPC1017N DNP", (x + 85, y + 42.54), 0, None,
            {"1": f"PM{n}_A", "2": "GND", "4": a, "3": b}, dnp=True)
    sense_frontend(sh, a, f"SENSE{n}", x + 120, y)


def input_channel(sh, name, label, x, y, divide=True, vth="VTH", pullup=True, fp=FP_TB2):
    sh.text(f"{label}", (x - 10, y - 25))
    ext = f"{name}_EXT"
    sh.part("Connector_Generic:Conn_01x02", ref("J"), f"{name} (SIG, GND)", (x, y), 0, fp, {"1": ext, "2": "GND"})
    sh.part("Diode:ESD9B5.0ST5G", ref("D"), "ESD9B5.0ST5G", (x + 20, y + 25), 90, None, {"1": ext, "2": "GND"})
    if pullup:
        R(sh, "10k", (x + 40, y - 15), ext, f"{name}_PU")
        sh.part("Connector_Generic:Conn_01x02", ref("JP"), "PULLUP", (x + 55, y - 20), 0,
                "Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical", {"1": f"{name}_PU", "2": "+3V3"})
    sense_frontend(sh, ext, name, x + 120, y, divide, vth)


def usb_c(sh, label, at, vbus, dp, dm, cc_prefix, shield):
    sh.part("Connector:USB_C_Receptacle_USB2.0_16P", ref("J"), label, at, 0, FP_USBC,
            {"VBUS": vbus, "CC1": f"{cc_prefix}_CC1", "CC2": f"{cc_prefix}_CC2", "A7": dm, "B7": dm,
             "A6": dp, "B6": dp, "SBU1": None, "SBU2": None, "GND": "GND", "SHIELD": shield})
    R(sh, "5.1k", (at[0] + 40, at[1] - 10), f"{cc_prefix}_CC1", "GND")
    R(sh, "5.1k", (at[0] + 50, at[1] - 10), f"{cc_prefix}_CC2", "GND")
    R(sh, "1M", (at[0] - 15, at[1] + 45), shield, "GND")
    C(sh, "4.7nF", (at[0] - 5, at[1] + 45), shield, "GND")


def build():
    sheets = []

    # ------------------------------------------------------------ power
    pw = Sheet("Power", "power.kicad_sch", "Power: CONTROL USB 5 V logic, 12 V jack for the solenoid and the EM driver")
    sheets.append(pw)
    pw.text("Logic runs from the CONTROL USB-C VBUS: polyfuse -> +5V -> AMS1117-3.3 -> +3V3.\n"
            "+5V also feeds the DUT VBUS switch (USB sheet). VSW (closer supply) is 3.3 V or 5 V by jumper.", (20, 20))
    pw.part("Device:Polyfuse", ref("F"), "1.5A hold", (40, 60), 90, "Fuse:Fuse_1206_3216Metric",
            {"1": "VBUS_CTL", "2": "+5V"})
    C(pw, "10uF", (70, 65), "+5V", "GND", FP_C0805)
    flag(pw, "+5V", (85, 50))
    pw.part("Regulator_Linear:AMS1117-3.3", ref("U"), "AMS1117-3.3", (110, 60), 0, None,
            {"VI": "+5V", "VO": "+3V3", "GND": "GND"})
    C(pw, "22uF", (135, 65), "+3V3", "GND", FP_C0805)
    C(pw, "100nF", (150, 65), "+3V3", "GND")
    flag(pw, "GND", (165, 50))
    R(pw, "1k", (185, 60), "+3V3", "LED_PWR")
    pw.part("Device:LED", ref("D"), "red", (200, 75), 90, FP_LED, {"2": "LED_PWR", "1": "GND"})
    pw.part("Connector_Generic:Conn_01x03", ref("JP"), "VSW (3V3 / VSW / 5V)", (240, 60), 0, FP_HDR3,
            {"1": "+3V3", "2": "VSW", "3": "+5V"})
    C(pw, "1uF", (265, 65), "VSW", "GND")
    flag(pw, "VSW", (280, 50))
    pw.text("Sense threshold VTH = 0.42 V (0.84 V at the DUT node after the /2 divider).", (230, 95))
    R(pw, "82k", (245, 115), "+3V3", "VTH")
    R(pw, "12k", (245, 135), "VTH", "GND")
    C(pw, "100nF", (260, 135), "VTH", "GND")
    pw.text("MOTION threshold VTHM = 0.89 V (direct, for 1.8 V and 3.3 V sensor logic).", (300, 95))
    R(pw, "27k", (315, 115), "+3V3", "VTHM")
    R(pw, "10k", (315, 135), "VTHM", "GND")
    C(pw, "100nF", (330, 135), "VTHM", "GND")

    pw.text("12 V DC jack (centre +): one 12 V adapter rated 3 A or more feeds the sensor-jig solenoid (its own\n"
            "polyfuse / Schottky / TVS / bulk on the solenoid sheet) and the EM H-bridge (optional, use unknown).\n"
            "Polyfuse 3 A hold, reverse-polarity Schottky, TVS (bulk: C52 / C51 at the loads). Not needed for direct-wiring measurements.", (20, 160))
    pw.part("Connector:Barrel_Jack", ref("J"), "12V DC", (40, 200), 0,
            "itlubs:BarrelJack_CUI_PJ-063AH_Horizontal_EdgeTrim", {"1": "DC_IN", "2": "GND"})
    pw.part("Device:Polyfuse", ref("F"), "3A hold", (70, 197.15), 90, "Fuse:Fuse_1812_4532Metric",
            {"1": "DC_IN", "2": "DC_F"})
    pw.part("Diode:SS34", ref("D"), "SS34", (100, 197.15), 180, None, {"2": "DC_F", "1": "+12V"})
    pw.part("Diode:SMAJ15A", ref("D"), "SMAJ15A", (125, 215), 90, None, {"1": "+12V", "2": "GND"})
    with removed():     # rev C: no jack bulk cap; C52 (solenoid) and C51 (EM) are the 12 V bulk
        pw.part("Device:C_Polarized", ref("C"), "330uF 35V", (145, 215), 0, "Capacitor_THT:CP_Radial_D10.0mm_P5.00mm",
                {"1": "+12V", "2": "GND"})
    C(pw, "100nF", (160, 215), "+12V", "GND")
    flag(pw, "+12V", (175, 195))

    # ------------------------------------------------------------ mcu
    mc = Sheet("MCU", "mcu.kicad_sch", "STM32H743VIT6 core", paper="A2")
    sheets.append(mc)
    mc.part("MCU_ST_STM32H7:STM32H743VITx", ref("U"), "STM32H743VIT6", (260, 210), 0, None,
            MCU_NETS, default_nc=True)
    mc.text("Decoupling: 100 nF per VDD pin + 4.7 uF bulk. VCAP: 2 x 2.2 uF low-ESR (LDO mode).\n"
            "PC2_C/PC3_C carry ULPI DIR/NXT: firmware must close the PC2SO/PC3SO analog switches (SYSCFG_PMCR).",
            (30, 30))
    for i in range(6):
        C(mc, "100nF", (30 + i * 10, 55))
    C(mc, "4.7uF", (100, 55), fp=FP_C0805)
    C(mc, "2.2uF", (120, 55), "VCAP1", "GND")
    C(mc, "2.2uF", (130, 55), "VCAP2", "GND")
    mc.text("VDDA / VREF+ filter", (30, 80))
    mc.part("Device:FerriteBead_Small", ref("FB"), "600R@100MHz", (35, 100), 0, "Inductor_SMD:L_0603_1608Metric",
            {"1": "+3V3", "2": "VDDA"})
    C(mc, "1uF", (55, 100), "VDDA", "GND")
    C(mc, "100nF", (65, 100), "VDDA", "GND")
    flag(mc, "VDDA", (80, 95))
    mc.text("Reset / boot (v1.1: user button SW1 and its pull-up removed, PC13 unused by the firmware)", (30, 125))
    C(mc, "100nF", (35, 140), "NRST", "GND")
    R(mc, "10k", (50, 140), "BOOT0", "GND")
    with removed():     # v1.1: PC13 user button had no firmware function (an extended part, $3 loading fee)
        mc.part("Switch:SW_Push", ref("SW"), "BTN", (75, 140), 0, "Button_Switch_SMD:SW_SPST_TL3342",
                {"1": "BTN", "2": "GND"})
        R(mc, "10k", (95, 135), "+3V3", "BTN")
    mc.text("HSE 25 MHz", (30, 165))
    mc.part("Device:Crystal_GND24", ref("Y"), "25MHz", (55, 185), 0, "Crystal:Crystal_SMD_3225-4Pin_3.2x2.5mm",
            {"1": "HSE_IN", "3": "HSE_OUT", "2": "GND", "4": "GND"})
    C(mc, "12pF", (40, 205), "HSE_IN", "GND")
    C(mc, "12pF", (70, 205), "HSE_OUT", "GND")
    mc.text("SWD (ARM 10-pin 1.27 mm)", (30, 235))
    mc.part("Connector:Conn_ARM_JTAG_SWD_10", ref("J"), "SWD", (60, 265), 0,
            "Connector_PinHeader_1.27mm:PinHeader_2x05_P1.27mm_Vertical",
            {"1": "+3V3", "2": "SWDIO", "4": "SWCLK", "6": "SWO", "8": None, "10": "NRST",
             "3": "GND", "5": "GND", "9": "GND"})
    mc.text("Status LED, MARKER output (mirrors every closer / solenoid command: scope or logic-analyzer trigger)", (30, 305))
    R(mc, "1k", (45, 320), "LED_STAT", "LED_STAT_R", rot=90)
    mc.part("Device:LED", ref("D"), "white", (65, 330), 90, FP_LED, {"2": "LED_STAT_R", "1": "GND"})
    mc.part("Connector_Generic:Conn_01x02", ref("J"), "MARKER (OUT, GND)", (100, 330), 0,
            "Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical", {"1": "MARKER_EXT", "2": "GND"})
    R(mc, "100", (125, 320), "MARKER", "MARKER_EXT", rot=90)
    for i in range(4):
        mc.part("Mechanical:MountingHole", ref("H"), "M3", (40 + i * 15, 370), 0, FP_HOLE, {})

    # ------------------------------------------------------------ usb
    us = Sheet("USB", "usb.kicad_sch", "CONTROL (FS CDC) and HS DUT host port", paper="A2")
    sheets.append(us)
    us.text("CONTROL: USB-C, OTG_FS device (CDC -> web/benchmark over Web Serial). Powers the board.", (20, 20))
    usb_c(us, "USB-C CONTROL", (40, 60), "VBUS_CTL", "CTL_DP", "CTL_DM", "CTL", "SHIELD_CTL")
    flag(us, "VBUS_CTL", (25, 30))
    us.part("Power_Protection:USBLC6-2SC6", ref("U"), "USBLC6-2SC6", (130, 70), 0, None,
            {"1": "CTL_DP", "6": "CTL_DP", "3": "CTL_DM", "4": "CTL_DM", "5": "VBUS_CTL", "2": "GND"})

    us.text("HS port: OTG_HS + USB3300 ULPI PHY (480 Mbit/s), host only: the board is the host of the device\n"
            "under test on the USB-A 'DUT' port and timestamps its HID reports (XLAT-style capture).\n"
            "PHY D+/D- -> USBLC6 -> USB-A directly (no mux). 90 ohm differential, solid GND reference (4-layer).", (20, 130))
    with removed():     # rev C: HS HID USB-C port and its mux
        usb_c(us, "USB-C HS HID", (40, 190), "VBUS_HID", "HID_DP", "HID_DM", "HID", "SHIELD_HID")
        R(us, "100k", (100, 230), "VBUS_HID", "HID_VBUS_DET", rot=90)
        R(us, "100k", (115, 245), "HID_VBUS_DET", "GND")
        flag(us, "VBUS_HID", (25, 160))
        us.part("Power_Protection:USBLC6-2SC6", ref("U"), "USBLC6-2SC6", (130, 200), 0, None,
                {"1": "HID_DP", "6": "HID_DP", "3": "HID_DM", "4": "HID_DM", "5": "+5V", "2": "GND"})
    us.part("Connector:USB_A", ref("J"), "USB-A DUT", (40, 310), 0, "itlubs:USB_A_Molex_67643_Horizontal_EdgeTrim",
            {"VBUS": "VBUS_DUT", "D+": "DUT_DP", "D-": "DUT_DM", "GND": "GND", "Shield": "SHIELD_A"})
    R(us, "1M", (25, 345), "SHIELD_A", "GND")
    C(us, "4.7nF", (35, 345), "SHIELD_A", "GND")
    us.part("Power_Protection:USBLC6-2SC6", ref("U"), "USBLC6-2SC6", (100, 320), 0, None,
            {"1": "DUT_DP", "6": "DUT_DP", "3": "DUT_DM", "4": "DUT_DM", "5": "VBUS_DUT", "2": "GND"})
    us.part("Power_Management:TPS2051CDBV", ref("U"), "TPS2051C", (100, 380), 0, None,
            {"IN": "+5V", "EN": "ULPI_CPEN", "GND": "GND", "OUT": "VBUS_DUT", "~{FLT}": "DUT_OC"})
    R(us, "10k", (125, 365), "+3V3", "DUT_OC")
    us.part("Device:C_Polarized", ref("C"), "150uF 25V", (140, 395), 0, "Capacitor_SMD:CP_Elec_6.3x7.7",
            {"1": "VBUS_DUT", "2": "GND"})
    C(us, "1uF", (75, 400), "+5V", "GND")

    with removed():
        us.part("Interface_USB:FSUSB42MUX", ref("U"), "FSUSB42", (200, 230), 0, None,
                {"D+": "PHY_DP", "D-": "PHY_DM", "HSD1+": "HID_DP", "HSD1-": "HID_DM",
                 "HSD2+": "DUT_DP", "HSD2-": "DUT_DM", "SEL": "HS_SEL", "~{OE}": "HS_OE", "VCC": "+3V3", "GND": "GND"})
        C(us, "100nF", (225, 245))
        R(us, "10k", (180, 265), "HS_OE", "+3V3")

    us.part("Interface_USB:USB3300-EZK", ref("U"), "USB3300-EZK", (330, 230), 0, None, {
        "VBUS": "VBUS_DUT", "DM": "DUT_DM", "DP": "DUT_DP", "ID": "GND",
        "XO": "ULPI_XO", "XI": "ULPI_XI", "CPEN": "ULPI_CPEN", "EXTVBUS": "GND",
        "REG_EN": "+3V3", "RBIAS": "ULPI_RBIAS", "VDD3.3": "+3V3", "GND": "GND",
        "15": "PHY_VDD18", "26": "PHY_VDD18", "29": "PHY_VDDA18",
        "DATA0": "ULPI_D0", "DATA1": "ULPI_D1", "DATA2": "ULPI_D2", "DATA3": "ULPI_D3",
        "DATA4": "ULPI_D4", "DATA5": "ULPI_D5", "DATA6": "ULPI_D6", "DATA7": "ULPI_D7",
        "NXT": "ULPI_NXT", "DIR": "ULPI_DIR", "STP": "ULPI_STP", "CLKOUT": "ULPI_CK",
        "RESET": "ULPI_RST"})
    us.text("ULPI: 12 lines short and length-matched (60 MHz).", (280, 160))
    R(us, "12k 1%", (285, 280), "ULPI_RBIAS", "GND")
    R(us, "10k", (390, 280), "ULPI_RST", "GND")
    us.part("Device:Crystal_GND24", ref("Y"), "24MHz", (270, 300), 0, "Crystal:Crystal_SMD_3225-4Pin_3.2x2.5mm",
            {"1": "ULPI_XI", "3": "ULPI_XO", "2": "GND", "4": "GND"})
    C(us, "18pF", (255, 320), "ULPI_XI", "GND")
    C(us, "18pF", (285, 320), "ULPI_XO", "GND")
    for i in range(4):
        C(us, "100nF", (300 + i * 10, 150))
    C(us, "4.7uF", (340, 150), fp=FP_C0805)
    # USB3300 pins 15 and 26 share one digital 1.8 V rail; pin 29 (analog) stays separate.
    us.text("U pins 15+26 joined (common digital 1.8 V); pin 29 separate.", (345, 167))
    C(us, "4.7uF", (380, 190), "PHY_VDD18", "GND", FP_C0805)
    C(us, "4.7uF", (395, 190), "PHY_VDD18", "GND", FP_C0805)
    C(us, "4.7uF", (410, 190), "PHY_VDDA18", "GND", FP_C0805)

    # ------------------------------------------------------------ closers / inputs
    ch = Sheet("Closers", "closers.kicad_sch", "Direct-wiring closer, onset sensing, MOTION input, scope port", paper="A2")
    sheets.append(ch)
    closer_channel(ch, 1, "CLICK/KEY", 40, 60)
    with removed():     # rev C: one closer channel; no CONTACT / PC IN inputs
        for k, label in enumerate(["SENS OUT", "KEY1 OUT", "KEY2 OUT"]):
            closer_channel(ch, k + 2, label, 40, 145 + k * 85)
        input_channel(ch, "CONTACT", "", 300, 60)
        input_channel(ch, "PC_IN", "", 300, 160)
    input_channel(ch, "MOTION", "MOTION: mouse sensor MOTION output (PAW3395-pinout sensors: pin 9 MOTION, pin 3 GND),\n"
                  "active low, 1.8/3.3 V. High impedance (1k series, no divider, no pull-up), threshold 0.89 V,\n"
                  "TIM2_CH3 hardware capture. Keep the SIG/GND pair short and twisted (5.08 mm screw terminal,\n"
                  "same KF128-5.08-2P as the click terminal: sensor pin 9 -> MOTION, pin 3 -> GND).",
                  300, 60, divide=False, vth="VTHM", pullup=False)

    # ------------------------------------------------------------ em
    em = Sheet("EM driver", "em.kicad_sch", "EM OUT H-bridge (as on the original board; use unknown / optional)")
    sheets.append(em)
    em.text("DRV8871 H-bridge from +12V. Both outputs float relative to GND: never clip OUT1/OUT2 to GND\n"
            "(baseline board silk: 'NO GND CLIP'). ILIM 30k -> about 2 A limit (check datasheet).\n"
            "Kept from the original H743 board; what it drove on the jig is unknown, so it is optional.\n"
            "The sensor-jig plate is moved by the solenoid (solenoid sheet), not by this output.", (20, 20))
    em.part("Driver_Motor:DRV8871DDA", ref("U"), "DRV8871", (80, 80), 0, None,
            {"IN1": "EM_IN1", "IN2": "EM_IN2", "VM": "+12V", "GND": "GND", "OUT1": "EM_OUT1",
             "OUT2": "EM_OUT2", "ILIM": "EM_ILIM"})
    R(em, "30k", (60, 115), "EM_ILIM", "GND")
    R(em, "100k", (40, 70), "EM_IN1", "GND")
    R(em, "100k", (40, 90), "EM_IN2", "GND")
    C(em, "100nF", (110, 110), "+12V", "GND")
    # C51: solid polymer bulk (ripple of EM chopping at ITRIP, hardware/sim C51 ripple sweep)
    em.part("Device:C_Polarized", ref("C"), "100uF 25V polymer", (125, 110), 0, "Capacitor_SMD:CP_Elec_6.3x7.7",
            {"1": "+12V", "2": "GND"})
    em.part("Connector_Generic:Conn_01x02", ref("J"), "EM OUT (OUT1, OUT2) NO GND CLIP", (160, 80), 0, FP_TB2,
            {"1": "EM_OUT1", "2": "EM_OUT2"})

    # ------------------------------------------------------------ solenoid
    so = Sheet("Solenoid driver", "sol.kicad_sch", "Sensor-jig solenoid: fed from the 12 V jack, low-side N-MOSFET, clamp, drive sense")
    sheets.append(so)
    so.text("Sensor jig: a 12 V push-pull solenoid (TSN0101B 12VDC 1.2A, about 10 ohm) pushes the plate under the\n"
            "mouse sensor. Supply from the board 12 V jack (J1), solenoid on SOL OUT (+12V, SW), low-side\n"
            "logic-level N-MOSFET, SOL GATE test pad. Not for pressing buttons (buttons are direct wiring).", (20, 20))
    so.text("Solenoid supply: permanently from +12V (J1 jack, one adapter >= 3 A for solenoid and EM), through the\n"
            "solenoid's own polyfuse 1.5 A hold (1.2 A continuous coil), Schottky (isolates its bulk cap), TVS, bulk.", (20, 45))
    with removed():     # rev C: no separate SOL12V input
        so.part("Connector_Generic:Conn_01x02", ref("J"), "SOL12V (+, GND)", (30, 80), 0, FP_TB2,
                {"1": "SOL_VIN", "2": "GND"})
    so.part("Device:Polyfuse", ref("F"), "1.5A hold", (60, 77.46), 90, "Fuse:Fuse_1812_4532Metric",
            {"1": "+12V", "2": "SOL_F"})
    so.part("Diode:SS34", ref("D"), "SS34", (90, 77.46), 180, None, {"2": "SOL_F", "1": "SOL_12V"})
    so.part("Diode:SMAJ15A", ref("D"), "SMAJ15A", (115, 95), 90, None, {"1": "SOL_12V", "2": "GND"})
    so.part("Device:C_Polarized", ref("C"), "220uF 25V", (135, 95), 0, "Capacitor_THT:CP_Radial_D8.0mm_P3.50mm",
            {"1": "SOL_12V", "2": "GND"})
    C(so, "100nF", (150, 95), "SOL_12V", "GND")
    flag(so, "SOL_12V", (165, 75))
    with removed():     # rev C: fixed +12V feed (F3 pin 1) instead of the SOL<-12V jumper
        so.part("Connector_Generic:Conn_01x02", ref("JP"), "SOL<-12V (DNP / open)", (185, 80), 0,
                "Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical", {"1": "+12V", "2": "SOL_12V"})

    so.text("Gate drive: SOL_IN (PE13, 3.3 V) -> 74AHCT1G125 at +5V (TTL input) -> 22R -> gate, so the FET is\n"
            "driven at 5 V where its Rds(on) is specified (BUK9M15-60EX: 60 V, 13 mohm at 5 V, logic level).\n"
            "100k pulldowns on SOL_IN and on the gate keep the solenoid off while the MCU is in reset or unpowered.",
            (20, 130))
    R(so, "100k", (35, 165), "SOL_IN", "GND")
    so.part("74xGxx:74AHCT1G125", ref("U"), "74AHCT1G125", (70, 160), 0, "Package_TO_SOT_SMD:SOT-23-5",
            {"2": "SOL_IN", "1": "GND", "5": "+5V", "3": "GND", "4": "SOL_DRV"})
    C(so, "100nF", (90, 180), "+5V", "GND")
    R(so, "22", (105, 160), "SOL_DRV", "SOL_GATE", rot=90)
    R(so, "100k", (120, 175), "SOL_GATE", "GND")
    so.part("Transistor_FET:BUK9M15-60EX", ref("Q"), "BUK9M15-60EX", (140, 160), 0, None,
            {"4": "SOL_GATE", "5": "SOL_SW", "1": "GND", "2": "GND", "3": "GND"})
    so.part("Connector:TestPoint", ref("TP"), "SOL GATE", (120, 145), 0,
            "TestPoint:TestPoint_Pad_D1.5mm", {"1": "SOL_GATE"})
    so.part("Connector:TestPoint", ref("TP"), "SOL SW", (155, 145), 0,
            "TestPoint:TestPoint_Pad_D1.5mm", {"1": "SOL_SW"})
    so.part("Connector_Generic:Conn_01x02", ref("J"), "SOL OUT (+12V, SW)", (200, 150), 0, FP_TB2,
            {"1": "SOL_12V", "2": "SOL_SW"})

    so.text("Clamp at turn-off: SS34 (3 A, 40 V) from SW to SOL_CLAMP, then SMAJ18A to SOL_12V.\n"
            "JP fitted (default): TVS shorted = plain flyback diode (slow decay, Vds about 12.5 V).\n"
            "JP open: fast decay, SW clamps near 12 + 29 V (SMAJ18A Vc) + 0.5 = about 42 V < 60 V Vds;\n"
            "the coil current (1.2 A) collapses about 3x faster so the plate is released sooner.", (180, 175))
    so.part("Diode:SS34", ref("D"), "SS34", (200, 205), 0, None, {"2": "SOL_SW", "1": "SOL_CLAMP"})
    so.part("Diode:SMAJ18A", ref("D"), "SMAJ18A", (230, 205), 0, None, {"1": "SOL_CLAMP", "2": "SOL_12V"})
    so.part("Connector_Generic:Conn_01x02", ref("JP"), "SLOW DECAY (fitted)", (230, 225), 0,
            "Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical", {"1": "SOL_CLAMP", "2": "SOL_12V"})

    so.text("Drive-start sense: SW falls from 12 V to ~0 when the FET turns on. 33k/10k divider (12 V -> 2.8 V),\n"
            "BAT54S clamps to +3V3/GND (fast-decay spikes), into PD15 SOL_SENSE (TIM4_CH4 capture planned,\n"
            "EXTI15 + TIM2 count in the skeleton). The SW falling edge is the hardware 'solenoid drive start'.",
            (20, 250))
    R(so, "33k", (60, 280), "SOL_SW", "SOL_SENSE", rot=90)
    R(so, "10k", (80, 295), "SOL_SENSE", "GND")
    so.part("Diode:BAT54S", ref("D"), "BAT54S", (110, 280), 0, None,
            {"1": "GND", "3": "SOL_SENSE", "2": "+3V3"})

    # ------------------------------------------------------------ rev C additions (last: keeps every
    # earlier reference and symbol UUID unchanged)
    scope_port(ch, so)
    closer_limit(ch)
    # ------------------------------------------------------------ v1.0 addition (last, same reason)
    reference_device(sheets, ch)
    # ------------------------------------------------------------ v1.1 addition (last, same reason)
    slide_start_input(ch)
    return sheets


def slide_start_input(ch):
    """v1.1: slide-start input J21 for the end-to-end sensor latency (slide moves -> HID report).

    The solenoid drive edge is not the start of motion (the solenoid's mechanical delay varies), so
    the sensor jig closes a contact while the slide rests on its home stop: a brass screw in the
    home-stop bridge touches a brass insert on the slide's front tab, wired to J21 SIG and GND.
    The slide is held on the stop by the plunger return force, so the contact is closed at rest
    and opens at the first micrometres of travel.  R pull-up 5.1k to +3V3 (0.65 mA closed), ESD at
    the terminal, then 1k + 18 pF into PA1 = TIM2_CH2: the same 32-bit 200 MHz timer as
    MOTION (CH3) and SENSE1 (CH1), hardware capture of the rising (contact opens) edge: (5.1k + 1k) x 18 pF plus the ESD diode
    give a rise time constant under 0.2 us, a constant offset far below the latency resolution.  A 3.3 V
    push-pull sensor output (e.g. a slotted optical switch module) can drive SIG instead; PA1 is
    5 V tolerant through the 1k.  Added last so every earlier reference and UUID stays unchanged."""
    ch.text("SLIDE START (J21, SIG GND): jig home-stop contact, closed while the slide rests on the stop,\n"
            "opens when the slide starts moving. 5.1k pull-up, ESD, 1k + 18pF -> PA1 TIM2_CH2 capture\n"
            "(same timer as MOTION). A 3.3 V push-pull sensor output may drive SIG instead.", (300, 260))
    ch.part("Connector_Generic:Conn_01x02", ref("J"), "SLIDE (SIG, GND)", (300, 285), 0, FP_TB2,
            {"1": "SLIDE_EXT", "2": "GND"})
    ch.part("Diode:ESD9B5.0ST5G", ref("D"), "ESD9B5.0ST5G", (320, 310), 90, None, {"1": "SLIDE_EXT", "2": "GND"})
    R(ch, "5.1k", (340, 275), "+3V3", "SLIDE_EXT")
    R(ch, "1k", (360, 290), "SLIDE_EXT", "SLIDE", rot=90)
    C(ch, "18pF", (380, 305), "SLIDE", "GND")


def closer_limit(ch):
    """R76 in series with the closer switch (TMUX1101 S1 -> R76 -> CH1_A).

    Closing on a DUT debounce capacitor (up to 100 nF at 5 V) dumped it through the TMUX1101
    Ron alone: ~1.9 A peak, over the 300 mA Ipeak rating.  18R holds the peak to 272 mA at a
    5.25 V DUT rail in the fast corner, and keeps the worst-case press-latency variable error
    at +4.8 us (< 5 us); 22R would give +5.5 us (hardware/sim, closer study).  SENSE1, the scope
    tap, the ESD diode and J7 stay on the CH1_A (DUT) side, so the onset is still read at the
    DUT node.  Added last so every earlier reference and UUID stays unchanged."""
    ch.text("R76 18R limits the closer current when it shorts a DUT debounce cap (100 nF at 5 V:\n"
            "272 mA peak vs TMUX1101 Ipeak 300 mA). SENSE1 / scope / ESD stay on the CH1_A (DUT) side.", (115, 32))
    ch.part("Device:R", ref("R"), "18", (125, 40), 90, "Resistor_SMD:R_0402_1005Metric",
            {"1": "CL1_S", "2": "CH1_A"})


def reference_device(sheets, ch):
    """v1.0: a second, independent MCU on the board that is a USB HID device of known latency.

    CH32V305RBT6 (QingKe V4F RISC-V, 144 MHz, USBHS controller with its own 480 Mbit/s PHY on
    PB6/PB7).  It is not wired to the DUT port: its own USB-C receptacle J19 is plugged into the
    DUT USB-A J6 with a short loop cable, exactly like a real mouse, so the J6 HS pair keeps no
    stub or switch.  It runs from the board +3V3; the loop cable's VBUS only drives a detect
    divider (no back-feed into +3V3).

    Stimulus: header J18 (2 x 3, default no shunt) on the Closers sheet routes either the closer
    node (CH1_A through 220R, with CH1_B grounded by the 3-4 shunt) or the H743 REF_TRIG GPIO
    (PB8) to REF_STIM = PA8 / TIM1_CH1 input capture of the reference MCU.  With no shunt the
    closer node only sees the 220R stub, as for the scope taps.  REF_STIM idles high (10k), so the
    closer then works the reference input like a common-GND mouse switch.

    Debug: J20 (3V3, GND, SWDIO, SWCLK, TX, RX: WCH-LinkE order), BOOT0 header JP7, LED D22, and
    TP4 = REF_MARK (a GPIO the firmware toggles when the report is loaded, for the scope).
    Pin map: firmware/refdev/README.md.  Added last so every earlier reference and UUID stays."""
    ch.text("Reference device input select J18 (2 x 3, no shunt by default = normal DUT measurement):\n"
            "  1-2 + 3-4: closer node A (220R) -> REF_STIM and closer B -> GND (the closer works the reference input)\n"
            "  5-6: H743 REF_TRIG GPIO -> REF_STIM.  Never fit 1-2 or 3-4 while a DUT is wired to J7.", (40, 300))
    R(ch, "220", (50, 330), "CH1_A", "REF_A", rot=90)
    ch.part("Connector_Generic:Conn_02x03_Odd_Even", ref("J"), "REF IN SEL", (90, 335), 0,
            "Connector_PinHeader_2.54mm:PinHeader_2x03_P2.54mm_Vertical",
            {"1": "REF_A", "2": "REF_STIM", "3": "CH1_B", "4": "GND", "5": "REF_TRIG_R", "6": "REF_STIM"})
    rd = Sheet("Reference device", "refdev.kicad_sch",
               "Reference device: CH32V305 USB HS HID of known latency (loop cable to the DUT port)", paper="A3")
    sheets.append(rd)
    rd.text("Reference device (v1.0): independent CH32V305RBT6, USBHS device with internal 480 Mbit/s PHY.\n"
            "J19 USB-C -> short loop cable -> DUT USB-A J6, like a real DUT (no stub / switch on the J6 HS pair).\n"
            "Powered from +3V3; the loop-cable VBUS only feeds the 47k/68k detect divider (PB12).\n"
            "Stimulus REF_STIM = PA8 / TIM1_CH1 capture, from header J18 on the Closers sheet (default open).",
            (20, 15))
    nets = {
        "VBAT": "+3V3", "VDD": "+3V3", "VIO": "+3V3", "VDDA": "+3V3", "VSS": "GND", "VSSA": "GND",
        "OSC_IN": "REF_XI", "OSC_OUT": "REF_XO", "~{RST}": "REF_NRST", "BOOT0": "REF_BOOT0",
        "PB6": "REF_DM", "PB7": "REF_DP",                   # USBHS (internal HS PHY)
        "SWDIO": "REF_SWDIO", "SWCLK": "REF_SWCLK",         # 2-wire debug (WCH-LinkE)
        "PA8": "REF_STIM",                                  # TIM1_CH1 input capture
        "PA9": "REF_TX", "PA10": "REF_RX",                  # USART1 debug
        "PB12": "REF_VBUS_DET", "PB8": "REF_LED", "PB9": "REF_MARK",
        "PB2": "REF_BOOT1",                                 # BOOT1: 10k pull-down below
    }
    rd.part("MCU_WCH_RiscV:CH32V30xRxTx", ref("U"), "CH32V305RBT6", (150, 110), 0, None, nets, default_nc=True)
    rd.text("Decoupling: 100 nF at each VDD / VIO pin and VBAT, 1 uF + 100 nF at VDDA, 10 uF bulk.", (20, 45))
    for i in range(5):
        C(rd, "100nF", (25 + i * 10, 60))
    C(rd, "1uF", (75, 60))
    C(rd, "100nF", (85, 60))
    C(rd, "10uF", (95, 60), fp=FP_C0805)
    rd.text("HSE 24 MHz (same part as the USB3300 crystal): USBHS PLL reference 24/6 = 4 MHz, SYSCLK 144 MHz.", (20, 80))
    rd.part("Device:Crystal_GND24", ref("Y"), "24MHz", (45, 100), 0, "Crystal:Crystal_SMD_3225-4Pin_3.2x2.5mm",
            {"1": "REF_XI", "3": "REF_XO", "2": "GND", "4": "GND"})
    C(rd, "18pF", (30, 120), "REF_XI", "GND")
    C(rd, "18pF", (60, 120), "REF_XO", "GND")
    rd.text("USB: J19 USB-C (UFP, 5.1k CC pull-downs) -> USBLC6 -> PB6/PB7. 90 ohm pair over In1 GND.\n"
            "VBUS (from the DUT port through the loop cable) only drives the detect divider and the ESD VBUS pin.",
            (200, 150))
    usb_c(rd, "USB-C REFERENCE", (220, 190), "REF_VBUS", "REF_DP", "REF_DM", "REF", "SHIELD_REF")
    flag(rd, "REF_VBUS", (205, 165))
    rd.part("Power_Protection:USBLC6-2SC6", ref("U"), "USBLC6-2SC6", (300, 200), 0, None,
            {"1": "REF_DP", "6": "REF_DP", "3": "REF_DM", "4": "REF_DM", "5": "REF_VBUS", "2": "GND"})
    R(rd, "47k", (300, 240), "REF_VBUS", "REF_VBUS_DET", rot=90)
    R(rd, "68k", (315, 255), "REF_VBUS_DET", "GND")
    rd.text("Reset / boot: NRST has an internal pull-up. JP7 fitted = BOOT0 high (system bootloader).", (20, 140))
    C(rd, "100nF", (30, 155), "REF_NRST", "GND")
    R(rd, "10k", (50, 155), "REF_BOOT0", "GND")
    rd.part("Connector_Generic:Conn_01x02", "JP7", "REF BOOT0", (70, 155), 0,
            "Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical", {"1": "REF_BOOT0", "2": "+3V3"})
    rd.text("Debug J20 (WCH-LinkE order): 3V3, GND, SWDIO, SWCLK, TX, RX.", (20, 175))
    rd.part("Connector_Generic:Conn_01x06", ref("J"), "REF DEBUG", (40, 195), 0,
            "Connector_PinHeader_2.54mm:PinHeader_1x06_P2.54mm_Vertical",
            {"1": "+3V3", "2": "GND", "3": "REF_SWDIO", "4": "REF_SWCLK", "5": "REF_TX", "6": "REF_RX"})
    rd.text("Status LED and scope marker (report loaded).", (90, 175))
    R(rd, "1k", (95, 190), "REF_LED", "REF_LED_R", rot=90)
    rd.part("Device:LED", ref("D"), "white", (110, 200), 90, FP_LED, {"2": "REF_LED_R", "1": "GND"})
    rd.part("Connector:TestPoint", ref("TP"), "REF MARK", (130, 190), 0, "TestPoint:TestPoint_Pad_D1.5mm",
            {"1": "REF_MARK"})
    rd.text("Stimulus input: REF_STIM idles high (10k) so the closer works it like a common-GND switch.", (200, 45))
    R(rd, "10k", (215, 60), "+3V3", "REF_STIM")
    rd.text("H743 PB8 (REF_TRIG) -> 100R -> J18 pin 5 (GPIO stimulus).", (250, 80))
    R(rd, "100", (270, 95), "REF_TRIG", "REF_TRIG_R", rot=90)
    rd.text("BOOT1 = PB2 pulled low (10k): with JP7 fitted, BOOT0 high + BOOT1 low selects the system\n"
            "bootloader (UART recovery); a floating BOOT1 could sample high and select SRAM boot.", (20, 215))
    rd.part("Device:R", ref("R"), "10k", (50, 230), 0, FP_R0402, {"1": "REF_BOOT1", "2": "GND"})


def scope_port(ch, so):
    """Oscilloscope debug port: a jumper on J17 picks one source, U26 buffers it to the J8 terminal.

    Every source reaches J17 through its own 220R, so the header, the jumper and a stray short
    there never touch a measurement node directly.  The selected pin drives only the OPA365
    input (CMOS, pA bias, a few pF), never the probe: the scope cable, a 10x probe or a short
    on the J8 terminal load U26's output through R75 (100R), not the node.  That matters for
    CH1_A: the DUT switch input is a weak pull-up (MCU internal, ~10-100k) also sensed by the
    comparator, and a probe or a short there (even through 220R) would slow or fake its edges.
    MOTION_EXT may be open-drain for the same reason.  R74 (10M) keeps the buffer input defined
    with no jumper fitted.  It was 1M: with CH1_A selected that added a 1M load to a 100k DUT
    pull-up already loaded by the divider (hardware/sim); 10M is ~1 % and the OPA365 bias (pA)
    still leaves the open input within a mV of GND."""
    so.text("Scope tap of the solenoid drain SW: 10k / 1k (1/11). 12 V -> 1.09 V; fast-decay clamp ~42 V -> 3.8 V,\n"
            "so the tap stays inside the OPA365 input range (+5 V rail); Thevenin 0.9k, ~15 ns with the header.", (180, 250))
    R(so, "10k", (200, 280), "SOL_SW", "SC_SOL_DIV", rot=90)
    R(so, "1k", (215, 295), "SC_SOL_DIV", "GND")
    ch.text("Oscilloscope port (J8, SIG GND): fit ONE jumper on J17 to pick the source:\n"
            "  1-2 closer node A (CH1_A), 3-4 sensor MOTION (MOTION_EXT), 5-6 solenoid drain (SW / 11), 7-8 MARKER.\n"
            "Each source -> 220R -> J17; the common pin -> OPA365 unity buffer (+5V) -> 100R -> J8.\n"
            "The buffer keeps the probe and any short on J8 off the measurement nodes (CH1_A is a weak pull-up).\n"
            "TP3 = GND hook for the probe ground clip. J3 MARKER stays the scope trigger.", (300, 160))
    R(ch, "220", (310, 200), "CH1_A", "SCOPE_A", rot=90)
    R(ch, "220", (310, 215), "MOTION_EXT", "SCOPE_MOT", rot=90)
    R(so, "220", (230, 280), "SC_SOL_DIV", "SCOPE_SOL", rot=90)
    R(ch, "220", (310, 230), "MARKER", "SCOPE_MRK", rot=90)
    ch.part("Connector_Generic:Conn_02x04_Odd_Even", ref("J"), "SCOPE SEL (jumper)", (345, 210), 0,
            "Connector_PinHeader_2.54mm:PinHeader_2x04_P2.54mm_Vertical",
            {"1": "SCOPE_A", "3": "SCOPE_MOT", "5": "SCOPE_SOL", "7": "SCOPE_MRK",
             "2": "SCOPE_IN", "4": "SCOPE_IN", "6": "SCOPE_IN", "8": "SCOPE_IN"})
    R(ch, "10M", (370, 225), "SCOPE_IN", "GND")
    ch.part("Amplifier_Operational:OPA365xxDBV", ref("U"), "OPA365", (395, 210), 0, None,
            {"+": "SCOPE_IN", "-": "SCOPE_BUF", "~": "SCOPE_BUF", "V+": "+5V", "V-": "GND"})
    C(ch, "100nF", (395, 235), "+5V", "GND")
    R(ch, "100", (420, 205), "SCOPE_BUF", "SCOPE_OUT", rot=90)
    # the freed SENS OUT terminal (J8, same KF128-5.08-2P part and board spot) is the scope terminal
    # pin 2 = SIG: on the board (terminal turned to the edge) SIG is then the left screw, so the
    # silk "오실로스코프 (SIG GND)" reads in screw order
    ch.part("Connector_Generic:Conn_01x02", "J8", "SCOPE (GND, SIG)", (450, 210), 0, FP_TB2,
            {"1": "GND", "2": "SCOPE_OUT"})
    ch.part("Diode:ESD9B5.0ST5G", ref("D"), "ESD9B5.0ST5G", (440, 235), 90, None, {"1": "SCOPE_OUT", "2": "GND"})
    ch.part("Connector:TestPoint", ref("TP"), "GND HOOK", (465, 235), 0,
            "TestPoint:TestPoint_Keystone_5000-5004_Miniature", {"1": "GND"})


def lib_tables(sheets, outdir):
    syms = sorted({p.lib_id.split(":")[0] for sh in sheets for p in sh.parts} | {"power"})
    fps = sorted({p.fp.split(":")[0] for sh in sheets for p in sh.parts if p.fp})
    with open(os.path.join(outdir, "sym-lib-table"), "w") as f:
        f.write("(sym_lib_table\n  (version 7)\n")
        for l in syms:
            f.write(f'  (lib (name "{l}")(type "KiCad")(uri "${{KICAD9_SYMBOL_DIR}}/{l}.kicad_sym")(options "")(descr "KiCad standard library"))\n')
        f.write(")\n")
    with open(os.path.join(outdir, "fp-lib-table"), "w") as f:
        f.write("(fp_lib_table\n  (version 7)\n")
        for l in fps:
            if l == PROJECT_FP_LIB:
                f.write(f'  (lib (name "{l}")(type "KiCad")(uri "${{KIPRJMOD}}/{l}.pretty")(options "")(descr "project library: edge-trimmed connector footprints"))\n')
                continue
            f.write(f'  (lib (name "{l}")(type "KiCad")(uri "${{KICAD9_FOOTPRINT_DIR}}/{l}.pretty")(options "")(descr "KiCad standard library"))\n')
        f.write(")\n")


# ---------------------------------------------------------------- writer
def lib_symbols_block(lib_ids):
    seen, out = set(), []
    for lib_id in lib_ids:
        if lib_id in seen:
            continue
        seen.add(lib_id)
        s = flatten(*lib_id.split(":"))
        s[1] = q(lib_id)
        out.append(ser(s, 2))
    return "\t(lib_symbols\n\t\t" + "\n\t\t".join(out) + "\n\t)\n"


def eff(justify=None, hide=False):
    s = "(effects (font (size 1.27 1.27))"
    if justify:
        s += f" (justify {justify})"
    if hide:
        s += " (hide yes)"
    return s + ")"


def symbol_instance(p, path, ref_, value, at, rot, extra_props=None):
    lib_id = p if isinstance(p, str) else p.lib_id
    key = (path, ref_)
    x, y = at
    out = [f'\t(symbol (lib_id {q(lib_id)}) (at {fmt(x)} {fmt(y)} {rot}) (unit 1)',
           f'\t\t(exclude_from_sim no) (in_bom {"no" if ref_.startswith("#") else "yes"})'
           f' (on_board {"no" if ref_.startswith("#") else "yes"}) (dnp {"yes" if extra_props and extra_props.get("dnp") else "no"})',
           f'\t\t(uuid {q(uid("sym", *key))})']
    props = extra_props["props"]
    for name, val, pat, hide, just in props:
        out.append(f'\t\t(property {q(name)} {q(val)} (at {fmt(pat[0])} {fmt(pat[1])} 0) {eff(just, hide)})')
    for num in extra_props["pins"]:
        out.append(f'\t\t(pin {q(num)} (uuid {q(uid("pin", *key, num))}))')
    out.append(f'\t\t(instances (project {q(PROJECT)} (path {q(path)} (reference {q(ref_)}) (unit 1))))')
    out.append("\t)")
    return "\n".join(out)


def write_sheet(sheet, path, globals_, outdir, sheet_uuid, pcounter):
    items = []
    used = [p.lib_id for p in sheet.parts]
    for p in sheet.parts:
        xs = [p.xform(pp["x"], pp["y"])[0] for pp in p.pins] or [p.at[0]]
        ys = [p.xform(pp["x"], pp["y"])[1] for pp in p.pins] or [p.at[1]]
        hide_ref = p.ref.startswith("#")
        if len(p.pins) > 6:
            rpos, vpos, just = (min(xs), min(ys) - 3.81), (min(xs), min(ys) - 1.27), "left"
        else:
            rpos, vpos, just = (max(xs) + 2.54, p.at[1] - 1.27), (max(xs) + 2.54, p.at[1] + 1.27), "left"
        props = [("Reference", p.ref, rpos, hide_ref, just),
                 ("Value", p.value, vpos, False, just),
                 ("Footprint", p.fp, p.at, True, None),
                 ("Datasheet", p.datasheet, p.at, True, None),
                 ("Description", p.description, p.at, True, None)]
        items.append(symbol_instance(p, path, p.ref, p.value, p.at, p.rot,
                                     {"props": props, "pins": [pp["number"] for pp in p.pins], "dnp": p.dnp}))
        # stubs
        ends = []
        for (x, y, d, net) in p.endpoints():
            if net is None:
                items.append(f'\t(no_connect (at {fmt(x)} {fmt(y)}) (uuid {q(uid("nc", path, p.ref, x, y))}))')
                continue
            dx, dy = round(math.cos(math.radians(d)), 4) * STUB, -round(math.sin(math.radians(d)), 4) * STUB
            ex, ey = round(x + dx, 4), round(y + dy, 4)
            items.append(f'\t(wire (pts (xy {fmt(x)} {fmt(y)}) (xy {fmt(ex)} {fmt(ey)})) (stroke (width 0) (type default))'
                         f' (uuid {q(uid("w", path, p.ref, x, y))}))')
            ends.append((ex, ey, d, net))
        # join contiguous runs of same-net stub ends that face the same way
        groups = {}
        for e in ends:
            axis = round(e[1], 4) if e[2] in (90, 270) else round(e[0], 4)
            groups.setdefault((e[2], axis), []).append(e)
        anchors = []
        for (d, axis), es in groups.items():
            along = (lambda e: e[0]) if d in (90, 270) else (lambda e: e[1])
            es.sort(key=along)
            run = [es[0]]
            for e in es[1:] + [None]:
                if e is not None and e[3] == run[-1][3] and e[3] in POWER_NETS:
                    run.append(e)
                    continue
                for k in range(len(run) - 1):
                    a, b = run[k], run[k + 1]
                    items.append(f'\t(wire (pts (xy {fmt(a[0])} {fmt(a[1])}) (xy {fmt(b[0])} {fmt(b[1])}))'
                                 f' (stroke (width 0) (type default)) (uuid {q(uid("wj", path, p.ref, a[0], a[1]))}))')
                    if k > 0:
                        items.append(f'\t(junction (at {fmt(a[0])} {fmt(a[1])}) (diameter 0) (color 0 0 0 0)'
                                     f' (uuid {q(uid("j", path, p.ref, a[0], a[1]))}))')
                anchors.append(run[0])
                run = [e]
        for (x, y, d, net) in anchors:
            if net in POWER_NETS:
                lid = POWER_NETS[net]
                used.append(lid)
                r = (d + 90) % 360 if net == "GND" else (d - 90) % 360
                pref = ref("#PWR")
                lab_off = (0, 3.81) if net == "GND" else (0, -3.81)
                rr = math.radians(r)
                vx = x + lab_off[0] * math.cos(rr) + lab_off[1] * math.sin(rr)
                vy = y - lab_off[0] * math.sin(rr) + lab_off[1] * math.cos(rr)
                items.append(symbol_instance(lid, path, pref, net, (x, y), r, {
                    "props": [("Reference", pref, (x, y), True, None), ("Value", net, (vx, vy), False, None),
                              ("Footprint", "", (x, y), True, None), ("Datasheet", "", (x, y), True, None),
                              ("Description", "", (x, y), True, None)],
                    "pins": ["1"]}))
            else:
                just = "left" if d in (0, 90) else "right"
                if net in globals_:
                    items.append(f'\t(global_label {q(net)} (shape bidirectional) (at {fmt(x)} {fmt(y)} {d})'
                                 f' (fields_autoplaced yes) {eff(just)} (uuid {q(uid("gl", path, p.ref, x, y))})\n'
                                 f'\t\t(property "Intersheetrefs" "${{INTERSHEET_REFS}}" (at {fmt(x)} {fmt(y)} {d}) {eff(just, True)}))')
                else:
                    items.append(f'\t(label {q(net)} (at {fmt(x)} {fmt(y)} {d}) {eff(just + " bottom")}'
                                 f' (uuid {q(uid("lb", path, p.ref, x, y))}))')
    for (s, at, size) in sheet.texts:
        items.append(f'\t(text {q(s)} (exclude_from_sim no) (at {fmt(at[0])} {fmt(at[1])} 0)'
                     f' (effects (font (size {size} {size})) (justify left top)) (uuid {q(uid("t", path, s))}))')
    body = (f'(kicad_sch\n\t(version {SCH_VERSION})\n\t(generator "eeschema")\n\t(generator_version "9.0")\n'
            f'\t(uuid {q(sheet_uuid)})\n\t(paper {q(sheet.paper)})\n'
            f'\t(title_block (title {q(sheet.title)}) (date {q(DATE)}) (rev {q(REV)}) (company "itlubs")'
            f' (comment 1 "v1.0 - generated by tools/gen_schematic.py"))\n'
            + lib_symbols_block(used) + "\n".join(items) + "\n\t(embedded_fonts no)\n)\n")
    with open(os.path.join(outdir, sheet.file), "w") as f:
        f.write(body)


def write_root(sheets, outdir, root_uuid, sheet_uuids):
    items = []
    x0, y0 = 30, 50
    for i, sh in enumerate(sheets):
        x, y = x0 + (i % 3) * 80, y0 + (i // 3) * 60
        su = sheet_uuids[sh.file]
        items.append(
            f'\t(sheet (at {x} {y}) (size 60 30) (exclude_from_sim no) (in_bom yes) (on_board yes) (dnp no)'
            f' (fields_autoplaced yes)\n\t\t(stroke (width 0.1524) (type solid)) (fill (color 0 0 0 0.0000))'
            f' (uuid {q(su)})\n'
            f'\t\t(property "Sheetname" {q(sh.name)} (at {x} {fmt(y - 0.7112)} 0) {eff("left bottom")})\n'
            f'\t\t(property "Sheetfile" {q(sh.file)} (at {x} {fmt(y + 30.5888)} 0) {eff("left top")})\n'
            f'\t\t(instances (project {q(PROJECT)} (path {q("/" + root_uuid)} (page {q(str(i + 2))}))))\n\t)')
    note = ("itlubs-bench v1.0: STM32H743VIT6, FS CDC control, HS DUT host port, one direct-wiring closer,\n"
            "MOTION input, buffered oscilloscope port, solenoid / EM drivers from one 12 V jack,\n"
            "built-in reference HID device (CH32V305, USB HS, loop cable to the DUT port).\n"
            "Sheets are connected through global labels; power nets through power symbols.\n"
            "See hardware/README.md for requirements, block diagram and part choices.")
    items.append(f'\t(text {q(note)} (exclude_from_sim no) (at 30 25 0) (effects (font (size 2 2)) (justify left top))'
                 f' (uuid {q(uid("root-note"))}))')
    body = (f'(kicad_sch\n\t(version {SCH_VERSION})\n\t(generator "eeschema")\n\t(generator_version "9.0")\n'
            f'\t(uuid {q(root_uuid)})\n\t(paper "A4")\n'
            f'\t(title_block (title "itlubs-bench v1.0") (date {q(DATE)}) (rev {q(REV)}) (company "itlubs"))\n'
            f'\t(lib_symbols)\n' + "\n".join(items) + "\n"
            f'\t(sheet_instances (path "/" (page "1")))\n\t(embedded_fonts no)\n)\n')
    with open(os.path.join(outdir, PROJECT + ".kicad_sch"), "w") as f:
        f.write(body)


def check(sheets):
    nets = {}
    for sh in sheets:
        for p in sh.parts:
            for (_, _, _, net) in p.endpoints():
                if net is not None and not p.ref.startswith("#FLG"):
                    nets.setdefault(net, []).append((sh.file, p.ref))
            if p.fp:
                lib, fp = p.fp.split(":")
                d = PROJECT_FP_DIR if lib == PROJECT_FP_LIB else os.path.join(KICAD_FP_DIR, lib + ".pretty")
                if not os.path.exists(os.path.join(d, fp + ".kicad_mod")):
                    print(f"warning: footprint {p.fp} ({p.ref}) not found", file=sys.stderr)
    for net, conns in sorted(nets.items()):
        if len(conns) < 2:
            print(f"warning: net {net} has a single connection {conns}", file=sys.stderr)
    return {n for n, c in nets.items() if len({f for f, _ in c}) > 1 and n not in POWER_NETS}


def main():
    outdir = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
    sheets = build()
    globals_ = check(sheets)
    root_uuid = uid("root")
    sheet_uuids = {sh.file: uid("sheet", sh.file) for sh in sheets}
    write_root(sheets, outdir, root_uuid, sheet_uuids)
    lib_tables(sheets, outdir)
    for sh in sheets:
        su = sheet_uuids[sh.file]
        write_sheet(sh, f"/{root_uuid}/{su}", globals_, outdir, uid("sheetfile", sh.file), None)
    print("wrote", PROJECT + ".kicad_sch +", ", ".join(s.file for s in sheets))


if __name__ == "__main__":
    main()
