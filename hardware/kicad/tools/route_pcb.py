#!/usr/bin/env python3
"""Route itlubs-bench.kicad_pcb (v0.8).

1. Hand-placed (scripted) critical routes, locked:
   - USB HS pairs PHY -> FSUSB42 -> ESD -> HS HID USB-C / DUT USB-A, and the
     CONTROL FS pair MCU -> ESD -> USB-C: 0.28 mm / 0.17 mm gap (90 ohm diff on
     L1 over the L2 GND plane), with the USB-C A/B pad jumpers behind the pads.
   - GND return vias next to every pair via.
2. Everything else: Freerouting (Specctra DSN/SES round trip), then
3. ULPI length matching (tune_ulpi.py), GND pours on F.Cu/B.Cu, stitching vias,
   zone fill.

usage: python3 tools/route_pcb.py [--prerouted-only] [--freerouting JAR]
"""
import argparse
import math
import os
import re
import signal
import subprocess
import sys

import pcbnew

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from kicad_io import dedupe_segments, save_board  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
KDIR = os.path.dirname(HERE)
PCB = os.path.join(KDIR, "itlubs-bench.kicad_pcb")
OX, OY = 100.0, 70.0
mm = pcbnew.FromMM

W_PAIR, GAP = 0.28, 0.17
H = (W_PAIR + GAP) / 2          # centreline -> trace centre
VIA_S = (0.45, 0.2)             # small via (pair layer changes, USB-C jumpers)


class R:
    def __init__(self, board):
        self.b = board
        self.n = 0

    def net(self, name):
        return self.b.FindNet(name)

    def track(self, a, b, net, w=W_PAIR, layer=pcbnew.F_Cu):
        if math.hypot(a[0] - b[0], a[1] - b[1]) < 1e-4:
            return
        t = pcbnew.PCB_TRACK(self.b)
        t.SetStart(pcbnew.VECTOR2I(mm(OX + a[0]), mm(OY + a[1])))
        t.SetEnd(pcbnew.VECTOR2I(mm(OX + b[0]), mm(OY + b[1])))
        t.SetWidth(mm(w))
        t.SetLayer(layer)
        t.SetNet(self.net(net))
        t.SetLocked(True)
        self.b.Add(t)
        self.n += 1

    def poly(self, pts, net, w=W_PAIR, layer=pcbnew.F_Cu):
        for a, b in zip(pts, pts[1:]):
            self.track(a, b, net, w, layer)

    def via(self, p, net, size=VIA_S):
        v = pcbnew.PCB_VIA(self.b)
        v.SetPosition(pcbnew.VECTOR2I(mm(OX + p[0]), mm(OY + p[1])))
        v.SetWidth(mm(size[0]))
        v.SetDrill(mm(size[1]))
        v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu)
        v.SetNet(self.net(net))
        v.SetLocked(True)
        self.b.Add(v)

    def pad(self, ref, num):
        fp = self.b.FindFootprintByReference(ref)
        for p in fp.Pads():
            if p.GetNumber() == num:
                v = p.GetPosition()
                return (pcbnew.ToMM(v.x) - OX, pcbnew.ToMM(v.y) - OY)
        raise KeyError((ref, num))


def offset(pts, d):
    """Offset a polyline by d to the traveller's left (y down => left normal = (dy, -dx))."""
    segs = []
    for (x0, y0), (x1, y1) in zip(pts, pts[1:]):
        L = math.hypot(x1 - x0, y1 - y0)
        nx, ny = (y1 - y0) / L, -(x1 - x0) / L
        segs.append(((x0 + nx * d, y0 + ny * d), (x1 + nx * d, y1 + ny * d)))
    out = [segs[0][0]]
    for (a0, a1), (b0, b1) in zip(segs, segs[1:]):
        # intersect line a and line b
        dax, day = a1[0] - a0[0], a1[1] - a0[1]
        dbx, dby = b1[0] - b0[0], b1[1] - b0[1]
        den = dax * dby - day * dbx
        if abs(den) < 1e-9:
            out.append(a1)
            continue
        t = ((b0[0] - a0[0]) * dby - (b0[1] - a0[1]) * dbx) / den
        out.append((a0[0] + t * dax, a0[1] + t * day))
    out.append(segs[-1][1])
    return out


def pair(r, centre, p_net, n_net, p_left=True):
    """Two coupled traces along a centreline; returns (p_pts, n_pts)."""
    lp = offset(centre, H if p_left else -H)
    ln = offset(centre, -H if p_left else H)
    r.poly(lp, p_net)
    r.poly(ln, n_net)
    return lp, ln


def usbc_jumpers(r, ref, dp, dm, x_dp, x_dm):
    """Join A6/B6 (D+) and A7/B7 (D-) behind the USB-C pad row: F.Cu stub outwards
    from each pad to a small via, B.Cu jumper between the two vias of a net."""
    for net, pads, x in ((dp, ("A6", "B6"), x_dp), (dm, ("A7", "B7"), x_dm)):
        ys = []
        for p in pads:
            px, py = r.pad(ref, p)
            r.track((px, py), (x, py), net, w=0.2)
            r.via((x, py), net)
            ys.append(py)
        r.track((x, ys[0]), (x, ys[1]), net, w=0.2, layer=pcbnew.B_Cu)


def esd_split(r, ref, dp, dm, x_in, x_out, yc):
    """Pair at centre yc enters at x_in, splits onto the USBLC6 flow-through pads
    (D+ on pins 1/6, D- on 3/4), rejoins at x_out."""
    p1, p6 = r.pad(ref, "1"), r.pad(ref, "6")
    p3, p4 = r.pad(ref, "3"), r.pad(ref, "4")
    for net, (pa, pb), sgn in ((dp, (p1, p6), -1), (dm, (p3, p4), +1)):
        y0 = yc + sgn * H
        y1 = pa[1]
        d = abs(y1 - y0)
        r.poly([(x_in, y0), (x_in + d, y1), (pb[0] + 0.6, y1), (pb[0] + 0.6 + d, y0), (x_out, y0)], net)


