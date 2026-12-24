#!/usr/bin/env python3
"""Build itlubs-bench.kicad_pcb (v0.9) from the schematic netlist: footprints, nets,
placement, stackup, net classes, zones.  Routing is done afterwards (route_pcb.py).

usage: python3 tools/build_pcb.py            (run from hardware/kicad)

Placement is explicit for every IC, connector and critical passive; the remaining
passives are put next to the pad they serve by a small greedy placer, so the
result is deterministic.  Coordinates below are board-local mm (origin = top-left
corner of the W x H outline, kicad_io.py, +x right, +y down).
"""
import math
import os
import subprocess
import sys
import xml.etree.ElementTree as ET

import pcbnew

HERE = os.path.dirname(os.path.abspath(__file__))
KDIR = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from parts import lcsc_for  # noqa: E402

PCB = os.path.join(KDIR, "itlubs-bench.kicad_pcb")
SCH = os.path.join(KDIR, "itlubs-bench.kicad_sch")
FPDIR = os.environ.get("KICAD9_FOOTPRINT_DIR", "/usr/share/kicad/footprints")
PROJECT_FP_LIB = "itlubs"       # v1.1: edge-trimmed connector footprints (tools/edge_footprints.py)


def fp_libdir(lib):
    """directory of a footprint library: the KiCad library, or the project library itlubs.pretty"""
    if lib == PROJECT_FP_LIB:
        return os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), lib + ".pretty")
    return os.path.join(FPDIR, lib + ".pretty")
from kicad_io import OX, OY, W, H, Y0  # noqa: E402  outline origin and size (top edge at y = Y0)

mm = pcbnew.FromMM


def P(x, y):
    return pcbnew.VECTOR2I(mm(OX + x), mm(OY + y))


