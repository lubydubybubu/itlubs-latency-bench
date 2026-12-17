#!/usr/bin/env python3
"""Post-route fixes from the v0.8 layout review (run after finish_pcb.py, before make_fab.py).

1. Via-in-pad: every via whose drill or ring overlaps an SMD pad is moved off the pad
   (dog-bone): the via goes to the nearest clear spot, a short track on the pad's layer joins
   the pad to it, and the tracks that met the via on the other layers follow it.  The USB3300
   (U8) exposed-pad GND vias stay (filled and capped, see README 6.8 and fab/FAB-NOTES.txt);
   tools/check_via_in_pad.py allow-lists exactly those.
2. USB HS reference: the B.Cu crossover of PHY_DP (polarity swap under PHY_DM) and the HS HID
   USB-C D+/D- jumpers sit over a GND island on In2 instead of the +3V3 plane, and every HS
   pair via and every ULPI layer-change via gets a GND return via next to it.
3. EM_OUT1 / EM_OUT2 (DRV8871, 3.6 A peak): 1.5 mm copper, and EM_OUT1 changes layer through
   three 0.6/0.3 mm vias north of U24 pin 6 instead of one 0.45 mm via inside the pad.

The pass is idempotent: run on an already-fixed board it finds nothing to move and leaves the
islands / vias it placed before.

usage: python3 tools/review_fixes.py [board]
"""
import math
import os
import sys

import pcbnew

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from check_via_in_pad import ALLOW, via_pad_overlaps  # noqa: E402
from kicad_io import remove_uuids, save_board  # noqa: E402

PCB = os.path.join(os.path.dirname(HERE), "itlubs-bench.kicad_pcb")
mm = pcbnew.FromMM
T = pcbnew.ToMM
CU = (pcbnew.F_Cu, pcbnew.In1_Cu, pcbnew.In2_Cu, pcbnew.B_Cu)
VIA_F = (0.6, 0.3)
HOLE_TO_HOLE = 0.25          # mm, same as repair_route.py (every drill, same net included)
MARGIN = 0.005               # mm on top of every clearance
NC_CLR = {"Default": 0.15, "Power": 0.15, "HighCurrent": 0.25, "USB_HS": 0.15, "USB_FS": 0.15,
          "ULPI": 0.15, "Closer": 0.3}
EM = "/EM driver/"
W_EM = 1.5


def V(x, y):
    return pcbnew.VECTOR2I(mm(x), mm(y))


def xy(p):
    return (T(p.x), T(p.y))


def clearance(a, b):
    ca, cb = a.GetNetClassName(), b.GetNetClassName()
    c = max(NC_CLR.get(ca, 0.15), NC_CLR.get(cb, 0.15))
    if {ca, cb} == {"Closer", "HighCurrent"}:
        c = 1.0
    return c + MARGIN


