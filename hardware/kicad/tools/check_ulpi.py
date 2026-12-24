#!/usr/bin/env python3
"""ULPI routing check (CI): every timed ULPI line short, spread and offset from ULPI_CK bounded.

Not meander-matched: at ~6 ps/mm (L1 microstrip, er_eff ~3.3) the limits below are ~190 ps of
total spread and ~110 ps against the clock, < 1.2 % of the 16.7 ns ULPI period.  ULPI_RST is
static and not checked.  (KiCad 9.0.9 drops `length` / `skew` DRC rules when the .kicad_dru also
holds clearance rules, so the check lives here.)

Also checks the USB HS reference: no USB_HS track on B.Cu may run over the In2 +3V3 plane
(the DUT_DP crossover under DUT_DM and the J19 jumpers sit over In2 GND islands, see
tools/review_fixes.py).  Absence of +3V3 alone would also pass a void: tools/check_usb_pairs.py
checks that In2 GND copper is actually there (and the GND return vias).

usage: python3 tools/check_ulpi.py [board]      exit 1 on violation
"""
import os
import sys

import pcbnew

MAX_LEN = 40.0     # mm, each line
MAX_SPREAD = 32.0  # mm, longest - shortest
MAX_VS_CK = 18.0   # mm, |line - ULPI_CK| (about 110 ps, < 1 % of the 16.7 ns period)
PS_PER_MM = 6.06


def hs_reference(board, step=0.05):
    """mm of each USB_HS B.Cu track whose centreline lies over In2 +3V3 copper"""
    p33 = [z.GetFilledPolysList(pcbnew.In2_Cu) for z in board.Zones()
           if z.IsOnLayer(pcbnew.In2_Cu) and z.GetNetname() == "+3V3"]
    over = {}
    for t in board.GetTracks():
        if t.GetClass() == "PCB_VIA" or t.GetLayer() != pcbnew.B_Cu or t.GetNetClassName() != "USB_HS":
            continue
        a, b = t.GetStart(), t.GetEnd()
        n = max(1, int(pcbnew.ToMM(t.GetLength()) / step))
        hit = sum(any(z.Contains(pcbnew.VECTOR2I(int(a.x + (b.x - a.x) * i / n), int(a.y + (b.y - a.y) * i / n)))
                      for z in p33) for i in range(n + 1))
        over[t.GetNetname()] = over.get(t.GetNetname(), 0.0) + hit * pcbnew.ToMM(t.GetLength()) / (n + 1)
    for net, mm_ in sorted(over.items()):
        print(f"USB HS {net}: B.Cu over In2 +3V3 {mm_:.2f} mm")
    return [f"{net} runs {mm_:.2f} mm on B.Cu over the +3V3 plane" for net, mm_ in over.items() if mm_ > 0]


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "itlubs-bench.kicad_pcb")
    board = pcbnew.LoadBoard(path)
    L, V = {}, {}
    for t in board.GetTracks():
        n = t.GetNetname()
        if not n.startswith("ULPI_") or n == "ULPI_RST":
            continue
        if t.GetClass() == "PCB_VIA":
            V[n] = V.get(n, 0) + 1
        else:
            L[n] = L.get(n, 0.0) + pcbnew.ToMM(t.GetLength())
    ck = L.get("ULPI_CK", 0.0)
    bad = []
    print(f"{'net':10s} {'mm':>6s} {'vs CK':>7s} {'ps vs CK':>9s} vias")
    for n in sorted(L):
        d = L[n] - ck
        print(f"{n:10s} {L[n]:6.1f} {d:+7.1f} {d * PS_PER_MM:+9.0f} {V.get(n, 0)}")
        if L[n] > MAX_LEN:
            bad.append(f"{n} {L[n]:.1f} mm > {MAX_LEN}")
        if abs(d) > MAX_VS_CK:
            bad.append(f"{n} {d:+.1f} mm vs ULPI_CK (limit {MAX_VS_CK})")
    if len(L) != 12:
        bad.append(f"expected 12 routed ULPI nets, found {len(L)}")
    spread = max(L.values()) - min(L.values()) if L else 0
    print(f"spread {spread:.1f} mm ({spread * PS_PER_MM:.0f} ps)")
    if spread > MAX_SPREAD:
        bad.append(f"spread {spread:.1f} mm > {MAX_SPREAD}")
    bad += hs_reference(board)
    for b in bad:
        print("FAIL:", b)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
