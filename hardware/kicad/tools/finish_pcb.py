#!/usr/bin/env python3
"""Finish itlubs-bench.kicad_pcb after routing: GND pours on F.Cu / B.Cu, GND stitching
vias, connector function labels and reference designators on silk, zone fill.

usage: python3 tools/finish_pcb.py      (from hardware/kicad)
"""
import math
import os
import sys

import pcbnew

HERE = os.path.dirname(os.path.abspath(__file__))
KDIR = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from kicad_io import save_board  # noqa: E402

PCB = os.path.join(KDIR, "itlubs-bench.kicad_pcb")
OX, OY, W, H = 100.0, 70.0, 100.0, 100.0
mm = pcbnew.FromMM
tomm = pcbnew.ToMM

# Silk labels for connectors and jumpers: ref -> (text, dx, dy, rot) relative to footprint origin.
LABELS = {
    "J1": ("12V (EM)", 6.0, 8.5, 0), "J15": ("SOL12V + GND", 12.5, -2.5, 90),
    "J16": ("SOL OUT +12V SW", 12.5, -2.5, 90), "J14": ("EM OUT  NO GND CLIP", 12.5, -2.5, 90),
    "J7": ("CLICK  A B G", -5.1, -6.6, 0), "J8": ("SENS  A B G", -5.1, -6.6, 0),
    "J9": ("KEY1  A B G", -5.1, -6.6, 0), "J10": ("KEY2  A B G", -5.1, -6.6, 0),
    "J11": ("CONTACT SIG GND", 2.5, 6.6, 0), "J12": ("PC IN SIG GND", 2.5, 6.6, 0),
    "J13": ("MOTION", 0.0, 3.2, 0), "J4": ("CONTROL", -9.0, -6.2, 0), "J5": ("HS HID", -9.0, 6.3, 0),
    "J6": ("DUT", -3.0, -6.5, 0), "J2": ("SWD", 0.0, -3.8, 0), "J3": ("MARKER", 1.3, -2.2, 0),
    "JP1": ("3V3 VSW 5V", 2.5, 2.4, 0), "JP2": ("PU", 0.0, 3.5, 0), "JP3": ("PU", 0.0, 3.5, 0),
    "JP4": ("SOL<-12V", 1.3, -2.2, 0), "JP5": ("SLOW DECAY", 1.3, 2.4, 0),
}
TITLE = ("itlubs-bench v0.8", 50.0, 97.2)


def board_rect(bb):
    return (tomm(bb.GetX()) - OX, tomm(bb.GetY()) - OY, tomm(bb.GetRight()) - OX, tomm(bb.GetBottom()) - OY)


def overlap(a, b, m=0.0):
    return a[0] < b[2] + m and a[2] > b[0] - m and a[1] < b[3] + m and a[3] > b[1] - m


def add_pours(board):
    gnd = board.FindNet("GND")
    for z in list(board.Zones()):
        if z.GetLayer() in (pcbnew.F_Cu, pcbnew.B_Cu):
            board.Remove(z)
    for layer in (pcbnew.F_Cu, pcbnew.B_Cu):
        z = pcbnew.ZONE(board)
        z.SetLayer(layer)
        z.SetNet(gnd)
        z.SetAssignedPriority(0)
        z.SetLocalClearance(mm(0.3))
        z.SetMinThickness(mm(0.25))
        z.SetThermalReliefGap(mm(0.3))
        z.SetThermalReliefSpokeWidth(mm(0.4))
        z.SetPadConnection(pcbnew.ZONE_CONNECTION_THT_THERMAL)   # SMD pads solid, through-hole thermal
        z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
        ol = z.Outline()
        ol.NewOutline()
        for (x, y) in [(0, 0), (W, 0), (W, H), (0, H)]:
            ol.Append(mm(OX + x), mm(OY + y))
        board.Add(z)