class Board:
    def __init__(self, board):
        self.b = board
        self.dead = set()      # uuids to delete after saving (pcbnew Remove() from SWIG corrupts the board)
        self.cache = None
        self.why = ""

    def kill(self, item):
        self.dead.add(item.m_Uuid.AsString())
        self.cache = None

    # ------------------------------------------------------------------ items
    def add(self, item):
        self.b.Add(item)
        self.cache = None

    def _build(self):
        """(item, uuid, x0, y0, x1, y1, layers, drill radius) for every pad / track / via"""
        c = []
        def ent(it, uid, drill):
            bb = it.GetBoundingBox()
            c.append((it, uid, bb.GetLeft(), bb.GetTop(), bb.GetRight(), bb.GetBottom(),
                      {l for l in CU if it.IsOnLayer(l)}, drill))
        for fp in self.b.GetFootprints():
            for p in fp.Pads():
                d = p.GetDrillSize()
                ent(p, None, min(d.x, d.y) / 2 if d.x > 0 else 0)
        for t in self.b.GetTracks():
            u = t.m_Uuid.AsString()
            if u not in self.dead:
                ent(t, u, t.GetDrill() / 2 if t.GetClass() == "PCB_VIA" else 0)
        self.cache = c
        self.smd = [p for fp in self.b.GetFootprints() for p in fp.Pads() if p.GetAttribute() == pcbnew.PAD_ATTRIB_SMD]

    def near(self, box, skip):
        if self.cache is None:
            self._build()
        x0, y0, x1, y1 = box.GetLeft(), box.GetTop(), box.GetRight(), box.GetBottom()
        for e in self.cache:
            if e[2] <= x1 and e[4] >= x0 and e[3] <= y1 and e[5] >= y0 and (e[1] is None or e[1] not in skip):
                yield e

    def clear(self, item, skip=frozenset()):
        """True if the new / moved `item` keeps every clearance to other-net copper and every
        hole-to-hole distance"""
        box = item.GetBoundingBox()
        box.Inflate(mm(1.2))
        net = item.GetNetCode()
        for layer in CU:
            if not item.IsOnLayer(layer):
                continue
            if layer in (pcbnew.In1_Cu, pcbnew.In2_Cu) and item.GetClass() == "PCB_VIA":
                continue          # planes are refilled around the via
            sh = item.GetEffectiveShape(layer)
            for e in self.near(box, skip):
                o = e[0]
                if layer not in e[6] or o.GetNetCode() == net or o.m_Uuid == item.m_Uuid:
                    continue
                if sh.Collide(o.GetEffectiveShape(layer), mm(clearance(item, o))):
                    self.why = f"{o.GetClass()} {o.GetNetname()} at {xy(o.GetPosition())} on {self.b.GetLayerName(layer)}"
                    return False
        if item.GetClass() == "PCB_VIA":
            c, r = item.GetPosition(), item.GetDrill() / 2
            for e in self.near(box, skip):
                if e[7] <= 0 or e[0].m_Uuid == item.m_Uuid:
                    continue
                p = e[0].GetPosition()
                if (p - c).EuclideanNorm() < r + e[7] + mm(HOLE_TO_HOLE):
                    self.why = f"hole at {xy(p)}"
                    return False
            if via_pad_overlaps(self.b, item, margin=mm(0.05), pads=self.smd):
                self.why = "via in pad"
                return False
        return True

    def new_via(self, p, net, size=VIA_F):
        v = pcbnew.PCB_VIA(self.b)
        v.SetPosition(V(*p))
        v.SetWidth(mm(size[0]))
        v.SetDrill(mm(size[1]))
        v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu)
        v.SetNet(self.b.FindNet(net) if isinstance(net, str) else net)
        v.SetLocked(True)
        return v

    def new_track(self, a, b, net, w, layer):
        t = pcbnew.PCB_TRACK(self.b)
        t.SetStart(V(*a))
        t.SetEnd(V(*b))
        t.SetWidth(mm(w))
        t.SetLayer(layer)
        t.SetNet(self.b.FindNet(net) if isinstance(net, str) else net)
        t.SetLocked(True)
        return t

    def tracks_at(self, p, net, tol=0.01):
        out = []
        for t in self.b.GetTracks():
            if t.GetClass() == "PCB_VIA" or t.GetNetCode() != net or t.m_Uuid.AsString() in self.dead:
                continue
            for end in ("start", "end"):
                q = t.GetStart() if end == "start" else t.GetEnd()
                if (q - p).EuclideanNorm() <= mm(tol):
                    out.append((t, end))
        return out


