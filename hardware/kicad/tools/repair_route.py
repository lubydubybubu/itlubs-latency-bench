#!/usr/bin/env python3
"""Close the connections Freerouting left open (route_pcb.py stage 2).

For every "unconnected items" pair that `kicad-cli pcb drc` reports, run a small A* maze
router on a 0.05 mm grid over F.Cu and B.Cu (with via hops) in a window around the pair,
keeping net-class clearances (plus the Closer <-> HighCurrent 1.0 mm rule) to all copper of
other nets.  New tracks and vias are locked.  Repeats until DRC reports no unconnected items
or a pass makes no progress.

usage: python3 tools/repair_route.py      (from hardware/kicad; edits itlubs-bench.kicad_pcb)
"""
import heapq
import json
import math
import os
import subprocess
import sys
import tempfile
from array import array

import pcbnew

HERE = os.path.dirname(os.path.abspath(__file__))
KDIR = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from kicad_io import H, OX, OY, W, Y0, remove_uuids, save_board  # noqa: E402

PCB = os.path.join(KDIR, "itlubs-bench.kicad_pcb")
G = 0.05                     # grid (mm)
MARGIN = 6.0                 # window around the pair (mm)
VIA = (0.45, 0.3)            # JLC standard via class (0.3 mm drill / 0.45 mm pad), as the USB pair vias
PLANE = ("GND", "+3V3")      # In1 / In2 planes: a via anywhere reaches the rest of the net
VIA_COST = 40                # cells
EDGE = 0.3
RIP_COST = 25                # per cell through copper that would have to be ripped up
BOARD = (OX, OY + Y0, OX + W, OY + H)
NC_CLR = {"Closer": 0.3, "HighCurrent": 0.25}
HOLE_CLR = 0.25              # JLC hole-to-hole (also same net: two drills must not overlap)
SLACK = 0.02 + G * 0.75     # on top of every clearance (covers the grid between checked cell centres)
tomm = pcbnew.ToMM
FC, BC = pcbnew.F_Cu, pcbnew.B_Cu


def ncname(item):
    try:
        return item.GetNetClassName().split(",")[0]
    except Exception:
        n = item.GetNet()
        return n.GetNetClassName().split(",")[0] if n else ""


def pair_clr(c1, c2):
    if {c1, c2} == {"Closer", "HighCurrent"}:
        return 1.0
    return max(NC_CLR.get(c1, 0.15), NC_CLR.get(c2, 0.15))


def seg_dist(px, py, ax, ay, bx, by):
    dx, dy = bx - ax, by - ay
    L2 = dx * dx + dy * dy
    t = 0.0 if L2 == 0 else max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / L2))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def copper(board):
    """[(shape, layers, net, class)] with shape ('rect', x0, y0, x1, y1) / ('seg', ax, ay, bx, by, hw)
    / ('circ', x, y, r), board mm"""
    out = []
    for fp in board.GetFootprints():
        for p in fp.Pads():
            bb = p.GetBoundingBox()
            layers = [L for L in (FC, BC) if p.IsOnLayer(L)]
            if not layers:
                continue
            shape = ("rect", tomm(bb.GetX()), tomm(bb.GetY()), tomm(bb.GetRight()), tomm(bb.GetBottom()))
            if p.GetShape(FC) == pcbnew.PAD_SHAPE_CIRCLE:
                v = p.GetPosition()
                shape = ("circ", tomm(v.x), tomm(v.y), tomm(p.GetSize(FC).x) / 2)
            out.append((shape, layers, p.GetNetname(), ncname(p), None))
            if p.GetDrillSize().x > 0 and p.GetAttribute() == pcbnew.PAD_ATTRIB_NPTH:
                v = p.GetPosition()
                out.append((("circ", tomm(v.x), tomm(v.y), tomm(p.GetDrillSize().x) / 2), [FC, BC], "", "", None))
    for t in board.GetTracks():
        # Freerouting's own (unlocked) tracks and vias may be ripped up; scripted routes,
        # stage-1 ULPI routes and earlier repairs are locked
        rip = None if t.IsLocked() else t.m_Uuid.AsString()
        if t.GetClass() == "PCB_VIA":
            v = t.GetPosition()
            out.append((("circ", tomm(v.x), tomm(v.y), tomm(t.GetWidth(FC)) / 2), [FC, BC], t.GetNetname(),
                        ncname(t), rip))
        else:
            a, b = t.GetStart(), t.GetEnd()
            out.append((("seg", tomm(a.x), tomm(a.y), tomm(b.x), tomm(b.y), tomm(t.GetWidth()) / 2),
                        [t.GetLayer()], t.GetNetname(), ncname(t), rip))
    return out