# ------------------------------------------------------------------ fixed placement
# v0.9 (rev C): 84 x 72 mm.  Edges by function:
#   left    12 V jack (J1), SOL OUT (J16), EM OUT (J14) with the solenoid / EM drivers behind them
#   right   CONTROL USB-C (J4, to the PC) and DUT USB-A (J6) together
#   bottom  measurement: CLICK/KEY closer (J7), scope terminal (J8) with its source jumper (J17) and
#           GND hook (TP3), MOTION terminal (J13), MARKER header (J3)
# The MCU / USB3300 core (CLUSTER) keeps the v0.8 relative placement, moved by CORE_D, so the
# v0.8 ULPI routing (checked by check_ulpi.py) is reused as is (route_pcb.copy_ulpi()).
CORE_D = (3.0, -16.0)
# v0.8 positions (board-local) of the core: MCU, HSE, PHY, its crystal, decoupling, VDDA filter
CLUSTER = {
    "U2": (47.0, 35.0, 0), "Y1": (34.6, 34.8, 90), "U8": (47.0, 52.5, 90), "Y2": (38.4, 51.2, 90),
    "C9": (39.8, 25.3, 180), "C10": (37.35, 33.75, 90), "C11": (41.5, 44.7, 180), "C12": (54.2, 44.7, 0),
    "C13": (56.7, 27.9, 90), "C14": (37.35, 30.55, 90), "C15": (55.2, 25.05, 0), "C16": (51.7, 45.45, -90),
    "C17": (58.35, 28.6, 90), "C18": (37.35, 39.85, -90), "C19": (35.7, 39.45, -90), "C20": (34.05, 38.9, -90),
    "C21": (31.75, 37.55, -90), "C22": (31.8, 33.1, 90),
    "C29": (38.95, 55.15, -90), "C30": (36.15, 48.15, 180), "C31": (42.15, 57.85, 0), "C32": (51.1, 49.7, 90),
    "C33": (39.0, 46.75, 90), "C34": (40.75, 59.5, 0), "C35": (40.7, 61.4, 0), "C36": (53.05, 50.45, 90),
    "C37": (41.65, 47.3, 180), "C38": (40.85, 55.2, -90), "R21": (44.7, 57.3, -90), "R22": (36.45, 46.4, 0),
    "FB1": (35.6, 42.65, 90),
}
# the v0.8 solenoid block (SOL OUT terminal, polyfuse, Schottky, TVS, bulk, clamp, FET, gate
# buffer) keeps its relative placement too (route_pcb.preroute draws its 1 mm loop from pads)
SOL_D = (0.0, -18.0)
SOL_BLOCK = {
    "J16": (5.2, 56.0, 90), "F3": (14.5, 41.0, 0), "D16": (22.0, 41.0, 180), "D17": (29.5, 41.0, 0),
    "C52": (30.0, 47.6, 270), "D18": (14.5, 46.2, 180), "D19": (21.7, 46.2, 0), "JP5": (19.0, 50.0, 90),
    "Q1": (13.4, 51.0, 180), "U25": (23.0, 59.0, 0), "TP1": (19.3, 58.4, 0), "TP2": (24.1, 53.2, 0),
}
FIXED = {ref: (x + CORE_D[0], y + CORE_D[1], r) for ref, (x, y, r) in CLUSTER.items()}
FIXED.update({ref: (x + SOL_D[0], y + SOL_D[1], r) for ref, (x, y, r) in SOL_BLOCK.items()})
FIXED.update({
    # --- mounting holes, M3, 3.5 mm in from each corner
    "H1": (3.5, Y0 + 3.5, 0), "H2": (W - 3.5, Y0 + 3.5, 0), "H3": (3.5, H - 3.5, 0), "H4": (W - 3.5, H - 3.5, 0),
    # --- left edge: 12 V jack and its protection (top), EM OUT driver (bottom); SOL OUT in SOL_BLOCK
    "J1": (12.0, 14.0, 270),
    "F2": (19.5, 9.3, 0), "D2": (21.0, 13.4, 0), "D3": (21.0, 17.6, 0),
    "J14": (5.2, 58.6, 90),     # EM OUT (OUT1, OUT2): pin 1 y = 58.6, pin 2 y = 53.52
    "U24": (16.5, 57.0, 90), "C51": (16.0, 47.6, 0),
    # --- right edge: CONTROL USB-C (PC) above DUT USB-A, ESD at each, DUT VBUS switch between
    "J4": (W - 3.65, 15.75, 90),
    "U3": (70.5, 15.25, 0),
    "J6": (W - 13.0, 48.5, 90),     # D+ (pin 3) y 44.0, D- (pin 2) y 46.0: the PHY pair runs east at y 45.0
    "U5": (64.5, 45.0, 0),
    "U6": (69.0, 31.0, 0), "C26": (78.0, 28.4, 0),
    "F1": (74.0, 7.6, 0), "U1": (66.0, 5.0, 0), "JP1": (64.5, 23.5, 90),
    # --- top strip: SWD and the user button
    "J2": (44.0, 3.5, 90), "SW1": (37.4, 4.5, 0),   # SW1 next to J2 (NRST): the strip above J1 is its label
    # --- bottom edge: measurement connectors, wires leave downwards (terminals rot 180: pin 1 right)
    "J7": (44.0, H - 5.2, 180),     # CLICK/KEY: A (pin 1) x 44, B (pin 2) x 38.92
    "JP6": (33.6, H - 6.0, 90),     # B=GND solder jumper, left of the B pin
    "U9": (42.0, 53.6, 0), "U10": (35.4, 50.2, 0), "U11": (48.0, 49.0, 0),
    "TP3": (51.6, H - 6.0, 0),      # GND hook for the probe ground clip, left of the scope terminal
                                    # (room for its label below; the probe tip goes to J8 SIG)
    "J17": (52.2, 55.4, 90),        # SCOPE SEL 2 x 4: pins 1/3/5/7 sources (top row), 2/4/6/8 common
    "U26": (64.4, 52.6, 0),
    "J3": (81.2, 57.2, 0),          # MARKER header (OUT, GND), vertical, logic analyzer / scope trigger
})
# v0.9 (MOTION terminal rework): MOTION (J13) is a KF128-5.08 screw terminal like the click terminal, on the bottom edge
# between the scope terminal and the H4 hole (J8 moves 1.6 mm left to make room).  The MOTION
# comparator U23 and its passives sit in two rows above the terminals, under the DUT USB-A; the
# Korean name runs vertically between J13 and J3 (finish_pcb KPOS).  tools/rework_motion.py
# applied this to the routed v0.9 board.
MOTION_GROUP = {
    "J8": (62.4, H - 5.2, 180),     # SCOPE: GND (pin 1) x 62.4, SIG (pin 2) x 57.32
    "D21": (59.9, 59.6, 0),         # SCOPE_OUT ESD, between the J8 pin labels
    "J13": (73.85, H - 5.2, 180),   # MOTION: SIG (pin 1) x 73.85, GND (pin 2) x 68.77
    "U23": (74.0, 56.0, 180),       # MOTION comparator: inputs (pins 1-3) face J13 / D15
    "D15": (76.75, 56.0, 90),       # MOTION_EXT ESD
    # row above the terminal pin labels (y 58.75): hysteresis, threshold, scope tap, decoupling, series
    "R58": (63.55, 58.75, 0), "R59": (66.65, 58.75, 0), "R71": (69.75, 58.75, 0),
    "C49": (72.9, 58.75, 0), "R57": (76.0, 58.75, 180),
    # VTHM divider (+3V3 - 27k - VTHM - 10k - GND, 100 nF) below the scope buffer U26
    "R4": (63.55, 57.0, 0), "R5": (66.75, 57.0, 0), "C6": (66.6, 55.3, 0),
}
FIXED.update(MOTION_GROUP)