# ---------------------------------------------------------------------- 1. via-in-pad
def dogbone(B, via, pad):
    c = via.GetPosition()
    cx, cy = xy(c)
    net = via.GetNetCode()
    att = B.tracks_at(c, net)
    lay = pad.GetPrincipalLayer()
    w_pad = max([T(t.GetWidth()) for t, _ in att if t.GetLayer() == lay] + [0.25])
    pc = xy(pad.GetPosition())
    skip = {via.m_Uuid.AsString()} | {t.m_Uuid.AsString() for t, _ in att}
    ref = pad.GetParentFootprint().GetReference()
    # a same-net via close by (not in a pad): drop this one and bridge to it
    for o in sorted((t for t in B.b.GetTracks() if t.GetClass() == "PCB_VIA" and t.GetNetCode() == net
                     and t.m_Uuid != via.m_Uuid and t.m_Uuid.AsString() not in B.dead
                     and (t.GetPosition() - c).EuclideanNorm() <= mm(1.5)
                     and not via_pad_overlaps(B.b, t, pads=B.smd)),
                    key=lambda t: (t.GetPosition() - c).EuclideanNorm()):
        q = xy(o.GetPosition())
        br = [B.new_track((cx, cy), q, via.GetNet(), T(t.GetWidth()), t.GetLayer())
              for t in {t.GetLayer(): t for t, _ in att if t.GetLayer() != lay}.values()]
        if all(B.clear(t, skip) for t in br):
            B.kill(via)
            for t in br:
                B.add(t)
            print(f"  dog-bone {via.GetNetname()} {ref}.{pad.GetNumber()}: via ({cx:.3f}, {cy:.3f}) dropped, "
                  f"tracks bridged to the {via.GetNetname()} via at ({q[0]:.3f}, {q[1]:.3f})")
            return True
    sizes = [(T(via.GetWidth(pcbnew.F_Cu)), T(via.GetDrill()))]
    if sizes[0][0] > 0.45:
        sizes.append((0.45, 0.2))
    for size, i in ((sz, i) for sz in sizes for i in range(4, 50)):   # 0.2 .. 2.45 mm from the old centre
        r = i * 0.05
        for k in range(24):
            a = math.radians(15 * k)
            q = (cx + r * math.cos(a), cy + r * math.sin(a))
            nv = B.new_via(q, via.GetNet(), size)
            if not B.clear(nv, skip):
                continue
            new = [B.new_track((cx, cy), q, via.GetNet(), w_pad, lay)]
            moved = []
            ok = B.clear(new[0], skip)
            for t, end in att:
                if not ok:
                    break
                if t.GetLayer() == lay:
                    continue
                # follow the via: move the track end, else bridge on that layer
                t2 = pcbnew.PCB_TRACK(t)
                (t2.SetStart if end == "start" else t2.SetEnd)(V(*q))
                if B.clear(t2, skip):
                    moved.append((t, end))
                    continue
                br = B.new_track((cx, cy), q, via.GetNet(), T(t.GetWidth()), t.GetLayer())
                if B.clear(br, skip):
                    new.append(br)
                else:
                    ok = False
            if not ok:
                continue
            via.SetPosition(V(*q))
            via.SetWidth(mm(size[0]))
            via.SetDrill(mm(size[1]))
            for t, end in moved:
                (t.SetStart if end == "start" else t.SetEnd)(V(*q))
            for t in new:
                B.add(t)
            B.cache = None
            print(f"  dog-bone {via.GetNetname()} {ref}.{pad.GetNumber()}: ({cx:.3f}, {cy:.3f}) -> "
                  f"({q[0]:.3f}, {q[1]:.3f}) {size[0]}/{size[1]}, {r:.2f} mm (pad centre {pc[0]:.3f}, {pc[1]:.3f})")
            return True
    print(f"  NO SPOT for via {via.GetNetname()} at ({cx:.3f}, {cy:.3f})")
    return False


def fix_via_in_pad(B):
    n, failed = 0, set()
    while True:
        hits = [(v, p) for v, p in via_pad_overlaps(B.b) if v.m_Uuid.AsString() not in B.dead | failed
                and (p.GetParentFootprint().GetReference(), p.GetNumber()) not in ALLOW]
        if not hits:
            return n, len(failed)
        v, p = hits[0]
        if dogbone(B, v, p):
            n += 1
        else:
            failed.add(v.m_Uuid.AsString())


def move_points(B, net, moves, tol=0.002):
    """move every track end / via of `net` at an old point to its new point; returns the
    changed items (not yet applied) for a clearance check"""
    code = B.b.FindNet(net).GetNetCode()
    plan = []
    for t in B.b.GetTracks():
        if t.GetNetCode() != code or t.m_Uuid.AsString() in B.dead:
            continue
        if t.GetClass() == "PCB_VIA":
            for a, b2 in moves:
                if (t.GetPosition() - V(*a)).EuclideanNorm() <= mm(tol):
                    plan.append((t, "pos", b2))
            continue
        for end in ("start", "end"):
            q = t.GetStart() if end == "start" else t.GetEnd()
            for a, b2 in moves:
                if (q - V(*a)).EuclideanNorm() <= mm(tol):
                    plan.append((t, end, b2))
    return plan