def smd_pads(board):
    """board-mm boxes of every SMD pad (any net): no via goes in a pad (tools/check_via_in_pad.py)"""
    out = []
    for fp in board.GetFootprints():
        for p in fp.Pads():
            if p.GetAttribute() == pcbnew.PAD_ATTRIB_SMD:
                bb = p.GetBoundingBox()
                out.append((tomm(bb.GetX()), tomm(bb.GetY()), tomm(bb.GetRight()), tomm(bb.GetBottom())))
    return out


def holes(board):
    """[(x, y, drill radius)] of every via and drilled pad, any net, board mm"""
    out = []
    for fp in board.GetFootprints():
        for p in fp.Pads():
            if p.GetDrillSize().x > 0:
                v = p.GetPosition()
                out.append((tomm(v.x), tomm(v.y), tomm(max(p.GetDrillSize().x, p.GetDrillSize().y)) / 2))
    for t in board.GetTracks():
        if t.GetClass() == "PCB_VIA":
            v = t.GetPosition()
            out.append((tomm(v.x), tomm(v.y), tomm(t.GetDrillValue()) / 2))
    return out


def shape_dist(s, x, y):
    if s[0] == "rect":
        dx = max(s[1] - x, 0, x - s[3])
        dy = max(s[2] - y, 0, y - s[4])
        return math.hypot(dx, dy)
    if s[0] == "circ":
        return max(0.0, math.hypot(x - s[1], y - s[2]) - s[3])
    return max(0.0, seg_dist(x, y, s[1], s[2], s[3], s[4]) - s[5])


def shape_bbox(s):
    if s[0] == "rect":
        return s[1], s[2], s[3], s[4]
    if s[0] == "circ":
        return s[1] - s[3], s[2] - s[3], s[1] + s[3], s[2] + s[3]
    return min(s[1], s[3]) - s[5], min(s[2], s[4]) - s[5], max(s[1], s[3]) + s[5], max(s[2], s[4]) + s[5]