def obstacles(board):
    """Copper obstacles on F.Cu, B.Cu as (x0, y0, x1, y1, net, layerset) board-local."""
    obs = []
    for fp in board.GetFootprints():
        for p in fp.Pads():
            obs.append((board_rect(p.GetBoundingBox()), p.GetNetname(), "FB" if p.GetAttribute() in (
                pcbnew.PAD_ATTRIB_PTH, pcbnew.PAD_ATTRIB_NPTH) else ("F" if p.IsOnLayer(pcbnew.F_Cu) else "B")))
    for t in board.GetTracks():
        if t.GetClass() == "PCB_VIA":
            v = t.GetPosition()
            r = tomm(t.GetWidth(pcbnew.F_Cu)) / 2
            x, y = tomm(v.x) - OX, tomm(v.y) - OY
            obs.append(((x - r, y - r, x + r, y + r), t.GetNetname(), "FB"))
        else:
            a, b = t.GetStart(), t.GetEnd()
            hw = tomm(t.GetWidth()) / 2
            ax, ay, bx, by = tomm(a.x) - OX, tomm(a.y) - OY, tomm(b.x) - OX, tomm(b.y) - OY
            L = math.hypot(bx - ax, by - ay)
            n = max(1, int(L / 0.4))
            lay = "F" if t.GetLayer() == pcbnew.F_Cu else "B"
            for k in range(n + 1):
                x, y = ax + (bx - ax) * k / n, ay + (by - ay) * k / n
                obs.append(((x - hw, y - hw, x + hw, y + hw), t.GetNetname(), lay))
    return obs


