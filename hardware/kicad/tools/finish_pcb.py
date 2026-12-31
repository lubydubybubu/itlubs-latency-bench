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
from kicad_io import H, OX, OY, W, Y0, save_board  # noqa: E402

PCB = os.path.join(KDIR, "itlubs-bench.kicad_pcb")
mm = pcbnew.FromMM
tomm = pcbnew.ToMM
T = pcbnew.ToMM

# Silk labels for connectors and jumpers: ref -> (text, dx, dy, rot) relative to the footprint
# origin; "ref/n" -> relative to pad n of that part (pin-by-pin labels).
LABELS = {
    # pin labels (ref/pad): next to the pin, within 1.2 mm of the spot given; optional 5th = size
    "J7/1": ("A", 0.0, -5.9, 0, 0.9), "J7/2": ("B", 0.0, -5.9, 0, 0.9),
    "J8/2": ("SIG", 0.0, -5.9, 0, 0.9), "J8/1": ("GND", 0.0, -5.9, 0, 0.9),
    "J17/1": ("A", 0.0, 2.5, 0, 0.8), "J17/3": ("MOT", 0.0, 2.5, 0, 0.8), "J17/5": ("SOL", 0.2, 2.5, 0, 0.8),
    "J17/7": ("MRK", 0.6, 2.5, 0, 0.8),   # spread right: R4 / R58 sit at x 61.8
    # J13: sensor pin numbers in the labels; 0.85 mm bold is the smallest TrueType size whose "9"
    # passes the 0.1 mm stroke check; GND(3번) sits left of its pin so the two clear each other
    "J13/1": ("MOTION(9번)", 0.0, -5.9, 0, 0.85), "J13/2": ("GND(3번)", -1.5, -5.9, 0, 0.85),
    # v1.1 slide-start input: U24 / R60 fill the row above J21, so its pin labels sit at its sides
    "J21/1": ("SIG", 4.4, 3.4, 0, 0.9), "J21/2": ("GND", -7.0, 3.4, 0, 0.9),
    "J3/1": ("OUT", 0.0, -2.0, 0, 0.8), "J3/2": ("GND", 0.0, 2.0, 0, 0.8),
    # names and jumper legends: near the spot given (searched within 4 mm). Connectors with a
    # Korean label (KLABELS) carry only the English short name where it adds something.
    "J16": ("SOL OUT", 8.0, -2.54, 90), "J14": ("EM OUT", 8.0, -2.54, 90),
    "JP6": ("B=GND", 0.0, -2.6, 0), "TP3": ("GND", 0.0, -2.4, 0),
    "J2": ("SWD", -2.6, 1.3, 90),
    "JP1": ("3V3 VSW 5V", 2.54, 2.6, 0), "JP5": ("SLOW", 1.27, 2.6, 0, 0.8),
    # v1.0 reference device: J18 input select (pairs 1-2 closer A, 3-4 closer B -> GND, 5-6 H743
    # trigger; the even pins are the reference input and GND), J20 debug pins, JP7 BOOT0
    "J18/1": ("A", 0.0, 2.1, 0, 0.8), "J18/3": ("B", 0.0, 2.1, 0, 0.8), "J18/5": ("TRG", 0.0, 2.1, 0, 0.8),
    "J18/2": ("IN", 0.0, -2.1, 0, 0.8), "J18/4": ("GND", 0.0, -2.1, 0, 0.8), "J18/6": ("IN", 1.9, 0.0, 90, 0.8),
    "J20/1": ("3V3", 0.0, 2.1, 0, 0.8), "J20/2": ("GND", 0.0, 2.1, 0, 0.8), "J20/3": ("DIO", 0.0, 2.1, 0, 0.8),
    "J20/4": ("CLK", 0.0, 2.1, 0, 0.8), "J20/5": ("TX", 0.0, 2.1, 0, 0.8), "J20/6": ("RX", 0.0, 2.1, 0, 0.8),
    "JP7/1": ("B0", 0.0, 2.1, 0, 0.8), "JP7/2": ("3V3", 0.0, 2.1, 0, 0.8),
}
TITLE = ("itlubs-bench v1.1", W / 2, H - 2.0)

