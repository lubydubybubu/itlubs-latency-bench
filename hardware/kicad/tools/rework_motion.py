#!/usr/bin/env python3
"""Rework of the routed v0.9 board: MOTION input J13 becomes a KF128-5.08 screw terminal.

The 2.54 mm MOTION header J13 is replaced by the same 2-pin 5.08 mm terminal as the click
terminal J7 (KF128-5.08-2P, C474952), on the bottom edge between the scope terminal J8 and the
H4 hole; J8 moves 1.6 mm left, and the MOTION comparator U23 with its passives moves to two rows
above the terminals (build_pcb.MOTION_GROUP, which a full rebuild places the same way).

Only the bottom-right corner is touched: every track and via there (no USB / ULPI / solenoid
copper runs there) is removed, and
repair_route.py routes the opened connections again; the rest of the v0.9 routing (ULPI, USB HS
pairs, solenoid loop) stays as it was.

usage (from hardware/kicad, after gen_schematic.py):
    python3 tools/rework_motion.py && python3 tools/repair_route.py && python3 tools/finish_pcb.py
"""
import os
import sys

import pcbnew

HERE = os.path.dirname(os.path.abspath(__file__))
KDIR = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from build_pcb import FPDIR, MOTION_GROUP  # noqa: E402
from kicad_io import OX, OY, save_board  # noqa: E402
from parts import lcsc_for  # noqa: E402

PCB = os.path.join(KDIR, "itlubs-bench.kicad_pcb")
FP_TB2 = "TerminalBlock_Phoenix:TerminalBlock_Phoenix_MKDS-1,5-2-5.08_1x02_P5.08mm_Horizontal"
# cleared area (board-local x0, y0, x1, y1): the bottom-right measurement corner under the DUT USB-A
AREA = (53.6, 53.8, 84.0, 72.0)
mm = pcbnew.FromMM
T = pcbnew.ToMM
_KEEP = []


def inside(p):
    x, y = T(p.x) - OX, T(p.y) - OY
    return AREA[0] <= x <= AREA[2] and AREA[1] <= y <= AREA[3]


def swap_j13(board):
    old = board.FindFootprintByReference("J13")
    if old.GetFPIDAsString() == FP_TB2:
        return False
    lib, name = FP_TB2.split(":")
    fp = pcbnew.FootprintLoad(os.path.join(FPDIR, lib + ".pretty"), name)
    fp.SetReference("J13")
    fp.SetValue(old.GetValue())
    fp.SetFPIDAsString(FP_TB2)
    fp.SetPath(old.GetPath())
    part = lcsc_for("J13", old.GetValue(), FP_TB2)
    fp.SetField("LCSC", part["lcsc"])
    fp.SetField("MPN", part["mpn"])
    for f in fp.GetFields():        # as on the other parts: only the reference may show on silk
        if f.GetName() in ("LCSC", "MPN", "Value"):
            f.SetVisible(False)
    fp.SetExcludedFromBOM(False)
    nets = {p.GetNumber(): p.GetNet() for p in old.Pads()}
    board.Remove(old)
    _KEEP.append(old)
    board.Add(fp)
    for p in fp.Pads():
        p.SetNet(nets[p.GetNumber()])
    return True


def main(path=PCB):
    board = pcbnew.LoadBoard(path)
    # tracks and vias to rip: everything in the area, and anything that ended on a pad of a part
    # that moves (decided before the parts move)
    moved = [p for ref in MOTION_GROUP for p in board.FindFootprintByReference(ref).Pads()]
    gone = []
    for t in list(board.GetTracks()):
        if t.GetClass() == "PCB_VIA":
            hit = inside(t.GetPosition())
        else:
            hit = inside(t.GetStart()) or inside(t.GetEnd()) or any(
                p.GetNetCode() == t.GetNetCode() and (p.HitTest(t.GetStart()) or p.HitTest(t.GetEnd()))
                for p in moved)
        if hit:
            gone.append(t)
    for t in gone:
        board.Remove(t)
        _KEEP.append(t)      # pcbnew frees a removed item twice if its wrapper dies: keep it
    # the outer GND pours go too (repair_route.py routes GND to the In1 plane as in the full
    # flow, finish_pcb.py pours, stitches and fills again)
    for z in list(board.Zones()):
        if z.GetLayer() in (pcbnew.F_Cu, pcbnew.B_Cu) and z.GetNetname() == "GND":
            board.Remove(z)
            _KEEP.append(z)
    swapped = swap_j13(board)
    fps = {f.GetReference(): f for f in board.GetFootprints()}
    for ref, (x, y, rot) in MOTION_GROUP.items():
        fp = fps[ref]
        fp.SetOrientationDegrees(0)
        fp.SetPosition(pcbnew.VECTOR2I(mm(OX + x), mm(OY + y)))
        fp.SetOrientationDegrees(rot)
    save_board(board, path)
    print(f"J13 footprint {'swapped' if swapped else 'already the terminal'}; "
          f"{len(MOTION_GROUP)} parts placed; {len(gone)} tracks / vias removed")


if __name__ == "__main__":
    main(*sys.argv[1:2])
