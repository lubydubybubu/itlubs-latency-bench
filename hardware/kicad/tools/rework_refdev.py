#!/usr/bin/env python3
"""v1.0 rework of the routed v0.9 board: the built-in reference device (CH32V305 USB HS HID).

The outline grows 22 mm upward (kicad_io.Y0): the reference device (U27 CH32V305RBT6, its
24 MHz crystal, decoupling, USB-C J19 with ESD U28, debug header J20, BOOT0 jumper JP7, LED D22,
REF MARK pad TP4) fills the new strip above the v0.9 board, and the two top mounting holes move
to the new corners.  J19 sits on the right edge above the CONTROL USB-C, so a short loop cable
reaches the DUT USB-A J6 on the same edge.  Two parts go into the v0.9 area: the input-select
header J18 (2 x 3) left of the closer, with its 220R tap R77 on CH1_A, and the 100R REF_TRIG
series resistor at the H743 PB8 pin.

The reference USB pair is drawn here, with the same geometry as the CONTROL pair (route_pcb.py:
pins -> USBLC6 flow-through -> USB-C, A6/B6 and A7/B7 joined behind the pad row), 0.28 / 0.17 mm
on F.Cu over the In1 GND plane, 90 ohm.  Tracks and vias of the v0.9 routing that the two new
parts in the old area overlap are removed; repair_route.py then routes every open connection.
Nothing else of the v0.9 routing (ULPI, DUT HS pair, CONTROL pair, solenoid loop) is touched.

usage (from hardware/kicad, after gen_schematic.py; once, on the v0.9 board):
    python3 tools/rework_refdev.py && python3 tools/repair_route.py
    python3 tools/finish_pcb.py && python3 tools/review_fixes.py
"""
import math
import os
import sys

import pcbnew

HERE = os.path.dirname(os.path.abspath(__file__))
KDIR = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from build_pcb import REFDEV, export_netlist, fp_libdir  # noqa: E402
from kicad_io import H, OX, OY, W, Y0, save_board  # noqa: E402
from parts import lcsc_for  # noqa: E402
import route_pcb  # noqa: E402

PCB = os.path.join(KDIR, "itlubs-bench.kicad_pcb")
mm = pcbnew.FromMM
T = pcbnew.ToMM
_KEEP = []
REV = "1.1"
DATE = "2026-12-24"


def P(x, y):
    return pcbnew.VECTOR2I(mm(OX + x), mm(OY + y))


def local(v):
    return T(v.x) - OX, T(v.y) - OY


def courtyard(fp, grow=0.0):
    cy = fp.GetCourtyard(pcbnew.F_CrtYd)
    bb = cy.BBox() if cy.OutlineCount() else fp.GetBoundingBox(False)
    return (T(bb.GetX()) - OX - grow, T(bb.GetY()) - OY - grow, T(bb.GetRight()) - OX + grow,
            T(bb.GetBottom()) - OY + grow)


def hit(a, b):
    return a[0] < b[2] and a[2] > b[0] and a[1] < b[3] and a[3] > b[1]


def seg_rect(a, b, r, hw):
    """segment a-b (half width hw) touches rect r"""
    r = (r[0] - hw, r[1] - hw, r[2] + hw, r[3] + hw)
    n = max(1, int(math.hypot(b[0] - a[0], b[1] - a[1]) / 0.05))
    return any(r[0] <= a[0] + (b[0] - a[0]) * k / n <= r[2] and r[1] <= a[1] + (b[1] - a[1]) * k / n <= r[3]
               for k in range(n + 1))


