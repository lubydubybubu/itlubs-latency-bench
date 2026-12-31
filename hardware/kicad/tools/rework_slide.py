#!/usr/bin/env python3
"""v1.1 rework: slide-start input J21 (end-to-end sensor latency, hardware/README.md 3.8).

New parts (gen_schematic.slide_start_input): J21 KF128-5.08 terminal (SIG, GND) on the bottom
edge left of the CLICK/KEY terminal J7, same orientation and edge trim as J7 / J8 / J13; its ESD
diode D23 and the 4.7k pull-up R88 next to the SIG pin; the 1k series resistor R89 and the
100 pF capacitor C68 next to the H743 PA1 pin (U2 pin 23, TIM2_CH2), so the long run is the
slow, pulled-up SLIDE_EXT side and the capture pin sees a short RC.  U2 pin 23 goes from
unconnected to SLIDE.

Tracks and vias of the routed board that the new courtyards overlap are removed; repair_route.py
routes every open connection again.  Nothing else (ULPI, USB pairs, solenoid loop) is touched.

usage (from hardware/kicad, after gen_schematic.py; once):
    python3 tools/rework_slide.py && python3 tools/repair_route.py
    python3 tools/finish_pcb.py && python3 tools/review_fixes.py && python3 tools/finish_v11.py
"""
import math
import os
import sys

import pcbnew

HERE = os.path.dirname(os.path.abspath(__file__))
KDIR = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from kicad_io import H, save_board  # noqa: E402
from rework_refdev import P, add_footprints, courtyard, hit, local, rip  # noqa: E402

PCB = os.path.join(KDIR, "itlubs-bench.kicad_pcb")
J21_AT = (22.0, H - 5.2, 180)      # SIG (pin 1) x 22.0, GND (pin 2) x 16.92; J7 is at x 44 / 38.92


def place(board, new, padnet):
    fps = {f.GetReference(): f for f in board.GetFootprints()}

    def put(ref, x, y, rot):
        fp = fps[ref]
        fp.SetOrientationDegrees(0)
        fp.SetPosition(P(x, y))
        fp.SetOrientationDegrees(rot)

    put("J21", *J21_AT)
    occ = [courtyard(f, 0.05) for f in board.GetFootprints() if f.GetReference() not in new or
           f.GetReference() == "J21"]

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
                    if b[0] > 0.3 and b[3] < H - 0.3 and not any(hit(b, o) for o in occ):
                        occ.append(b)
                        return x, y, rot
            r += 0.15
        raise SystemExit(f"no spot for {ref} near ({tx:.1f}, {ty:.1f})")

    def by(*want):
        return [r for r in new if all(w in {padnet.get((r, p.GetNumber())) for p in fps[r].Pads()} for w in want)][0]

    def pad_xy(ref, num):
        return local([p for p in fps[ref].Pads() if p.GetNumber() == num][0].GetPosition())

    sx, sy = pad_xy("J21", "1")
    out = {}
    # in the free strip between J21 and JP6 / J7, below the pin labels' row
    out["D23"] = spiral(by("/Closers/SLIDE_EXT", "GND"), sx + 5.6, sy - 3.0, (90, 0), maxr=3.0)
    out["R88"] = spiral(by("/Closers/SLIDE_EXT", "+3V3"), sx + 5.6, sy - 0.2, (90, 0), maxr=3.0)
    px, py = pad_xy("U2", "23")
    out["R89"] = spiral(by("/Closers/SLIDE_EXT", "SLIDE"), px - 3.2, py, (0, 180))
    out["C68"] = spiral(by("SLIDE", "GND"), px - 3.2, py + 1.6, (0, 180))
    return out


def main():
    board = pcbnew.LoadBoard(PCB)
    new, changed, padnet = add_footprints(board)
    if not new:
        raise SystemExit("no new parts: rework already applied?")
    print("new:", " ".join(new))
    for c in changed:
        print("  pad net change:", *c)
    spots = place(board, new, padnet)
    for ref, s in spots.items():
        print(f"  {ref} at ({s[0]:.2f}, {s[1]:.2f}) rot {s[2]}")
    print(f"ripped {rip(board, new)} track(s) / via(s) under the new parts")
    tb = board.GetTitleBlock()
    tb.SetComment(1, "v1.1: slide-start input J21 -> PA1 TIM2_CH2 (rework_slide.py)")
    save_board(board, PCB)


if __name__ == "__main__":
    main()