# v1.0: built-in reference device (CH32V305 USB HS HID) in a strip above the v0.9 board
# (y from Y0 to 0; v1.0: 22 mm, v1.1: 13 mm plus the free top-left corner of the v0.9 area).
# U27's PB6/PB7 side faces east; the ESD U28 and the reference USB-C J19
# sit on the pair centre with the CONTROL port's offsets (rework_refdev.py places them from the
# pads, the pair is scripted there).  J19 is on the right edge above J4, so a short loop cable
# reaches the DUT USB-A J6.  J18 (input select, 2 x 3) sits left of the closer, in the v0.9 area.
# tools/rework_refdev.py applied this to the routed v0.9 board.
REFDEV = {
    # v1.1 (13 mm strip): U27 in the free top-left corner of the v0.9 area (where the PC13 button
    # was), crystal above its OSC pins, USB pair east along the strip to U28 / J19 on the right edge
    # (above the CONTROL USB-C J4, short loop cable to J6 as in v1.0), debug header and BOOT0
    # jumper along the top edge.
    "U27": (28.0, 0.0, 270),        # CH32V305RBT6: pins 49-64 (USBHS PB6/PB7) east, 1-16 (OSC) north
    "Y3": (29.5, -9.9, 0),          # 24 MHz, above OSC_IN / OSC_OUT (pins 5 / 6)
    "J20": (40.0, -10.6, 90),       # debug 1 x 6 (3V3 GND SWDIO SWCLK TX RX), pin 1 west
    "JP7": (60.0, -10.6, 90),       # BOOT0 jumper (pin 1 REF_BOOT0, pin 2 +3V3)
    "TP4": (38.4, -2.75, 0),        # REF MARK pad (scope), straight east of PB9 (pin 62)
    "D22": (42.4, -4.6, 0),         # status LED, its resistor west of it (towards PB8, pin 61)
    "J18": (23.05, 50.2, 90),       # input select 2 x 3, left of the closer (CPC1017N site U10):
                                    # odd pins (A, B, TRG) in the lower row, even pins (IN, GND, IN) above
}
FIXED.update(REFDEV)