def add_footprints(board):
    """the new parts from the schematic netlist (same fields as build_pcb.py), U2 pad 95 -> REF_TRIG"""
    tmp = os.path.join(os.environ.get("TMPDIR", "/tmp"), "itlubs-net-v10.xml")
    comps, padnet = export_netlist(tmp)
    padnet = {k: (v.replace("/", "{slash}") if v.startswith("unconnected-(") else v) for k, v in padnet.items()}
    have = {f.GetReference() for f in board.GetFootprints()}
    nets = {n: board.FindNet(n) for n in set(padnet.values())}
    for n, ni in list(nets.items()):
        if ni is None:
            ni = pcbnew.NETINFO_ITEM(board, n)
            board.Add(ni)
            nets[n] = ni
    new = []
    for ref, c in sorted(comps.items()):
        if ref in have:
            continue
        lib, name = c["fp"].split(":")
        fp = pcbnew.FootprintLoad(fp_libdir(lib), name)
        fp.SetReference(ref)
        fp.SetValue(c["value"])
        fp.SetFPIDAsString(c["fp"])
        fp.SetPath(pcbnew.KIID_PATH(c["path"]))
        part = lcsc_for(ref, c["value"], c["fp"])
        if part.get("lcsc"):
            fp.SetField("LCSC", part["lcsc"])
        if part.get("mpn"):
            fp.SetField("MPN", part["mpn"])
        fp.SetExcludedFromBOM(False)
        if fp.GetLocalClearance() is not None and fp.GetLocalClearance() > 0:
            fp.SetLocalClearance(None)
        t = fp.Reference()
        t.SetTextSize(pcbnew.VECTOR2I(mm(0.8), mm(0.8)))
        t.SetTextThickness(mm(0.12))
        fp.Value().SetVisible(False)
        for f in fp.GetFields():
            if not f.IsReference():
                f.SetVisible(False)
        board.Add(fp)
        for pad in fp.Pads():
            n = padnet.get((ref, pad.GetNumber()))
            if n:
                pad.SetNet(nets[n])
        new.append(ref)
    # pads of existing parts whose net changed (H743 PB8: unconnected -> REF_TRIG)
    changed = []
    for f in board.GetFootprints():
        if f.GetReference() in new:
            continue
        for pad in f.Pads():
            n = padnet.get((f.GetReference(), pad.GetNumber()))
            if n and pad.GetNetname() != n:
                changed.append((f.GetReference(), pad.GetNumber(), pad.GetNetname(), n))
                pad.SetNet(nets[n])
    return new, changed, padnet


def outline(board):
    for d in board.GetDrawings():
        if d.GetLayer() == pcbnew.Edge_Cuts:
            d.SetStart(P(0, Y0))
            d.SetEnd(P(W, H))
    for ref, x in (("H1", 3.5), ("H2", W - 3.5)):
        board.FindFootprintByReference(ref).SetPosition(P(x, Y0 + 3.5))
    for z in list(board.Zones()):
        if z.GetLayer() in (pcbnew.F_Cu, pcbnew.B_Cu) and z.GetNetname() == "GND":
            board.Remove(z)          # outer pours: finish_pcb.py pours them again on the new outline
            _KEEP.append(z)
            continue
        if z.GetLayer() in (pcbnew.In1_Cu, pcbnew.In2_Cu) and z.GetNetname() in ("GND", "+3V3") \
                and z.GetAssignedPriority() == 0:
            ol = z.Outline()
            ol.RemoveAllContours()
            ol.NewOutline()
            for (x, y) in [(0, Y0), (W, Y0), (W, H), (0, H)]:
                ol.Append(mm(OX + x), mm(OY + y))
    tb = board.GetTitleBlock()
    tb.SetTitle(f"itlubs-bench v{REV} (STM32H743VIT6 + CH32V305 reference device)")
    tb.SetRevision(REV)
    tb.SetDate(DATE)
    tb.SetComment(0, f"v{REV}: v0.9 board + {-Y0:.0f} mm strip with the built-in reference HID device (rework_refdev.py)")


