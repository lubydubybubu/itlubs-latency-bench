#!/usr/bin/env python3
"""v0.8 rev B: 2-pin closer terminals on the routed board, in place (no re-route).

The schematic (gen_schematic.py) changed J7-J10 from 3-pin (A, B, G) to 2-pin (A, B) terminal
blocks and added the open solder jumpers JP6-JP9 (B=GND).  A full re-route through
route_pcb.py gives a different Freerouting result each run (and, in the runs tried, a ULPI bus
that fails check_ulpi.py), so this pass edits the routed v0.8 board instead:

1. J7-J10: the 3-pin footprint is replaced by the 2-pin one at the same origin and rotation.
   Pin 1 (A) and pin 2 (B) keep their positions, so every A / B track still lands on its pad;
   pin 3 (G) was a GND pad tied to the pours only (no tracks), so nothing is left dangling.
2. JP6-JP9: placed left of each block (where pin 3 was) at the first spot clear of copper and
   courtyards, then joined to CHn_B and GND by repair_route.py (run afterwards).
3. Value / footprint / LCSC / MPN fields and the schematic link (path) follow the netlist.

Idempotent: on a board that already has the 2-pin blocks and JP6-JP9 it changes nothing.

usage: python3 tools/closer_terminals.py [board]     (then repair_route.py, silk, review_fixes)
"""
import os
import sys

import pcbnew

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from build_pcb import FPDIR, FIXED, OX, OY, export_netlist  # noqa: E402
from kicad_io import save_board  # noqa: E402
from parts import lcsc_for  # noqa: E402

PCB = os.path.join(os.path.dirname(HERE), "itlubs-bench.kicad_pcb")
mm = pcbnew.FromMM
T = pcbnew.ToMM
TERMS = ("J7", "J8", "J9", "J10")
JPS = ("JP6", "JP7", "JP8", "JP9")
CLR = 0.35          # copper to other-net copper while choosing a jumper spot (Closer class 0.3)


def rect(bb, grow=0.0):
    return (T(bb.GetX()) - OX - grow, T(bb.GetY()) - OY - grow,
            T(bb.GetRight()) - OX + grow, T(bb.GetBottom()) - OY + grow)


def overlap(a, b):
    return a[0] < b[2] and a[2] > b[0] and a[1] < b[3] and a[3] > b[1]


_PROTO = {}


def seg_rect(a, b, r):
    """distance from segment a-b (F.Cu track or via) to the axis-aligned rectangle r"""
    def pt(x, y):
        dx = max(r[0] - x, 0, x - r[2])
        dy = max(r[1] - y, 0, y - r[3])
        return (dx * dx + dy * dy) ** 0.5
    n = max(1, int(((b[0] - a[0]) ** 2 + (b[1] - a[1]) ** 2) ** 0.5 / 0.05))
    return min(pt(a[0] + (b[0] - a[0]) * k / n, a[1] + (b[1] - a[1]) * k / n) for k in range(n + 1))


def load_fp(fpid):
    """a fresh copy of a library footprint: each library part is loaded once and copied (a
    repeated pcbnew.FootprintLoad() of the same part comes back as an unwrapped SwigPyObject)"""
    if fpid not in _PROTO:
        lib, name = fpid.split(":")
        fp = pcbnew.FootprintLoad(os.path.join(FPDIR, lib + ".pretty"), name)
        if fp is None:
            raise SystemExit(f"missing footprint {fpid}")
        _PROTO[fpid] = fp
    fp = _PROTO[fpid].Duplicate()      # Duplicate(): new UUIDs for the part and its pads
    if not isinstance(fp, pcbnew.FOOTPRINT):
        fp = fp.Cast()
    fp.SetFPIDAsString(fpid)
    return fp


def set_fields(fp, ref, c):
    # the symbols are all "in BOM" (gen_schematic.py); the solder-jumper library footprint says
    # "exclude from BOM", which DRC parity reports.  make_fab.py leaves the bare pads out itself
    fp.SetExcludedFromBOM(False)
    fp.SetReference(ref)
    fp.SetValue(c["value"])
    fp.SetPath(pcbnew.KIID_PATH(c["path"]))
    part = lcsc_for(ref, c["value"], c["fp"])
    for k, v in (("LCSC", part.get("lcsc")), ("MPN", part.get("mpn"))):
        if v:
            fp.SetField(k, v)
        elif fp.HasField(k):
            fp.RemoveField(k)
    # like every other part: only the reference is shown, value / LCSC / MPN stay hidden
    for f in fp.GetFields():
        if f.GetName() != "Reference":
            f.SetVisible(False)