def preroute(board):
    r = R(board)
    # ---------------------------------------------------------------- R1: PHY -> FSUSB42 (polarity swap)
    dp7, dm8 = r.pad("U8", "7"), r.pad("U8", "8")        # (48.25, 54.94), (48.75, 54.94)
    x_dm = dm8[0]
    x_dp = x_dm + 2 * H
    y_join = dp7[1] + 4.31
    v1 = (dp7[0] - 0.65, dp7[1] + 1.61)
    v2 = (v1[0] + 2.15, v1[1] + 2.15)
    r.poly([dp7, (dp7[0], v1[1] - 0.65), v1], "/USB/PHY_DP")
    r.via(v1, "/USB/PHY_DP")
    r.track(v1, v2, "/USB/PHY_DP", layer=pcbnew.B_Cu)
    r.via(v2, "/USB/PHY_DP")
    r.poly([v2, (x_dp, v2[1] + (v2[0] - x_dp)), (x_dp, y_join)], "/USB/PHY_DP")
    r.track(dm8, (x_dm, y_join), "/USB/PHY_DM")
    u3, u4 = r.pad("U7", "3"), r.pad("U7", "4")
    yc = (u3[1] + u4[1]) / 2
    xc = (x_dm + x_dp) / 2
    x_end = u3[0] - 0.5
    lp, ln = pair(r, [(xc, y_join), (xc, yc - 1.25), (xc + 1.25, yc), (x_end, yc)],
                  "/USB/PHY_DP", "/USB/PHY_DM", p_left=True)
    r.track(lp[-1], u3, "/USB/PHY_DP")
    r.track(ln[-1], u4, "/USB/PHY_DM")
    for g in ((v1[0], v1[1] + 1.45), (v2[0] + 0.95, v2[1] - 0.6)):
        r.via(g, "GND")

    # ---------------------------------------------------------------- R2: FSUSB42 HSD1 -> ESD U4 -> HS HID USB-C (J5)
    p7, p6 = r.pad("U7", "7"), r.pad("U7", "6")
    yc = (p7[1] + p6[1]) / 2
    x0 = p7[0] + 0.5
    r.track(p7, (x0, yc - H), "/USB/HID_DP")
    r.track(p6, (x0, yc + H), "/USB/HID_DM")
    u4c = r.pad("U4", "1")[0] + 1.14
    x_in, x_out = u4c - 3.5, u4c + 3.2
    r.track((x0, yc - H), (x_in, yc - H), "/USB/HID_DP")
    r.track((x0, yc + H), (x_in, yc + H), "/USB/HID_DM")
    esd_split(r, "U4", "/USB/HID_DP", "/USB/HID_DM", x_in, x_out, yc)
    b6, a7 = r.pad("J5", "B6"), r.pad("J5", "A7")
    r.track((x_out, yc - H), (b6[0] - 0.8, yc - H), "/USB/HID_DP")
    r.track((x_out, yc + H), (a7[0] - 0.8, yc + H), "/USB/HID_DM")
    r.track((b6[0] - 0.8, yc - H), b6, "/USB/HID_DP")
    r.track((a7[0] - 0.8, yc + H), a7, "/USB/HID_DM")
    usbc_jumpers(r, "J5", "/USB/HID_DP", "/USB/HID_DM", b6[0] + 1.14, b6[0] + 1.94)

    # ---------------------------------------------------------------- R3: FSUSB42 HSD2 -> ESD U5 -> DUT USB-A (J6)
    p9, p8 = r.pad("U7", "9"), r.pad("U7", "8")
    yc = (p9[1] + p8[1]) / 2
    x0 = p9[0] + 0.5
    r.track(p9, (x0, yc - H), "/USB/DUT_DP")
    r.track(p8, (x0, yc + H), "/USB/DUT_DM")
    xv = 67.05
    u5c = r.pad("U5", "1")[0] + 1.14
    yt = (r.pad("U5", "1")[1] + r.pad("U5", "3")[1]) / 2
    x_in = u5c - 3.2
    lp, ln = pair(r, [(x0, yc), (xv - 1.3, yc), (xv, yc - 1.3), (xv, yt + 1.5), (xv + 1.5, yt), (x_in, yt)],
                  "/USB/DUT_DP", "/USB/DUT_DM", p_left=True)
    jp3, jp2 = r.pad("J6", "3"), r.pad("J6", "2")
    x_out = u5c + 2.4
    esd_split(r, "U5", "/USB/DUT_DP", "/USB/DUT_DM", x_in, x_out, yt)
    # fan out to the THT pins 2 mm apart
    d = abs(jp3[1] - (yt - H))
    r.poly([(x_out, yt - H), (jp3[0] - 1.2 - d, yt - H), (jp3[0] - 1.2, jp3[1]), jp3], "/USB/DUT_DP")
    d = abs(jp2[1] - (yt + H))
    r.poly([(x_out, yt + H), (jp2[0] - 1.2 - d, yt + H), (jp2[0] - 1.2, jp2[1]), jp2], "/USB/DUT_DM")

    # ---------------------------------------------------------------- R4: MCU OTG_FS -> ESD U3 -> CONTROL USB-C (J4)
    p71, p70 = r.pad("U2", "71"), r.pad("U2", "70")
    yc = (p71[1] + p70[1]) / 2
    x0 = p71[0] + 0.75
    r.track(p71, (x0, yc - H), "CTL_DP")
    r.track(p70, (x0, yc + H), "CTL_DM")
    u3c = r.pad("U3", "1")[0] + 1.14
    x_in, x_out = u3c - 3.5, u3c + 3.2
    r.track((x0, yc - H), (x_in, yc - H), "CTL_DP")
    r.track((x0, yc + H), (x_in, yc + H), "CTL_DM")
    esd_split(r, "U3", "CTL_DP", "CTL_DM", x_in, x_out, yc)
    b6, a7 = r.pad("J4", "B6"), r.pad("J4", "A7")
    r.track((x_out, yc - H), (b6[0] - 0.8, yc - H), "CTL_DP")
    r.track((x_out, yc + H), (a7[0] - 0.8, yc + H), "CTL_DM")
    r.track((b6[0] - 0.8, yc - H), b6, "CTL_DP")
    r.track((a7[0] - 0.8, yc + H), a7, "CTL_DM")
    usbc_jumpers(r, "J4", "CTL_DP", "CTL_DM", b6[0] + 1.14, b6[0] + 1.94)
    # ---------------------------------------------------------------- solenoid power loop (1.0 mm, F.Cu)
    S = "/Solenoid driver/"
    WH = 1.0
    j15, f3a, f3b = r.pad("J15", "1"), r.pad("F3", "1"), r.pad("F3", "2")
    r.poly([j15, (f3a[0] - 1.5, j15[1]), (f3a[0] - 0.5, f3a[1]), f3a], S + "SOL_VIN", w=WH)
    r.track(f3b, r.pad("D16", "2"), S + "SOL_F", w=WH)
    k16, t17 = r.pad("D16", "1"), r.pad("D17", "1")
    r.track(k16, t17, S + "SOL_12V", w=WH)
    d19b, jp5b, c52p = r.pad("D19", "2"), r.pad("JP5", "2"), r.pad("C52", "1")
    r.poly([k16, (k16[0], d19b[1] - 1.5), (d19b[0], d19b[1])], S + "SOL_12V", w=WH)
    r.poly([c52p, (c52p[0] - 1.0, d19b[1]), d19b], S + "SOL_12V", w=WH)
    j16a = r.pad("J16", "1")
    r.poly([d19b, (jp5b[0], d19b[1] + 2.0), jp5b, (jp5b[0], j16a[1] - 0.6), (jp5b[0] - 0.6, j16a[1]), j16a],
           S + "SOL_12V", w=WH)
    # clamp: D18 K -> D19 pin 1 -> SLOW DECAY jumper
    d18k, d19a, jp5a = r.pad("D18", "1"), r.pad("D19", "1"), r.pad("JP5", "1")
    r.track(d18k, d19a, S + "SOL_CLAMP", w=WH)
    r.poly([d19a, (jp5a[0], d19a[1] + 1.2), jp5a], S + "SOL_CLAMP", w=WH)
    # switch node: SOL OUT pin 2 -> Q1 drain tab, freewheel diode anode
    j16b, q1d, d18a = r.pad("J16", "2"), r.pad("Q1", "5"), r.pad("D18", "2")
    r.track(j16b, q1d, S + "SOL_SW", w=WH)
    r.poly([d18a, (d18a[0], q1d[1] - 0.6)], S + "SOL_SW", w=WH)
    # Q1 source pins: bar + 3 GND vias right next to the package (return to the In1 plane)
    s1, s3 = r.pad("Q1", "1"), r.pad("Q1", "3")
    r.track(s3, s1, "GND", w=0.4)
    for dy in (-0.15, 0.85):
        r.track((s1[0], s3[1] + dy + 0.15 if dy < 0 else s1[1]), (s1[0] + 1.0, s3[1] + dy + 0.15 if dy < 0 else s1[1]),
                "GND", w=0.4)
    r.via((s1[0] + 1.25, s3[1] + 0.1), "GND", size=VIA_F)
    r.via((s1[0] + 1.25, s1[1] + 0.5), "GND", size=VIA_F)
    # gate: pin 4 -> R65 (pull-down) around the source vias, left of the SLOW DECAY jumper
    g4, r65 = r.pad("Q1", "4"), r.pad("R65", "1")
    xg = g4[0] + 2.36
    r.poly([g4, (xg, g4[1]), (xg, r65[1]), r65], S + "SOL_GATE", w=0.3)

    # ---------------------------------------------------------------- HS HID USB-C VBUS pads (A4/B9 and B4/A9)
    for ref, net in (("J5", "/USB/VBUS_HID"),):
        pa, pb = r.pad(ref, "A4"), r.pad(ref, "B4")
        x = pa[0] - 1.25
        for p in (pa, pb):
            r.track(p, (x, p[1]), net, w=0.3)
            r.via((x, p[1]), net, size=VIA_F)
        r.track((x, pa[1]), (x, pb[1]), net, w=0.3, layer=pcbnew.B_Cu)

    # ---------------------------------------------------------------- USB3300 exposed pad: GND vias to In1
    fp = board.FindFootprintByReference("U8")
    c = fp.GetPosition()
    cx, cy = pcbnew.ToMM(c.x) - OX, pcbnew.ToMM(c.y) - OY
    for dx, dy in ((-0.9, -0.9), (0.9, -0.9), (-0.9, 0.9), (0.9, 0.9)):
        r.via((cx + dx, cy + dy), "GND", size=VIA_F)
    # AMS1117 (SOT-223): pin 2 and the tab are both pad "2"; join them under the body
    pads2 = [p for p in board.FindFootprintByReference("U1").Pads() if p.GetNumber() == "2"]
    if len(pads2) == 2:
        a, b = (((pcbnew.ToMM(p.GetPosition().x) - OX), pcbnew.ToMM(p.GetPosition().y) - OY) for p in pads2)
        r.track(a, b, pads2[0].GetNetname(), w=0.8)
    phy_left(r, board)
    # GND pins 1, 2, 5, 10 tie straight into the exposed pad (no fan-out vias next to
    # CPEN / VBUS / PHY_DP, which need the room below the package)
    for num in U8_EP_PINS:
        px, py = r.pad("U8", num)
        if abs(py - cy) > abs(px - cx):
            q = (min(max(px, cx - 1.45), cx + 1.45), cy + math.copysign(1.4, py - cy))
        else:
            q = (cx + math.copysign(1.4, px - cx), min(max(py, cy - 1.45), cy + 1.45))
        r.track((px, py), q, "GND", w=0.2)
    return r.n