def place(board, new, padnet):
    """REFDEV parts at their fixed spots; the remaining new passives next to the pin they serve"""
    fps = {f.GetReference(): f for f in board.GetFootprints()}

    def put(ref, x, y, rot):
        fp = fps[ref]
        fp.SetOrientationDegrees(0)
        fp.SetPosition(P(x, y))
        fp.SetOrientationDegrees(rot)

    for ref, (x, y, rot) in REFDEV.items():
        if ref in fps:
            put(ref, x, y, rot)
    # USB-C / ESD follow the pair centre (the CONTROL port's J4 / U3 offsets from its pair)
    u = fps["U27"]
    pads = {p.GetNumber(): local(p.GetPosition()) for p in u.Pads()}
    yc = (pads["58"][1] + pads["59"][1]) / 2
    put("U28", 70.5, yc, 0)
    put("J19", W - 3.65, yc + 0.5, 90)
    occ = [courtyard(f, 0.05) for f in board.GetFootprints() if f.GetReference() not in new or
           f.GetReference() in REFDEV or f.GetReference() in ("U28", "J19")]
    placed = set(REFDEV) | {"U28", "J19"}

    def pad_xy(ref, num):
        return local([p for p in fps[ref].Pads() if p.GetNumber() == num][0].GetPosition())

    def free(b):
        if b[0] < 0.3 or b[1] < Y0 + 0.3 or b[2] > W - 0.3 or b[3] > H - 0.3:
            return False
        return not any(hit(b, o) for o in occ)

    def spiral(ref, tx, ty, rots, maxr=8.0):
        r = 0.0
        while r <= maxr:
            n = max(1, int(2 * math.pi * r / 0.2)) if r else 1
            for i in range(n):
                x = round((tx + r * math.cos(2 * math.pi * i / n)) / 0.05) * 0.05
                y = round((ty + r * math.sin(2 * math.pi * i / n)) / 0.05) * 0.05
                for rot in rots:
                    put(ref, x, y, rot)
                    b = courtyard(fps[ref], 0.05)
                    if free(b):
                        occ.append(b)
                        placed.add(ref)
                        return x, y, rot
            r += 0.15
        raise SystemExit(f"no spot for {ref} near ({tx:.1f}, {ty:.1f})")

    def by_nets(*want, value=None):
        out = []
        for ref in new:
            if ref in placed:
                continue
            ns = {padnet.get((ref, p.GetNumber())) for p in fps[ref].Pads()}
            if all(w in ns for w in want) and (value is None or fps[ref].GetValue() == value):
                out.append(ref)
        return sorted(out, key=lambda r: int("".join(c for c in r if c.isdigit())))

    def anchored(ref, aref, apad, d=1.6, rots=(0, 90)):
        px, py = pad_xy(aref, apad)
        a = local(fps[aref].GetPosition())
        dx, dy = px - a[0], py - a[1]
        L = math.hypot(dx, dy) or 1.0
        return spiral(ref, px + dx / L * d, py + dy / L * d, rots)

    # crystal load capacitors either side of the crystal, then the decoupling: one 100 nF at each
    # VDD / VIO pin and VBAT, 1 uF + 100 nF at VDDA, 10 uF bulk; NRST capacitor
    yx = local(fps["Y3"].GetPosition())
    for ref in by_nets("/Reference device/REF_XI", "GND") + by_nets("/Reference device/REF_XO", "GND"):
        xi = "/Reference device/REF_XI" in {padnet.get((ref, p.GetNumber())) for p in fps[ref].Pads()}
        spiral(ref, yx[0] + (-3.1 if xi else 3.1), yx[1], (90, 270), maxr=3.0)
    caps = by_nets("+3V3", "GND", value="100nF")
    for ref, pin in zip(caps, ("19", "48", "32", "64", "1")):
        if pin == "64":
            # v1.1: horizontal and 2.4 mm out, so the GND pin 63 below it keeps a straight escape
            anchored(ref, "U27", pin, d=2.4, rots=(0,))
        else:
            anchored(ref, "U27", pin)
    anchored(by_nets("+3V3", "GND", value="1uF")[0], "U27", "13")
    anchored(by_nets("+3V3", "GND", value="100nF")[0], "U27", "12")
    anchored(by_nets("+3V3", "GND", value="10uF")[0], "U27", "48", d=4.0)
    anchored(by_nets("/Reference device/REF_NRST")[0], "U27", "7")
    # BOOT0 pull-down by its pin, VBUS divider and CC / shield parts by the USB-C
    # v1.1: BOOT0 pull-down by the jumper JP7 (top edge), so the east pins 60-63 above the USB pair
    # keep their escape room (v1.0: 2.5 mm off pin 60)
    jp = local(fps["JP7"].GetPosition())
    spiral(by_nets("/Reference device/REF_BOOT0", "GND")[0], jp[0] - 3.4, jp[1], (90, 0))
    # v1.1: BOOT1 (PB2, pin 28) 10k pull-down placed here (v1.0 added it afterwards,
    # rework_refdev_boot1.py)
    for ref in by_nets("/Reference device/REF_BOOT1", "GND"):
        anchored(ref, "U27", "28", d=1.4, rots=(0, 180))
    vb = local(fps["J19"].GetPosition())
    spiral(by_nets("/Reference device/REF_VBUS", "/Reference device/REF_VBUS_DET")[0], vb[0] - 7.5, vb[1] + 5.0, (0,))
    spiral(by_nets("/Reference device/REF_VBUS_DET", "GND")[0], vb[0] - 7.5, vb[1] + 6.6, (0,))
    for ref in by_nets("/Reference device/REF_CC1") + by_nets("/Reference device/REF_CC2"):
        cc = [p.GetNumber() for p in fps["J19"].Pads() if p.GetNetname().endswith(("REF_CC1", "REF_CC2"))
              and p.GetNetname() == padnet.get((ref, "1"))][0]
        cx, cy = pad_xy("J19", cc)
        spiral(ref, cx - 2.4, cy + (1.2 if cy > vb[1] else -1.2), (0,))
    for ref in by_nets("/Reference device/SHIELD_REF"):
        spiral(ref, vb[0] - 3.0, vb[1] - 6.2, (0,))
    # LED and its resistor, REF_STIM pull-up by PA8, REF_TRIG series resistor at the H743 pin
    # LED resistor in line with D22, above the USB pair (v1.0: 2.4 mm off pin 61)
    dl = local(fps["D22"].GetPosition())
    spiral(by_nets("/Reference device/REF_LED")[0], dl[0] - 2.9, dl[1], (0,), maxr=3.0)
    anchored(by_nets("REF_STIM", "+3V3")[0], "U27", "41", d=4.6)   # beyond the PA8-PA10 escapes
    anchored(by_nets("REF_TRIG", "REF_TRIG_R")[0], "U2", "95", d=2.0)
    # J18 by the closer, R77 (CH1_A tap) next to it
    spiral(by_nets("/Closers/CH1_A", "/Closers/REF_A")[0], 29.6, 45.6, (0, 90))
    # J18's GND pin sits between the A / B / TRG tracks: a solid pour connection (the thermal
    # spokes get starved to one there), still an easy hand-solder for a 2.54 mm header
    [p for p in fps["J18"].Pads() if p.GetNumber() == "4"][0].SetLocalZoneConnection(pcbnew.ZONE_CONNECTION_FULL)
    left = [r for r in new if r not in placed]
    if left:
        raise SystemExit(f"not placed: {left}")