class Window:
    def __init__(self, items, net, cls, box, hw, rip=False, drills=(), smd=()):
        self.x0, self.y0 = box[0], box[1]
        self.nx = int((box[2] - box[0]) / G) + 1
        self.ny = int((box[3] - box[1]) / G) + 1
        n = self.nx * self.ny
        cap = 0.5               # >= widest half-width (0.4) and via radius (0.3)
        # free[L][i]: clearance left at that cell = min over obstacles (distance - clearance)
        self.free = {FC: array("f", [cap]) * n, BC: array("f", [cap]) * n}
        # rip mode: unlocked copper of other nets goes to `soft` (passable at a cost)
        self.soft = {FC: array("f", [cap]) * n, BC: array("f", [cap]) * n} if rip else None
        self.rippable = []
        self.net, self.cls = net, cls
        for s, layers, n2, c2, ru in items:
            if n2 == net and net:
                continue
            clr = pair_clr(cls, c2) + SLACK
            target = self.free
            if rip and ru:
                target = self.soft
                self.rippable.append((s, layers, clr, ru, n2))
            bx0, by0, bx1, by1 = shape_bbox(s)
            reach = clr + cap
            i0 = max(0, int((bx0 - reach - self.x0) / G))
            i1 = min(self.nx - 1, int((bx1 + reach - self.x0) / G) + 1)
            j0 = max(0, int((by0 - reach - self.y0) / G))
            j1 = min(self.ny - 1, int((by1 + reach - self.y0) / G) + 1)
            if i0 > i1 or j0 > j1:
                continue
            for L in layers:
                f = target[L]
                for j in range(j0, j1 + 1):
                    y = self.y0 + j * G
                    row = j * self.nx
                    for i in range(i0, i1 + 1):
                        d = shape_dist(s, self.x0 + i * G, y) - clr
                        if d < f[row + i]:
                            f[row + i] = d
        # via spots: hole-to-hole from every drill, same net included
        self.via_ok = bytearray(b"\x01") * n
        need = VIA[1] / 2 + HOLE_CLR + SLACK
        for hx, hy, hr in drills:
            reach = need + hr
            i0, i1 = max(0, int((hx - reach - self.x0) / G)), min(self.nx - 1, int((hx + reach - self.x0) / G) + 1)
            j0, j1 = max(0, int((hy - reach - self.y0) / G)), min(self.ny - 1, int((hy + reach - self.y0) / G) + 1)
            for j in range(j0, j1 + 1):
                for i in range(i0, i1 + 1):
                    if math.hypot(self.x0 + i * G - hx, self.y0 + j * G - hy) < reach:
                        self.via_ok[j * self.nx + i] = 0
        # nor on an SMD pad, own net included (an open via there wicks the joint's solder)
        vr = VIA[0] / 2 + SLACK
        for (px0, py0, px1, py1) in smd:
            i0, i1 = max(0, int((px0 - vr - self.x0) / G)), min(self.nx - 1, int((px1 + vr - self.x0) / G) + 1)
            j0, j1 = max(0, int((py0 - vr - self.y0) / G)), min(self.ny - 1, int((py1 + vr - self.y0) / G) + 1)
            for j in range(j0, j1 + 1):
                y = self.y0 + j * G
                for i in range(i0, i1 + 1):
                    x = self.x0 + i * G
                    if math.hypot(max(px0 - x, 0, x - px1), max(py0 - y, 0, y - py1)) < vr:
                        self.via_ok[j * self.nx + i] = 0
        # board edge
        for L in (FC, BC):
            f = self.free[L]
            for j in range(self.ny):
                y = self.y0 + j * G
                for i in range(self.nx):
                    x = self.x0 + i * G
                    d = min(x - BOARD[0], BOARD[2] - x, y - BOARD[1], BOARD[3] - y) - EDGE
                    if d < f[j * self.nx + i]:
                        f[j * self.nx + i] = d
        self.hw = hw

    def cell(self, x, y):
        return int(round((x - self.x0) / G)), int(round((y - self.y0) / G))

    def xy(self, i, j):
        return self.x0 + i * G, self.y0 + j * G

    def route(self, start, goal):
        """start/goal: (x, y, [layers]); returns list of (x, y, layer) or None"""
        nx, ny, hw = self.nx, self.ny, self.hw
        vr = VIA[0] / 2
        fF, fB = self.free[FC], self.free[BC]
        vok = self.via_ok
        sF, sB = (self.soft[FC], self.soft[BC]) if self.soft else (None, None)
        si, sj = self.cell(start[0], start[1])
        gi, gj = self.cell(goal[0], goal[1])
        goals = {(gi, gj, L) for L in goal[2]}
        to_plane = goal[2] == "plane"     # any cell that takes a via (more than 0.4 mm out)
        openq = []
        best = {}
        for L in start[2]:
            best[(si, sj, L)] = 0.0
            heapq.heappush(openq, (0.0, 0.0, si, sj, L, None))
        prev = {}
        sq2 = math.sqrt(2)
        moves = [(1, 0, 1), (-1, 0, 1), (0, 1, 1), (0, -1, 1), (1, 1, sq2), (1, -1, sq2), (-1, 1, sq2), (-1, -1, sq2)]

        def ok(i, j, L):
            if not (0 <= i < nx and 0 <= j < ny):
                return False
            # the start / goal cells sit on same-net copper; allow them even when a neighbour's
            # clearance band reaches the pad centre (the first step out is still checked)
            if (i, j) == (si, sj) or (i, j) == (gi, gj):
                return True
            return (fF if L == FC else fB)[j * nx + i] >= hw

        expanded = 0
        while openq:
            f, g, i, j, L, _ = heapq.heappop(openq)
            if to_plane and math.hypot(i - si, j - sj) * G > 0.4 and \
                    fF[j * nx + i] >= vr and fB[j * nx + i] >= vr and vok[j * nx + i]:
                path = [(i, j, L)]
                k = (i, j, L)
                while k in prev:
                    k = prev[k]
                    path.append(k)
                path.reverse()
                return [(*self.xy(a, b), c) for a, b, c in path] + [(*self.xy(i, j), "via")]
            if (i, j, L) in goals:
                path = [(i, j, L)]
                k = (i, j, L)
                while k in prev:
                    k = prev[k]
                    path.append(k)
                path.reverse()
                return [(*self.xy(a, b), c) for a, b, c in path]
            if g > best.get((i, j, L), 1e18):
                continue
            expanded += 1
            if expanded > 1_500_000:
                return None
            for di, dj, c in moves:
                a, b = i + di, j + dj
                if not ok(a, b, L):
                    continue
                if di and dj and not (ok(i + di, j, L) and ok(i, j + dj, L)):
                    continue
                ng = g + c
                if sF is not None and (sF if L == FC else sB)[b * nx + a] < hw:
                    ng += RIP_COST
                k = (a, b, L)
                if ng < best.get(k, 1e18):
                    best[k] = ng
                    prev[k] = (i, j, L)
                    h = 0 if to_plane else max(abs(a - gi), abs(b - gj)) + (sq2 - 1) * min(abs(a - gi), abs(b - gj))
                    heapq.heappush(openq, (ng + h, ng, a, b, L, None))
            # via
            idx = j * nx + i
            if fF[idx] >= vr and fB[idx] >= vr and vok[idx]:
                L2 = BC if L == FC else FC
                ng = g + VIA_COST
                if sF is not None and (sF[idx] < vr or sB[idx] < vr):
                    ng += RIP_COST * 4
                k = (i, j, L2)
                if ng < best.get(k, 1e18):
                    best[k] = ng
                    prev[k] = (i, j, L)
                    h = max(abs(i - gi), abs(j - gj)) + (sq2 - 1) * min(abs(i - gi), abs(j - gj))
                    heapq.heappush(openq, (ng + h, ng, i, j, L2, None))
        return None