# What each user-wired connector is for, in Korean (owner request), next to the English name /
# pin-polarity label above.  TrueType face (KiCad 9 renders it to outlines in the Gerbers, so the
# fab needs no font); placed by kor_labels() on F.SilkS next to the part where it fits, otherwise
# on B.SilkS under the connector.
KFONT = "Noto Sans CJK KR"
KSIZE = 1.2          # mm em size: Hangul glyphs about 1.05 mm tall
KLABELS = {
    "J1": "12V 전원 (솔레노이드·EM, 3A↑, 꽂고 켜기)", "J16": "솔레노이드 출력", "J14": "전자석(EM) 출력",
    "J7": "클릭·키 직결", "J8": ("스코프", 0.95), "J17": "스코프 선택 (점퍼 1개)",
    "J13": ("센서 MOTION 직결", 0.95), "J3": ("마커", 1.0), "J4": "PC 연결 (웹, 전원)", "J6": "측정 장비(DUT)",
    "TP3": ("프로브 GND", 0.9), "J21": ("슬라이드 시작", 0.85),
    # v1.0 reference device
    "J19": ("기준 기기 USB (DUT 포트로 루프)", 1.0), "J18": ("기준 기기 입력 선택", 1.0),
    "J20": ("기준 기기 디버그 (SWD·UART)", 1.0), "JP7": ("기준 기기 BOOT0", 1.0), "TP4": ("기준 기기 마커", 0.9),
}
# fixed spots tried first (dx, dy from the footprint origin, F.SilkS, optional rot, default 0)
KPOS = {"J3": (0.0, 6.3), "TP3": (-0.75, 3.6),     # under the header / hook, below its GND pin label
        "J13": (4.55, -7.5, 90),                   # up the gap between the J13 terminal and J3
        "J8": (-6.1, -7.4),                        # v1.1 r1: over J8's own SIG pin label (was above J7)
        "J21": (-9.0, -0.5, 90)}                   # v1.1: up J21's left courtyard edge, under the EM OUT label

