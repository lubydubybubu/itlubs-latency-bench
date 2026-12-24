#!/usr/bin/env python3
"""v1.1 review round 1 board fixes (run after finish_v11.py, before the checks and make_fab.py).

1. DUT pair skew.  DUT_DP crosses under DUT_DM on B.Cu (two F.Cu -> B.Cu via hops, 2 x 1.551 mm
   of barrel, about 22 ps) and is also 0.64 mm longer in plane, about 26 ps in all
   (tools/check_usb_pairs.py).  DUT_DM gets two rectangular tuning bumps (45 deg chamfered
   corners) on its straight run between the PHY and U5, on the side away from DUT_DP, sized so
   the total skew (planar + barrels) comes out near zero.
2. Reference USB-C jumper return path.  The A6/B6 and A7/B7 jumpers inside J19 hop to B.Cu for
   1 mm; the four signal vias sit 0.8 / 1.0 mm apart, so the antipads of their In1/In2 pads
   voided the In2 GND island under both links.  The signal vias drop their unused inner pads
   (KiCad "remove unconnected layers", start/end kept), which shrinks each inner antipad to the
   drill + clearance (the DUT_DP crossover vias get the same treatment); the islands take the plane clearance (0.2 mm, min width 0.2 mm), and
   GND return vias are placed as close as they fit to each signal via (<= 1.0 mm).  To make
   room, the REF_VBUS A4/B9 <-> A9/B4 jumper (F.Cu, 0.4 mm), which looped tightly around the
   four signal vias, is redrawn wider (x = 179.6 instead of 178.9), and the three GND vias it
   hemmed in (two stitching, one return at 1.07 / 1.25 / 1.50 mm) are replaced by the new
   return vias.

Idempotent: a second run finds the bumps / vias in place and changes nothing.

usage: python3 tools/review_v11r1.py [board]
"""
import math
import os
import sys

import pcbnew

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import check_usb_pairs as cup  # noqa: E402
from kicad_io import remove_uuids, save_board  # noqa: E402
from review_fixes import Board, xy  # noqa: E402

PCB = os.path.join(os.path.dirname(HERE), "itlubs-bench.kicad_pcb")
mm = pcbnew.FromMM
T = pcbnew.ToMM

DP, DM = "/USB/DUT_DP", "/USB/DUT_DM"
REF = ("/Reference device/REF_DP", "/Reference device/REF_DM")
BUMP_X = (154.6, 156.2)    # left leg of each bump (KiCad mm) on the DM run y = 115.225
BUMP_F = 0.8               # mm between the two legs of a bump (centrelines)
CHAMFER = 0.3              # mm, each 90 deg corner cut at 45 deg
HS_W = 0.29


def skew_ps(board, path):
    """total DUT skew (planar + barrels) in ps, as check_usb_pairs.py computes it"""
    stk = cup.stackup(path)
    cup.CU[:] = [l[0] for l in stk if l[0].endswith(".Cu")]
    L, VPS = {}, {}
    for t in board.GetTracks():
        n = t.GetNetname()
        if n not in (DP, DM):
            continue
        if t.GetClass() == "PCB_VIA":
            used = sorted(cup.via_layers(board, t), key=cup.CU.index)
            if len(used) >= 2:
                VPS[n] = VPS.get(n, 0.0) + cup.vertical(stk, used[0], used[-1])[1]
        else:
            L[n] = L.get(n, 0.0) + T(t.GetLength())
    return (L[DP] - L[DM]) * cup.PS_PER_MM + VPS.get(DP, 0) - VPS.get(DM, 0)


def bump_path(x0, y, h, f=BUMP_F, c=CHAMFER):
    """points of one bump downward (+y) from the run at height y, legs at x0 and x0 + f"""
    return [(x0 - c, y), (x0, y + c), (x0, y + h - c), (x0 + c, y + h), (x0 + f - c, y + h),
            (x0 + f, y + h - c), (x0 + f, y + c), (x0 + f + c, y)]


