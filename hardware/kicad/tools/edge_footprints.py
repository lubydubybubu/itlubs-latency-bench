#!/usr/bin/env python3
"""Edge-trimmed copies of the edge-mounted connector footprints (project library itlubs.pretty).

The USB-C, USB-A, barrel-jack and 5.08 mm terminal-block footprints overhang the board edge, and
their silk outline runs along or past it (v1.0: 18 silk_edge_clearance warnings; JLC cuts that silk
off).  v1.1 uses copies of the KiCad library footprints whose silk lines stop SILK_EDGE inside the
edge for the way each connector sits on this board (opening / wire entry facing the edge).  Pads,
courtyard, fab layer and 3D model are the KiCad originals, so the board footprints still match
their library copy (no lib_footprint_mismatch).

The trim is taken from a reference instance on the board (its position and rotation against the
outline); every instance of the same footprint sits the same way against its edge.

usage (from hardware/kicad, on a placed board; writes itlubs.pretty/):
    python3 tools/edge_footprints.py [board]
"""
import os
import sys

import pcbnew

HERE = os.path.dirname(os.path.abspath(__file__))
KDIR = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from finish_pcb import SILK_EDGE, _clip  # noqa: E402
from kicad_io import H, OX, OY, W, Y0  # noqa: E402

PCB = os.path.join(KDIR, "itlubs-bench.kicad_pcb")
LIB = os.path.join(KDIR, "itlubs.pretty")
LIBNAME = "itlubs"
FPDIR = os.environ.get("KICAD9_FOOTPRINT_DIR", "/usr/share/kicad/footprints")
SUFFIX = "_EdgeTrim"
# KiCad footprint -> reference instance on this board
EDGE = {
    "Connector_USB:USB_C_Receptacle_HRO_TYPE-C-31-M-12": "J4",
    "Connector_USB:USB_A_Molex_67643_Horizontal": "J6",
    "Connector_BarrelJack:BarrelJack_CUI_PJ-063AH_Horizontal": "J1",
    "TerminalBlock_Phoenix:TerminalBlock_Phoenix_MKDS-1,5-2-5.08_1x02_P5.08mm_Horizontal": "J7",
}


def trimmed_id(fpid):
    return f"{LIBNAME}:{fpid.split(':')[1]}{SUFFIX}"


def trim(fp):
    """clip fp's silk lines (board coordinates) to the outline inset by SILK_EDGE; returns count"""
    mm, T = pcbnew.FromMM, pcbnew.ToMM
    n = 0
    for g in list(fp.GraphicalItems()):
        if g.GetClass() != "PCB_SHAPE" or g.GetLayer() not in (pcbnew.F_SilkS, pcbnew.B_SilkS) \
                or g.GetShape() != pcbnew.SHAPE_T_SEGMENT:
            continue
        m = SILK_EDGE + T(g.GetWidth()) / 2
        a = (T(g.GetStart().x) - OX, T(g.GetStart().y) - OY)
        e = (T(g.GetEnd().x) - OX, T(g.GetEnd().y) - OY)
        c = _clip(a, e, (m, Y0 + m, W - m, H - m))
        if c is None:
            fp.Remove(g)
            n += 1
        elif c != (a, e):
            g.SetStart(pcbnew.VECTOR2I(mm(OX + c[0][0]), mm(OY + c[0][1])))
            g.SetEnd(pcbnew.VECTOR2I(mm(OX + c[1][0]), mm(OY + c[1][1])))
            n += 1
    return n


def one(path, fpid):
    board = pcbnew.LoadBoard(path)
    os.makedirs(LIB, exist_ok=True)
    io = pcbnew.PCB_IO_KICAD_SEXPR()
    ref = EDGE[fpid]
    inst = board.FindFootprintByReference(ref)
    lib, name = fpid.split(":")
    fp = io.FootprintLoad(os.path.join(FPDIR, lib + ".pretty"), name)
    fp.SetPosition(inst.GetPosition())
    fp.SetOrientation(inst.GetOrientation())
    n = trim(fp)
    fp.SetOrientationDegrees(0)
    fp.SetPosition(pcbnew.VECTOR2I(0, 0))
    new = name + SUFFIX
    fp.SetFPIDAsString(f"{LIBNAME}:{new}")
    fp.SetLibDescription((fp.GetLibDescription() or "") +
                         " (itlubs-bench: silk trimmed at the board edge, pads / courtyard unchanged)")
    fp.SetValue(new)
    io.FootprintSave(LIB, fp)
    print(f"{LIBNAME}:{new}  <- {fpid} ({n} silk line(s) trimmed, reference {ref})")


def main(path=PCB):
    # one process per footprint: pcbnew's SWIG wrappers lose the FOOTPRINT type after a few
    # library loads in one process
    import subprocess
    for fpid in EDGE:
        subprocess.run([sys.executable, os.path.abspath(__file__), "--one", path, fpid], check=True)


if __name__ == "__main__":
    if sys.argv[1:2] == ["--one"]:
        one(sys.argv[2], sys.argv[3])
    else:
        main(*sys.argv[1:2])
