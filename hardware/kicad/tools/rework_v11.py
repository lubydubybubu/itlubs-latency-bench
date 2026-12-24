#!/usr/bin/env python3
"""v1.1 optimisation pass, step 1 of the rebuild from the routed v0.9 board.

v1.1 changes no function: it shrinks the board (the reference-device strip is 13 mm instead of
22 mm, U27 moves into the free top-left corner of the v0.9 area, see build_pcb.REFDEV) and cuts the
JLC assembly cost (fewer extended part types, see parts.py).  This script prepares the v0.9 board
before rework_refdev.py adds the reference device:

  * SW1 (PC13 user button, extended part TL3342) and its 10k pull-up R7 go: the firmware never read
    PC13.  Their tracks and vias (net /MCU/BTN, and GND stubs that end on SW1's pads) go with them.
  * The edge-mounted connectors (USB-C J4, USB-A J6, jack J1, terminal blocks) become the
    edge-trimmed copies in itlubs.pretty (tools/edge_footprints.py): silk inside the board edge.
  * Value and LCSC / MPN fields of every footprint follow the schematic netlist and parts.py
    (v1.1: basic LEDs, preferred-extended TVS / BAT54S, one 150 uF 25 V bulk part).

usage (from hardware/kicad, after gen_schematic.py):
    git show ea3cc63:hardware/kicad/itlubs-bench.kicad_pcb > itlubs-bench.kicad_pcb
    python3 tools/rework_v11.py && python3 tools/rework_refdev.py && python3 tools/repair_route.py
    python3 tools/finish_pcb.py && python3 tools/review_fixes.py && python3 tools/finish_v11.py
    after a parts.py change only: python3 tools/rework_v11.py --fields-only
"""
import os
import sys

import pcbnew

HERE = os.path.dirname(os.path.abspath(__file__))
KDIR = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from build_pcb import export_netlist, fp_libdir  # noqa: E402
from kicad_io import save_board  # noqa: E402
from parts import lcsc_for  # noqa: E402

PCB = os.path.join(KDIR, "itlubs-bench.kicad_pcb")
DROP = ("SW1", "R7")
T = pcbnew.ToMM
_KEEP = []      # removed items stay referenced (pcbnew Remove() from SWIG frees them otherwise)


def drop_parts(board):
    """remove DROP footprints, every track / via of nets that only served them, and the GND / +3V3
    stubs left dangling where their pads were"""
    gone = [f for f in (board.FindFootprintByReference(r) for r in DROP) if f is not None]
    if not gone:
        return 0, 0
    pads = [p for f in gone for p in f.Pads()]
    dead = {p.GetNetname() for p in pads if p.GetNetname() not in ("", "GND", "+3V3")}
    kill = [t for t in board.GetTracks() if t.GetNetname() in dead]
    for t in kill:
        board.Remove(t)
        _KEEP.append(t)
    for f in gone:
        board.Remove(f)
        _KEEP.append(f)
    n = len(kill)
    # then: tracks with a free end (no pad, track or via of the same net there), repeatedly
    while True:
        ends = {}
        for t in board.GetTracks():
            pts = [t.GetPosition()] if t.GetClass() == "PCB_VIA" else [t.GetStart(), t.GetEnd()]
            for q in pts:
                ends.setdefault((t.GetNetCode(), q.x, q.y), []).append(t)
        free = []
        for t in board.GetTracks():
            if t.GetClass() == "PCB_VIA" or t.GetNetname() not in ("GND", "+3V3"):
                continue
            for q in (t.GetStart(), t.GetEnd()):
                if len(ends[(t.GetNetCode(), q.x, q.y)]) > 1:
                    continue
                if any(p.GetNetCode() == t.GetNetCode() and p.HitTest(q) for f in board.GetFootprints()
                       for p in f.Pads()):
                    continue
                if any(p.HitTest(q) for p in pads):
                    free.append(t)
                    break
        if not free:
            break
        for t in free:
            board.Remove(t)
            _KEEP.append(t)
            pads.append(_PointPad(t))
        n += len(free)
    return len(gone), n