def ripped(win, pts):
    """uuids of the rippable items the path (list of (x, y, layer|'via')) comes too close to"""
    out = set()
    vr = VIA[0] / 2
    for s, layers, clr, ru, _n in win.rippable:
        for k, (x, y, L) in enumerate(pts):
            via = L == "via" or (k + 1 < len(pts) and pts[k + 1][2] not in (L, "via"))
            if via:
                if shape_dist(s, x, y) - clr < vr:
                    out.add(ru)
                    break
            elif L in layers and shape_dist(s, x, y) - clr < win.hw:
                out.add(ru)
                break
    return out


def endpoint(board, uuid, other_pos, own_pos=None):
    item = board.GetItem(pcbnew.KIID(uuid))
    if item is None:
        return None
    item = item.Cast()
    cls = item.GetClass()
    if cls == "PAD":
        v = item.GetPosition()
        layers = [L for L in (FC, BC) if item.IsOnLayer(L)]
        return (tomm(v.x), tomm(v.y), layers), item.GetNetname(), ncname(item)
    if cls == "PCB_VIA":
        v = item.GetPosition()
        return (tomm(v.x), tomm(v.y), [FC, BC]), item.GetNetname(), ncname(item)
    if cls == "ZONE":
        # a pour island: the point DRC reports on it, on the pour's outer layer
        lay = [L for L in (FC, BC) if item.IsOnLayer(L)]
        if own_pos is None or not lay:
            return None
        return (own_pos[0], own_pos[1], lay[:1]), item.GetNetname(), ncname(item)
    a, b = item.GetStart(), item.GetEnd()
    pa, pb = (tomm(a.x), tomm(a.y)), (tomm(b.x), tomm(b.y))
    p = min((pa, pb), key=lambda q: math.hypot(q[0] - other_pos[0], q[1] - other_pos[1]))
    return (p[0], p[1], [item.GetLayer()]), item.GetNetname(), ncname(item)