# explicit decoupling / critical passives: ref -> (anchor_ref, anchor_pad, rot)
# placed right next to that pad, on the outside of the package.
ANCHOR = {
    # MCU VDD pins: 100, 11, 27, 50, 75, VBAT 6
    "C9": ("U2", "100", 90), "C10": ("U2", "11", 0), "C11": ("U2", "27", 90),
    "C12": ("U2", "50", 90), "C13": ("U2", "75", 0), "C14": ("U2", "6", 0),
    "C16": ("U2", "48", 90), "C17": ("U2", "73", 0),
    "C18": ("U2", "21", 0), "C19": ("U2", "20", 0),
    "C20": ("U2", "14", 0),
    "C21": ("Y1", "1", 0), "C22": ("Y1", "3", 0),
    # PHY VDD3.3 pins 6, 16, 25, 30; 1.8 V pins 15, 26, 29.  C31 (pin 6) sits below pin 1:
    # under pins 3..6 there is only room for the CPEN / VBUS / VDD3.3 escape vias
    "C32": ("U8", "16", 0),
    "C36": ("U8", "15", 0),
    "C29": ("Y2", "1", 0), "C30": ("Y2", "3", 0),
    "C53": ("C52", "1", 0),
    "C50": ("U24", "5", 0),
    # comparator / switch decoupling
    "C39": ("U9", "5", 0), "C40": ("U11", "6", 0), "C49": ("U23", "6", 0), "C55": ("U26", "5", 0),
    # regulators, bulk
    "C1": ("U1", "3", 90), "C2": ("U1", "2", 90), "C3": ("U1", "2", 90),
    "C27": ("U6", "5", 0), "C54": ("U25", "5", 0), "C8": ("D3", "1", 0),
    "C4": ("JP1", "2", 90),
    # MOTION comparator: series (D) and hysteresis (TH) resistors at the pins; ESD at the header
    "R57": ("U23", "1", 90), "R58": ("U23", "3", 90), "R59": ("U23", "3", 90), "D15": ("J13", "1", 0),
    # closer: ESD at the terminal pins
    "D5": ("J7", "1", 90), "D6": ("J7", "2", 90),
    # scope port: series resistors at their sources, buffer feedback / output resistor, ESD at J8
    "R70": ("U9", "1", 0), "R71": ("J13", "1", 0), "R72": ("Q1", "5", 0),
    "R68": ("Q1", "5", 0), "R74": ("U26", "3", 0), "R75": ("U26", "1", 0), "D21": ("J8", "2", 90),

}
# USB3300 left side (pins 25..32: 3V3, VDD18, XO, XI, VDDA18, 3V3, 3V3, RBIAS at 0.5 mm): the
# passives go where route_pcb.phy_left() expects them, clear of the XI / XO / VDDA18 lanes.
# ref -> (x, y, rot); placed first, with a small search if the spot is taken
# (v0.9: these are in CLUSTER at their v0.8 spots; NEAR stays empty)
NEAR = {}

# closer channel CH1: TMUX U9, TLV U11, R23..R28
for _k in range(1):
    _r = 23 + 6 * _k
    _sw, _cmp = f"U{9 + 3 * _k}", f"U{11 + 3 * _k}"
    ANCHOR.update({
        f"R{_r}": (_sw, "4", 0),                                   # CTRL pull-down
        f"R{_r + 2}": (_cmp, "1", 90), f"R{_r + 3}": (_cmp, "1", 90),   # A divider -> IN-
        f"R{_r + 4}": (_cmp, "3", 90), f"R{_r + 5}": (_cmp, "3", 90),   # VTH / hysteresis -> IN+
    })

# rectangles the greedy placer must leave free (board-local x0, y0, x1, y1).
# KEEPOUT_EARLY also applies to the anchored decoupling caps (USB pair corridors);
# KEEPOUT_LATE only to the remaining passives (MCU fan-out ring, ULPI channel).
def _mv(r, d):
    return (r[0] + d[0], r[1] + d[1], r[2] + d[0], r[3] + d[1])


KEEPOUT_EARLY = [
    _mv((47.2, 54.6, 50.8, 63.3), CORE_D),                         # PHY pair down (polarity swap)
    (51.5, 43.7, W - 12.0, 46.3),                                  # PHY -> ESD U5 -> DUT USB-A, y 45.0
    _mv((55.5, 30.3, 92.0, 32.2), CORE_D)[:2] + (W - 6.0, 16.2),   # MCU -> ESD U3 -> CONTROL (FS)
    _mv((11.0, 54.9, 23.2, 57.1), SOL_D), _mv((20.6, 48.0, 22.6, 57.1), SOL_D),   # +12 V trunk to SOL OUT
    _mv((10.8, 49.6, 13.6, 52.4), SOL_D),                          # SOL OUT SW -> Q1 drain
]
KEEPOUT_LATE = [
    _mv((36.5, 24.5, 57.5, 45.5), CORE_D),    # MCU + fan-out ring
    _mv((40.0, 43.0, 56.5, 50.0), CORE_D),    # ULPI channel between MCU and PHY
    _mv((35.0, 45.0, 56.0, 62.5), CORE_D),    # PHY, its crystal and the scripted lanes left of it
]

REGION = {}


def region_for(ref):
    return REGION.get(ref)