U8_EP_PINS = ("1", "2", "5", "10")
PHY_LEFT_DONE = {("U8", "25"), ("U8", "30"), ("U8", "31"), ("U8", "15")}   # pins done in phy_left


def phy_left(r, board):
    """USB3300 left side, scripted (build_pcb.NEAR places the passives):
    VDD18 (26) out and up at C37's pad column; XO (27) out, then into the channel between Y2's
    two pad rows; XI (28) straight to Y2; VDDA18 (29) out and down to C38; 3V3 pins 30 + 31
    joined, one via; 3V3 pin 25 one via; RBIAS (32) straight down to R21."""
    p = {n: r.pad("U8", n) for n in ("25", "26", "27", "28", "29", "30", "31", "32")}
    c37, c38, r21 = r.pad("C37", "1"), r.pad("C38", "1"), r.pad("R21", "1")
    y1, y3 = r.pad("Y2", "1"), r.pad("Y2", "3")
    yc = board.FindFootprintByReference("Y2").GetPosition()
    ycy = pcbnew.ToMM(yc.y) - OY
    r.poly([p["26"], (c37[0], p["26"][1]), c37], "/USB/PHY_VDD18", w=0.3)
    xj = c37[0] - 0.6
    r.poly([p["27"], (xj, p["27"][1]), (xj - 0.55, ycy), (y3[0], ycy), y3], "/USB/ULPI_XO", w=0.2)
    r.track(p["28"], y1, "/USB/ULPI_XI", w=0.2)
    r.poly([p["29"], (c38[0], p["29"][1]), c38], "/USB/PHY_VDDA18", w=0.3)
    r.track(p["30"], p["31"], "+3V3", w=0.25)
    v = (p["31"][0] - 1.06, p["31"][1] + 0.25)
    r.track(p["31"], v, "+3V3", w=0.25)
    r.via(v, "+3V3", size=VIA_S)
    v = (p["25"][0] - 1.16, p["25"][1] - 0.55)
    r.track(p["25"], v, "+3V3", w=0.25)
    r.via(v, "+3V3", size=VIA_S)
    r.poly([p["32"], (p["32"][0], r21[1]), r21], "/USB/ULPI_RBIAS", w=0.2)
    # VDD18 pins 26 (left) and 15 (right) sit on opposite sides of the QFN: tie them on B.Cu
    # under the package (between the top pin row and the EP vias); V2 is tucked against the
    # left pin row.  CK (pin 14, next to 15) leaves to the right and bends down at
    # about +1.9 mm: V1 sits past that bend (where Freerouting itself put the VDD18 via) and the
    # F.Cu stub is 0.2 mm so CK still fits beside it
    c36, p15, p26 = r.pad("C36", "1"), r.pad("U8", "15"), r.pad("U8", "26")
    v1 = (p15[0] + 2.43, p15[1] + 0.14)
    v2 = (p26[0] - 0.86, p26[1])        # on the pin 26 -> C37 track
    yb = p15[1] - 0.35
    r.poly([p15, v1, c36], "/USB/PHY_VDD18", w=0.2)
    r.poly([v1, (p15[0] - 0.14, p15[1]), (p15[0] - 0.49, yb), (p26[0] + 0.49, yb), (p26[0] + 0.14, p26[1]), v2],
           "/USB/PHY_VDD18", w=0.25, layer=pcbnew.B_Cu)
    r.via(v1, "/USB/PHY_VDD18", size=VIA_S)
    r.via(v2, "/USB/PHY_VDD18", size=VIA_S)