class _PointPad:
    """the far end of a removed stub becomes a 'removed pad' spot, so the chain is followed"""
    def __init__(self, t):
        self.pts = [t.GetStart(), t.GetEnd()]

    def HitTest(self, q):
        return any(abs(q.x - p.x) < 1000 and abs(q.y - p.y) < 1000 for p in self.pts)


def swap_footprints(board):
    """footprints whose library id changed in the schematic (v1.1: edge-trimmed connector copies in
    itlubs.pretty) are replaced in place: same spot, rotation, nets (pad by pad position), fields"""
    tmp = os.path.join(os.environ.get("TMPDIR", "/tmp"), "itlubs-net-v11.xml")
    comps, _ = export_netlist(tmp)
    out = []
    for old in list(board.GetFootprints()):
        c = comps.get(old.GetReference())
        if c is None or not c["fp"] or old.GetFPIDAsString() == c["fp"]:
            continue
        lib, name = c["fp"].split(":")
        new = pcbnew.FootprintLoad(fp_libdir(lib), name)
        if new is None:
            raise SystemExit(f"footprint {c['fp']} not found")
        _KEEP.append(new)
        new.SetFPIDAsString(c["fp"])
        new.SetPosition(old.GetPosition())
        new.SetOrientation(old.GetOrientation())
        new.SetReference(old.GetReference())
        new.SetValue(old.GetValue())
        new.SetPath(old.GetPath())
        new.SetLocked(old.IsLocked())
        new.SetExcludedFromBOM(old.IsExcludedFromBOM())
        new.SetDNP(old.IsDNP())
        for f in old.GetFields():
            if f.GetName() not in ("Reference", "Value", "Footprint", "Datasheet", "Description"):
                new.SetField(f.GetName(), f.GetText())
                new.GetFieldByName(f.GetName()).SetVisible(False)
        new.Value().SetVisible(False)
        olds = list(old.Pads())
        for p in new.Pads():
            same = [o for o in olds if o.GetNumber() == p.GetNumber()] or olds
            q = min(same, key=lambda o: (o.GetPosition() - p.GetPosition()).EuclideanNorm())
            if (q.GetPosition() - p.GetPosition()).EuclideanNorm() > 1000 or q.GetNumber() != p.GetNumber():
                raise SystemExit(f"{old.GetReference()}: pad {p.GetNumber()} has no counterpart")
            p.SetNet(q.GetNet())
        board.Remove(old)
        _KEEP.append(old)
        board.Add(new)
        out.append(f"{new.GetReference()}: {old.GetFPIDAsString()} -> {c['fp']}")
    return out


def sync_fields(board):
    tmp = os.path.join(os.environ.get("TMPDIR", "/tmp"), "itlubs-net-v11.xml")
    comps, _ = export_netlist(tmp)
    out = []
    for f in board.GetFootprints():
        ref = f.GetReference()
        c = comps.get(ref)
        if c is None:
            continue
        if f.GetValue() != c["value"]:
            out.append(f"{ref}: value {f.GetValue()} -> {c['value']}")
            f.SetValue(c["value"])
        part = lcsc_for(ref, c["value"], c["fp"])
        for key in ("LCSC", "MPN"):
            v = part.get(key.lower())
            old = f.GetFieldText(key) if f.HasField(key) else None
            if v and old != v:
                out.append(f"{ref}: {key} {old} -> {v}")
                f.SetField(key, v)
                f.GetFieldByName(key).SetVisible(False)
    return out


def main(path=PCB, fields_only=False):
    board = pcbnew.LoadBoard(path)
    if fields_only:  # refresh Value / LCSC / MPN on the finished board after a parts.py change
        for line in sync_fields(board):
            print(" ", line)
        save_board(board, path)
        return
    if board.FindFootprintByReference("U27") is not None:
        raise SystemExit("run this on the v0.9 board (U27 is already on it)")
    n_fp, n_tr = drop_parts(board)
    print(f"removed {n_fp} footprints ({', '.join(DROP)}) and {n_tr} tracks / vias")
    for line in swap_footprints(board):
        print(" ", line)
    for line in sync_fields(board):
        print(" ", line)
    save_board(board, path)


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if a != "--fields-only"]
    main(*args[:1], fields_only="--fields-only" in sys.argv)