def simplify(path):
    out = [path[0]]
    for k in range(1, len(path) - 1):
        a, b, c = out[-1], path[k], path[k + 1]
        if b[2] != a[2] or c[2] != b[2]:
            out.append(b)
            continue
        if abs((b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0])) > 1e-9:
            out.append(b)
    out.append(path[-1])
    return out


def add_path(board, pts, net, w, start, goal):
    ni = board.FindNet(net)
    if pts[-1][2] == "via":            # plane net: end in a via to In1 / In2
        pts = pts[:-1]
        last = pts[-1]
        pts = [(start[0], start[1], pts[0][2])] + pts[1:] + [(last[0], last[1], BC if last[2] == FC else FC)]
    else:
        pts = [(start[0], start[1], pts[0][2])] + pts[1:-1] + [(goal[0], goal[1], pts[-1][2])]
    n = 0
    for a, b in zip(pts, pts[1:]):
        if a[2] != b[2]:
            v = pcbnew.PCB_VIA(board)
            v.SetPosition(pcbnew.VECTOR2I(pcbnew.FromMM(a[0]), pcbnew.FromMM(a[1])))
            v.SetWidth(pcbnew.FromMM(VIA[0]))
            v.SetDrill(pcbnew.FromMM(VIA[1]))
            v.SetLayerPair(FC, BC)
            v.SetNet(ni)
            v.SetLocked(True)
            board.Add(v)
            continue
        if math.hypot(a[0] - b[0], a[1] - b[1]) < 1e-6:
            continue
        t = pcbnew.PCB_TRACK(board)
        t.SetStart(pcbnew.VECTOR2I(pcbnew.FromMM(a[0]), pcbnew.FromMM(a[1])))
        t.SetEnd(pcbnew.VECTOR2I(pcbnew.FromMM(b[0]), pcbnew.FromMM(b[1])))
        t.SetWidth(pcbnew.FromMM(w))
        t.SetLayer(a[2])
        t.SetNet(ni)
        t.SetLocked(True)
        board.Add(t)
        n += 1
    return n


def drc_json(path):
    d = tempfile.mkdtemp()
    base = os.path.join(d, "b")
    import shutil
    shutil.copy(path, base + ".kicad_pcb")
    for ext in (".kicad_pro", ".kicad_dru"):
        src = os.path.splitext(PCB)[0] + ext
        if os.path.exists(src):
            shutil.copy(src, base + ext)
    rpt = os.path.join(d, "drc.json")
    subprocess.run(["kicad-cli", "pcb", "drc", "--format", "json", "--severity-all", "-o", rpt,
                    base + ".kicad_pcb"], check=True, capture_output=True)
    data = json.load(open(rpt))
    shutil.rmtree(d, ignore_errors=True)
    return data


def remove_dangling(path, rounds=10):
    """drop dangling track stubs / vias (left by rip-up, Freerouting, or a fan-out whose via
    turned out unneeded) until DRC reports none"""
    total = 0
    for _ in range(rounds):
        data = drc_json(path)
        uu = {it["uuid"] for v in data["violations"] if v["type"] in ("track_dangling", "via_dangling")
              for it in v["items"]}
        if not uu:
            break
        remove_uuids(path, uu)
        total += len(uu)
    return total


def unconnected(path):
    d = tempfile.mkdtemp()
    base = os.path.join(d, "b")
    import shutil
    shutil.copy(path, base + ".kicad_pcb")
    for ext in (".kicad_pro", ".kicad_dru"):
        src = os.path.splitext(PCB)[0] + ext
        if os.path.exists(src):
            shutil.copy(src, base + ext)
    rpt = os.path.join(d, "drc.json")
    subprocess.run(["kicad-cli", "pcb", "drc", "--format", "json", "-o", rpt, base + ".kicad_pcb"],
                   check=True, capture_output=True)
    data = json.load(open(rpt))
    shutil.rmtree(d, ignore_errors=True)
    return data["unconnected_items"]


