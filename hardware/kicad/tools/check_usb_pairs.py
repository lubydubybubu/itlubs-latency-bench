#!/usr/bin/env python3
"""USB pair report (CI): routed length, via barrels, total intra-pair skew, width, return path.

Planar length is the sum of the net's track segments (both layers; the USB-C A6/B6 + A7/B7
jumpers and the USBLC6 flow-through split are counted, they are symmetric between D+ and D-),
at 5.8 ps/mm (odd/even average of the L1 pair, hardware/sim/usb_impedance.py; B.Cu over In2 is
the same microstrip geometry).

Vertical delay: for every via of the net the signal runs through the barrel between the
outermost copper layers it actually uses there (tracks or pads ending on the via).  That span is
taken from the board stackup (copper + dielectric thicknesses) and timed at 3.336 ps/mm x
sqrt(er) of each dielectric it crosses (copper at the neighbouring dielectric's er): a full
F.Cu -> B.Cu hop on the JLC04161H-7628 stack is 1.551 mm, about 11.0 ps.  The unused part of
the barrel (stub) is reported, not timed.  Via excess capacitance is not modelled (equal via
counts cancel it; an unbalanced via adds a little more delay on the via side).

Skew = planar + vertical difference.  USB 2.0 HS has no hard intra-pair number for a board; the
usual design limit is 100 ps for the whole channel (cable included), so the board share is held
to 25 ps here, and the report prints the margin.  Every HS pair segment (F.Cu) must be drawn at
the 90 ohm width.

Return path of B.Cu pair segments (HS): every point of the centreline needs In2 GND copper within
0.5 mm, In2 GND copper directly under >= 90 % of the centreline outside the antipads of its own
vias (the 0.40 mm knock-out at each end is the via transition itself), no +3V3 under it
(tools/check_ulpi.py), and every HS signal via needs a GND via within 1.0 mm (centre to centre)
carrying the return current between In1 and In2.

usage: python3 tools/check_usb_pairs.py [board]      exit 1 on violation
"""
import math
import os
import re
import sys

import pcbnew

PS_PER_MM = 5.8
C_PS_PER_MM = 3.3356
MAX_SKEW_PS = 25.0
HS_W = 0.29
GND_NEAR_SEG = 0.5    # mm, In2 GND copper from any point of a B.Cu HS centreline
GND_VIA_NEAR = 1.0    # mm, GND stitching via from each HS signal via (centre to centre)
ANTIPAD = 0.40        # mm, In2 knock-out radius of a signal via (0.15 drill radius + 0.2 + 0.05 slack)
MIN_UNDER = 0.90      # In2 GND under >= 90 % of the B.Cu centreline outside the end-via antipads
CU = []               # copper layer names of the stackup, top first (filled by main)
PAIRS = [
    ("DUT (PHY -> U5 -> J6)", "/USB/DUT_DP", "/USB/DUT_DM", True),
    ("reference (U27 -> U28 -> J19)", "/Reference device/REF_DP", "/Reference device/REF_DM", True),
    ("CONTROL FS (H743 -> U3 -> J4)", "CTL_DP", "CTL_DM", False),
]


def stackup(path):
    """[(layer name, z top mm, z bottom mm, er)] for copper and dielectric layers, top first"""
    txt = open(path, encoding="utf-8").read()
    blk = txt[txt.index("(stackup"):]
    out, z = [], 0.0
    for m in re.finditer(r'\(layer "([^"]+)"\s*\(type "([^"]+)"\)(.*?)\n\t\t\t\)', blk, re.S):
        name, typ, body = m.groups()
        if typ not in ("copper", "core", "prepreg"):
            continue
        t = float(re.search(r"\(thickness ([\d.]+)\)", body).group(1))
        er = re.search(r"\(epsilon_r ([\d.]+)\)", body)
        out.append([name, z, z + t, float(er.group(1)) if er else None])
        z += t
    for i, l in enumerate(out):   # copper: er of the neighbouring dielectric(s)
        if l[3] is None:
            nb = [out[j][3] for j in (i - 1, i + 1) if 0 <= j < len(out) and out[j][3]]
            l[3] = sum(nb) / len(nb)
    return out


