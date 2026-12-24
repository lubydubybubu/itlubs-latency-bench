#!/usr/bin/env python3
"""USB HS pair impedance on the board stackup: 2D finite-difference field solver (quasi-static).

Edge-coupled microstrip on F.Cu over the In1 GND plane (JLC04161H-7628: 7628 prepreg 0.2104 mm,
er 4.4; 1 oz outer copper 0.035 mm; LPI solder mask about 0.015 mm over copper and 0.025 mm over
bare laminate, er 3.8).  Laplace's equation is solved on a uniform grid with the dielectric per
cell, once with the dielectrics and once in air; Z = 1 / (c * sqrt(C * C_air)).  Odd mode gives
the differential impedance (Zdiff = 2 Z_odd), even mode the common-mode impedance (Zcm = Z_even / 2).

Closed-form estimates (IPC-2141, Hammerstad-Jensen) are printed next to it for comparison; the
solver is the number the README quotes.  USB 2.0 HS asks for 90 ohm +/- 15 % differential.

Defaults are the v1.1 board geometry: 0.29 mm traces, 0.16 mm gap, 0.45 mm centre pitch
(v1.0: 0.28 / 0.17 mm).  --check fails unless Zdiff is 90 ohm +/- 10 % and w + s equals the routed
centre pitch (PITCH; every HS pair segment is drawn on that pitch, tools/check_usb_pairs.py checks
the width on the board).

usage: python3 usb_impedance.py [--w 0.29 --s 0.16] [--sweep] [--check]
       needs numpy and scipy (not part of the CI sim job's apt set: run locally)
"""
import argparse
import math
import sys

import numpy as np
import scipy.sparse as sp
import scipy.sparse.linalg as spl

C0 = 299792458.0
W_V11, S_V11 = 0.29, 0.16   # mm, v1.1 USB HS pair (tools/finish_v11.py)
PITCH = 0.45                # mm, centre pitch of the routed HS pairs (unchanged since v0.8)
EPS0 = 8.8541878128e-12


def solve(w, s, h=0.2104, t=0.035, er=4.4, mask_t=0.015, mask_sub=0.025, er_mask=3.8,
          d=0.005, mode="odd", air=False, n_cond=2):
    """per-unit-length capacitance (F/m) of conductor 1 for the given excitation"""
    width = max(3.0, 2 * w + s + 10 * h)
    top = h + t + 1.5
    nx, ny = int(round(width / d)) + 1, int(round(top / d)) + 1
    x = np.linspace(-width / 2, width / 2, nx)
    y = np.linspace(0.0, top, ny)
    # cell permittivity (cells between nodes)
    xc, yc = (x[:-1] + x[1:]) / 2, (y[:-1] + y[1:]) / 2
    XC, YC = np.meshgrid(xc, yc, indexing="ij")
    eps = np.ones_like(XC)
    if not air:
        eps[YC < h] = er
        if n_cond == 2:
            c1 = (XC > s / 2) & (XC < s / 2 + w)
            c2 = (XC < -s / 2) & (XC > -s / 2 - w)
            onc = c1 | c2
        else:
            onc = (np.abs(XC) < w / 2)
        mask = ((YC >= h) & (YC < h + mask_sub) & ~onc) | (onc & (YC >= h + t) & (YC < h + t + mask_t))
        # side walls of the traces are coated too (about mask_t)
        if n_cond == 2:
            side = ((np.abs(XC - (s / 2 + w / 2)) < w / 2 + mask_t) | (np.abs(XC + (s / 2 + w / 2)) < w / 2 + mask_t)) \
                & (YC >= h) & (YC < h + t) & ~onc
        else:
            side = (np.abs(XC) < w / 2 + mask_t) & (YC >= h) & (YC < h + t) & ~onc
        eps[mask | side] = er_mask
    X, Y = np.meshgrid(x, y, indexing="ij")
    fixed = np.zeros((nx, ny), bool)
    val = np.zeros((nx, ny))
    fixed[:, 0] = True                              # GND plane
    fixed[0, :] = fixed[-1, :] = fixed[:, -1] = True   # far box at 0 V
    ins = (Y >= h - 1e-9) & (Y <= h + t + 1e-9)
    if n_cond == 2:
        k1 = ins & (X >= s / 2 - 1e-9) & (X <= s / 2 + w + 1e-9)
        k2 = ins & (X <= -s / 2 + 1e-9) & (X >= -s / 2 - w - 1e-9)
        fixed |= k1 | k2
        val[k1] = 1.0
        val[k2] = -1.0 if mode == "odd" else 1.0
    else:
        k1 = ins & (np.abs(X) <= w / 2 + 1e-9)
        fixed |= k1
        val[k1] = 1.0
    # edge coefficients: mean of the two cells sharing the edge
    epad = np.pad(eps, 1, mode="edge")
    idx = -np.ones((nx, ny), int)
    free = ~fixed
    idx[free] = np.arange(free.sum())
    rows, cols, vals = [], [], []
    b = np.zeros(free.sum())
    I, J = np.nonzero(free)
    diag = np.zeros(len(I))
    for di, dj in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        if di:
            ci = I + (0 if di > 0 else -1)
            e = (epad[ci + 1, J] + epad[ci + 1, J + 1]) / 2
        else:
            cj = J + (0 if dj > 0 else -1)
            e = (epad[I, cj + 1] + epad[I + 1, cj + 1]) / 2
        ni, nj = I + di, J + dj
        diag += e
        nf = free[ni, nj]
        rows.append(idx[I[nf], J[nf]])
        cols.append(idx[ni[nf], nj[nf]])
        vals.append(-e[nf])
        b[idx[I[~nf], J[~nf]]] += e[~nf] * val[ni[~nf], nj[~nf]]
    rows.append(np.arange(len(I)))
    cols.append(np.arange(len(I)))
    vals.append(diag)
    A = sp.csr_matrix((np.concatenate(vals), (np.concatenate(rows), np.concatenate(cols))), shape=(len(I),) * 2)
    phi = val.copy()
    phi[free] = spl.spsolve(A, b)
    # field energy per unit length: W = 1/2 sum eps |grad phi|^2 dA ; C1 = 2W / sum(V_k^2)
    gx = (phi[1:, 1:] - phi[:-1, 1:] + phi[1:, :-1] - phi[:-1, :-1]) / (2 * d)
    gy = (phi[1:, 1:] - phi[1:, :-1] + phi[:-1, 1:] - phi[:-1, :-1]) / (2 * d)
    W = 0.5 * np.sum(eps * (gx ** 2 + gy ** 2)) * d * d * EPS0   # d in mm cancels (V/mm)^2 * mm^2
    vsum = 2.0 if n_cond == 2 else 1.0
    return 2 * W / vsum


