#!/usr/bin/env python3
"""Via-in-pad check (CI): no via may overlap an SMD pad.

An open via in a pad wicks solder away from the joint, so every via is dog-boned off its pad
(tools/review_fixes.py).  ALLOW lists the (reference, pad) pairs where vias in the pad are
intended: the USB3300 exposed pad (U8 pad 33, four GND vias to In1).  Those vias need the
fab's filled-and-capped via process (JLCPCB "via-in-pad"), see README 6.8 and
fab/FAB-NOTES.txt.

usage: python3 tools/check_via_in_pad.py [board]      exit 1 on violation
"""
import os
import sys

import pcbnew

ALLOW = {("U8", "33")}


def via_pad_overlaps(board, via=None, margin=0, pads=None):
    """(via, pad) pairs where a via's copper (plus `margin`, IU) overlaps an SMD pad on a layer
    both have.  With `via`, only that via (it need not be on the board)."""
    if pads is None:
        pads = [p for fp in board.GetFootprints() for p in fp.Pads() if p.GetAttribute() == pcbnew.PAD_ATTRIB_SMD]
    vias = [via] if via is not None else [t for t in board.GetTracks() if t.GetClass() == "PCB_VIA"]
    out = []
    for v in vias:
        c = pcbnew.VECTOR2I(v.GetPosition())
        r = v.GetWidth(pcbnew.F_Cu) // 2 + margin
        for p in pads:
            layers = [l for l in (pcbnew.F_Cu, pcbnew.B_Cu) if p.IsOnLayer(l) and v.IsOnLayer(l)]
            if not layers:
                continue
            bb = p.GetBoundingBox()      # keep the box: Inflate() on a temporary returns a dangling ref
            bb.Inflate(r)
            if not bb.Contains(c):
                continue
            if any(p.GetEffectivePolygon(l, pcbnew.ERROR_INSIDE).Collide(c, r) for l in layers):
                out.append((v, p))
    return out


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "itlubs-bench.kicad_pcb")
    board = pcbnew.LoadBoard(path)
    bad = allowed = 0
    for v, p in via_pad_overlaps(board):
        ref, num = p.GetParentFootprint().GetReference(), p.GetNumber()
        ok = (ref, num) in ALLOW
        allowed += ok
        bad += not ok
        c = v.GetPosition()
        print(f"{'allowed' if ok else 'FAIL'}: via {v.GetNetname()} at ({pcbnew.ToMM(c.x):.3f}, {pcbnew.ToMM(c.y):.3f}) "
              f"overlaps {ref} pad {num} ({p.GetNetname()})")
    print(f"{bad} via(s) overlap SMD pads, {allowed} allowed ({', '.join(f'{r}.{n}' for r, n in sorted(ALLOW))})")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