def vertical(stk, top, bot):
    """(mm, ps) from the middle of copper layer `top` to the middle of `bot`"""
    names = [l[0] for l in stk]
    i, j = sorted((names.index(top), names.index(bot)))
    z0 = (stk[i][1] + stk[i][2]) / 2
    z1 = (stk[j][1] + stk[j][2]) / 2
    ps = 0.0
    for name, a, b, er in stk:
        lo, hi = max(a, z0), min(b, z1)
        if hi > lo:
            ps += (hi - lo) * C_PS_PER_MM * math.sqrt(er)
    return z1 - z0, ps


def via_layers(board, via):
    """copper layer names actually used at `via` by tracks / pads of its net"""
    pos, net, r = via.GetPosition(), via.GetNetCode(), via.GetWidth(pcbnew.F_Cu) / 2
    used = set()
    for t in board.GetTracks():
        if t.GetClass() == "PCB_VIA" or t.GetNetCode() != net:
            continue
        for e in (t.GetStart(), t.GetEnd()):
            if (e - pos).EuclideanNorm() <= r:
                used.add(t.GetLayerName())
    for fp in board.GetFootprints():
        for p in fp.Pads():
            if p.GetNetCode() == net and p.HitTest(pos):
                used |= {board.GetLayerName(l) for l in p.GetLayerSet().CuStack()} & set(CU)
    return used