# ------------------------------------------------------------------ netlist
def export_netlist(path):
    subprocess.run(["kicad-cli", "sch", "export", "netlist", "--format", "kicadxml", "-o", path, SCH],
                   check=True, stdout=subprocess.DEVNULL)
    root = ET.parse(path).getroot()
    comps = {}
    for c in root.iter("comp"):
        sp = c.find("sheetpath")
        comps[c.get("ref")] = dict(
            value=c.findtext("value"), fp=c.findtext("footprint"),
            path=sp.get("tstamps") + c.findtext("tstamps" if c.find("tstamps") is not None else "tstamp"),
            dnp=any(p.get("name") == "dnp" for p in c.iter("property")),
            desc=c.findtext("description") or "")
    pads = {}   # (ref, pad) -> net
    for n in root.iter("net"):
        for node in n.iter("node"):
            pads[(node.get("ref"), node.get("pin"))] = n.get("name")
    return comps, pads


# ------------------------------------------------------------------ net classes
NETCLASS_RULES = [
    # (class, patterns)
    ("HighCurrent", ["/Power/DC_IN", "/Power/DC_F", "+12V", "/Solenoid driver/SOL_*", "/EM driver/EM_OUT*"]),
    ("Power", ["+5V", "+3V3", "VSW", "VBUS_CTL", "/USB/VBUS_*", "/USB/PHY_VDD*", "/MCU/VDDA",
               "/MCU/VCAP*", "/Reference device/REF_VBUS"]),
    ("USB_HS", ["/USB/DUT_D*", "/Reference device/REF_D?"]),
    ("USB_FS", ["CTL_D*"]),
    ("ULPI", ["ULPI_D*", "ULPI_CK", "ULPI_STP", "ULPI_DIR", "ULPI_NXT"]),
    ("Closer", ["/Closers/CH*_A", "/Closers/CH*_B", "/Closers/*_EXT"]),
]


def nc(name, track, clearance, via=(0.6, 0.3), dp=(0.2, 0.25), prio=0):
    return {"bus_width": 12, "clearance": clearance, "diff_pair_gap": dp[1], "diff_pair_via_gap": 0.25,
            "diff_pair_width": dp[0], "line_style": 0, "microvia_diameter": 0.3, "microvia_drill": 0.1,
            "name": name, "pcb_color": "rgba(0, 0, 0, 0.000)", "priority": prio,
            "schematic_color": "rgba(0, 0, 0, 0.000)", "track_width": track,
            "via_diameter": via[0], "via_drill": via[1], "wire_width": 6}


def setup_project(d):
    """Net classes, patterns and JLCPCB-compatible design rules in the .kicad_pro dict."""
    ns = d["net_settings"]
    ns["classes"] = [
        nc("Default", 0.2, 0.15, prio=2147483647),
        nc("HighCurrent", 1.0, 0.25, via=(0.8, 0.4), prio=0),
        nc("Power", 0.4, 0.15, prio=1),
        # 90 ohm differential on L1 over the L2 GND plane (JLC04161H-7628): w 0.28, gap 0.17
        nc("USB_HS", 0.29, 0.15, dp=(0.29, 0.16), prio=2),   # v1.1: 0.29 / 0.16 = 90 ohm (sim/usb_impedance.py)
        nc("USB_FS", 0.28, 0.15, dp=(0.28, 0.17), prio=3),
        nc("ULPI", 0.2, 0.15, prio=4),
        nc("Closer", 0.3, 0.3, prio=5),
    ]
    ns["netclass_patterns"] = [{"netclass": c, "pattern": p} for c, pats in NETCLASS_RULES for p in pats]
    ns["netclass_assignments"] = None
    bd = d["board"]["design_settings"]
    bd["rules"].update({
        "min_clearance": 0.127, "min_track_width": 0.127, "min_via_diameter": 0.45,
        "min_through_hole_diameter": 0.3, "min_via_annular_width": 0.075, "min_hole_clearance": 0.2,
        "min_hole_to_hole": 0.25, "min_copper_edge_clearance": 0.3, "min_silk_clearance": 0.0,
    })
    bd["track_widths"] = [0.0, 0.2, 0.28, 0.4, 0.6, 1.0]
    bd["via_dimensions"] = [{"diameter": 0.0, "drill": 0.0}, {"diameter": 0.45, "drill": 0.3},
                            {"diameter": 0.6, "drill": 0.3}, {"diameter": 0.8, "drill": 0.4}]
    bd["diff_pair_dimensions"] = [{"gap": 0.0, "via_gap": 0.0, "width": 0.0},
                                  {"gap": 0.17, "via_gap": 0.25, "width": 0.28}]
    return d