def main(path=PCB):
    tmp = os.path.join(os.environ.get("TMPDIR", "/tmp"), "itlubs-net-ct.xml")
    comps, padnet = export_netlist(tmp)
    # every new footprint is made up front, before the board is touched: once parts have been
    # removed from a board, later Duplicate() / FootprintLoad() results come back unwrapped
    new = {ref: load_fp(comps[ref]["fp"]) for ref in TERMS + JPS}
    b = pcbnew.LoadBoard(path)
    removed = []
    changed = 0
    # ------------------------------------------------------------ 1. terminals
    for ref in TERMS:
        old = b.FindFootprintByReference(ref)
        c = comps[ref]
        if old.GetFPIDAsString() == c["fp"] and len(old.Pads()) == 2:
            continue
        pos, rot = old.GetPosition(), old.GetOrientationDegrees()
        fp = new[ref]
        set_fields(fp, ref, c)
        fp.SetOrientationDegrees(0)
        fp.SetPosition(pos)
        fp.SetOrientationDegrees(rot)
        # keep the reference / value text placement of the old part
        fp.Reference().SetPosition(old.Reference().GetPosition())
        fp.Reference().SetLayer(old.Reference().GetLayer())
        b.Remove(old)
        removed.append(old)      # keep the wrapper alive: letting Python free it corrupts later SWIG calls
        b.Add(fp)
        for p in fp.Pads():
            p.SetNet(b.FindNet(padnet[(ref, p.GetNumber())]))
        changed += 1
        print(f"  {ref}: {c['fp'].split(':')[1]}, pins {[(p.GetNumber(), p.GetNetname()) for p in fp.Pads()]}")

    # ------------------------------------------------------------ 2. jumpers
    def obstacles(skip_ref):
        cop, crt = [], []
        for f in b.GetFootprints():
            if f.GetReference() == skip_ref:
                continue
            cy = f.GetCourtyard(pcbnew.F_CrtYd)
            if cy.OutlineCount():
                crt.append(rect(cy.BBox()))
            for p in f.Pads():
                cop.append((rect(p.GetBoundingBox(), CLR), p.GetNetname()))
        segs = []
        for t in b.GetTracks():
            if t.GetClass() == "PCB_VIA":
                v = t.GetPosition()
                q = (T(v.x) - OX, T(v.y) - OY)
                segs.append((q, q, T(t.GetWidth(pcbnew.F_Cu)) / 2, t.GetNetname()))
            elif t.GetLayer() == pcbnew.F_Cu:
                a_, b_ = t.GetStart(), t.GetEnd()
                segs.append(((T(a_.x) - OX, T(a_.y) - OY), (T(b_.x) - OX, T(b_.y) - OY), T(t.GetWidth()) / 2,
                             t.GetNetname()))
        return cop, crt, segs

    for jp, term in zip(JPS, TERMS):
        if b.FindFootprintByReference(jp) is not None:
            continue
        c = comps[jp]
        fp = new[jp]
        set_fields(fp, jp, c)
        b.Add(fp)
        for p in fp.Pads():
            p.SetNet(b.FindNet(padnet[(jp, p.GetNumber())]))
        cop, crt, segs = obstacles(jp)
        t = b.FindFootprintByReference(term).GetPosition()
        tx, ty = T(t.x) - OX, T(t.y) - OY          # terminal pin 1 (A)
        x0, y0, _ = FIXED[jp]
        # nearest free spot to the planned one (build_pcb.FIXED: where pin 3 was)
        cands = sorted(((x0 + 0.25 * i, y0 - 0.25 * j) for i in range(-40, 41) for j in range(-4, 41)),
                       key=lambda q: (q[0] - x0) ** 2 + (q[1] - y0) ** 2)
        best = None
        for (x, y) in cands:
            for rot in (90, 0):
                fp.SetOrientationDegrees(0)
                fp.SetPosition(pcbnew.VECTOR2I(mm(OX + x), mm(OY + y)))
                fp.SetOrientationDegrees(rot)
                cy = rect(fp.GetCourtyard(pcbnew.F_CrtYd).BBox())
                if cy[0] < 0.5 or cy[1] < 0.5 or cy[2] > 99.5 or cy[3] > 99.5:
                    continue
                if any(overlap(cy, q) for q in crt):
                    continue
                if any(overlap(rect(p.GetBoundingBox()), o) for p in fp.Pads() for o, n in cop if n != p.GetNetname()):
                    continue
                if any(seg_rect(a_, b_, rect(p.GetBoundingBox())) < hw + CLR for p in fp.Pads()
                       for a_, b_, hw, n in segs if n != p.GetNetname()):
                    continue
                best = (x, y, rot)
                break
            if best:
                break
        if best is None:
            raise SystemExit(f"no spot for {jp} near ({x0}, {y0})")
        print(f"  {jp}: ({best[0]:.2f}, {best[1]:.2f}) rot {best[2]} (terminal {term} A at {tx:.2f})")
        changed += 1
    if changed:
        save_board(b, path)
    print(f"closer terminals: {changed} change(s)")
    return changed


if __name__ == "__main__":
    main(*sys.argv[1:2])