def return_path(board, nets):
    """problems with the GND return of the HS B.Cu segments and signal vias of `nets`"""
    gnd2 = [z.GetFilledPolysList(pcbnew.In2_Cu) for z in board.Zones()
            if z.IsOnLayer(pcbnew.In2_Cu) and z.GetNetname() == "GND"]
    gvias = [t.GetPosition() for t in board.GetTracks() if t.GetClass() == "PCB_VIA" and t.GetNetname() == "GND"]
    near = pcbnew.FromMM(GND_NEAR_SEG)
    bad, rep = [], []
    for t in board.GetTracks():
        n = t.GetNetname()
        if n not in nets:
            continue
        if t.GetClass() == "PCB_VIA":
            d = min((g - t.GetPosition()).EuclideanNorm() for g in gvias)
            rep.append(f"  {n.split('/')[-1]} via ({pcbnew.ToMM(t.GetPosition().x):.2f}, "
                       f"{pcbnew.ToMM(t.GetPosition().y):.2f}): GND via at {pcbnew.ToMM(d):.2f} mm")
            if pcbnew.ToMM(d) > GND_VIA_NEAR:
                bad.append(f"{n} via at {pcbnew.ToMM(t.GetPosition())}: nearest GND via {pcbnew.ToMM(d):.2f} mm "
                           f"> {GND_VIA_NEAR}")
            continue
        if t.GetLayer() != pcbnew.B_Cu:
            continue
        a, b = t.GetStart(), t.GetEnd()
        k = max(1, int(pcbnew.ToMM(t.GetLength()) / 0.02))
        own = [v.GetPosition() for v in board.GetTracks() if v.GetClass() == "PCB_VIA" and v.GetNetname() == n]
        under, worst, mid, mid_under = 0, 0.0, 0, 0
        for i in range(k + 1):
            p = pcbnew.VECTOR2I(int(a.x + (b.x - a.x) * i / k), int(a.y + (b.y - a.y) * i / k))
            out = all(pcbnew.ToMM((p - v).EuclideanNorm()) > ANTIPAD for v in own)
            mid += out
            if any(z.Contains(p) for z in gnd2):
                under += 1
                mid_under += out
                continue
            d = min((math.sqrt(z.SquaredDistance(p)) for z in gnd2), default=1e9)
            worst = max(worst, pcbnew.ToMM(d))
            if d > near:
                bad.append(f"{n} B.Cu at ({pcbnew.ToMM(p.x):.2f}, {pcbnew.ToMM(p.y):.2f}): In2 GND "
                           f"{pcbnew.ToMM(d):.2f} mm away > {GND_NEAR_SEG}")
                break
        cov = mid_under / mid if mid else 1.0
        rep.append(f"  {n.split('/')[-1]} B.Cu {pcbnew.ToMM(t.GetLength()):.2f} mm: In2 GND under "
                   f"{100 * under / (k + 1):.0f} % of the centreline ({100 * cov:.0f} % outside the via "
                   f"antipads), elsewhere within {worst:.2f} mm")
        if cov < MIN_UNDER:
            bad.append(f"{n} B.Cu: In2 GND under {100 * cov:.0f} % of the centreline outside the antipads "
                       f"< {100 * MIN_UNDER:.0f} %")
    return bad, rep


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "itlubs-bench.kicad_pcb")
    board = pcbnew.LoadBoard(path)
    stk = stackup(path)
    cu = [l[0] for l in stk if l[0].endswith(".Cu")]
    CU[:] = cu
    L, V, VMM, VPS, STUB, W = {}, {}, {}, {}, {}, {}
    for t in board.GetTracks():
        n = t.GetNetname()
        if t.GetClass() == "PCB_VIA":
            V[n] = V.get(n, 0) + 1
            used = sorted(via_layers(board, t), key=cu.index)
            if len(used) >= 2:
                mm_, ps = vertical(stk, used[0], used[-1])
                VMM[n] = VMM.get(n, 0.0) + mm_
                VPS[n] = VPS.get(n, 0.0) + ps
            span = vertical(stk, board.GetLayerName(t.TopLayer()), board.GetLayerName(t.BottomLayer()))[0]
            STUB[n] = STUB.get(n, 0.0) + span - (vertical(stk, used[0], used[-1])[0] if len(used) >= 2 else 0)
            continue
        L[n] = L.get(n, 0.0) + pcbnew.ToMM(t.GetLength())
        if t.GetLayer() == pcbnew.F_Cu and pcbnew.ToMM(t.GetWidth()) > 0.25:
            W.setdefault(n, set()).add(round(pcbnew.ToMM(t.GetWidth()), 3))
    bad = []
    print(f"{'pair':32s} {'D+ mm':>6s} {'D- mm':>6s} {'planar':>7s} {'vias':>5s} {'vert mm':>9s} "
          f"{'plan ps':>7s} {'vert ps':>7s} {'skew ps':>7s} {'margin':>6s}  widths")
    hs_nets = set()
    for name, p, m, hs in PAIRS:
        if p not in L or m not in L:
            bad.append(f"{name}: not routed")
            continue
        d = L[p] - L[m]
        dv = VPS.get(p, 0.0) - VPS.get(m, 0.0)
        tot = d * PS_PER_MM + dv
        print(f"{name:32s} {L[p]:6.1f} {L[m]:6.1f} {d:+7.2f} {V.get(p, 0):2d}/{V.get(m, 0):<2d} "
              f"{VMM.get(p, 0):4.2f}/{VMM.get(m, 0):<4.2f} {d * PS_PER_MM:+7.1f} {dv:+7.1f} {tot:+7.1f} "
              f"{MAX_SKEW_PS - abs(tot):6.1f}  {sorted(W.get(p, set()) | W.get(m, set()))}")
        if STUB.get(p, 0) + STUB.get(m, 0) > 1e-3:
            print(f"{'':32s} via stubs {STUB.get(p, 0):.2f}/{STUB.get(m, 0):.2f} mm (not timed)")
        if hs and abs(tot) > MAX_SKEW_PS:
            bad.append(f"{name}: skew {abs(tot):.1f} ps (planar {d * PS_PER_MM:+.1f}, vias {dv:+.1f}) > {MAX_SKEW_PS}")
        if hs and (W.get(p, set()) | W.get(m, set())) - {HS_W}:
            bad.append(f"{name}: pair segments not at {HS_W} mm: {sorted(W[p] | W[m])}")
        if hs:
            hs_nets |= {p, m}
    print(f"via F.Cu -> B.Cu: {vertical(stk, cu[0], cu[-1])[0]:.3f} mm, {vertical(stk, cu[0], cu[-1])[1]:.1f} ps; "
          f"planar {PS_PER_MM} ps/mm; gate |skew| <= {MAX_SKEW_PS} ps")
    rb, rep = return_path(board, hs_nets)
    print("HS return path (B.Cu over In2 GND, GND via next to each signal via):")
    print("\n".join(rep))
    bad += rb
    for b in bad:
        print("FAIL:", b)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