PRO = os.path.join(KDIR, "itlubs-bench.kicad_pro")


def write_project(d):
    """pcbnew's Save() rewrites the .kicad_pro and drops sections it does not own
    (e.g. the schematic ERC exclusions), so the original is restored with only the
    board and net settings replaced."""
    import json
    with open(PRO, "w") as f:
        json.dump(d, f, indent=2)
        f.write("\n")


def main():
    import json
    original = json.load(open(PRO))
    tmp = os.path.join(os.environ.get("TMPDIR", "/tmp"), "itlubs-net.xml")
    comps, padnet = export_netlist(tmp)
    # the netlist spells a pin name's "/" out ("NC/TDI") but the schematic's own net name for an
    # unconnected pin escapes it ("NC{slash}TDI"); match it or DRC reports a net_conflict
    padnet = {k: (v.replace("/", "{slash}") if v.startswith("unconnected-(") else v) for k, v in padnet.items()}

    board = pcbnew.LoadBoard(os.path.join(HERE, "pcb_template.kicad_pcb"))   # outline only
    for d in board.GetDrawings():
        if d.GetLayer() == pcbnew.Edge_Cuts:
            d.SetStart(P(0, Y0))
            d.SetEnd(P(W, H))

    # nets
    nets = {}
    for name in sorted(set(padnet.values())):
        ni = pcbnew.NETINFO_ITEM(board, name)
        board.Add(ni)
        nets[name] = ni

    # footprints
    fps = {}
    for ref in sorted(comps, key=lambda r: (r.rstrip("0123456789"), int("".join(c for c in r if c.isdigit()) or 0))):
        c = comps[ref]
        lib, name = c["fp"].split(":")
        fp = pcbnew.FootprintLoad(fp_libdir(lib), name)
        if fp is None:
            raise SystemExit(f"missing footprint {c['fp']} for {ref}")
        fp.SetReference(ref)
        fp.SetValue(c["value"])
        fp.SetFPIDAsString(c["fp"])
        fp.SetPath(pcbnew.KIID_PATH(c["path"]))
        part = lcsc_for(ref, c["value"], c["fp"])
        if part.get("lcsc"):
            fp.SetField("LCSC", part["lcsc"])
        if part.get("mpn"):
            fp.SetField("MPN", part["mpn"])
        if c["dnp"]:
            fp.SetDNP(True)             # still "in BOM" like the symbol; make_fab lists it as DNP
            fp.SetExcludedFromPosFiles(True)
        fp.SetExcludedFromBOM(False)    # match the symbols (all "in BOM"); make_fab.py filters
        if fp.GetLocalClearance() is not None and fp.GetLocalClearance() > 0:
            fp.SetLocalClearance(None)    # MSOP-10 lib override (0.2 mm) is wider than its own pad gap
        if ref.startswith("H"):
            fp.SetExcludedFromPosFiles(True)
        board.Add(fp)
        for pad in fp.Pads():
            n = padnet.get((ref, pad.GetNumber()))
            if n:
                pad.SetNet(nets[n])
        fps[ref] = fp

    placed = set()

    def put(ref, x, y, rot):
        fp = fps[ref]
        fp.SetOrientationDegrees(0)
        fp.SetPosition(P(x, y))
        fp.SetOrientationDegrees(rot)
        placed.add(ref)

    for ref, (x, y, rot) in FIXED.items():
        put(ref, x, y, rot)

    # ---------------------------------------------------------- greedy placer
    occ = []   # list of (x0, y0, x1, y1) board-local

    def bbox_local(fp, grow=0.0):
        cy = fp.GetCourtyard(pcbnew.F_CrtYd)
        bb = cy.BBox() if cy.OutlineCount() else fp.GetBoundingBox(False)
        return (pcbnew.ToMM(bb.GetX()) - OX - grow, pcbnew.ToMM(bb.GetY()) - OY - grow,
                pcbnew.ToMM(bb.GetRight()) - OX + grow, pcbnew.ToMM(bb.GetBottom()) - OY + grow)

    def overlaps(b):
        if b[0] < 0.3 or b[1] < Y0 + 0.3 or b[2] > W - 0.3 or b[3] > H - 0.3:
            return True
        for o in occ:
            if b[0] < o[2] and b[2] > o[0] and b[1] < o[3] and b[3] > o[1]:
                return True
        return False

    for ref in placed:
        occ.append(bbox_local(fps[ref], 0.05))
    occ.extend(KEEPOUT_EARLY)

    def pad_local(ref, num):
        for p in fps[ref].Pads():
            if p.GetNumber() == num:
                v = p.GetPosition()
                return pcbnew.ToMM(v.x) - OX, pcbnew.ToMM(v.y) - OY
        raise KeyError((ref, num))

    def try_place(ref, tx, ty, rots, maxr=14.0, step=0.25):
        fp = fps[ref]
        best = None
        r = 0.0
        while r <= maxr and best is None:
            n = max(1, int(2 * math.pi * r / step)) if r > 0 else 1
            cands = []
            for i in range(n):
                a = 2 * math.pi * i / n
                cands.append((tx + r * math.cos(a), ty + r * math.sin(a)))
            for (x, y) in cands:
                for rot in rots:
                    put(ref, round(x / 0.05) * 0.05, round(y / 0.05) * 0.05, rot)
                    b = bbox_local(fp, 0.05)
                    if not overlaps(b):
                        best = (x, y, rot, b)
                        break
                if best:
                    break
            r += step
        if best is None:
            raise SystemExit(f"cannot place {ref} near ({tx:.1f},{ty:.1f})")
        x, y, rot, b = best
        put(ref, round(x / 0.05) * 0.05, round(y / 0.05) * 0.05, rot)
        occ.append(b)

    for ref, (x, y, rot) in NEAR.items():
        if ref in placed:
            continue
        try_place(ref, x, y, [rot], maxr=3.0, step=0.1)

    # anchored passives: start just outside the anchor pad, away from the package centre
    for ref, (aref, apad, rot) in ANCHOR.items():
        if ref in placed:          # CLUSTER parts keep their v0.8 spot
            continue
        px, py = pad_local(aref, apad)
        a = fps[aref].GetPosition()
        ax, ay = pcbnew.ToMM(a.x) - OX, pcbnew.ToMM(a.y) - OY
        dx, dy = px - ax, py - ay
        d = math.hypot(dx, dy) or 1.0
        tx, ty = px + dx / d * 1.8, py + dy / d * 1.8
        anet = padnet.get((aref, apad))

        def facing(r):
            # distance from the anchor pin to this part's pad on the same net, at rotation r
            put(ref, tx, ty, r)
            return min((math.hypot(pad_local(ref, p.GetNumber())[0] - px, pad_local(ref, p.GetNumber())[1] - py)
                        for p in fps[ref].Pads() if padnet.get((ref, p.GetNumber())) == anet), default=0)
        # per axis, the polarity that puts the connected pad towards the pin
        rots = [min((r0 % 360, (r0 + 180) % 360), key=facing) for r0 in (rot, rot + 90)]
        try:
            try_place(ref, tx, ty, rots, maxr=6.0, step=0.2)
        except SystemExit:
            print(f"  anchor {ref}: no spot within 6 mm of {aref}.{apad}, searching wider")
            try_place(ref, tx, ty, rots, maxr=14.0, step=0.2)

    occ.extend(KEEPOUT_LATE)

    # the rest: next to the mean position of the non-power pads they connect to
    SKIP_NETS = {"GND", "+3V3", "+5V", "VSW", "+12V"}
    rest = [r for r in fps if r not in placed]

    netsize = {}
    for n in padnet.values():
        netsize[n] = netsize.get(n, 0) + 1

    def target(ref):
        # local nets (<= 3 pads: hysteresis node, divider tap, pull-up on one pin) decide
        # where a passive goes; shared nets (VTH, MCU buses) only when there is no local one
        pts = []
        mynets = [p.GetNetname() for p in fps[ref].Pads()]
        mynets = [n for n in mynets if n and n not in SKIP_NETS and not n.startswith("unconnected")]
        local = [n for n in mynets if netsize.get(n, 0) <= 3]
        for n in (local or mynets):
            for (r2, num), n2 in padnet.items():
                if n2 == n and r2 != ref and r2 in placed:
                    pts.append(pad_local(r2, num))
        if not pts:
            for p in fps[ref].Pads():
                n = p.GetNetname()
                for (r2, num), n2 in padnet.items():
                    if n2 == n and r2 != ref and r2 in placed and n != "GND":
                        pts.append(pad_local(r2, num))
        if not pts:
            return None
        return sum(p[0] for p in pts) / len(pts), sum(p[1] for p in pts) / len(pts)

    # iterate: place parts whose target is known; repeat
    pending = list(rest)
    while pending:
        progress = False
        for ref in list(pending):
            t = target(ref)
            if t is None:
                continue
            try_place(ref, t[0], t[1], [0, 90])
            pending.remove(ref)
            progress = True
        if not progress:
            for ref in pending:
                try_place(ref, 50, 50, [0, 90], maxr=50)
            break

    # ---------------------------------------------------------- reference text: small, on silk
    for fp in fps.values():
        t = fp.Reference()
        t.SetTextSize(pcbnew.VECTOR2I(mm(0.8), mm(0.8)))
        t.SetTextThickness(mm(0.12))
        fp.Value().SetVisible(False)
        for f in fp.GetFields():
            if not f.IsReference():
                f.SetVisible(False)     # LCSC / MPN / datasheet fields: data only, not silk

    # ---------------------------------------------------------- planes (In1 = GND, In2 = +3V3)
    def zone(layer, net, prio, inset=0.0):
        z = pcbnew.ZONE(board)
        z.SetLayer(layer)
        z.SetNet(nets[net])
        z.SetAssignedPriority(prio)
        z.SetLocalClearance(mm(0.2))
        z.SetMinThickness(mm(0.2))
        z.SetThermalReliefGap(mm(0.25))
        z.SetThermalReliefSpokeWidth(mm(0.35))
        z.SetPadConnection(pcbnew.ZONE_CONNECTION_THERMAL)
        z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
        ol = z.Outline()
        ol.NewOutline()
        for (x, y) in [(inset, Y0 + inset), (W - inset, Y0 + inset), (W - inset, H - inset), (inset, H - inset)]:
            ol.Append(mm(OX + x), mm(OY + y))
        board.Add(z)
        return z

    zone(pcbnew.In1_Cu, "GND", 0)
    zone(pcbnew.In2_Cu, "+3V3", 0)

    ds = board.GetDesignSettings()
    ds.SetCopperLayerCount(4)
    board.Save(PCB)
    add_stackup(PCB)
    generated = json.load(open(PRO))
    project = dict(original)
    project["board"] = generated["board"]
    project["net_settings"] = generated["net_settings"]
    write_project(setup_project(project))
    print(f"placed {len(fps)} footprints, {len(nets)} nets")