def fix_u5_vbus(B):
    """U5 (DUT USBLC6) pin 5 VBUS via sits between the DUT pair's 45 deg jogs, touching the
    pad: slide both jogs 0.2 mm east (lengths and skew unchanged) and move the via off the pad"""
    b = B.b
    vb = "/USB/VBUS_DUT"
    p5 = [p for p in b.FindFootprintByReference("U5").Pads() if p.GetNumber() == "5"][0]
    via = [t for t in b.GetTracks() if t.GetClass() == "PCB_VIA" and t.GetNetname() == vb
           and (t.GetPosition() - V(181.837, 118.5)).EuclideanNorm() < mm(0.01)]
    if not via:
        print("  U5.5 VBUS via already moved")
        return
    d = 0.2
    plan = move_points(B, "/USB/DUT_DP", [((181.737, 117.55), (181.737 + d, 117.55)),
                                          ((182.462, 118.275), (182.462 + d, 118.275)),
                                          ((182.403, 118.275), (182.462 + d, 118.275))])
    plan += move_points(B, "/USB/DUT_DM", [((181.737, 119.45), (181.737 + d, 119.45)),
                                           ((182.462, 118.725), (182.462 + d, 118.725)),
                                           ((182.403, 118.725), (182.462 + d, 118.725))])
    up, lo = (182.1, 118.5), (182.38, 119.88)
    plan += move_points(B, vb, [((181.837, 118.5), up), ((182.337, 119.7), lo),
                                ((182.387, 119.7), lo), ((182.337, 119.0), lo)])
    if len(plan) != 18:
        raise SystemExit(f"U5 fix: expected 18 points, found {len(plan)}")
    for t, end, q in plan:
        {"pos": t.SetPosition, "start": t.SetStart, "end": t.SetEnd}[end](V(*q))
    B.cache = None
    # the old B.Cu dog-leg collapses to one segment up -> lo; drop the zero-length leftovers
    for t in b.GetTracks():
        if t.GetClass() != "PCB_VIA" and t.GetNetname() in (vb, "/USB/DUT_DP", "/USB/DUT_DM") \
                and (t.GetStart() - t.GetEnd()).EuclideanNorm() < mm(0.001):
            B.kill(t)
    for t, _e, _q in plan:
        if t.m_Uuid.AsString() not in B.dead and not B.clear(t):
            raise SystemExit(f"U5 fix: {t.GetClass()} {t.GetNetname()} not clear: {B.why}")
    print(f"  U5.5 VBUS via -> {up}, lower VBUS via -> {lo}, DUT pair jogs +{d} mm east")