def impedance(w, s, **kw):
    out = {}
    for mode in ("odd", "even"):
        c = solve(w, s, mode=mode, **kw)
        ca = solve(w, s, mode=mode, air=True, **kw)
        z = 1 / (C0 * math.sqrt(c * ca))
        out[mode] = (z, c / ca)
    c = solve(w, s, n_cond=1, **kw)
    ca = solve(w, s, n_cond=1, air=True, **kw)
    out["single"] = (1 / (C0 * math.sqrt(c * ca)), c / ca)
    return {"zdiff": 2 * out["odd"][0], "zcm": out["even"][0] / 2, "z0": out["single"][0],
            "eeff_odd": out["odd"][1], "eeff_even": out["even"][1],
            "ps_per_mm": 1e12 / C0 * math.sqrt((out["odd"][1] + out["even"][1]) / 2) * 1e-3}


def ipc2141(w, s, h=0.2104, t=0.035, er=4.4):
    z0 = 87 / math.sqrt(er + 1.41) * math.log(5.98 * h / (0.8 * w + t))
    return z0, 2 * z0 * (1 - 0.48 * math.exp(-0.96 * s / h))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--w", type=float, default=W_V11)
    ap.add_argument("--s", type=float, default=S_V11)
    ap.add_argument("--d", type=float, default=0.005, help="grid step, mm")
    ap.add_argument("--no-mask", action="store_true")
    ap.add_argument("--sweep", action="store_true")
    ap.add_argument("--check", action="store_true", help="exit 1 unless 90 ohm +/- 10 % and w + s = PITCH")
    a = ap.parse_args()
    kw = dict(d=a.d)
    if a.no_mask:
        kw.update(mask_t=0.0, mask_sub=0.0)
    r = impedance(a.w, a.s, **kw)
    z0i, zdi = ipc2141(a.w, a.s)
    print(f"w {a.w:.3f} / s {a.s:.3f} mm on 0.2104 mm 7628 (er 4.4), 35 um Cu, "
          f"{'no mask' if a.no_mask else 'LPI mask'}: Zdiff {r['zdiff']:.1f} ohm, Zcm {r['zcm']:.1f} ohm, "
          f"Z0 (single trace) {r['z0']:.1f} ohm, {r['ps_per_mm']:.2f} ps/mm")
    print(f"  IPC-2141 closed form: Z0 {z0i:.1f}, Zdiff {zdi:.1f} ohm")
    if a.sweep:
        for w in (0.20, 0.22, 0.24, 0.26, 0.28):
            for s in (0.13, 0.15, 0.17, 0.20):
                rr = impedance(w, s, d=0.01)
                print(f"  w {w:.2f} s {s:.2f}: Zdiff {rr['zdiff']:.1f}  Z0 {rr['z0']:.1f}")
    bad = []
    if not (81.0 <= r["zdiff"] <= 99.0):
        bad.append("differential impedance outside 90 ohm +/- 10 %")
    if abs(a.w + a.s - PITCH) > 1e-3:
        bad.append(f"w + s = {a.w + a.s:.3f} mm, the routed pairs are on a {PITCH} mm centre pitch")
    print(f"  centre pitch w + s = {a.w + a.s:.3f} mm (board {PITCH} mm)")
    if a.check and bad:
        for b in bad:
            print("FAIL:", b)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