def width_for(cls):
    return {"HighCurrent": [0.8, 0.5, 0.3], "Power": [0.4, 0.25, 0.2]}.get(cls, [0.2])


def main(path=PCB, passes=16):
    rips = set()
    for it in range(passes):
        rip_ok = it >= 1            # first pass: free space only
        pairs = unconnected(path)
        print(f"pass {it}: {len(pairs)} unconnected")
        if not pairs:
            break                   # still clean up the dangling copper below
        board = pcbnew.LoadBoard(path)
        done = 0
        for u in pairs:
            a, b = u["items"][0], u["items"][1]
            pa, pb = (a["pos"]["x"], a["pos"]["y"]), (b["pos"]["x"], b["pos"]["y"])
            ea = endpoint(board, a["uuid"], pb, pa)
            eb = endpoint(board, b["uuid"], pa, pb)
            if not ea or not eb:
                continue
            if "Pad" in b["description"] and "Pad" not in a["description"]:
                ea, eb = eb, ea          # start from the pad: on plane nets it is the isolated end
            (s, net, cls), (g, _, _) = ea, eb
            items = copper(board)
            drills = holes(board)
            smd = smd_pads(board)
            box = (max(BOARD[0], min(s[0], g[0]) - MARGIN), max(BOARD[1], min(s[1], g[1]) - MARGIN),
                   min(BOARD[2], max(s[0], g[0]) + MARGIN), min(BOARD[3], max(s[1], g[1]) + MARGIN))
            routed = False
            for w in width_for(cls):
                win = Window(items, net, cls, box, w / 2, drills=drills, smd=smd)
                goal = (g[0], g[1], "plane") if net in PLANE else g
                pts = win.route(s, goal)
                if pts:
                    tail = [pts.pop()] if pts[-1][2] == "via" else []
                    n = add_path(board, simplify(pts) + tail, net, w, s, g)
                    print(f"  {net}: {a['description'][:40]} -> {b['description'][:40]}: {n} segments, w {w}")
                    routed = True
                    done += 1
                    break
            if not routed and rip_ok:
                w = width_for(cls)[-1]
                win = Window(items, net, cls, box, w / 2, rip=True, drills=drills, smd=smd)
                goal = (g[0], g[1], "plane") if net in PLANE else g
                pts = win.route(s, goal)
                if pts:
                    gone = ripped(win, pts)
                    tail = [pts.pop()] if pts[-1][2] == "via" else []
                    n = add_path(board, simplify(pts) + tail, net, w, s, g)
                    print(f"  {net}: routed through {len(gone)} ripped-up items "
                          f"({', '.join(sorted({r[4] for r in win.rippable if r[3] in gone}))})")
                    rips.update(gone)
                    routed = True
                    done += 1
                    break        # board changed under the other pairs: re-run DRC
            if not routed:
                print(f"  {net}: no path ({a['description'][:40]} -> {b['description'][:40]})")
        pcbnew.ZONE_FILLER(board).Fill(board.Zones())
        save_board(board, path)
        if rips:
            remove_uuids(path, rips)
            rips.clear()
        if not done and rip_ok:
            break
    left = unconnected(path)
    print(f"left: {len(left)} unconnected")
    n = remove_dangling(path)
    print(f"dangling tracks / vias removed: {n}")
    if n:
        board = pcbnew.LoadBoard(path)
        pcbnew.ZONE_FILLER(board).Fill(board.Zones())
        save_board(board, path)
        left = unconnected(path)
        print(f"after cleanup: {len(left)} unconnected")
    return len(left)


if __name__ == "__main__":
    sys.exit(1 if main(sys.argv[1] if len(sys.argv) > 1 else PCB) else 0)