def fix_dut_skew(B, path):
    b = B.b
    dm = [t for t in b.GetTracks() if t.GetClass() == "PCB_TRACK" and t.GetNetname() == DM
          and t.GetLayer() == pcbnew.F_Cu]
    if any(T(t.GetStart().y) > 115.4 and 153.0 < T(t.GetStart().x) < 161.0 for t in dm):
        print(f"  DUT_DM bumps already in place, skew {skew_ps(b, path):+.1f} ps")
        return 0
    run = [t for t in dm if abs(T(t.GetStart().y) - 115.225) < 0.01 and abs(T(t.GetEnd().y) - 115.225) < 0.01
           and min(T(t.GetStart().x), T(t.GetEnd().x)) < BUMP_X[0] - 0.5
           and max(T(t.GetStart().x), T(t.GetEnd().x)) > BUMP_X[-1] + BUMP_F + 0.5]
    if len(run) != 1:
        raise SystemExit(f"DUT_DM straight run not found ({len(run)})")
    run = run[0]
    s0 = skew_ps(b, path)
    need = s0 / cup.PS_PER_MM                          # mm to add to DM
    per = need / len(BUMP_X)
    h = (per + 4 * (2 - math.sqrt(2)) * CHAMFER) / 2   # added = 2h - 4 (2 - sqrt 2) c
    y = 115.225
    xa, xb = sorted((T(run.GetStart().x), T(run.GetEnd().x)))
    pts = [(xa, y)]
    for x0 in BUMP_X:
        pts += bump_path(x0, y, h)
    pts.append((xb, y))
    new = [B.new_track(p, q, DM, HS_W, pcbnew.F_Cu) for p, q in zip(pts, pts[1:])]
    B.kill(run)
    for t in new:
        if not B.clear(t):
            raise SystemExit(f"DUT_DM bump at {xy(t.GetStart())}-{xy(t.GetEnd())} not clear: {B.why}")
    for t in new:
        t.SetLocked(True)
        B.add(t)
    print(f"  DUT skew {s0:+.1f} ps before: DUT_DM +{need:.2f} mm in {len(BUMP_X)} bumps of {h:.3f} mm "
          f"(legs {BUMP_F} mm apart, {CHAMFER} mm chamfers)")
    return 1


VBUS = "/Reference device/REF_VBUS"
VBUS_BOX = (177.1, 67.1, 179.2, 71.9)       # old jumper loop (KiCad mm)
VBUS_PATH = [(177.155, 67.15), (177.505, 67.5), (179.6, 67.5), (179.6, 71.65), (177.355, 71.65),
             (177.155, 71.85)]
OLD_GND = [(178.409, 67.601), (179.495, 69.25), (177.827, 70.748)]


def reroute_ref_vbus(B):
    b = B.b
    if any(abs(T(t.GetStart().x) - 179.6) < 0.01 for t in b.GetTracks()
           if t.GetClass() == "PCB_TRACK" and t.GetNetname() == VBUS):
        print("  REF_VBUS jumper already rerouted")
        return
    inside = lambda p: VBUS_BOX[0] <= p[0] <= VBUS_BOX[2] and VBUS_BOX[1] <= p[1] <= VBUS_BOX[3]
    old = [t for t in b.GetTracks() if t.GetClass() == "PCB_TRACK" and t.GetNetname() == VBUS
           and t.GetLayer() == pcbnew.F_Cu and inside(xy(t.GetStart())) and inside(xy(t.GetEnd()))
           and not (xy(t.GetStart()) in VBUS_PATH[:1] + VBUS_PATH[-1:] and xy(t.GetEnd()) in VBUS_PATH[:1] + VBUS_PATH[-1:])]
    gv = [t for t in b.GetTracks() if t.GetClass() == "PCB_VIA" and t.GetNetname() == "GND"
          and any(math.dist(xy(t.GetPosition()), q) < 0.01 for q in OLD_GND)]
    if len(gv) != len(OLD_GND):
        raise SystemExit(f"REF_VBUS reroute: expected {len(OLD_GND)} GND vias, found {len(gv)}")
    for t in old + gv:
        B.kill(t)
    new = [B.new_track(p, q, VBUS, 0.4, pcbnew.F_Cu) for p, q in zip(VBUS_PATH, VBUS_PATH[1:])]
    for t in new:
        if not B.clear(t):
            raise SystemExit(f"REF_VBUS reroute {xy(t.GetStart())}-{xy(t.GetEnd())} not clear: {B.why}")
    for t in new:
        B.add(t)
    print(f"  REF_VBUS jumper: {len(old)} F.Cu segment(s) -> {len(new)} at x 179.6; "
          f"{len(gv)} hemmed-in GND via(s) removed")