# ------------------------------------------------------------------ plane fan-out
PLANE_NETS = ("GND", "+3V3")
VIA_F = (0.6, 0.3)          # standard via for fan-out (JLC 0.3 mm drill)
CLR = 0.26                  # fan-out / short-link clearance to other-net copper (>= every net class)
LINK_CLR = 0.2              # pin <-> decoupling cap / crystal links (Default / Power class nets: 0.15)


def _seg_dist(p, a, b):
    ax, ay = a
    bx, by = b
    px, py = p
    dx, dy = bx - ax, by - ay
    L2 = dx * dx + dy * dy
    t = 0.0 if L2 == 0 else max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / L2))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def _rect_dist(p, r):
    x0, y0, x1, y1 = r
    dx = max(x0 - p[0], 0, p[0] - x1)
    dy = max(y0 - p[1], 0, p[1] - y1)
    return math.hypot(dx, dy)


def fanout(board, skip=()):
    """Short stub + via from every SMD pad on GND / +3V3 to its plane (In1 / In2)."""
    r = R(board)
    tomm = pcbnew.ToMM
    pads = []      # (rect, net, is_tht)
    for fp in board.GetFootprints():
        for p in fp.Pads():
            bb = p.GetBoundingBox()
            pads.append(((tomm(bb.GetX()) - OX, tomm(bb.GetY()) - OY, tomm(bb.GetRight()) - OX,
                          tomm(bb.GetBottom()) - OY), p.GetNetname(), p))
    segs = []      # (a, b, halfwidth, net, layer)
    vias = []      # (p, radius, net)
    for t in board.GetTracks():
        if t.GetClass() == "PCB_VIA":
            v = t.GetPosition()
            vias.append(((tomm(v.x) - OX, tomm(v.y) - OY), tomm(t.GetWidth(pcbnew.F_Cu)) / 2, t.GetNetname()))
        else:
            a, b = t.GetStart(), t.GetEnd()
            segs.append(((tomm(a.x) - OX, tomm(a.y) - OY), (tomm(b.x) - OX, tomm(b.y) - OY),
                         tomm(t.GetWidth()) / 2, t.GetNetname(), t.GetLayer()))
    # courtyards: keep fan-out vias out of other parts' bodies (no via under a part except its own)
    n_added = 0
    failed = []
    vr = VIA_F[0] / 2
    for fp in board.GetFootprints():
        c = fp.GetPosition()
        cx, cy = tomm(c.x) - OX, tomm(c.y) - OY
        for p in fp.Pads():
            net = p.GetNetname()
            if net not in PLANE_NETS or p.GetAttribute() != pcbnew.PAD_ATTRIB_SMD:
                continue
            if not p.IsOnLayer(pcbnew.F_Cu):
                continue
            v = p.GetPosition()
            px, py = tomm(v.x) - OX, tomm(v.y) - OY
            sx, sy = tomm(p.GetBoundingBox().GetWidth()) / 2, tomm(p.GetBoundingBox().GetHeight()) / 2
            if (px, py) == (cx, cy) or fp.GetReference().startswith(("U8", "U24")) and abs(px - cx) < 2 and abs(py - cy) < 2:
                continue   # exposed pads: thermal vias come from the footprint
            if (fp.GetReference(), p.GetNumber()) in skip or (fp.GetReference(), p.GetNumber()) in PHY_LEFT_DONE:
                continue   # already joined to its decoupling cap (anchor_links)
            if fp.GetReference() == "U8" and p.GetNumber() in U8_EP_PINS:
                continue   # tied to the exposed pad in preroute()
            dx, dy = px - cx, py - cy
            if abs(dx) >= abs(dy):
                ax, ay = (1 if dx >= 0 else -1), 0
            else:
                ax, ay = 0, (1 if dy >= 0 else -1)
            cands = []
            ext = sx if ax else sy
            for k in range(0, 12):
                d = ext + vr + 0.12 + 0.15 * k
                for side in (0, 0.5, -0.5, 1.0, -1.0, 1.5, -1.5):
                    cands.append((px + ax * d + ay * side, py + ay * d + ax * side))
            # also sideways (perpendicular) for parts crowded along their axis
            for k in range(0, 8):
                d = (sy if ax else sx) + vr + 0.12 + 0.15 * k
                for sgn in (1, -1):
                    cands.append((px + ay * d * sgn, py + ax * d * sgn))
            def clear(q):
                if q[0] < 1 or q[1] < 1 or q[0] > 99 or q[1] > 99:
                    return False
                L = math.hypot(q[0] - px, q[1] - py)
                n = max(2, int(L / 0.05))
                stub = [(px + (q[0] - px) * k / n, py + (q[1] - py) * k / n) for k in range(n + 1)]
                for rect, n2, p2 in pads:
                    if n2 == net:
                        continue
                    if _rect_dist(q, rect) < vr + CLR:
                        return False
                    if min(_rect_dist(m, rect) for m in stub) < 0.15 + CLR:
                        return False
                for a, b, hw, n2, lay in segs:
                    if n2 == net:
                        continue
                    if _seg_dist(q, a, b) < vr + hw + CLR:
                        return False
                    if lay == pcbnew.F_Cu and min(_seg_dist(m, a, b) for m in stub) < hw + 0.15 + CLR:
                        return False
                for vq, rr, n2 in vias:
                    lim = vr + rr + (CLR if n2 != net else 0.15)
                    if math.hypot(q[0] - vq[0], q[1] - vq[1]) < lim:
                        return False
                    if n2 != net and min(math.hypot(m[0] - vq[0], m[1] - vq[1]) for m in stub) < rr + 0.15 + CLR:
                        return False
                return True

            for q in cands:
                if not clear(q):
                    continue
                r.track((px, py), q, net, w=0.3)
                r.via(q, net, size=VIA_F)
                vias.append((q, vr, net))
                segs.append(((px, py), q, 0.15, net, pcbnew.F_Cu))
                n_added += 1
                break
            else:
                failed.append((fp.GetReference(), p.GetNumber()))
    return n_added, failed