# ---------------------------------------------------------------------- 3. EM outputs
def fix_em(B):
    b = B.b
    o1, o2 = b.FindNet(EM + "EM_OUT1"), b.FindNet(EM + "EM_OUT2")
    u24 = b.FindFootprintByReference("U24")
    pad = {p.GetNumber(): xy(p.GetPosition()) for p in u24.Pads()}
    p6, p7, p8 = pad["6"], pad["7"], pad["8"]
    j14 = {p.GetNumber(): xy(p.GetPosition()) for p in b.FindFootprintByReference("J14").Pads()}
    vias = [t for t in b.GetTracks() if t.GetClass() == "PCB_VIA" and t.GetNetCode() == o1.GetNetCode()]
    gnd = b.FindNet("GND")
    c50 = [xy(p.GetPosition()) for p in b.FindFootprintByReference("C50").Pads() if p.GetNetname() == "GND"][0]
    if len(vias) >= 3:
        print("  EM_OUT1 already has", len(vias), "vias")
        return
    # old EM_OUT1 path (pad 6 via, B.Cu under pins 7/8) out; EM_OUT2 widened in place
    for t in list(b.GetTracks()):
        if t.GetNetCode() == o1.GetNetCode():
            B.kill(t)
        elif t.GetNetCode() == o2.GetNetCode() and t.GetClass() != "PCB_VIA":
            t.SetWidth(mm(W_EM))
    # PGND pin 7 -> C50 (VM bypass) GND link: moved north of the new EM_OUT1 via row
    y_g = 142.85
    for t in list(b.GetTracks()):
        if t.GetClass() == "PCB_VIA" or t.GetNetCode() != gnd.GetNetCode() or t.GetLayer() != pcbnew.F_Cu \
                or not t.IsLocked():
            continue
        s, e = xy(t.GetStart()), xy(t.GetEnd())
        if abs(s[1] - e[1]) < 1e-3 and abs(s[1] - 143.825) < 1e-3 and min(s[0], e[0]) <= p7[0] + 1e-3:
            B.kill(t)              # (pin 7 x, 143.825) -> (C50 x, 143.825)
        elif abs(s[0] - p7[0]) < 1e-3 and abs(e[0] - p7[0]) < 1e-3 and min(s[1], e[1]) < p7[1]:
            B.kill(t)              # pin 7 riser
    add = [B.new_track(p7, (p7[0], y_g), gnd, 0.3, pcbnew.F_Cu),
           B.new_track((p7[0], y_g), (c50[0], y_g), gnd, 0.3, pcbnew.F_Cu),
           B.new_track((c50[0], y_g), c50, gnd, 0.3, pcbnew.F_Cu)]
    # EM_OUT1: pin 6 straight north (1.2 mm between the PGND and VM pins), a 1.5 mm bar
    # with three 0.6/0.3 vias, then 1.5 mm on B.Cu to J14 pin 1
    y_v = 144.15
    # between the PGND riser (x 115.37) and EM_IN1/EM_IN2 on B.Cu (x 118.32): 0.75 mm pitch
    xs = (p6[0] - 0.535, p6[0] + 0.215, p6[0] + 0.965)
    # (starts at the pad's north end: the 1.0 mm VM track leaves pin 5 at its centre)
    p6n = (p6[0], p6[1] - 1.1 + 0.3)
    add.append(B.new_track(p6, p6n, o1, 0.5, pcbnew.F_Cu))
    add.append(B.new_track(p6n, (p6[0], y_v), o1, 1.2, pcbnew.F_Cu))
    add.append(B.new_track((xs[0], y_v), (xs[2], y_v), o1, 0.6, pcbnew.F_Cu))
    add.append(B.new_track((xs[0], y_v), (xs[2], y_v), o1, 0.6, pcbnew.B_Cu))
    for x in xs:
        add.append(B.new_via((x, y_v), o1))
    j1 = j14["1"]
    y_k = 147.875
    knee = (xs[0] - (y_k - y_v), y_k)                 # 45 deg down-left from the left via
    x2 = j1[0] + (j1[1] - y_k)                        # 45 deg into J14 pin 1
    add.append(B.new_track((xs[0], y_v), knee, o1, W_EM, pcbnew.B_Cu))
    add.append(B.new_track(knee, (x2, y_k), o1, W_EM, pcbnew.B_Cu))
    add.append(B.new_track((x2, y_k), j1, o1, W_EM, pcbnew.B_Cu))
    skip = set()
    for t in add:
        if not B.clear(t, skip):
            c = t.GetPosition() if t.GetClass() == "PCB_VIA" else t.GetStart()
            raise SystemExit(f"EM fix: {t.GetClass()} {t.GetNetname()} at {xy(c)} {t.GetLayerName()} not clear: {B.why}")
    for t in add:
        B.add(t)
    print(f"  EM_OUT1: 3 vias at y {y_v}, {W_EM} mm B.Cu to J14.1; EM_OUT2 {W_EM} mm F.Cu")