def fix_ref_return(B):
    b = B.b
    n = 0
    sig = [t for t in b.GetTracks() if t.GetClass() == "PCB_VIA" and t.GetNetname() in REF]
    for v in b.GetTracks():
        if v.GetClass() != "PCB_VIA" or v.GetNetClassName() != "USB_HS":
            continue
        if not v.GetRemoveUnconnected():
            v.SetRemoveUnconnected(True)
            v.SetKeepStartEnd(True)
            n += 1
    print(f"  {n} USB HS signal via(s) (DUT_DP crossover, J19 jumpers): unused inner pads removed")
    for z in b.Zones():
        if z.GetLayer() == pcbnew.In2_Cu and z.GetNetname() == "GND" and z.GetAssignedPriority() == 1 \
                and z.GetLocalClearance() != mm(0.2):
            z.SetLocalClearance(mm(0.2))
            z.SetMinThickness(mm(0.2))
            bb = z.GetBoundingBox()
            print(f"  In2 GND island at ({T(bb.GetX()):.1f}, {T(bb.GetY()):.1f}): clearance / min width 0.2 mm")
    gv = lambda: [t.GetPosition() for t in b.GetTracks() if t.GetClass() == "PCB_VIA"
                  and t.GetNetname() == "GND" and t.m_Uuid.AsString() not in B.dead]
    for v in sorted(sig, key=lambda v: (v.GetNetname(), v.GetPosition().x, v.GetPosition().y)):
        at = xy(v.GetPosition())
        near = min(T((g - v.GetPosition()).EuclideanNorm()) for g in gv())
        if near <= cup.GND_VIA_NEAR:
            print(f"  {v.GetNetname().split('/')[-1]} via {at}: GND via at {near:.2f} mm")
            continue
        best = None
        for i in range(20, int(cup.GND_VIA_NEAR / 0.01 + 1e-6) + 1):
            r = i * 0.01
            for k in range(144):
                a = math.radians(2.5 * k)
                q = (at[0] + r * math.cos(a), at[1] + r * math.sin(a))
                c = B.new_via(q, "GND", (0.45, 0.3))
                if B.clear(c):
                    best = (c, q, r)
                    break
            if best:
                break
        if not best:
            print(f"  NO GND via within {cup.GND_VIA_NEAR} mm of {v.GetNetname()} at {at} (nearest {near:.2f})")
            continue
        B.add(best[0])
        print(f"  {v.GetNetname().split('/')[-1]} via {at}: GND return via 0.45/0.3 at "
              f"({best[1][0]:.3f}, {best[1][1]:.3f}), {best[2]:.2f} mm (was {near:.2f})")


def main(path=PCB):
    board = pcbnew.LoadBoard(path)
    B = Board(board)
    print("DUT pair skew")
    fix_dut_skew(B, path)
    print("reference USB-C jumper return path")
    reroute_ref_vbus(B)
    # the killed tracks / vias leave the file only after the save, and a new via saved over a
    # dead track takes that track's net: save + drop them before the return vias go in
    save_board(board, path)
    remove_uuids(path, B.dead)
    board = pcbnew.LoadBoard(path)
    B = Board(board)
    fix_ref_return(B)
    save_board(board, path)
    board = pcbnew.LoadBoard(path)
    pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    save_board(board, path)
    print(f"DUT skew now {skew_ps(board, path):+.1f} ps")


if __name__ == "__main__":
    main(*sys.argv[1:2])