NC_WIDTH = {"Power": 0.4, "HighCurrent": 1.0, "ULPI": 0.2, "Closer": 0.3}


class Geo:
    """Copper on the board (board-local mm) for straight / L-shaped F.Cu link checks."""

    def __init__(self, board):
        self.board = board
        self.r = R(board)
        tomm = pcbnew.ToMM
        self.pads = []
        for fp in board.GetFootprints():
            for p in fp.Pads():
                bb = p.GetBoundingBox()
                v = p.GetPosition()
                self.pads.append(dict(
                    rect=(tomm(bb.GetX()) - OX, tomm(bb.GetY()) - OY, tomm(bb.GetRight()) - OX,
                          tomm(bb.GetBottom()) - OY),
                    c=(tomm(v.x) - OX, tomm(v.y) - OY), net=p.GetNetname(), pad=p,
                    ref=fp.GetReference(), num=p.GetNumber(),
                    smd=p.GetAttribute() == pcbnew.PAD_ATTRIB_SMD,
                    narrow=min(tomm(p.GetSize(pcbnew.F_Cu).x), tomm(p.GetSize(pcbnew.F_Cu).y))))
        self._ncc = {}
        self.segs, self.vias = [], []
        for t in board.GetTracks():
            if t.GetClass() == "PCB_VIA":
                v = t.GetPosition()
                self.vias.append(((tomm(v.x) - OX, tomm(v.y) - OY), tomm(t.GetWidth(pcbnew.F_Cu)) / 2,
                                  t.GetNetname()))
            else:
                a, b = t.GetStart(), t.GetEnd()
                self.segs.append(((tomm(a.x) - OX, tomm(a.y) - OY), (tomm(b.x) - OX, tomm(b.y) - OY),
                                  tomm(t.GetWidth()) / 2, t.GetNetname(), t.GetLayer()))

    def find(self, ref, num):
        for pi in self.pads:
            if pi["ref"] == ref and pi["num"] == num:
                return pi
        raise KeyError((ref, num))

    def clear(self, a, b, hw, net, clr=CLR):
        L = math.hypot(b[0] - a[0], b[1] - a[1])
        n = max(2, int(L / 0.05))
        pts = [(a[0] + (b[0] - a[0]) * k / n, a[1] + (b[1] - a[1]) * k / n) for k in range(n + 1)]
        for pi in self.pads:
            if pi["net"] == net:
                continue
            if min(_rect_dist(m, pi["rect"]) for m in pts) < hw + max(clr, self.pair_clr(net, pi["net"])):
                return False
        for sa, sb, shw, n2, lay in self.segs:
            if n2 == net or lay != pcbnew.F_Cu:
                continue
            if min(_seg_dist(m, sa, sb) for m in pts) < hw + shw + max(clr, self.pair_clr(net, n2)):
                return False
        for vq, rr, n2 in self.vias:
            if n2 == net:
                continue
            if min(math.hypot(m[0] - vq[0], m[1] - vq[1]) for m in pts) < hw + rr + max(clr, self.pair_clr(net, n2)):
                return False
        return True

    def link(self, a, b, hw, net, esc=None, extra=(), clr=CLR):
        """straight, else one of the two L-shapes, else (esc = outward unit vector of the pad at
        a) a short escape out of the pin row first, else the `extra` paths; adds locked F.Cu
        track(s)"""
        paths = [[a, b], [a, (b[0], a[1]), b], [a, (a[0], b[1]), b]]
        if esc:
            for d in (0.9, 1.2, 1.6):
                e = (a[0] + esc[0] * d, a[1] + esc[1] * d)
                paths += [[a, e, b], [a, e, (b[0], e[1]), b], [a, e, (e[0], b[1]), b]]
        paths += [list(x) for x in extra]
        for path in paths:
            if all(self.clear(path[i], path[i + 1], hw, net, clr) for i in range(len(path) - 1)):
                for i in range(len(path) - 1):
                    if path[i] != path[i + 1]:
                        self.r.track(path[i], path[i + 1], net, w=2 * hw)
                        self.segs.append((path[i], path[i + 1], hw, net, pcbnew.F_Cu))
                return True
        return False

    NC_CLR = {"Closer": 0.32, "HighCurrent": 0.3}

    def nc(self, net):
        if net not in self._ncc:
            n = self.board.FindNet(net) if net else None
            self._ncc[net] = n.GetNetClassName().split(",")[0] if n else ""
        return self._ncc[net]

    def pair_clr(self, n1, n2):
        """net-class clearance (+ margin) between copper on n1 and n2 (custom rules included)"""
        c = {self.nc(n1), self.nc(n2)}
        if c == {"Closer", "HighCurrent"}:
            return 1.05
        return max(self.NC_CLR.get(x, 0.0) for x in c)

    def netclass_w(self, net):
        n = self.board.FindNet(net)
        nc = n.GetNetClassName() if n else ""
        for k, w in NC_WIDTH.items():
            if k in nc:
                return w
        return 0.25