def stitch(board, pitch=4.0):
    """GND vias on a grid wherever both outer layers are free of other copper (ties the
    F.Cu / B.Cu pours to the In1 GND plane, and fences the solenoid / EM power area)."""
    gnd = board.FindNet("GND")
    obs = obstacles(board)
    court = [board_rect(fp.GetCourtyard(pcbnew.F_CrtYd).BBox()) for fp in board.GetFootprints()
             if fp.GetCourtyard(pcbnew.F_CrtYd).OutlineCount()]
    # spatial hash
    cell = 2.0
    grid = {}
    for o in obs:
        r = o[0]
        for i in range(int(r[0] // cell) - 1, int(r[2] // cell) + 2):
            for j in range(int(r[1] // cell) - 1, int(r[3] // cell) + 2):
                grid.setdefault((i, j), []).append(o)
    n = 0
    vr = 0.3
    y = 2.5
    while y < H - 2.0:
        x = 2.5
        while x < W - 2.0:
            q = (x - vr - 0.35, y - vr - 0.35, x + vr + 0.35, y + vr + 0.35)
            ok = all(not overlap(q, c, 0.0) for c in court)
            if ok:
                for o in grid.get((int(x // cell), int(y // cell)), []):
                    if overlap(q, o[0]) and o[1] != "GND":
                        ok = False
                        break
                    if overlap((x - vr - 0.15, y - vr - 0.15, x + vr + 0.15, y + vr + 0.15), o[0]) and o[1] == "GND":
                        ok = False
                        break
            if ok:
                v = pcbnew.PCB_VIA(board)
                v.SetPosition(pcbnew.VECTOR2I(mm(OX + x), mm(OY + y)))
                v.SetWidth(mm(0.6))
                v.SetDrill(mm(0.3))
                v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu)
                v.SetNet(gnd)
                board.Add(v)
                n += 1
            x += pitch
        y += pitch
    return n


def silk(board):
    """Connector labels, then reference designators placed where they do not overlap
    pads, other parts' courtyards or other text; refs that do not fit stay on F.Fab only."""
    for d in list(board.GetDrawings()):
        if d.GetClass() == "PCB_TEXT" and d.GetLayer() == pcbnew.F_SilkS:
            board.Remove(d)
    taken = []
    pads = [board_rect(p.GetBoundingBox()) for fp in board.GetFootprints() for p in fp.Pads()]
    courts = {fp.GetReference(): board_rect(fp.GetCourtyard(pcbnew.F_CrtYd).BBox())
              for fp in board.GetFootprints() if fp.GetCourtyard(pcbnew.F_CrtYd).OutlineCount()}

    def text(s, x, y, rot, size=1.0):
        t = pcbnew.PCB_TEXT(board)
        t.SetText(s)
        t.SetLayer(pcbnew.F_SilkS)
        t.SetTextSize(pcbnew.VECTOR2I(mm(size), mm(size)))
        t.SetTextThickness(mm(0.15))
        t.SetPosition(pcbnew.VECTOR2I(mm(OX + x), mm(OY + y)))
        t.SetTextAngleDegrees(rot)
        board.Add(t)
        taken.append(board_rect(t.GetBoundingBox()))

    for ref, (s, dx, dy, rot) in LABELS.items():
        fp = board.FindFootprintByReference(ref)
        p = fp.GetPosition()
        text(s, tomm(p.x) - OX + dx, tomm(p.y) - OY + dy, rot)
    text(TITLE[0], TITLE[1], TITLE[2], 0, 1.2)

    placed = hidden = 0
    for fp in sorted(board.GetFootprints(), key=lambda f: f.GetReference()):
        ref = fp.Reference()
        ref.SetLayer(pcbnew.F_SilkS)
        ref.SetTextSize(pcbnew.VECTOR2I(mm(0.8), mm(0.8)))
        ref.SetTextThickness(mm(0.13))
        ref.SetKeepUpright(True)
        c = courts.get(fp.GetReference())
        if c is None or fp.GetReference().startswith("H"):
            ref.SetVisible(False)
            continue
        cx, cy = (c[0] + c[2]) / 2, (c[1] + c[3]) / 2
        cands = []
        for rot in (0, 90):
            ref.SetTextAngleDegrees(rot + fp.GetOrientationDegrees() * 0)
            # candidates: just outside each courtyard side, centred and shifted
            for (x, y) in [(cx, c[1] - 0.55), (cx, c[3] + 0.55), (c[0] - 0.55, cy), (c[2] + 0.55, cy),
                           (c[0] - 0.55, c[1] - 0.45), (c[2] + 0.55, c[1] - 0.45),
                           (c[0] - 0.55, c[3] + 0.45), (c[2] + 0.55, c[3] + 0.45),
                           (cx - 1.5, c[1] - 0.55), (cx + 1.5, c[1] - 0.55),
                           (cx - 1.5, c[3] + 0.55), (cx + 1.5, c[3] + 0.55),
                           (cx, c[1] - 1.4), (cx, c[3] + 1.4), (c[0] - 1.6, cy), (c[2] + 1.6, cy)]:
                cands.append((rot, x, y))
        ok = False
        for rot, x, y in cands:
            ref.SetTextAngle(pcbnew.EDA_ANGLE(rot, pcbnew.DEGREES_T))
            ref.SetPosition(pcbnew.VECTOR2I(mm(OX + x), mm(OY + y)))
            r = board_rect(ref.GetBoundingBox())
            if r[0] < 0.4 or r[1] < 0.4 or r[2] > W - 0.4 or r[3] > H - 0.4:
                continue
            if any(overlap(r, p, 0.15) for p in pads):
                continue
            if any(overlap(r, t, 0.1) for t in taken):
                continue
            if any(overlap(r, cc, -0.05) for k, cc in courts.items() if k != fp.GetReference()):
                continue
            ok = True
            break
        if ok:
            ref.SetVisible(True)
            taken.append(board_rect(ref.GetBoundingBox()))
            placed += 1
        else:
            ref.SetVisible(False)
            hidden += 1
    return placed, hidden


def main(path=PCB):
    board = pcbnew.LoadBoard(path)
    # exposed pads and their thermal vias: solid to the GND pours (heat, and no starved spokes)
    for ref in ("U24", "U8"):
        fp = board.FindFootprintByReference(ref)
        for p in fp.Pads():
            if p.GetNetname() == "GND" and p.GetNumber() in ("9", "33"):
                p.SetLocalZoneConnection(pcbnew.ZONE_CONNECTION_FULL)
    # solenoid bulk capacitor: the 12 V return, no thermal spokes
    for p in board.FindFootprintByReference("C52").Pads():
        if p.GetNetname() == "GND":
            p.SetLocalZoneConnection(pcbnew.ZONE_CONNECTION_FULL)
    # debug header GND pin 9: a track next to it leaves room for only one thermal spoke
    # (starved_thermal); connect it solid
    for p in board.FindFootprintByReference("J2").Pads():
        if p.GetNetname() == "GND" and p.GetNumber() == "9":
            p.SetLocalZoneConnection(pcbnew.ZONE_CONNECTION_FULL)
    add_pours(board)
    n = stitch(board)
    print(f"stitching vias: {n}")
    placed, hidden = silk(board)
    print(f"silk refs placed {placed}, fab-only {hidden}")
    pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    save_board(board, path)


if __name__ == "__main__":
    main(*sys.argv[1:2])