def rip(board, new):
    """v0.9 tracks / vias under the parts placed in the old area (J18, R77 and the REF_TRIG
    resistor): repair_route.py routes those nets again"""
    boxes = [courtyard(board.FindFootprintByReference(r), 0.35) for r in new
             if courtyard(board.FindFootprintByReference(r))[3] > 0.0]
    gone = []
    for t in list(board.GetTracks()):
        if t.GetClass() == "PCB_VIA":
            x, y = local(t.GetPosition())
            rr = T(t.GetWidth(pcbnew.F_Cu)) / 2
            hit_ = any(hit((x - rr, y - rr, x + rr, y + rr), b) for b in boxes)
        else:
            hw = T(t.GetWidth()) / 2
            hit_ = any(seg_rect(local(t.GetStart()), local(t.GetEnd()), b, hw) for b in boxes)
        if hit_:
            gone.append(t)
    for t in gone:
        board.Remove(t)
        _KEEP.append(t)
    return len(gone)


def ref_pair(board):
    """U27 PB7/PB6 -> U28 (USBLC6 flow-through) -> J19, as the CONTROL pair (route_pcb.py)"""
    r = route_pcb.R(board)
    Hh = route_pcb.H
    dp, dm = "/Reference device/REF_DP", "/Reference device/REF_DM"
    p59, p58 = r.pad("U27", "59"), r.pad("U27", "58")
    yc = (p59[1] + p58[1]) / 2
    x0 = p59[0] + 0.75
    r.track(p59, (x0, yc - Hh), dp)
    r.track(p58, (x0, yc + Hh), dm)
    uc = r.pad("U28", "1")[0] + 1.14
    x_in, x_out = uc - 3.5, uc + 3.2
    r.track((x0, yc - Hh), (x_in, yc - Hh), dp)
    r.track((x0, yc + Hh), (x_in, yc + Hh), dm)
    route_pcb.esd_split(r, "U28", dp, dm, x_in, x_out, yc)
    b6, a7 = r.pad("J19", "B6"), r.pad("J19", "A7")
    r.track((x_out, yc - Hh), (b6[0] - 0.8, yc - Hh), dp)
    r.track((x_out, yc + Hh), (a7[0] - 0.8, yc + Hh), dm)
    r.track((b6[0] - 0.8, yc - Hh), b6, dp)
    r.track((a7[0] - 0.8, yc + Hh), a7, dm)
    route_pcb.usbc_jumpers(r, "J19", dp, dm, b6[0] + 1.14, b6[0] + 1.94)
    # ESD VBUS pin 5 sits between the two flow-through rows: under-body via as at the CONTROL
    # port's U3, the router takes it on from B.Cu
    p5, p2 = r.pad("U28", "5"), r.pad("U28", "2")
    vb = ((p5[0] + p2[0]) / 2 + 0.19, p5[1])
    r.track(p5, vb, "/Reference device/REF_VBUS", w=0.25)
    r.via(vb, "/Reference device/REF_VBUS")
    # ... and back to F.Cu below the ESD, outside the pair (the router starts from there)
    vb2 = (vb[0] - 0.8, p5[1] + 3.5)
    r.poly([vb, (vb[0], vb2[1] - 0.8), vb2], "/Reference device/REF_VBUS", w=0.4, layer=pcbnew.B_Cu)
    r.via(vb2, "/Reference device/REF_VBUS")
    r.track(vb2, (vb2[0] + 1.0, vb2[1]), "/Reference device/REF_VBUS", w=0.4)
    return r.n


