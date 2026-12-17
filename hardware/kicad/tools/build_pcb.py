#!/usr/bin/env python3
"""Build itlubs-bench.kicad_pcb (v0.8) from the schematic netlist: footprints, nets,
placement, stackup, net classes, zones.  Routing is done afterwards (route_pcb.py).

usage: python3 tools/build_pcb.py            (run from hardware/kicad)

Placement is explicit for every IC, connector and critical passive; the remaining
passives are put next to the pad they serve by a small greedy placer, so the
result is deterministic.  Coordinates below are board-local mm (origin = top-left
corner of the 100 x 100 mm outline, +x right, +y down).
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
OX, OY = 100.0, 70.0          # outline origin (existing outline 100..200 x 70..170)
W, H = 100.0, 100.0

mm = pcbnew.FromMM


def P(x, y):
    return pcbnew.VECTOR2I(mm(OX + x), mm(OY + y))


# ------------------------------------------------------------------ fixed placement
# ref: (x, y, rot_deg, side)  side 'F' (all parts are top side; bottom is copper only)
FIXED = {
    # --- mounting holes (as on the original board: four M3 near the corners)
    "H1": (4.0, 4.0, 0), "H2": (96.0, 4.0, 0), "H3": (4.0, 96.0, 0), "H4": (96.0, 96.0, 0),
    # --- left edge: 12 V jack (top-left, as original), SOL12V, SOL OUT, EM OUT
    "J1": (12.0, 15.0, 270),
    "J15": (5.2, 42.0, 90),     # SOL12V (+, GND): pin1 y=42, pin2 y=36.92
    "J16": (5.2, 56.0, 90),     # SOL OUT (+12V, SW)
    "J14": (5.2, 84.0, 90),     # EM OUT (OUT1, OUT2)
    # --- right edge: CONTROL (FS), HS HID (USB-C), DUT (USB-A)
    "J4": (96.35, 31.75, 90),
    "J5": (96.35, 63.25, 90),
    "J6": (87.0, 52.0, 90),
    # --- bottom edge: closer terminals, 2 pins (A = switch input, B = switch GND / other side),
    # wires leave downwards; pin 1 (A) and pin 2 (B) stay where the v0.8 3-pin blocks had them.
    # B=GND solder jumpers (open) left of each block, where the old G pin was
    "J7": (32.7, 94.8, 180), "J8": (49.1, 94.8, 180), "J9": (65.5, 94.8, 180), "J10": (81.9, 94.8, 180),
    "JP6": (22.3, 92.6, 90), "JP7": (38.7, 92.6, 90), "JP8": (55.1, 92.6, 90), "JP9": (71.5, 92.6, 90),
    # --- top edge: MOTION (header), CONTACT, PC_IN terminals, wires leave upwards
    "J13": (40.0, 3.6, 90),
    "J11": (58.0, 5.2, 0), "J12": (74.0, 5.2, 0),
    # --- MCU and core
    "U2": (47.0, 35.0, 0),
    "Y1": (34.6, 34.8, 90),
    "J2": (26.0, 7.0, 90),        # SWD 2x5 1.27 mm
    "SW1": (30.5, 23.3, 0),
    "J3": (31.0, 13.5, 0),        # MARKER header next to SWD
    # --- HS USB: PHY below the MCU, mux between PHY and the two HS connectors
    "U8": (47.0, 52.5, 90),
    "Y2": (38.4, 51.2, 90),     # XI pad level with U8 pin 28, XO pad above
    "U7": (62.0, 62.0, 0),
    "U4": (84.0, 62.75, 0),
    "U5": (80.0, 48.5, 0),
    "U6": (80.0, 55.5, 0),
    "C26": (73.0, 55.0, 90),
    "U3": (86.0, 31.25, 0),
    # --- power (from CONTROL VBUS)
    "F1": (88.0, 22.5, 0),
    "U1": (78.0, 21.0, 0),
    "JP1": (64.0, 21.0, 90),
    "D1": (70.0, 17.5, 0),      # VSW select near the closer supply trunk
    # --- 12 V input protection (top-left)
    "F2": (20.0, 5.5, 0),
    "D2": (21.0, 10.5, 0),
    "D3": (21.0, 15.5, 0),
    "C7": (18.5, 24.0, 0),        # 330 uF radial
    # --- solenoid driver (left, between SOL12V and SOL OUT)
    "F3": (14.5, 41.0, 0),
    "D16": (22.0, 41.0, 180),
    "D17": (29.5, 41.0, 0),
    "C52": (30.0, 47.6, 270),
    "D18": (14.5, 46.2, 180),
    "D19": (21.5, 46.2, 0),
    "JP5": (19.0, 50.0, 90),
    "Q1": (13.4, 51.0, 180),
    "JP4": (31.0, 29.6, 90),
    "U25": (23.0, 59.0, 0),
    # --- EM H-bridge (bottom-left)
    "U24": (16.0, 79.0, 90),
    "C51": (15.0, 69.0, 0),
    # --- closers: per channel TMUX / CPC1017N (DNP) / TLV3501 above its terminal
    "U9": (27.0, 83.5, 0), "U10": (27.0, 77.5, 0), "U11": (25.5, 71.5, 0),
    "U12": (43.4, 83.5, 0), "U13": (43.4, 77.5, 0), "U14": (41.9, 71.5, 0),
    "U15": (59.8, 83.5, 0), "U16": (59.8, 77.5, 0), "U17": (58.3, 71.5, 0),
    "U18": (76.2, 83.5, 0), "U19": (76.2, 77.5, 0), "U20": (74.7, 71.5, 0),
    # --- top inputs: comparators under their terminals
    "U21": (60.5, 14.5, 0), "U22": (76.5, 14.5, 0), "U23": (40.0, 13.5, 0),
    "JP2": (66.0, 13.0, 90), "JP3": (82.0, 13.0, 90),
}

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
    "C28": ("U7", "1", 0),
    "C53": ("C52", "1", 0),
    "C50": ("U24", "5", 0),
    # comparator / switch decoupling
    "C39": ("U9", "5", 0), "C40": ("U11", "6", 0), "C41": ("U12", "5", 0), "C42": ("U14", "6", 0),
    "C43": ("U15", "5", 0), "C44": ("U17", "6", 0), "C45": ("U18", "5", 0), "C46": ("U20", "6", 0),
    "C47": ("U21", "6", 0), "C48": ("U22", "6", 0), "C49": ("U23", "6", 0),
    # regulators, bulk
    "C1": ("U1", "3", 90), "C2": ("U1", "2", 90), "C3": ("U1", "2", 90),
    "C27": ("U6", "5", 0), "C54": ("U25", "5", 0), "C8": ("D3", "1", 0),
    "C4": ("JP1", "2", 90), "C15": ("U2", "75", 90),
    # top comparators: input divider (D) and hysteresis (TH) resistors at the pins
    "R48": ("U21", "1", 90), "R49": ("U21", "1", 90), "R50": ("U21", "3", 90), "R51": ("U21", "3", 90),
    "R53": ("U22", "1", 90), "R54": ("U22", "1", 90), "R55": ("U22", "3", 90), "R56": ("U22", "3", 90),
    "R57": ("U23", "1", 90), "R58": ("U23", "3", 90), "R59": ("U23", "3", 90),

}
# USB3300 left side (pins 25..32: 3V3, VDD18, XO, XI, VDDA18, 3V3, 3V3, RBIAS at 0.5 mm): the
# passives go where route_pcb.phy_left() expects them, clear of the XI / XO / VDDA18 lanes.
# ref -> (x, y, rot); placed first, with a small search if the spot is taken
NEAR = {
    "C37": (41.65, 47.3, 180),   # VDD18 (pin 26): pad 1 on the right, the lane turns up at its x
    "C38": (40.85, 55.2, 270),   # VDDA18 (pin 29): pad 1 on top
    "R21": (44.56, 56.9, 270),   # RBIAS (pin 32): straight down from the pin
    "C31": (42.0, 57.4, 0),      # VDD3.3 (pin 6), 3V3 via
    "C33": (39.6, 46.6, 90),     # VDD3.3 (pin 25), 3V3 via
    "C34": (40.6, 58.9, 0),      # VDD3.3 (pins 30/31), 3V3 via
    "C35": (40.6, 60.9, 0),      # bulk
}

# closer channels CH1..CH4: TMUX U9/U12/U15/U18, TLV U11/U14/U17/U20, R23..R46 (6 per channel)
for _k in range(4):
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
KEEPOUT_EARLY = [
    (47.2, 54.6, 50.8, 63.3), (50.0, 61.2, 60.0, 63.4),            # PHY -> mux (with polarity swap)
    (64.0, 61.9, 92.0, 63.7),                                      # mux -> HS HID
    (64.0, 60.6, 68.0, 62.3), (66.2, 48.0, 67.9, 61.5), (66.2, 47.5, 87.0, 49.6),   # mux -> DUT
    (55.5, 30.3, 92.0, 32.2),                                      # MCU -> CONTROL (FS)
    (11.0, 54.9, 23.2, 57.1), (20.6, 48.0, 22.6, 57.1),            # solenoid +12 V trunk to SOL OUT
    (10.8, 49.6, 13.6, 52.4),                                      # SOL OUT SW -> Q1 drain
]
KEEPOUT_LATE = [
    (36.5, 24.5, 57.5, 45.5),    # MCU + fan-out ring
    (40.0, 43.0, 56.5, 50.0),    # ULPI channel between MCU and PHY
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
               "/MCU/VCAP*"]),
    ("USB_HS", ["/USB/PHY_D*", "/USB/HID_D*", "/USB/DUT_D*"]),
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
        nc("USB_HS", 0.28, 0.15, dp=(0.28, 0.17), prio=2),
        nc("USB_FS", 0.28, 0.15, dp=(0.28, 0.17), prio=3),
        nc("ULPI", 0.2, 0.15, prio=4),
        nc("Closer", 0.3, 0.3, prio=5),
    ]
    ns["netclass_patterns"] = [{"netclass": c, "pattern": p} for c, pats in NETCLASS_RULES for p in pats]
    ns["netclass_assignments"] = None
    bd = d["board"]["design_settings"]
    bd["rules"].update({
        "min_clearance": 0.127, "min_track_width": 0.127, "min_via_diameter": 0.45,
        "min_through_hole_diameter": 0.2, "min_via_annular_width": 0.1, "min_hole_clearance": 0.2,
        "min_hole_to_hole": 0.25, "min_copper_edge_clearance": 0.3, "min_silk_clearance": 0.0,
    })
    bd["track_widths"] = [0.0, 0.2, 0.28, 0.4, 0.6, 1.0]
    bd["via_dimensions"] = [{"diameter": 0.0, "drill": 0.0}, {"diameter": 0.45, "drill": 0.2},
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
        fp = pcbnew.FootprintLoad(os.path.join(FPDIR, lib + ".pretty"), name)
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
        if b[0] < 0.3 or b[1] < 0.3 or b[2] > W - 0.3 or b[3] > H - 0.3:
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
        try_place(ref, x, y, [rot], maxr=3.0, step=0.1)

    # anchored passives: start just outside the anchor pad, away from the package centre
    for ref, (aref, apad, rot) in ANCHOR.items():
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
        for (x, y) in [(inset, inset), (W - inset, inset), (W - inset, H - inset), (inset, H - inset)]:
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