def anchor_links(board):
    """Before fan-out: join every anchored decoupling cap / comparator resistor (build_pcb.ANCHOR)
    to the pins of its IC on the same net, so the neighbouring fan-out vias cannot box the
    pin in.  Returns the set of IC pads joined this way (they need no fan-out via of their own)."""
    from build_pcb import ANCHOR
    g = Geo(board)
    joined = set()
    # crystals first (XI / XO between the pins of a 0.5 mm QFN / LQFP need the direct path)
    for yref, ic in (("Y1", "U2"),):         # Y2 / U8: phy_left()
        c = board.FindFootprintByReference(ic).GetPosition()
        cx, cy = pcbnew.ToMM(c.x) - OX, pcbnew.ToMM(c.y) - OY
        yc = board.FindFootprintByReference(yref).GetPosition()
        ycx, ycy = pcbnew.ToMM(yc.x) - OX, pcbnew.ToMM(yc.y) - OY
        for pi in [p for p in g.pads if p["ref"] == yref and p["net"] not in PLANE_NETS and p["net"]]:
            for q in [q for q in g.pads if q["ref"] == ic and q["net"] == pi["net"]]:
                dx, dy = q["c"][0] - cx, q["c"][1] - cy
                esc = (math.copysign(1, dx), 0) if abs(dx) > abs(dy) else (0, math.copysign(1, dy))
                a, b = q["c"], pi["c"]
                # through the channel between the crystal's two pad rows
                if esc[1] == 0:
                    e = (a[0] + esc[0] * 0.9, a[1])
                    extra = [[a, e, (e[0], ycy), (b[0], ycy), b]]
                else:
                    e = (a[0], a[1] + esc[1] * 0.9)
                    extra = [[a, e, (ycx, e[1]), (ycx, b[1]), b]]
                if g.link(a, b, 0.1, pi["net"], esc=esc, extra=extra, clr=LINK_CLR):
                    joined.add((ic, q["num"]))
    pairs = list((ref, aref) for ref, (aref, _apad, _rot) in ANCHOR.items())
    # USB-C CC pull-downs -> connector CC pins (between VBUS and the D+/D- jumpers)
    for fp in board.GetFootprints():
        if fp.GetReference().startswith("R") and any("_CC" in p.GetNetname() for p in fp.Pads()):
            for j in ("J4", "J5"):
                if any(p.GetNetname() == q.GetNetname() for p in fp.Pads()
                       for q in board.FindFootprintByReference(j).Pads()):
                    pairs.insert(0, (fp.GetReference(), j))
    # signal nets (VDD18, VDDA18, RBIAS, divider nodes) first, then the plane nets, which can
    # also reach their plane through a fan-out via
    for ref, aref, plane in [(r, a, pl) for pl in (False, True) for r, a in pairs]:
        if board.FindFootprintByReference(ref) is None:
            continue
        c = board.FindFootprintByReference(aref).GetPosition()
        cx, cy = pcbnew.ToMM(c.x) - OX, pcbnew.ToMM(c.y) - OY
        for pi in [p for p in g.pads if p["ref"] == ref and p["net"] and (p["net"] in PLANE_NETS) == plane]:
            ic = [q for q in g.pads if q["ref"] == aref and q["net"] == pi["net"] and q["smd"]]
            ic.sort(key=lambda q: math.hypot(q["c"][0] - pi["c"][0], q["c"][1] - pi["c"][1]))
            for q in ic[:2]:
                if math.hypot(q["c"][0] - pi["c"][0], q["c"][1] - pi["c"][1]) > 6.0:
                    break
                if pi["net"] == "GND" and (aref, q["num"]) in joined:
                    continue
                dx, dy = q["c"][0] - cx, q["c"][1] - cy
                esc = (math.copysign(1, dx), 0) if abs(dx) > abs(dy) else (0, math.copysign(1, dy))
                hw = min(0.1, q["narrow"] / 2, pi["narrow"] / 2)
                if g.link(q["c"], pi["c"], hw, pi["net"], esc=esc, clr=LINK_CLR):
                    joined.add((aref, q["num"]))
    return len(joined), joined


