#!/usr/bin/env python3
"""v1.0 review fix: R87 (10k, 0402) pulls the reference MCU's BOOT1 (U27 PB2, pin 28) to GND.

PB2 was a no-connect.  With JP7 fitted (BOOT0 high) a floating BOOT1 can sample high and select
SRAM boot instead of the system bootloader, so the UART recovery in firmware/refdev/README.md
could fail after a power cycle.  Normal flash boot (BOOT0 low) is unaffected.

R87 sits horizontally just left of U27 pin 28, in the free strip between C56 and C58: pin 1
(REF_BOOT1) runs straight into the pin 28 pad, pin 2 drops to a new GND via.  Nothing else of
the routing is touched; the outer zones are refilled.

usage (from hardware/kicad, after gen_schematic.py and rework_refdev.py):
    python3 tools/rework_refdev_boot1.py
"""
import os
import sys

import pcbnew

HERE = os.path.dirname(os.path.abspath(__file__))
KDIR = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from build_pcb import FPDIR  # noqa: E402
from kicad_io import save_board  # noqa: E402
from parts import lcsc_for  # noqa: E402
from rework_closer_r76 import P, sch_path as _sch_path, track  # noqa: E402

PCB = os.path.join(KDIR, "itlubs-bench.kicad_pcb")
SCH = os.path.join(KDIR, "refdev.kicad_sch")
FP_R0402 = "Resistor_SMD:R_0402_1005Metric"
REF, VALUE = "R87", "10k"
BOOT1 = "/Reference device/REF_BOOT1"
mm = pcbnew.FromMM
T = pcbnew.ToMM
# absolute board coordinates (mm)
R_AT = (149.2, 63.25)
VIA_AT = (148.1, 63.95)


def sch_path(ref):
    import rework_closer_r76
    rework_closer_r76.SCH = SCH
    return _sch_path(ref)


def main(path=PCB):
    board = pcbnew.LoadBoard(path)
    if board.FindFootprintByReference(REF):
        print(f"{REF} already on the board")
        return
    net = board.FindNet(BOOT1)
    if net is None:
        board.Add(pcbnew.NETINFO_ITEM(board, BOOT1))
        net = board.FindNet(BOOT1)
    gnd = board.FindNet("GND")
    u27 = board.FindFootprintByReference("U27")
    p28 = [p for p in u27.Pads() if p.GetNumber() == "28"][0]
    assert p28.GetNetname().startswith("unconnected-") or p28.GetNetname() == BOOT1, p28.GetNetname()
    p28.SetNet(net)

    lib, name = FP_R0402.split(":")
    fp = pcbnew.FootprintLoad(os.path.join(FPDIR, lib + ".pretty"), name)
    fp.SetReference(REF)
    fp.SetValue(VALUE)
    fp.SetFPIDAsString(FP_R0402)
    fp.SetPath(pcbnew.KIID_PATH(sch_path(REF)))
    part = lcsc_for(REF, VALUE, FP_R0402)
    assert part["lcsc"], "no LCSC part for 10k 0402"
    fp.SetField("LCSC", part["lcsc"])
    fp.SetField("MPN", part["mpn"])
    for f in fp.GetFields():
        if f.GetName() in ("LCSC", "MPN", "Value"):
            f.SetVisible(False)
    fp.Reference().SetVisible(False)
    board.Add(fp)
    fp.SetPosition(P(R_AT))
    fp.SetOrientationDegrees(180)            # pin 1 (REF_BOOT1) towards U27, pin 2 (GND) away
    pads = {p.GetNumber(): p for p in fp.Pads()}
    pads["1"].SetNet(net)
    pads["2"].SetNet(gnd)
    a = (T(pads["1"].GetPosition().x), T(pads["1"].GetPosition().y))
    g = (T(pads["2"].GetPosition().x), T(pads["2"].GetPosition().y))
    assert a[0] > g[0], (a, g)

    track(board, a, (T(p28.GetPosition().x), T(p28.GetPosition().y)), net, 0.2)
    v = pcbnew.PCB_VIA(board)
    v.SetPosition(P(VIA_AT))
    v.SetWidth(mm(0.45))
    v.SetDrill(mm(0.3))
    v.SetNet(gnd)
    board.Add(v)
    track(board, g, (g[0], VIA_AT[1]), gnd, 0.25)
    track(board, (g[0], VIA_AT[1]), VIA_AT, gnd, 0.25)

    filler = pcbnew.ZONE_FILLER(board)
    filler.Fill(board.Zones())
    save_board(board, path)
    print(f"{REF} at {R_AT}: pin 1 {a} -> U27 pin 28, pin 2 {g} -> GND via {VIA_AT}; zones refilled")


if __name__ == "__main__":
    main(*sys.argv[1:2])