# ---------------------------------------------------------------------- 2. HS / ULPI reference
def gnd_island(B, segs, grow=1.0):
    """In2 GND island (priority over the +3V3 plane) under B.Cu segments"""
    xs = [x for s in segs for x in (s[0][0], s[1][0])]
    ys = [y for s in segs for y in (s[0][1], s[1][1])]
    x0, x1, y0, y1 = min(xs) - grow, max(xs) + grow, min(ys) - grow, max(ys) + grow
    for z in B.b.Zones():
        if z.GetLayer() == pcbnew.In2_Cu and z.GetNetname() == "GND":
            bb = z.GetBoundingBox()
            if bb.Contains(V((x0 + x1) / 2, (y0 + y1) / 2)):
                return False
    z = pcbnew.ZONE(B.b)
    z.SetLayer(pcbnew.In2_Cu)
    z.SetNet(B.b.FindNet("GND"))
    z.SetAssignedPriority(1)
    z.SetLocalClearance(mm(0.25))
    z.SetMinThickness(mm(0.25))
    z.SetPadConnection(pcbnew.ZONE_CONNECTION_FULL)
    z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
    ol = z.Outline()
    ol.NewOutline()
    for p in ((x0, y0), (x1, y0), (x1, y1), (x0, y1)):
        ol.Append(mm(p[0]), mm(p[1]))
    B.add(z)
    print(f"  In2 GND island ({x0:.2f}, {y0:.2f}) - ({x1:.2f}, {y1:.2f})")
    return True


def return_via(B, at, have=1.6, rmax=2.5, size=VIA_F, label=""):
    """GND via as close as possible to `at` (a signal via): none if a GND via is already within
    `have` mm, or if no spot closer than the nearest existing GND via is free (so a second run
    adds nothing)"""
    c = V(*at)
    near = min(T((t.GetPosition() - c).EuclideanNorm()) for t in B.b.GetTracks() if t.GetClass() == "PCB_VIA"
               and t.GetNetname() == "GND" and t.m_Uuid.AsString() not in B.dead)
    if near <= have:
        return None
    for i in range(10, int(min(rmax, near - 0.05) / 0.05) + 1):
        r = i * 0.05
        for k in range(36):
            a = math.radians(10 * k)
            q = (at[0] + r * math.cos(a), at[1] + r * math.sin(a))
            for s in (size, (0.45, 0.2)):
                v = B.new_via(q, "GND", s)
                if B.clear(v):
                    B.add(v)
                    return (q, r, s)
    if near > rmax:
        print(f"  NO return via for {label} at {at} (nearest GND via {near:.2f} mm)")
        return False
    return None


def fix_reference(B):
    b = B.b
    hs_b = {}
    for t in b.GetTracks():
        if t.GetClass() != "PCB_VIA" and t.GetLayer() == pcbnew.B_Cu and t.GetNetClassName() == "USB_HS":
            hs_b.setdefault(t.GetNetname().split("_")[0], []).append((xy(t.GetStart()), xy(t.GetEnd())))
    # PHY_DP crossover, HID D+ / D- jumpers (one island for the pair)
    for k, segs in sorted(hs_b.items()):
        gnd_island(B, segs)
    sigvias = [t for t in b.GetTracks() if t.GetClass() == "PCB_VIA" and (
        t.GetNetClassName() == "USB_HS" or t.GetNetClassName() == "ULPI" and t.GetNetname() != "ULPI_RST")]
    bad = 0
    for v in sorted(sigvias, key=lambda v: (v.GetNetname(), v.GetPosition().x, v.GetPosition().y)):
        at = xy(v.GetPosition())
        r = return_via(B, at, label=v.GetNetname())
        if r is False:
            bad += 1
        elif r:
            print(f"  return via {v.GetNetname()} ({at[0]:.3f}, {at[1]:.3f}): GND {r[2][0]}/{r[2][1]} at "
                  f"({r[0][0]:.3f}, {r[0][1]:.3f}), {r[1]:.2f} mm")
    return bad


def main(path=PCB):
    board = pcbnew.LoadBoard(path)
    B = Board(board)
    print("EM outputs")
    fix_em(B)
    print("via-in-pad")
    fix_u5_vbus(B)
    n, bad = fix_via_in_pad(B)
    print(f"  {n} via(s) moved, {bad} without a spot")
    print("USB HS / ULPI reference")
    bad += fix_reference(B)
    save_board(board, path)
    remove_uuids(path, B.dead)
    board = pcbnew.LoadBoard(path)
    pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    save_board(board, path)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:2]))