# pins hemmed in below the USB3300 (GND pins tie to the exposed pad, D+/D- polarity swap
# to the right): VDD3.3 to In2, then CPEN / VBUS sense to B.Cu; MCU CTRL1 / SOL_IN (bottom
# row): walled in by the locked ULPI routes unless a via is claimed first
ESCAPE_VIAS = (("U8", "6"), ("U8", "4"), ("U8", "3"), ("U2", "38"), ("U2", "43"))


def escape_vias(board):
    g = Geo(board)
    n = 0
    vr = VIA_S[0] / 2
    for ref, num in ESCAPE_VIAS:
        pi = g.find(ref, num)
        net = pi["net"]
        c = board.FindFootprintByReference(ref).GetPosition()
        cx, cy = pcbnew.ToMM(c.x) - OX, pcbnew.ToMM(c.y) - OY
        dx, dy = pi["c"][0] - cx, pi["c"][1] - cy
        ex, ey = (math.copysign(1, dx), 0) if abs(dx) > abs(dy) else (0, math.copysign(1, dy))
        a = pi["c"]
        cands = []
        for i in range(-12, 13):          # across the pin row
            for j in range(8, 26):        # outward
                s_, d = 0.1 * i, 0.1 * j
                cands.append((abs(s_) * 1.5 + d, (a[0] + ex * d + ey * s_, a[1] + ey * d + ex * s_)))
        cands.sort()
        done = False
        for _, q in cands:
            if not g.clear(q, q, vr, net, LINK_CLR):
                continue
            for k in (0.0, 0.5, 0.7):
                knee = (a[0] + ex * k, a[1] + ey * k)
                path = [a, q] if k == 0 else [a, knee, q]
                if all(g.clear(path[i], path[i + 1], 0.1, net, LINK_CLR) for i in range(len(path) - 1)):
                    for i in range(len(path) - 1):
                        g.r.track(path[i], path[i + 1], net, w=0.2)
                        g.segs.append((path[i], path[i + 1], 0.1, net, pcbnew.F_Cu))
                    g.r.via(q, net, size=VIA_S)
                    g.vias.append((q, vr, net))
                    n += 1
                    done = True
                    break
            if done:
                break
        if not done:
            print(f"  no escape via for {ref}.{num}")
    return n


def _joined(g, net, plist):
    """Union-find over this net's pads, tracks and vias: which pads are already connected by
    pre-routed copper (so short_links does not draw a second, overlapping link)."""
    par = {}

    def f(x):
        while par.setdefault(x, x) != x:
            par[x] = par[par[x]]
            x = par[x]
        return x

    def u(a, b):
        par[f(a)] = f(b)

    def inpad(pt, pi):
        x0, y0, x1, y1 = pi["rect"]
        return x0 - 0.01 <= pt[0] <= x1 + 0.01 and y0 - 0.01 <= pt[1] <= y1 + 0.01

    pts = []                                         # (point, node)
    for i, (a, b, _hw, n, _l) in enumerate(g.segs):
        if n == net:
            u(("s", i, 0), ("s", i, 1))
            pts += [(a, ("s", i, 0)), (b, ("s", i, 1))]
    for i, (c, _r, n) in enumerate(g.vias):
        if n == net:
            pts.append((c, ("v", i)))
    for i, (pa, na) in enumerate(pts):
        for pb, nb in pts[i + 1:]:
            if abs(pa[0] - pb[0]) < 0.005 and abs(pa[1] - pb[1]) < 0.005:
                u(na, nb)
        for pi in plist:
            if inpad(pa, pi):
                u(na, ("p", pi["ref"], pi["num"]))
    return lambda a, b: f(("p", a["ref"], a["num"])) == f(("p", b["ref"], b["num"]))