def fanout(board):
    """U27 signal pins on the south and east rows that run far (stimulus, debug, UART, VBUS detect):
    a short F.Cu stub straight out of the pad and a via, staggered, so the A* router starts from
    the vias instead of hugging the pad row (it boxed PA8 / PA9 / PA10 in otherwise)."""
    r = route_pcb.R(board)
    u = board.FindFootprintByReference("U27")
    c = local(u.GetPosition())
    pads = [(local(p.GetPosition()), p) for f in board.GetFootprints() for p in f.Pads()]
    vias = []
    esc = {}

    def clear(q, net):
        for (x, y), p in pads:
            if abs(x - q[0]) > 3 or abs(y - q[1]) > 3:
                continue
            bb = p.GetBoundingBox()
            x0, y0, x1, y1 = T(bb.GetX()) - OX, T(bb.GetY()) - OY, T(bb.GetRight()) - OX, T(bb.GetBottom()) - OY
            d = math.hypot(max(x0 - q[0], 0, q[0] - x1), max(y0 - q[1], 0, q[1] - y1))
            if d < 0.225 + (0.1 if p.GetNetname() == net else 0.2):
                return False
        return all(math.hypot(q[0] - v[0], q[1] - v[1]) >= 0.85 for v in vias)

    def clear_track(q, net):
        for (x, y), p in pads:
            if abs(x - q[0]) > 3 or abs(y - q[1]) > 3 or p.GetNetname() == net:
                continue
            bb = p.GetBoundingBox()
            x0, y0, x1, y1 = T(bb.GetX()) - OX, T(bb.GetY()) - OY, T(bb.GetRight()) - OX, T(bb.GetBottom()) - OY
            if math.hypot(max(x0 - q[0], 0, q[0] - x1), max(y0 - q[1], 0, q[1] - y1)) < 0.1 + 0.2:
                return False
        return True

    n = 0
    # (v1.1: and the east pins above the USB pair: BOOT0 (60) and LED (61) drop to B.Cu, staggered,
    # so PB9 / REF MARK (62) runs straight east between the vias to TP4, and GND (63) gets its via)
    # south row: RX (43) vias nearest the pads, TX (42) one row out, PB12 / PA8 (33, 41) two rows
    # out, so the TX / RX B.Cu runs below have their rows to themselves
    for pin, steps in (("41", (2.5, 3.0)), ("42", (1.7, 2.5)), ("43", (0.9, 1.7)), ("46", (0.9, 1.7)),
                       ("33", (2.5, 3.0)), ("49", (0.9, 1.7)), ("61", (0.9, 1.7)), ("47", (1.7, 2.5, 0.9)),
                       ("60", (1.7, 2.5)), ("63", (0.9, 1.7, 2.5))):
        p = [q for q in u.Pads() if q.GetNumber() == pin][0]
        a = local(p.GetPosition())
        net = p.GetNetname()
        dx, dy = a[0] - c[0], a[1] - c[1]
        out = (0, 1 if dy > 0 else -1) if abs(dy) > abs(dx) else (1 if dx > 0 else -1, 0)
        end = (a[0] + out[0] * 0.75, a[1] + out[1] * 0.75)          # pad tip
        for d in steps + (3.4,):
            q = (end[0] + out[0] * d, end[1] + out[1] * d)
            # the via spot and the stub itself (sampled) must keep off other nets' pads
            if clear(q, net) and all(clear_track((end[0] + out[0] * t, end[1] + out[1] * t), net)
                                     for t in [i * 0.1 for i in range(int(d / 0.1) + 1)]):
                r.track(a, q, net, w=0.2)
                r.via(q, net)
                vias.append(q)
                n += 1
                break
        else:
            print(f"  NOTE: no fan-out via for U27.{pin} ({net})")
        if q in vias:
            esc[pin] = q
    # REF_TX / REF_RX (two of three adjacent escapes) drawn on to J20 pins 5 / 6 on B.Cu, under
    # the strip, so the router does not have to start from the boxed-in pads: TX along its via
    # row then 45 deg up to pin 5; RX along its own via row (nearer the chip), 45 deg straight
    # into pin 6, parallel to TX and about 4 mm outside it, so the two never cross
    # v1.1: PB9 (62) straight east into the REF MARK pad TP4 on its row, between the staggered vias
    tp = r.pad("TP4", "1")
    p62 = local([q for q in u.Pads() if q.GetNumber() == "62"][0].GetPosition())
    if abs(tp[1] - p62[1]) < 0.05 and tp[0] > p62[0]:
        r.track(p62, tp, "/Reference device/REF_MARK", w=0.2)
    j5 = r.pad("J20", "5")
    if j5[0] > c[0]:
        # v1.1: J20 sits north-east of U27 (top edge); the router takes TX / RX on from the vias
        return n
    if "42" in esc:
        q, j = esc["42"], r.pad("J20", "5")
        r.poly([q, (j[0] + 15.0, q[1]), (j[0], q[1] - 15.0), j], "/Reference device/REF_TX",
               w=0.2, layer=pcbnew.B_Cu)
    if "43" in esc:
        q, j = esc["43"], r.pad("J20", "6")
        r.poly([q, (j[0] + (q[1] - j[1]), q[1]), j], "/Reference device/REF_RX", w=0.2, layer=pcbnew.B_Cu)
    return n


def main(path=PCB):
    board = pcbnew.LoadBoard(path)
    if board.FindFootprintByReference("U27") is not None:
        raise SystemExit("already reworked (U27 is on the board)")
    new, changed, padnet = add_footprints(board)
    print(f"added {len(new)} footprints: {', '.join(new)}")
    for c in changed:
        print(f"  pad {c[0]}.{c[1]}: {c[2]} -> {c[3]}")
    outline(board)
    place(board, new, padnet)
    n = rip(board, new)
    print(f"removed {n} v0.9 tracks / vias under the new parts in the old area")
    print(f"reference USB pair: {ref_pair(board)} segments")
    print(f"U27 fan-out vias: {fanout(board)}")
    save_board(board, path)


if __name__ == "__main__":
    main(*sys.argv[1:2])