# JLCPCB JLC04161H-7628 (4 layers, 1.6 mm): L1 1 oz, 7628 prepreg 0.2104 mm (er 4.4),
# L2 0.5 oz, core 1.065 mm, L3 0.5 oz, 7628 prepreg 0.2104 mm, L4 1 oz.
STACKUP = """		(stackup
			(layer "F.SilkS" (type "Top Silk Screen"))
			(layer "F.Paste" (type "Top Solder Paste"))
			(layer "F.Mask" (type "Top Solder Mask") (thickness 0.01))
			(layer "F.Cu" (type "copper") (thickness 0.035))
			(layer "dielectric 1" (type "prepreg") (thickness 0.2104) (material "7628") (epsilon_r 4.4) (loss_tangent 0.02))
			(layer "In1.Cu" (type "copper") (thickness 0.0152))
			(layer "dielectric 2" (type "core") (thickness 1.065) (material "FR4") (epsilon_r 4.6) (loss_tangent 0.02))
			(layer "In2.Cu" (type "copper") (thickness 0.0152))
			(layer "dielectric 3" (type "prepreg") (thickness 0.2104) (material "7628") (epsilon_r 4.4) (loss_tangent 0.02))
			(layer "B.Cu" (type "copper") (thickness 0.035))
			(layer "B.Mask" (type "Bottom Solder Mask") (thickness 0.01))
			(layer "B.Paste" (type "Bottom Solder Paste"))
			(layer "B.SilkS" (type "Bottom Silk Screen"))
			(copper_finish "HAL lead-free")
			(dielectric_constraints no)
		)
"""


def add_stackup(path):
    text = open(path).read()
    if "(stackup" in text:
        return
    i = text.index("(setup")
    j = text.index("\n", i) + 1
    text = text[:j] + STACKUP + text[j:]
    open(path, "w").write(text)


if __name__ == "__main__":
    main()