def short_links(board, maxlen=5.0, failed=()):
    """Pre-route straight / L-shaped pad-to-pad links shorter than maxlen where nothing is in the
    way (decoupling cap <-> pin, divider resistor <-> comparator, ...).  Plane nets only
    for the pads listed in `failed` (no fan-out via spot): those join the nearest
    same-net pad or via."""
    g = Geo(board)
    bynet = {}
    for pi in g.pads:
        if pi["net"] and not pi["net"].startswith("unconnected") and pi["smd"]:
            bynet.setdefault(pi["net"], []).append(pi)
    n_added = 0
    skip = ("/USB/PHY_D", "/USB/HID_D", "/USB/DUT_D", "CTL_D")
    for net, plist in bynet.items():
        if net.startswith(skip):
            continue
        if net in PLANE_NETS:
            for pi in [pi for pi in plist if (pi["ref"], pi["num"]) in failed]:
                targets = [q["c"] for q in plist if q is not pi and q["ref"] != pi["ref"]]
                targets += [vq for vq, rr, n2 in g.vias if n2 == net]
                targets = [t for t in targets if math.hypot(t[0] - pi["c"][0], t[1] - pi["c"][1]) < maxlen + 1.5]
                targets.sort(key=lambda t: math.hypot(t[0] - pi["c"][0], t[1] - pi["c"][1]))
                hw = min(0.1, pi["narrow"] / 2)
                for t in targets:
                    if g.link(pi["c"], t, hw, net):
                        n_added += 1
                        break
            continue
        # Prim MST over the pads of this net, add short clear edges
        joined = _joined(g, net, plist)
        done = [plist[0]]
        rest = plist[1:]
        while rest:
            best = None
            for a in done:
                for b in rest:
                    d = math.hypot(a["c"][0] - b["c"][0], a["c"][1] - b["c"][1])
                    if best is None or d < best[0]:
                        best = (d, a, b)
            d, a, b = best
            rest.remove(b)
            done.append(b)
            if d > maxlen or a["ref"] == b["ref"] or joined(a, b):
                continue
            hw = min(g.netclass_w(net), a["narrow"], b["narrow"]) / 2
            if g.link(a["c"], b["c"], hw, net):
                n_added += 1
    return n_added


def freeroute(board, jar, passes, workdir, only=None):
    """Specctra round trip through Freerouting 1.9.0 (needs a display: xvfb-run).
    only: if given, a predicate on net names; the pins of every other net are taken out of
    the DSN network (pads stay as obstacles, existing wires and vias of those nets stay
    fixed), so Freerouting routes just those nets."""
    dsn = os.path.join(workdir, "itlubs-bench.dsn")
    ses = os.path.join(workdir, "itlubs-bench.ses")
    if os.path.exists(ses):
        os.remove(ses)
    assert pcbnew.ExportSpecctraDSN(board, dsn)
    if only is not None:
        txt = open(dsn).read()

        def strip(m):
            return m.group(0) if only(m.group(1).strip('"')) else f"(net {m.group(1)}\n      (pins)"
        txt = re.sub(r'\(net ("[^"]*"|\S+)\s*\n\s*\(pins[^)]*\)', strip, txt)
        open(dsn, "w").write(txt)
    cmd = ["java", "-Xmx3g", "-jar", jar, "-de", dsn, "-do", ses, "-mp", str(passes)]
    if not os.environ.get("DISPLAY"):
        cmd = ["xvfb-run", "-a"] + cmd
    print("+", " ".join(cmd))
    with open(os.path.join(workdir, "freerouting.log"), "w") as log:
        # a hung net normalization (overlapping fixed wires) never returns: give up after an
        # hour and kill the whole group (xvfb-run, Xvfb, java)
        proc = subprocess.Popen(cmd, stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
        try:
            rc = proc.wait(timeout=3600)
        except subprocess.TimeoutExpired:
            os.killpg(proc.pid, signal.SIGKILL)
            raise
        if rc:
            raise subprocess.CalledProcessError(rc, cmd)
    assert pcbnew.ImportSpecctraSES(board, ses)


# stage 1: the ULPI bus (with the PHY clock / bias / CPEN nets) and the DUT VBUS, routed while the
# space between MCU and PHY is still free
STAGE1 = ("ULPI_", "/USB/ULPI_", "/USB/VBUS_DUT")
# PHY crystal / bias nets are already complete from phy_left(); routing them again in stage 1
# lays a second, crossing copy over the fixed wires
STAGE1_SKIP = ("/USB/ULPI_XI", "/USB/ULPI_XO", "/USB/ULPI_RBIAS")


def freeroute_stage1(board, jar, passes, workdir, prefixes=STAGE1):
    """Route only the STAGE1 nets first, so Freerouting spends the free space between MCU and
    PHY on them; then lock what it routed."""
    # stripped pads become default-class (0.15 mm) obstacles, so nets with wider clearances
    # (Closer, HighCurrent) keep their pins in this pass; their routes stay unlocked and are
    # redone in stage 2
    wide = set()
    for name, ni in board.GetNetsByName().items():
        if ni.GetNetClassName().split(",")[0] in ("Closer", "HighCurrent"):
            wide.add(str(name))
    freeroute(board, jar, passes, workdir, only=lambda n: (n.startswith(prefixes) and n not in STAGE1_SKIP) or n in wide)
    n = 0
    for t in board.GetTracks():
        if t.GetNetname().startswith(prefixes) and not t.IsLocked():
            t.SetLocked(True)
            n += 1
    return n


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--prerouted-only", action="store_true")
    ap.add_argument("--freerouting", default=os.path.expanduser("~/tools/freerouting-1.9.0.jar"))
    ap.add_argument("--passes", type=int, default=40)
    ap.add_argument("--workdir", default=os.environ.get("TMPDIR", "/tmp"))
    args = ap.parse_args()
    board = pcbnew.LoadBoard(PCB)
    n = preroute(board)
    print(f"pre-routed {n} segments")
    print(f"escape vias: {escape_vias(board)}")
    na, joined = anchor_links(board)
    print(f"anchored pin links: {na}")
    nv, failed = fanout(board, skip=joined)
    print(f"fan-out vias: {nv}, pads without a via spot: {len(failed)}")
    print(f"short links: {short_links(board, failed=set(failed))}")
    save_board(board, PCB)
    print(f"duplicate segments removed: {dedupe_segments(PCB)}")
    if args.prerouted_only:
        return
    board = pcbnew.LoadBoard(PCB)
    print(f"stage 1 (ULPI / PHY) items: {freeroute_stage1(board, args.freerouting, args.passes, args.workdir)}")
    save_board(board, PCB)
    print(f"duplicate / crossing segments removed: {dedupe_segments(PCB)}")
    board = pcbnew.LoadBoard(PCB)
    freeroute(board, args.freerouting, args.passes, args.workdir)
    pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    save_board(board, PCB)


if __name__ == "__main__":
    main()
