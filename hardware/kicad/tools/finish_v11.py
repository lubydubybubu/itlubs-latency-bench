#!/usr/bin/env python3
"""v1.1 last board step (after finish_pcb.py and review_fixes.py): USB HS pairs at 0.29 / 0.16 mm.

hardware/sim/usb_impedance.py (2D field solver, JLC04161H-7628 L1 over In1 GND, LPI mask) gives
93.1 ohm for the v1.0 geometry 0.28 / 0.17 mm and 90.4 ohm for 0.29 / 0.16 mm at the same
0.45 mm centre pitch, so every USB_HS track drawn at the old pair width grows by 0.01 mm on its
own centreline: no track moves, the pair gap shrinks to 0.16 mm.  The pours are refilled.

usage: python3 tools/finish_v11.py [board]
"""
import os
import sys

import pcbnew

HERE = os.path.dirname(os.path.abspath(__file__))
KDIR = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from kicad_io import save_board  # noqa: E402

PCB = os.path.join(KDIR, "itlubs-bench.kicad_pcb")
OLD, NEW = 0.28, 0.29


def main(path=PCB):
    board = pcbnew.LoadBoard(path)
    n = 0
    for t in board.GetTracks():
        if t.GetClass() == "PCB_VIA" or t.GetNetClassName() != "USB_HS":
            continue
        if abs(pcbnew.ToMM(t.GetWidth()) - OLD) < 1e-4:
            t.SetWidth(pcbnew.FromMM(NEW))
            n += 1
    print(f"USB_HS: {n} track(s) {OLD} -> {NEW} mm")
    pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    save_board(board, path)


if __name__ == "__main__":
    main(*sys.argv[1:2])