# labels that go on the back, under their own connector
KBACK = set()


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
        for (x, y) in [(0, Y0), (W, Y0), (W, H), (0, H)]:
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
    y = 2.5 - pitch * int((2.5 - (Y0 + 2.0)) // pitch)    # the v0.9 grid (y 2.5 + 4k), extended up into the v1.0 strip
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


_KEEP = []


def cjk_font():
    """KIFONT handle for KFONT: the Python API cannot name a TrueType face directly, so load it
    from a one-text board file that sets (face ...)"""
    import tempfile
    src = ('(kicad_pcb (version 20241229) (generator "pcbnew") (generator_version "9.0") (general (thickness 1.6))'
           ' (paper "A4") (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (5 "F.SilkS" user "F.Silkscreen"))'
           ' (gr_text "가" (at 0 0 0) (layer "F.SilkS") (effects (font (face "%s") (size 1 1)))))' % KFONT)
    with tempfile.NamedTemporaryFile("w", suffix=".kicad_pcb", delete=False) as f:
        f.write(src)
    try:
        b = pcbnew.LoadBoard(f.name)
        _KEEP.append(b)          # the font handle belongs to this board's text: keep it alive
        d = [d for d in b.GetDrawings() if d.GetClass() == "PCB_TEXT"][0]
        font, name = d.GetFont(), d.GetFontName()
    finally:
        os.remove(f.name)
    if font is None or name != KFONT:
        raise SystemExit(f"font '{KFONT}' not installed (e.g. apt install fonts-noto-cjk)")
    return font


def kor_labels(board, taken, pads, courts):
    """KLABELS: first clear spot on F.SilkS around the connector's courtyard (no pad, no courtyard,
    no other silk text, inside the board), else B.SilkS (mirrored) under the connector, clear of
    the through-hole pads and other back text.  Returns {ref: (side, x, y, rot)}."""
    font = cjk_font()
    # existing back text (the board title) is an obstacle like the through-hole pads
    back = [board_rect(d.GetBoundingBox()) for d in board.GetDrawings()
            if d.GetClass() == "PCB_TEXT" and d.GetLayer() == pcbnew.B_SilkS]
    thpads = [board_rect(p.GetBoundingBox()) for fp in board.GetFootprints() for p in fp.Pads()
              if p.GetAttribute() in (pcbnew.PAD_ATTRIB_PTH, pcbnew.PAD_ATTRIB_NPTH)]
    out = {}
    for ref, s in KLABELS.items():
        s, ks = (s, KSIZE) if isinstance(s, str) else s
        fp = board.FindFootprintByReference(ref)
        c = courts[ref]
        cx, cy = (c[0] + c[2]) / 2, (c[1] + c[3]) / 2
        t = pcbnew.PCB_TEXT(board)
        t.SetText(s)
        t.SetFont(font)
        t.SetTextSize(pcbnew.VECTOR2I(mm(ks), mm(ks)))
        t.SetTextThickness(mm(0.15))
        t.SetBold(ks < 0.9)     # as text(): small TrueType text needs the bold strokes (>= 0.1 mm)
        board.Add(t)

        def at(layer, x, y, rot):
            t.SetLayer(layer)
            t.SetMirrored(layer == pcbnew.B_SilkS)
            t.SetTextAngleDegrees(rot)
            t.SetPosition(pcbnew.VECTOR2I(mm(OX + x), mm(OY + y)))
            # KiCad's box for a TrueType text adds the font's full line gap (about 2 em tall);
            # the Hangul glyphs themselves stay within one em around the anchor
            r = board_rect(t.GetBoundingBox())
            if rot == 0:
                return (r[0], y - 0.55 * ks, r[2], y + 0.55 * ks)
            return (x - 0.55 * ks, r[1], x + 0.55 * ks, r[3])

        def inside(r):
            return r[0] >= 0.5 and r[1] >= Y0 + 0.5 and r[2] <= W - 0.5 and r[3] <= H - 0.5

        done = None
        if ref in KPOS:
            p0 = fp.GetPosition()
            x, y = T(p0.x) - OX + KPOS[ref][0], T(p0.y) - OY + KPOS[ref][1]
            krot = KPOS[ref][2] if len(KPOS[ref]) > 2 else 0
            r = at(pcbnew.F_SilkS, x, y, krot)
            if inside(r) and not any(overlap(r, q, 0.2) for q in pads) and not any(overlap(r, q, 0.15) for q in taken) \
                    and not any(overlap(r, cc, 0.1) for cc in courts.values()):
                done = ("F", x, y, krot)
                taken.append(r)
            else:
                why = [q for q in pads if overlap(r, q, 0.2)] + [q for q in taken if overlap(r, q, 0.15)] \
                    + [k for k, cc in courts.items() if overlap(r, cc, 0.1)]
                print(f"  NOTE: KPOS spot for {ref} not clear ({r}, {why[:3]}), searching")
        # front: the clear spot nearest to the connector's courtyard (gap between the boxes),
        # horizontal text preferred, within 10 mm
        best = None
        for rot in (0, 90):
            if done:
                break
            r0 = at(pcbnew.F_SilkS, 0, 0, rot)
            reach = (c[0] - 10, c[1] - 10, c[2] + 10, c[3] + 10)
            # obstacles anywhere the text can reach from a spot in `reach`
            ext = (reach[0] + r0[0] - 0.5, reach[1] + r0[1] - 0.5, reach[2] + r0[2] + 0.5, reach[3] + r0[3] + 0.5)
            obst = [q for q in pads if overlap(q, ext)] + [q for q in taken if overlap(q, ext)]
            obst_c = [cc for cc in courts.values() if overlap(cc, ext)]
            for i in range(int((reach[2] - reach[0]) / 0.25) + 1):
                x = reach[0] + 0.25 * i
                for j in range(int((reach[3] - reach[1]) / 0.25) + 1):
                    y = reach[1] + 0.25 * j
                    r = (r0[0] + x, r0[1] + y, r0[2] + x, r0[3] + y)
                    gap = max(c[0] - r[2], r[0] - c[2], 0) + max(c[1] - r[3], r[1] - c[3], 0) + (0.6 if rot else 0)
                    if best and gap >= best[0]:
                        continue
                    if not inside(r) or any(overlap(r, q, 0.2) for q in obst) or any(overlap(r, cc, 0.1) for cc in obst_c):
                        continue
                    best = (gap, x, y, rot, r)
        if not done and best and best[0] <= 10:
            done = ("F", best[1], best[2], best[3])
            taken.append(best[4])
        if done is None:
            rot0 = 90 if (c[3] - c[1]) > (c[2] - c[0]) else 0
            # the connector's long direction first, at any distance, before turning the text
            for rot in (rot0, 90 - rot0):
                for k in range(0, 48):
                    rad = k * 0.25
                    n = 1 if k == 0 else 24
                    for i in range(n):
                        x = cx + rad * math.cos(2 * math.pi * i / n)
                        y = cy + rad * math.sin(2 * math.pi * i / n)
                        r = at(pcbnew.B_SilkS, x, y, rot)
                        if inside(r) and not any(overlap(r, p, 0.25) for p in thpads) \
                                and not any(overlap(r, q, 0.2) for q in back):
                            done = ("B", x, y, rot)
                            back.append(r)
                            break
                    if done:
                        break
                if done:
                    break
        if done is None:
            raise SystemExit(f"no room for the {ref} label")
        at({"F": pcbnew.F_SilkS, "B": pcbnew.B_SilkS}[done[0]], *done[1:])
        out[ref] = done
    return out


SILK_EDGE = 0.35     # mm, footprint silk kept this far inside the board edge (line centre + half width)


def clip_silk(board):
    """v1.1: footprint silk lines of the edge-mounted connectors (USB-C, USB-A, barrel jack, terminal
    blocks) run along or past the board edge; JLC would cut them off anyway.  Clip every footprint
    silk line to the board outline inset by SILK_EDGE, drop what is left outside.  Clears the
    silk_edge_clearance warnings without touching the parts."""
    x0, y0, x1, y1 = 0.0, Y0, W, H
    n_clip = n_drop = 0
    for fp in board.GetFootprints():
        for g in list(fp.GraphicalItems()):
            if g.GetClass() != "PCB_SHAPE" or g.GetLayer() not in (pcbnew.F_SilkS, pcbnew.B_SilkS):
                continue
            m = SILK_EDGE + tomm(g.GetWidth()) / 2
            r = (x0 + m, y0 + m, x1 - m, y1 - m)
            if g.GetShape() != pcbnew.SHAPE_T_SEGMENT:
                b = board_rect(g.GetBoundingBox())
                if b[0] < r[0] - m or b[1] < r[1] - m or b[2] > r[2] + m or b[3] > r[3] + m:
                    print(f"  NOTE: {fp.GetReference()} silk {g.GetShapeStr()} crosses the edge (not a line)")
                continue
            a = (tomm(g.GetStart().x) - OX, tomm(g.GetStart().y) - OY)
            e = (tomm(g.GetEnd().x) - OX, tomm(g.GetEnd().y) - OY)
            c = _clip(a, e, r)
            if c is None:
                fp.Remove(g)
                _KEEP.append(g)
                n_drop += 1
            elif c != (a, e):
                g.SetStart(pcbnew.VECTOR2I(mm(OX + c[0][0]), mm(OY + c[0][1])))
                g.SetEnd(pcbnew.VECTOR2I(mm(OX + c[1][0]), mm(OY + c[1][1])))
                n_clip += 1
    print(f"silk at the board edge: {n_clip} line(s) clipped, {n_drop} removed")


def _clip(a, e, r):
    """Liang-Barsky: segment a-e clipped to rect r; None if outside, or if clipping leaves < 0.05 mm"""
    dx, dy = e[0] - a[0], e[1] - a[1]
    t0, t1 = 0.0, 1.0
    for p, q in ((-dx, a[0] - r[0]), (dx, r[2] - a[0]), (-dy, a[1] - r[1]), (dy, r[3] - a[1])):
        if abs(p) < 1e-12:
            if q < 0:
                return None
            continue
        t = q / p
        if p < 0:
            t0 = max(t0, t)
        else:
            t1 = min(t1, t)
        if t0 > t1:
            return None
    if t0 == 0.0 and t1 == 1.0:
        return (a, e)
    if (t1 - t0) * math.hypot(dx, dy) < 0.05:
        return None
    return ((a[0] + t0 * dx, a[1] + t0 * dy), (a[0] + t1 * dx, a[1] + t1 * dy))


def silk(board):
    """Connector labels, then reference designators placed where they do not overlap
    pads, other parts' courtyards or other text; refs that do not fit stay on F.Fab only."""
    for d in list(board.GetDrawings()):
        if d.GetClass() == "PCB_TEXT" and d.GetLayer() in (pcbnew.F_SilkS, pcbnew.B_SilkS):
            board.Remove(d)
            _KEEP.append(d)      # pcbnew frees a removed item twice if its wrapper dies: keep it
    clip_silk(board)
    # footprint outlines on silk count as taken: no label or reference on a part's own outline
    taken = [board_rect(g.GetBoundingBox()) for fp in board.GetFootprints() for g in fp.GraphicalItems()
             if g.GetClass() == "PCB_SHAPE" and g.GetLayer() == pcbnew.F_SilkS]
    pads = [board_rect(p.GetBoundingBox()) for fp in board.GetFootprints() for p in fp.Pads()]
    courts = {fp.GetReference(): board_rect(fp.GetCourtyard(pcbnew.F_CrtYd).BBox())
              for fp in board.GetFootprints() if fp.GetCourtyard(pcbnew.F_CrtYd).OutlineCount()}

    def text(s, x, y, rot, size=1.0, search=0.0):
        """F.SilkS text at (x, y), or (search > 0) the nearest spot within `search` mm that is
        clear of pads, courtyards (no label under a part) and other text; None if there is none"""
        t = pcbnew.PCB_TEXT(board)
        t.SetText(s)
        t.SetLayer(pcbnew.F_SilkS)
        if any("\uac00" <= ch <= "\ud7a3" for ch in s):     # Hangul: the same TrueType face
            t.SetFont(cjk_font())
            t.SetBold(size < 0.9)       # small TrueType text: regular strokes are under the 0.1 mm minimum
        t.SetTextSize(pcbnew.VECTOR2I(mm(size), mm(size)))
        t.SetTextThickness(mm(0.15))
        t.SetTextAngleDegrees(rot)
        board.Add(t)
        spots = [(x, y)]
        k, step = 1, (0.1 if search <= 1.5 else 0.25)
        while search and k * step <= search:
            spots += [(x + k * step * math.cos(math.pi * i / 8), y + k * step * math.sin(math.pi * i / 8)) for i in range(16)]
            k += 1
        for (qx, qy) in spots:
            t.SetPosition(pcbnew.VECTOR2I(mm(OX + qx), mm(OY + qy)))
            # the glyphs: KiCad's box adds the line spacing across the text (0.8 mm text -> 1.46 mm)
            r = board_rect(t.GetBoundingBox())
            g = 0.5 * size + 0.15
            r = (r[0], qy - g, r[2], qy + g) if rot % 180 == 0 else (qx - g, r[1], qx + g, r[3])
            if not search or (r[0] >= 0.5 and r[1] >= Y0 + 0.5 and r[2] <= W - 0.5 and r[3] <= H - 0.5
                              and not any(overlap(r, q, 0.2) for q in pads)
                              and not any(overlap(r, q, 0.15) for q in taken)
                              and not any(overlap(r, q, 0.1) for q in courts.values())):
                taken.append(r)
                return (qx, qy)
        board.Remove(t)
        _KEEP.append(t)
        return None

    def label_at(ref, dx, dy):
        fp = board.FindFootprintByReference(ref.split("/")[0])
        p = fp.GetPosition()
        if "/" in ref:
            p = [q for q in fp.Pads() if q.GetNumber() == ref.split("/")[1]][0].GetPosition()
        return tomm(p.x) - OX + dx, tomm(p.y) - OY + dy

    # pin labels first (next to their pins), then the Korean connector labels, then the English
    # connector names near their preferred spots; nothing goes on a pad, under a part or on text
    for ref, (s, dx, dy, rot, *size) in LABELS.items():
        if "/" in ref and text(s, *label_at(ref, dx, dy), rot, *size, search=1.2) is None:
            raise SystemExit(f"no room for the {ref} pin label {s!r}")
    for ref, (side, x, y, rot) in sorted(kor_labels(board, taken, pads, courts).items()):
        print(f"  label {ref}: {side}.SilkS ({x:.1f}, {y:.1f}) rot {rot}")
    for ref, (s, dx, dy, rot, *size) in LABELS.items():
        if "/" not in ref and text(s, *label_at(ref, dx, dy), rot, *size, search=4.0) is None:
            print(f"  NOTE: no clear spot for the {ref} name {s!r} (the Korean label names it)")
    # board name and revision on the back
    text(TITLE[0], TITLE[1], TITLE[2], 0, 1.2)
    title = [d for d in board.GetDrawings() if d.GetClass() == "PCB_TEXT" and d.GetText() == TITLE[0]][0]
    title.SetLayer(pcbnew.B_SilkS)
    title.SetMirrored(True)
    taken.pop()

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
            if r[0] < 0.4 or r[1] < Y0 + 0.4 or r[2] > W - 0.4 or r[3] > H - 0.4:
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


def silk_only(path=PCB):
    """labels and reference designators only (pours, stitching and routing untouched): for a
    board that was edited after the full finish pass"""
    board = pcbnew.LoadBoard(path)
    placed, hidden = silk(board)
    print(f"silk refs placed {placed}, fab-only {hidden}")
    pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    save_board(board, path)


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if a != "--silk-only"]
    (silk_only if "--silk-only" in sys.argv[1:] else main)(*args[:1])
