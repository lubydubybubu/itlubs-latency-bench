#!/usr/bin/env python3
"""Rework of the routed v0.9 board: R76 (18R, 0402) in series with the closer switch.

TMUX1101 U9 pin 1 (S1) moves from CH1_A to the new net CL1_S, and R76 joins CL1_S to CH1_A
(hardware/sim, closer study: limits the discharge of a DUT debounce capacitor to < 300 mA).
J7, the ESD diode D5, the SENSE1 divider R25, the scope tap R70 and U10 stay on CH1_A.

Only the copper around U9 pin 1 changes: the two F.Cu stubs into U9 pin 1 and the CH1_A via
next to it are removed, the via moves 0.13 mm left (short B.Cu jog from the J7 track), the via
joins R70 pin 1 directly, and R76 sits in the free gap between R70 and R28 above U9.  ULPI, USB
and the solenoid loop are not touched.  The outer zones are refilled.

usage (from hardware/kicad, after gen_schematic.py):
    python3 tools/rework_closer_r76.py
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

PCB = os.path.join(KDIR, "itlubs-bench.kicad_pcb")
SCH = os.path.join(KDIR, "closers.kicad_sch")
FP_R0402 = "Resistor_SMD:R_0402_1005Metric"
mm = pcbnew.FromMM
T = pcbnew.ToMM
_KEEP = []

CH1_A = "/Closers/CH1_A"
CL1_S = "/Closers/CL1_S"
# absolute board coordinates (mm)
OLD_VIA = (141.1288, 121.7104)
NEW_VIA = (141.0, 121.72)
R76_AT = (141.8, 120.0)
R70_P1 = (140.05, 121.025)
U9_P1_EDGE = (141.45, 122.65)      # inside U9 pad 1, at its inner end


def P(xy):
    return pcbnew.VECTOR2I(mm(xy[0]), mm(xy[1]))


def near(a, xy, tol=0.02):
    return abs(T(a.x) - xy[0]) < tol and abs(T(a.y) - xy[1]) < tol


def track(board, a, b, net, width, layer=pcbnew.F_Cu):
    t = pcbnew.PCB_TRACK(board)
    t.SetStart(P(a))
    t.SetEnd(P(b))
    t.SetWidth(mm(width))
    t.SetLayer(layer)
    t.SetNet(net)
    board.Add(t)


def sch_path(ref):
    """KIID path of the R76 symbol, as the other footprints carry it (sheet instance + symbol)."""
    txt = open(SCH).read()
    i = txt.index(f'(property "Reference" "{ref}"')
    j = txt.rfind("(symbol (lib_id", 0, i)
    sym_uuid = txt[txt.index('(uuid "', j) + 7:][:36]
    k = txt.index('(path "', i) + 7
    sheet = txt[k:txt.index('"', k)]
    return f"{sheet}/{sym_uuid}"


def main(path=PCB):
    board = pcbnew.LoadBoard(path)
    if board.FindFootprintByReference("R76"):
        print("R76 already on the board")
        return
    a_net = board.FindNet(CH1_A)
    s_net = pcbnew.NETINFO_ITEM(board, CL1_S)
    board.Add(s_net)
    s_net = board.FindNet(CL1_S)
    u9 = board.FindFootprintByReference("U9")
    p1 = [p for p in u9.Pads() if p.GetNumber() == "1"][0]

    # rip the CH1_A copper that ends on U9 pin 1, and the via beside it
    gone = []
    for t in list(board.GetTracks()):
        if t.GetNetname() != CH1_A:
            continue
        if t.GetClass() == "PCB_VIA":
            if near(t.GetPosition(), OLD_VIA):
                gone.append(t)
        elif t.GetLayer() == pcbnew.F_Cu and any(
                near(e, xy) for e in (t.GetStart(), t.GetEnd())
                for xy in ((140.729, 122.11), (140.863, 122.244), (140.863, 122.65))):
            gone.append(t)
    assert len(gone) == 5, f"expected 4 tracks + 1 via, found {len(gone)}"
    for t in gone:
        board.Remove(t)
        _KEEP.append(t)
    p1.SetNet(s_net)

    # CH1_A: J7 track (B.Cu) -> jog -> via -> R70 pin 1, and via -> up -> R76 pin 2
    track(board, OLD_VIA, NEW_VIA, a_net, 0.3, pcbnew.B_Cu)
    v = pcbnew.PCB_VIA(board)
    v.SetPosition(P(NEW_VIA))
    v.SetWidth(mm(0.6))
    v.SetDrill(mm(0.3))
    v.SetNet(a_net)
    board.Add(v)
    track(board, NEW_VIA, R70_P1, a_net, 0.3)

    # R76
    lib, name = FP_R0402.split(":")
    fp = pcbnew.FootprintLoad(os.path.join(FPDIR, lib + ".pretty"), name)
    fp.SetReference("R76")
    fp.SetValue("18")
    fp.SetFPIDAsString(FP_R0402)
    fp.SetPath(pcbnew.KIID_PATH(sch_path("R76")))
    part = lcsc_for("R76", "18", FP_R0402)
    fp.SetField("LCSC", part["lcsc"])
    fp.SetField("MPN", part["mpn"])
    for f in fp.GetFields():        # as on the other parts
        if f.GetName() in ("LCSC", "MPN", "Value"):
            f.SetVisible(False)
    fp.Reference().SetVisible(False)
    board.Add(fp)
    fp.SetPosition(P(R76_AT))
    fp.SetOrientationDegrees(90)
    pads = {p.GetNumber(): p for p in fp.Pads()}
    if T(pads["2"].GetPosition().y) > T(pads["1"].GetPosition().y):
        fp.SetOrientationDegrees(270)        # pin 2 (CH1_A) on top, towards nothing; pin 1 down to U9
    pads["1"].SetNet(s_net)
    pads["2"].SetNet(a_net)
    top = (T(pads["2"].GetPosition().x), T(pads["2"].GetPosition().y))
    bot = (T(pads["1"].GetPosition().x), T(pads["1"].GetPosition().y))
    track(board, NEW_VIA, (NEW_VIA[0], top[1]), a_net, 0.3)
    track(board, (NEW_VIA[0], top[1]), top, a_net, 0.3)

    # CL1_S: U9 pin 1 -> R76 pin 1
    knee = (bot[0], 122.3)
    track(board, U9_P1_EDGE, knee, s_net, 0.2)
    track(board, knee, bot, s_net, 0.2)

    # R28's reference sat where R76 now is; move it above R28 (silk DRC back to baseline)
    r28 = board.FindFootprintByReference("R28").Reference()
    r28.SetPosition(P((142.8, 118.3)))
    r28.SetTextAngleDegrees(0)

    filler = pcbnew.ZONE_FILLER(board)
    filler.Fill(board.Zones())
    save_board(board, path)
    print(f"R76 at {R76_AT}, pin 2 {top}, pin 1 {bot}; {len(gone)} items removed; zones refilled")


if __name__ == "__main__":
    main(*sys.argv[1:2])
