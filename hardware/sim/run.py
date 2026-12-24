#!/usr/bin/env python3
"""Pre-order ngspice simulation of the itlubs-bench v0.9 analog paths.

    python3 run.py                 # all studies, vendor TI models when fetched, else generic
    python3 run.py --generic       # generic models only (what CI runs)
    python3 run.py --check         # exit 1 if any limit in LIMITS fails
    python3 run.py --only closer   # one study (closer, motion, solenoid, rail, scope)
    python3 run.py --board v0.9    # the values as ordered in v0.9 rev A (before this PR's changes)

Writes results/results.json, results/summary.md (also pasted into README.md between the
results markers) and results/*.png (when matplotlib is installed).
"""
import argparse
import itertools
import json
import math
import os
import sys
from concurrent.futures import ProcessPoolExecutor

import numpy as np

import simlib
from simlib import at, cross, trapz

HERE = os.path.dirname(os.path.abspath(__file__))
RES = os.path.join(HERE, "results")

# ---------------------------------------------------------------------------------------------
# Board values.  "v0.9" = as in the v0.9 schematic before this simulation; "current" = after the
# value changes this simulation proposes (see README.md, "Changes").
BOARDS = {
    "v0.9": dict(r25="100k", r26="100k", r74="1Meg", rser="1m"),
    "current": dict(r25="330k", r26="330k", r74="10Meg", rser="18"),
}

# TMUX1101 on-resistance (datasheet SCDS410D): typ at 25 C, max over -40..85 C
RON = {3.3: dict(typ=3.7, max=9.5), 5.0: dict(typ=1.8, max=4.5)}

# process/temperature corners for the comparator paths.  fast: low Ron, 0 C, fast comparator,
# low pad capacitance.  slow: datasheet max Ron, 70 C, comparator tpd at its 25 C max (10 ns,
# 5 mV overdrive; the real overdrive is larger), 5 pF at the comparator input.
CORNERS = {
    "fast": dict(temp=0, ron_k=0.75, ttran="8n", tpd="4n", cpar="1p"),
    "typ": dict(temp=25, ron_k=None, ttran="12n", tpd="4.5n", cpar="2p"),
    "slow": dict(temp=70, ron_k="max", ttran="17n", tpd="10n", cpar="5p"),
}

LIMITS = {
    "closer_press_variable_us": 5.0,     # task: variable latency error over ~5 us is a problem
    "closer_idle_frac_min": 0.70,        # DUT node idle level vs a CMOS VIH of 0.7 VDD
    "motion_variable_us": 5.0,
    "sol_vds_max_frac": 0.80,            # peak drain voltage <= 80 % of the 60 V rating
    "rail_min_v": 6.4,                   # DRV8871 VM UVLO (max of the falling threshold)
    "scope_pm_min_deg": 45.0,
    "scope_vin_max": 5.1,                # OPA365 VCM max at 5 V ((V+) + 0.1 V)
}

VTH = 3.3 * 12 / 94                   # 0.421 V
VTHM = 3.3 * 10 / 37                  # 0.892 V


def fmt_us(x):
    return "—" if x is None else f"{x * 1e6:.3f}"


def fmt_ns(x):
    return "—" if x is None else f"{x * 1e9:.1f}"


# With J17 open the buffer input is only R74 to GND and cannot load the measured node, so those
# runs leave U26 out (TI's op-amp macromodels can chatter numerically with the input held at 0 V).
NO_BUF = {"XU26 SCOPE_IN SCOPE_BUF +5V 0 SCOPE_BUF OPA365":
          "RU26 SCOPE_BUF 0 1Meg   ; U26 left out: J17 open, it cannot load the node"}

# ---------------------------------------------------------------------------------------------
# 1. closer -> SENSE1
def ron_for(vsw, corner):
    c = CORNERS[corner]
    r = RON[vsw]
    if c["ron_k"] == "max":
        return r["max"]
    if c["ron_k"] is None:
        return r["typ"]
    return r["typ"] * c["ron_k"]


def closer_case(args):
    (edge, vdut, rpu, cdut, corner, j17, board, use_vendor) = args
    vsw = 5.0 if vdut > 3.4 else 3.3
    c = CORNERS[corner]
    b = BOARDS[board]
    ron = ron_for(vsw, corner)
    rdiv = simlib_r(b["r25"]) + simlib_r(b["r26"])
    rmid = simlib_r(b["r25"]) * simlib_r(b["r26"]) / rdiv
    cpar = simlib_r(c["cpar"])
    if edge == 0:
        tstop = 1e-6 + 8e-6 + 12 * (ron + 0.1) * cdut + 12 * rmid * (cpar + 3e-12)
        tmax = 1e-9 if cdut < 50e-9 else 2e-9
    else:
        rload = rdiv if not j17 else 1 / (1 / rdiv + 1 / simlib_r(b["r74"]))
        rth = 1 / (1 / simlib_r(rpu) + 1 / rload)
        tstop = 1e-6 + 6 * rth * (cdut + 60e-12) + 12 * rmid * (cpar + 3e-12) + 5e-6
        tmax = max(1e-9, tstop / 20000)
    b = dict(b)
    # R76 is a 5 % part: low end in the fast corner (peak current), high end in the slow one
    b["rser"] = f"{simlib_r(b['rser']) * {'fast': 0.95, 'typ': 1.0, 'slow': 1.05}[corner]:g}"
    params = dict(edge=edge, vdut=vdut, vsw=vsw, rpu=rpu, cdut=f"{cdut:g}", ron=f"{ron:g}",
                  ttran=c["ttran"], tpd=c["tpd"], cpar=c["cpar"], j17=j17, **b)
    vec, used = simlib.run("closer_sense.cir", params, temp=c["temp"],
                           tran=("0.2n", f"{tstop:.4g}", 0, f"{tmax:.3g}"), use_vendor=use_vendor,
                           extra=None if j17 else NO_BUF)
    t = vec["time"]
    node, out, ctl = vec["v(node)"], vec["v(sense1)"], vec["v(ctrl1)"]
    v_idle = at(t, node, 0.9e-6)
    r = dict(edge=edge, vdut=vdut, rpu=rpu, cdut=cdut, corner=corner, j17=j17, board=board,
             models=used, v_idle=v_idle, v_end=float(node[-1]))
    if edge == 0:
        t_cmd = cross(t, ctl, 1.65, "rise")
        t_sw = cross(t, node, v_idle - 0.02, "fall", 0.9e-6)
        t_out = cross(t, out, 1.65, "rise", 0.9e-6)
        t_vil = cross(t, node, 0.3 * vdut, "fall", 0.9e-6)
        itm = vec["i(vtm)"]
        r.update(t_cmd=t_cmd, t_sw=t_sw, t_out=t_out, t_vil=t_vil,
                 ipk=float(np.max(np.abs(itm[t > 0.9e-6]))),
                 i2t=float(trapz(itm ** 2, t)))
    else:
        t_cmd = cross(t, ctl, 1.65, "fall")
        t_out = cross(t, out, 1.65, "fall", 0.9e-6)
        t_vih = cross(t, node, 0.7 * vdut, "rise", 0.9e-6)
        r.update(t_cmd=t_cmd, t_out=t_out, t_vih=t_vih)
    r["lat"] = None if (r["t_out"] is None or r["t_cmd"] is None) else r["t_out"] - r["t_cmd"]
    return r


def simlib_r(s):
    """'47k' -> 47000.0 (SPICE suffixes used in this file)."""
    if isinstance(s, (int, float)):
        return float(s)
    s = s.strip()
    for suf, k in (("Meg", 1e6), ("k", 1e3), ("n", 1e-9), ("p", 1e-12), ("u", 1e-6), ("m", 1e-3)):
        if s.endswith(suf):
            return float(s[: -len(suf)]) * k
    return float(s)


VDUTS = (1.8, 3.3, 5.0)
RPUS = ("10k", "47k", "100k")
CDUTS = (0.0, 1e-9, 10e-9, 100e-9)


def study_closer(pool, board, use_vendor):
    cases = [(e, v, r, c, k, j, board, False) for e, v, r, c, k, j in
             itertools.product((0, 1), VDUTS, RPUS, CDUTS, CORNERS, (0, 1))]
    res = list(pool.map(closer_case, cases, chunksize=4))
    xcheck = []
    if use_vendor and simlib.vendor_available("TLV3501"):
        # vendor TLV3501 + OPA365 at the typ corner, every DUT condition, both edges, J17 off
        vc = [(e, v, r, c, "typ", 0, board, True) for e, v, r, c in
              itertools.product((0, 1), VDUTS, RPUS, CDUTS)]
        xcheck = list(pool.map(closer_case, vc, chunksize=2))
    return res, xcheck


def tmux_vendor_check():
    """TI's TMUX1101 model (5 V only) against the generic one: press, 5 V DUT, 47k, all C."""
    out = []
    if not simlib.vendor_available("TMUX1101"):
        return out
    for cdut in CDUTS:
        row = {}
        for which in ("tmux", False):
            params = dict(edge=0, vdut=5.0, vsw=5.0, rpu="47k", cdut=f"{cdut:g}", ron="1.8",
                          ttran="12n", tpd="4.5n", cpar="2p", j17=0, **BOARDS["current"])
            vec, used = simlib.run("closer_sense.cir", params, temp=25,
                                   tran=("0.2n", "12u", 0, "1n"), use_vendor=which)
            t = vec["time"]
            row["vendor" if which else "generic"] = dict(
                t_sw=cross(t, vec["v(node)"], at(t, vec["v(node)"], 0.9e-6) - 0.02, "fall", 0.9e-6),
                t_out=cross(t, vec["v(sense1)"], 1.65, "rise", 0.9e-6),
                ipk=float(np.max(np.abs(vec["i(vtm)"]))))
        out.append(dict(cdut=cdut, **row))
    return out


def summarize_closer(res):
    s = {}
    for edge, name in ((0, "press"), (1, "release")):
        for j17 in (0, 1):
            rows = [r for r in res if r["edge"] == edge and r["j17"] == j17]
            lats = [r["lat"] for r in rows if r["lat"] is not None]
            miss = [r for r in rows if r["lat"] is None]
            typ = [r["lat"] for r in rows if r["corner"] == "typ" and r["lat"] is not None]
            s[f"{name}_j17{j17}"] = dict(min=min(lats), max=max(lats), median=float(np.median(lats)),
                                         typ_min=min(typ), typ_max=max(typ), missing=len(miss))
    return s


# ---------------------------------------------------------------------------------------------
# 2. MOTION
def motion_case(args):
    (vio, tf, od, ccab, corner, j17, board, use_vendor) = args
    c = CORNERS[corner]
    b = BOARDS[board]
    params = dict(vio=vio, tf=f"{tf:g}", od=od, ccab=f"{ccab:g}", tpd=c["tpd"], cpar=c["cpar"],
                  r74=b["r74"], j17=j17)
    vec, used = simlib.run("motion.cir", params, temp=c["temp"], use_vendor=use_vendor,
                           extra=None if j17 else NO_BUF)
    t = vec["time"]
    pin, out = vec["v(pin)"], vec["v(motion)"]
    t_mid = cross(t, pin, vio / 2, "fall", 0.9e-6)
    t_out = cross(t, out, 1.65, "rise", 0.9e-6)
    return dict(vio=vio, tf=tf, od=od, ccab=ccab, corner=corner, j17=j17, board=board, models=used,
                v_idle=at(t, pin, 0.9e-6), t_mid=t_mid, t_out=t_out,
                d_start=None if t_out is None else t_out - 1e-6,
                d_mid=None if (t_out is None or t_mid is None) else t_out - t_mid)


def study_motion(pool, board, use_vendor):
    cases = [(v, tf, od, cc, k, j, board, False) for v, tf, od, cc, k, j in
             itertools.product((1.8, 3.3), (5e-9, 50e-9, 300e-9), (0, 1), (10e-12, 50e-12, 150e-12),
                               CORNERS, (0, 1))]
    res = list(pool.map(motion_case, cases, chunksize=4))
    xcheck = []
    if use_vendor and simlib.vendor_available("TLV3501"):
        vc = [(v, tf, od, cc, "typ", 0, board, True) for v, tf, od, cc in
              itertools.product((1.8, 3.3), (5e-9, 50e-9, 300e-9), (0, 1), (50e-12,))]
        xcheck = list(pool.map(motion_case, vc))
    return res, xcheck


# ---------------------------------------------------------------------------------------------
# 3. solenoid
SOL_PULLIN_A = (0.6, 0.9)      # assumed pull-in current band (50 % .. 75 % of the 1.2 A rating)


def solenoid_case(args):
    (lsol, jp5, corner, keep) = args[:4]
    c51 = args[4] if len(args) > 4 else {}
    rsol = 10.0
    tau = lsol / rsol
    tdur = max(10 * tau, 5e-3)
    ton = 1e-3
    tstop = ton + tdur + max(10 * tau, 3e-3)
    corner_p = {
        "typ": dict(rdscale=1, vto=1.7, rout=40, tvs="SMAJ18A"),
        # worst for drain voltage and TVS energy: SMAJ18A at its max VBR, slow gate (70 ohm
        # driver, Vth 2.1 V), hot FET (RDS x1.5)
        "worst": dict(rdscale=1.5, vto=2.1, rout=70, tvs="SMAJ18A_max"),
    }[corner]
    tvs = corner_p.pop("tvs")
    params = dict(lsol=f"{lsol:g}", rsol=rsol, jp5=jp5, ton=f"{ton:g}", tdur=f"{tdur:g}", **corner_p, **c51)
    vec, _ = simlib.run("solenoid.cir", params, temp=25 if corner == "typ" else 70,
                        tran=("10n", f"{tstop:.4g}", 0, "2u"),
                        extra={"D19 SOL_12V TV1 SMAJ18A": f"D19 SOL_12V TV1 {tvs}"},
                        use_vendor=False, keep=keep)
    t = vec["time"]
    sw, isol, iq, itvs = vec["v(sol_sw)"], vec["i(visol)"], vec["i(viq)"], vec["i(vitvs)"]
    vin, vg, sense = vec["v(sol_in)"], vec["v(sol_gate)"], vec["v(sol_sense)"]
    t_on = cross(t, vin, 1.65, "rise")
    t_off = cross(t, vin, 1.65, "fall", ton + 1e-6)
    i_final = at(t, isol, t_off - 1e-6)
    r = dict(lsol=lsol, jp5=jp5, corner=corner, tau=tau, i_final=i_final, c51=c51,
             vds_max=float(sw.max()), vsc_div_max=float(vec["v(sc_sol_div)"].max()),
             sol12_max=float(vec["v(sol_12v)"].max()))
    # turn-on: command -> drain at 10 % of its off-state value; SOL_SENSE falling edge
    v_off = at(t, sw, ton - 1e-6)
    r["t_fet_on"] = cross(t, sw, 0.1 * v_off, "fall", ton) - t_on
    ts = cross(t, sense, 1.65, "fall", ton)
    r["t_sense"] = None if ts is None else ts - t_on
    for ia in SOL_PULLIN_A:
        tc = cross(t, isol, ia, "rise", ton)
        r[f"t_i{ia}"] = None if tc is None else tc - t_on
    # turn-off: command -> FET current < 10 %; coil current -> 10 % (release)
    tq = cross(t, iq, 0.1 * i_final, "fall", t_off)
    r["t_fet_off"] = None if tq is None else tq - t_off
    tr = cross(t, isol, 0.1 * i_final, "fall", t_off)
    r["t_release"] = None if tr is None else tr - t_off
    # FET energy: conduction while on, switching at the two edges
    p_fet = sw * iq
    m_on = (t > t_on) & (t < t_on + 20e-6)
    m_off = (t > t_off) & (t < t_off + 50e-6)
    m_cond = (t >= t_on + 20e-6) & (t <= t_off)
    r["e_fet_on"] = float(trapz(p_fet[m_on], t[m_on]))
    r["e_fet_off"] = float(trapz(p_fet[m_off], t[m_off]))
    r["p_fet_cond"] = float(trapz(p_fet[m_cond], t[m_cond]) / (t[m_cond][-1] - t[m_cond][0]))
    # TVS energy (fast decay) and peak power
    vtvs = vec["v(sol_clamp)"] - vec["v(sol_12v)"]
    p_tvs = vtvs * itvs
    r["e_tvs"] = float(trapz(np.clip(p_tvs, 0, None), t))
    r["p_tvs_pk"] = float(p_tvs.max())
    r["i_tvs_pk"] = float(itvs.max())
    r["e_coil"] = 0.5 * lsol * i_final ** 2
    return r


def study_solenoid(pool):
    cases = [(l, j, k, None) for l, j, k in itertools.product((5e-3, 15e-3, 50e-3), (1, 0), ("typ", "worst"))]
    return list(pool.map(solenoid_case, cases))


# ---------------------------------------------------------------------------------------------
# 4. 12 V rail
F2 = dict(name="F2 1812L300/24SL", ihold={0: 3.75, 20: 3.00, 40: 2.45, 60: 1.85}, itrip=6.0,
          ttrip=(15.0, 2.0), r=(0.001, 0.030))
F3 = dict(name="F3 1812L150/24GR", ihold={0: 1.77, 25: 1.50, 40: 1.23, 60: 0.95}, itrip=3.0,
          ttrip=(8.0, 0.5), r=(0.040, 0.160))


def rail_case(args):
    (name, kw) = args
    p = dict(kw)
    tstop = p.pop("tstop", "30m")
    vec, _ = simlib.run("rail12.cir", p, tran=("10n", tstop, 0, "0.5u"), use_vendor=False)
    t = vec["time"]
    m = t > 0.5e-3 if not kw.get("hot") else t > 0
    r = dict(case=name, params=kw)
    r["v12_min"] = float(vec["v(+12v)"][m].min())
    r["v12_max"] = float(vec["v(+12v)"].max())
    r["sol12_min"] = float(vec["v(sol_12v)"][m].min())
    r["sol12_max"] = float(vec["v(sol_12v)"].max())
    r["dcin_max"] = float(vec["v(dc_in)"].max())
    # D3 SMAJ15A clamp (current into the cathode) and C51 ripple current while the loads run
    i3 = vec["i(vid3)"]
    r["d3_ipk"] = float(i3.max())
    r["d3_ppk"] = float((vec["v(+12v)"] * np.clip(i3, 0, None)).max())
    ic = vec["i(vic51)"]
    r["c51_ipk"] = float(np.max(np.abs(ic)))
    w = t > (5e-3 if not kw.get("hot") else t[-1] / 2)
    r["c51_irms"] = float(np.sqrt(trapz(ic[w] ** 2, t[w]) / (t[w][-1] - t[w][0])))
    r["c51_band_rms"] = band_rms(t[w], ic[w])
    for f, v in (("f2", "i(vif2)"), ("f3", "i(vif3)")):
        i = vec[v]
        r[f"{f}_ipk"] = float(np.max(np.abs(i)))
        r[f"{f}_i2t"] = float(trapz(i ** 2, t))
        r[f"{f}_fwhm"] = fwhm(t, np.abs(i)) if kw.get("hot") else None
        tail = t > t[-1] - 5e-3
        r[f"{f}_iavg_end"] = float(np.mean(i[tail]))
    return r


# C51 ripple-current frequency bands of the capacitor datasheets: 120 Hz-1 kHz, 1-10 kHz, 10-100 kHz,
# >= 100 kHz (the rated frequency).  Below 1 kHz is lumped into the first band.
RIPPLE_BANDS = (0.0, 1e3, 10e3, 100e3, math.inf)
FFT_DT = 0.25e-6


def band_rms(t, i):
    """AC RMS of i(t) per RIPPLE_BANDS band (one-sided spectrum, DC removed; sum of squares = AC RMS^2)."""
    tu = np.arange(t[0], t[-1], FFT_DT)
    iu = np.interp(tu, t, i)
    iu = iu - iu.mean()
    p = np.abs(np.fft.rfft(iu)) ** 2 / len(iu) ** 2
    p[1:] *= 2
    if len(iu) % 2 == 0:
        p[-1] /= 2
    f = np.fft.rfftfreq(len(iu), FFT_DT)
    return [float(np.sqrt(p[(f >= lo) & (f < hi) & (f > 0)].sum())) for lo, hi in zip(RIPPLE_BANDS, RIPPLE_BANDS[1:])]


def ripple_equiv(bands, kf):
    """Ripple current referred to the rated frequency: sqrt(sum (I_band / multiplier_band)^2), the usual
    way to combine a non-sinusoidal ripple current with a datasheet's frequency multipliers (equal
    ESR heating)."""
    return math.sqrt(sum((i / k) ** 2 for i, k in zip(bands, kf)))


def fwhm(t, i):
    """full width at half maximum of the largest pulse in i(t), seconds"""
    k = int(np.argmax(i))
    half = i[k] / 2
    a = k
    while a > 0 and i[a] > half:
        a -= 1
    b = k
    while b < len(i) - 1 and i[b] > half:
        b += 1
    return float(t[b] - t[a])


def study_rail(pool):
    return list(pool.map(rail_case, rail_cases()))


# C51 (DRV8871 VM bulk).  Each part: capacitance +-20 % corners, ESR corners from its datasheet, ripple
# rating at its rated frequency (irated) and its datasheet frequency multipliers per RIPPLE_BANDS (kf).
#
# Review round 2: CapXon PM101M025E077PTR (C2858382), conductive-polymer solid, 100 uF 25 V +-20 %,
# 6.3x7.7 mm on the same land pattern.  ESR <= 30 mohm at 100 kHz / 20 C, endurance <= 150 %,
# Z(-55 C) / Z(20 C) <= 2 -> 90 mohm high corner; low corner 10 mohm (a third of the maximum: most
# inrush and most of the chopping ripple).  Ripple 2.67 A rms at 100 kHz / 105 C; multipliers 0.05 /
# 0.3 / 0.7 / 1.0 (120 Hz-1 kHz / 1-10 kHz / 10-100 kHz / 100-300 kHz).
# Review round 1 (replaced): Lelon HBO151M1ETR-0608 (C23692907) hybrid, ESR <= 30 mohm, 10 / 150 mohm
# corners, ripple 1.8 A at 100 kHz / 125 C, multipliers 0.1 / 0.3 / 0.6 / 1.0: below 1.2x its
# rating at the worst ITRIP / on-time, so not enough.
# v1.1 (rejected): JIERR RVT25V150M6X8 (C49233127): tan d <= 0.16 at 120 Hz -> ESR <= 1.41 ohm at 20 C,
# x2 at -25 C; ripple 100 mA at 120 Hz / 105 C, x1.35 at >= 10 kHz (rated 135 mA there, 1-10 kHz
# taken as the 120 Hz value); low ESR bound 0.1 ohm assumed (no HF ESR in its datasheet).
C51_PARTS = {
    "PM101M025E077PTR": dict(name="CapXon PM101M025E077PTR (C2858382, solid polymer, review r2)",
                             c=("80u", "120u"), esr=(0.010, 0.090), irated=2.67, frated="100 kHz / 105 °C",
                             kf=(0.05, 0.3, 0.7, 1.0)),
    "HBO151M1ETR-0608": dict(name="Lelon HBO151M1ETR-0608 (C23692907, hybrid, review r1, replaced)",
                             c=("120u", "180u"), esr=(0.010, 0.150), irated=1.8, frated="100 kHz / 125 °C",
                             kf=(0.1, 0.3, 0.6, 1.0)),
    "RVT25V150M6X8": dict(name="JIERR RVT25V150M6X8 (C49233127, v1.1 before review, rejected)",
                          c=("120u", "180u"), esr=(0.10, 2.83), irated=0.135, frated="≥ 10 kHz / 105 °C",
                          kf=(1 / 1.35, 1 / 1.35, 1.0, 1.0)),
}
C51_PART = "PM101M025E077PTR"
C51_MARGIN_MIN = 1.20          # rated / worst-case equivalent ripple current
D2_IFSM = 80.0                 # SS34 IFSM, one 8.3 ms half sine
D2_I2T = D2_IFSM ** 2 * 8.3e-3 / 2

# DRV8871 current regulation (SLVSCY9, 6.5): ITRIP = A_ITRIP / R_ILIM, A_ITRIP 59 / 64 / 69 kV
# (min / typ / max, specified at 1 A; used here as the spread at 2 A too), R60 30 k +-1 %.
# tOFF 25 us (typ).  The on-time depends on the unknown EM coil (L/R): swept from 5 us to 400 us,
# with 25 us (50 % duty, the largest AC RMS) and tOFF 20 / 30 us at 50 % duty as well.
R60 = 30e3
ITRIP_CASES = (("ITRIP min (59 kV / 30.3k)", 59e3 / (R60 * 1.01)),
               ("ITRIP typ (64 kV / 30k)", 64e3 / R60),
               ("ITRIP max (69 kV / 29.7k)", 69e3 / (R60 * 0.99)))
CHOP_TIMES = [(f"{on}u", "25u") for on in (5, 14, 25, 40, 75, 150, 400)] + [("20u", "20u"), ("30u", "30u")]


def rail_cases():
    cases = []
    for lsol in ("5m", "50m"):
        for em, emname in ((0, "solenoid only"), (1, "+ EM chopping at ITRIP 2.13 A"), (2, "+ EM 2.0 A DC")):
            for radp, aname in ((0.1, "adapter 0.1 ohm"), (0.3, "weak adapter 0.3 ohm")):
                cases.append((f"L={lsol} {emname}, {aname}",
                              dict(lsol=lsol, em=em, radp=radp, rf2=0.030, rf3=0.160)))
    cases.append(("hot-plug, caps discharged, adapter 0.1 ohm, 1.2 uH cable",
                  dict(hot=1, em=0, tsol="1", tem="1", radp=0.1, rf2=0.001, rf3=0.040, tstop="3m")))
    cases.append(("hot-plug, caps discharged, adapter 0.05 ohm, 2.5 uH cable",
                  dict(hot=1, em=0, tsol="1", tem="1", radp=0.05, lcab="2.5u", rf2=0.001, rf3=0.040, tstop="3m")))
    return cases


def study_rail_c51(pool):
    """every rail case at C51 120 / 180 uF x low / high ESR (chosen part); the rejected part on the
    EM chopping and hot-plug cases for comparison; solenoid clamp (fast decay, worst) at the same corners"""
    jobs, sol = [], []
    for part, P in C51_PARTS.items():
        for c, esr in itertools.product(P["c"], P["esr"]):
            for name, kw in rail_cases():
                if part != C51_PART and not ("chopping" in name and "weak" in name or kw.get("hot")):
                    continue
                jobs.append((f"{name} | C51 {c} {esr:g} ohm", dict(kw, c51=c, r51=f"{esr:g}"), part, c, esr))
            if part == C51_PART:
                for lsol in (5e-3, 50e-3):
                    sol.append((lsol, 0, "worst", None, dict(c51=c, r51=f"{esr:g}")))
    # ripple sweep: ITRIP x chopping on/off time x C51 corner x adapter, EM chopping with the solenoid on;
    # the replaced HBO at its low-ESR corners and ITRIP max for comparison
    rip = []
    for part, P in C51_PARTS.items():
        if part == "RVT25V150M6X8":
            continue
        for c, esr in itertools.product(P["c"], P["esr"]):
            if part != C51_PART and esr != P["esr"][0]:
                continue
            for (iname, itrip), (on, off) in itertools.product(ITRIP_CASES, CHOP_TIMES):
                if part != C51_PART and iname != ITRIP_CASES[-1][0]:
                    continue
                for radp in ((0.1, 0.3) if part == C51_PART else (0.1,)):
                    kw = dict(lsol="5m", em=1, radp=radp, rf2=0.030, rf3=0.160, c51=c, r51=f"{esr:g}",
                              itrip=f"{itrip:.4f}", emon=on, emoff=off)
                    rip.append((f"{part} {c} {esr:g} ohm, {iname}, on {on} off {off}, adapter {radp} ohm", kw,
                                part, c, esr, iname, itrip))
    jobs += rip
    res = list(pool.map(rail_case, [(n, kw) for n, kw, *_ in jobs]))
    for r, (_, _, part, c, esr, *it) in zip(res, jobs):
        r.update(part=part, c51=c, r51=esr)
        if it:
            r.update(sweep=True, itrip_case=it[0], itrip=it[1])
    for r in res:
        r["c51_ieq"] = ripple_equiv(r["c51_band_rms"], C51_PARTS[r["part"]]["kf"])
    return dict(rail=[r for r in res if not r.get("sweep")], ripple=[r for r in res if r.get("sweep")],
                solenoid=list(pool.map(solenoid_case, sol)))


def fuse_rms():
    """Steady RMS currents for the polyfuse hold check (analytic: the fuses respond in seconds)."""
    i_sol = 12 / 10.2
    out = []
    for name, duty, i_em in (("SOLRUN 300/150 ms, EM off", 0.5, 0.0),
                             ("SOLRUN 300/150 ms + EM 2.13 A for its 500 ms guard window", 0.5, 2.13),
                             ("solenoid held 500 ms of every 501 ms (guard limit), EM off", 500 / 501, 0.0)):
        f3 = i_sol * math.sqrt(duty)
        f2 = math.sqrt(duty * (i_sol + i_em) ** 2 + (1 - duty) * i_em ** 2)
        out.append(dict(case=name, f2_rms=f2, f3_rms=f3))
    return out


# ---------------------------------------------------------------------------------------------
# 5. scope buffer
def scope_case(args):
    (load, ccab, cprobe, use_vendor) = args
    d = simlib.tempfile.mkdtemp(prefix="scope_")
    try:
        vec, used = simlib.run("scope_buf.cir", dict(load=load, ccab=f"{ccab:g}", cprobe=f"{cprobe:g}"),
                               use_vendor=use_vendor, keep=d)
        ac = simlib.load_wrdata(os.path.join(d, "out_ac.dat"))
    finally:
        simlib.shutil.rmtree(d, ignore_errors=True)
    f, g, ph = ac["frequency"], ac["vdb(tloop)"], np.degrees(np.unwrap(ac["vp(tloop)"]))  # vp() is radians
    ph = ph - 360 * np.round(ph[0] / 360)      # loop gain phase starts at 0 deg
    i = np.nonzero((g[:-1] > 0) & (g[1:] <= 0))[0][0]
    fc = float(f[i])
    pm = float(180 + np.interp(0, [g[i + 1], g[i]], [ph[i + 1], ph[i]]))
    t = vec["time"]
    m = (t > 20e-9) & (t < 220e-9)
    res = dict(load=load, ccab=ccab, cprobe=cprobe, models=used, fc=fc, pm=pm)
    for node in ("v(scope_buf)", "v(prb)"):
        y = vec[node]
        y0, y1 = at(t, y, 19e-9), at(t, y, 215e-9)
        res[node + "_ovs"] = float((y[m].max() - y1) / (y1 - y0) * 100)
        t10 = cross(t, y, y0 + 0.1 * (y1 - y0), "rise", 20e-9)
        t90 = cross(t, y, y0 + 0.9 * (y1 - y0), "rise", 20e-9)
        res[node + "_tr"] = None if (t10 is None or t90 is None) else t90 - t10
        res[node + "_t50"] = cross(t, y, y0 + 0.5 * (y1 - y0), "rise", 20e-9)
    res["delay_src_prb"] = res["v(prb)_t50"] - cross(t, vec["v(src)"], 1.75, "rise", 19e-9)
    return res


def study_scope(pool, use_vendor):
    cases = []
    for v in ([True, False] if use_vendor and simlib.vendor_available("OPA365") else [False]):
        cases += [(0, cc, cp, v) for cc, cp in ((0, 0), (0, 15e-12), (100e-12, 15e-12), (300e-12, 15e-12),
                                                (1e-9, 15e-12))]
        cases += [(1, 0, cp, v) for cp in (15e-12, 100e-12)]
    return list(pool.map(scope_case, cases))


# ---------------------------------------------------------------------------------------------
def write_summary(R, board, models_note):
    L = []
    w = L.append
    w(f"Board values: **{board}** ({', '.join(f'{k.upper()}={v}' for k, v in BOARDS[board].items())}). "
      f"Models: {models_note}.\n")

    # ---- closer
    cl = R["closer"]
    w("### 1. Closer → SENSE1 latency\n")
    w("CTRL1 50 % → SENSE1 50 % (TIM2_CH1 capture edge). Grid: DUT 1.8/3.3/5 V × pull-up 10k/47k/100k × "
      "C 0/1/10/100 nF × corners fast/typ/slow, J17 jumper off/on.\n")
    w("| edge | J17 | min µs | median µs | max µs | spread µs | typ-corner range µs |")
    w("|---|---|---|---|---|---|---|")
    for key, s in cl["summary"].items():
        edge, j = key.split("_j17")
        w(f"| {edge} | {'on (A)' if j == '1' else 'off'} | {s['min']*1e6:.3f} | {s['median']*1e6:.3f} | "
          f"{s['max']*1e6:.3f} | {(s['max']-s['min'])*1e6:.3f} | {s['typ_min']*1e6:.3f}–{s['typ_max']*1e6:.3f} |")
    w("")
    p = cl["press_breakdown"]
    w("Press latency split (J17 off):\n")
    w("| part | value | calibratable? |")
    w("|---|---|---|")
    w(f"| TMUX1101 turn-on (CTRL1 → node starts to fall) | {p['tmux_on_ns'][0]:.1f}–{p['tmux_on_ns'][1]:.1f} ns | "
      "yes (board constant, ±5 ns over temp) |")
    w(f"| node fall + divider RC + TLV3501, no DUT capacitor | {p['sense_c0_us'][0]:.3f}–{p['sense_c0_us'][1]:.3f} µs | "
      "fixed offset: calibrate with the typ value |")
    w(f"| extra from DUT capacitor (Ron·C, up to 100 nF) | up to {p['extra_c_us']:.3f} µs | no (depends on the DUT) |")
    w(f"| fixed offset (typ corner, C = 0, median DUT voltage) | **{p['offset_us']:.3f} µs** | subtract |")
    w(f"| variable error after subtracting the offset | **{p['var_lo_us']:+.3f} / {p['var_hi_us']:+.3f} µs** | "
      f"limit ±{LIMITS['closer_press_variable_us']:.0f} µs |")
    w("")
    w(f"J17 on CH1_A shifts the press latency by at most {cl['j17_shift_press_ns']:.1f} ns and the release by "
      f"{cl['j17_shift_release_us']:.2f} µs (worst DUT corner). Peak TMUX1101 current: "
      f"{cl['ipk_max']*1e3:.0f} mA (5 V DUT, 100 nF, fast corner{', R76 at −5 %' if board == 'current' else ', no R76'}), "
      f"{cl['ipk_max']*5.25/5*1e3:.0f} mA scaled to a 5.25 V DUT rail; Ipeak rating 300 mA. "
      f"Pulse I²t {cl['i2t_max']*1e6:.2f} A²·µs.\n")
    rl = cl["release_vs_dut"]
    w(f"Release: the long release latencies are the DUT's own RC (pull-up × node capacitance), not the board. "
      f"SENSE1 falls when the node rises through ~0.9 V, before the DUT's 0.7·VDD input threshold: "
      f"SENSE1 − DUT crossing = {-rl['lead_max_us']:.1f} to {-rl['lead_min_us']:+.2f} µs (negative = SENSE1 first; "
      f"the small positive lag is a 1.8 V DUT with no capacitor, where 0.7·VDD is only 1.26 V); in {rl['never']} of {rl['n']} release cases the node never reaches 0.7·VDD "
      f"(see the idle-level table). Release onsets therefore sit at the start of the DUT's RC edge, "
      f"as for a mechanical switch opening.\n")
    w("DUT node idle level (closer open) vs 0.7·VDD (CMOS VIH), worst corner per pull-up:\n")
    w("| DUT | pull-up | idle, J17 off | idle, J17 on A | 0.7·VDD | OK |")
    w("|---|---|---|---|---|---|")
    for row in cl["idle"]:
        w(f"| {row['vdut']} V | {row['rpu']} | {row['off']:.2f} V ({row['off']/row['vdut']*100:.0f} %) | "
          f"{row['on']:.2f} V ({row['on']/row['vdut']*100:.0f} %) | {0.7*row['vdut']:.2f} V | "
          f"{'yes' if row['ok'] else '**no**'} |")
    w("")
    if cl.get("xcheck"):
        x = cl["xcheck"]
        w(f"Vendor cross-check (TI TLV3501 + OPA365, typ corner, {x['n']} cases): max |vendor − generic| = "
          f"{x['max_diff_ns']:.1f} ns on press; release within {x['max_rel_release_pct']:.1f} % (TI's model "
          "has a 1 mV input offset, which moves the crossing of a slow RC edge).")
    if cl.get("tmux_check"):
        d = max(abs(r["vendor"]["t_out"] - r["generic"]["t_out"]) for r in cl["tmux_check"]) * 1e9
        w(f" TI TMUX1101 model (5 V only) vs generic, 47k, 0–100 nF: max |Δ| = {d:.1f} ns.")
    w("\n")

    # ---- motion
    mo = R["motion"]
    w("### 2. MOTION → TIM2_CH3\n")
    w("Sensor pin 50 % → MOTION 50 %. Grid: VDDIO 1.8/3.3 V × fall time 5/50/300 ns × push-pull/open-drain "
      "(50k pull-up) × cable 10/50/150 pF × corners, J17 off/on.\n")
    w("| J17 | from pin 50 %: min–max ns | from edge start: min–max ns | spread ns |")
    w("|---|---|---|---|")
    for j in ("0", "1"):
        s = mo["summary"][j]
        w(f"| {'on (MOT)' if j == '1' else 'off'} | {s['mid'][0]:.1f}–{s['mid'][1]:.1f} | "
          f"{s['start'][0]:.1f}–{s['start'][1]:.1f} | {s['start'][1]-s['start'][0]:.1f} |")
    w("")
    w(f"Idle level with J17 on and a 50k pull-up (open drain): {mo['idle_od_j17']:.2f} V at 1.8 V VDDIO. "
      f"Fixed part (typ, 3.3 V, 50 ns, 50 pF): {mo['typ_ns']:.1f} ns; the rest is the sensor's own edge "
      f"(fall time × threshold fraction).\n")
    if mo.get("xcheck_ns") is not None:
        w(f"Vendor cross-check (TI TLV3501, typ): max |vendor − generic| = {mo['xcheck_ns']:.1f} ns.\n")
    w("\n")

    # ---- solenoid
    w("### 3. Solenoid driver\n")
    w("TSN0101B as 10 Ω + L (assumed 5–50 mH; not on the label), 12 V, BUK9M15-60E driven by 74AHCT1G125 + 22 Ω. "
      "`typ`: SMAJ18A mid VBR, 40 Ω driver, 25 °C. `worst`: SMAJ18A max VBR 22.1 V, 70 Ω driver, Vth 2.1 V, "
      "RDS(on) ×1.5, 70 °C. Pull-in current assumed between 0.6 A and 0.9 A.\n")
    w("| L | JP5 | corner | Vds peak V | % of 60 V | TVS E mJ | TVS P pk W | FET on→off ns | release to 10 % ms | "
      "cmd → 0.6 A ms | cmd → 0.9 A ms | SOL_SENSE µs | FET E/pulse µJ |")
    w("|---|---|---|---|---|---|---|---|---|---|---|---|---|")
    def ms(x):
        return "—" if x is None else f"{x * 1e3:.2f}"

    for r in R["solenoid"]:
        w(f"| {r['lsol']*1e3:.0f} mH | {'fitted (slow)' if r['jp5'] else 'open (fast)'} | {r['corner']} | "
          f"{r['vds_max']:.1f} | {r['vds_max']/60*100:.0f} % | {r['e_tvs']*1e3:.2f} | {r['p_tvs_pk']:.1f} | "
          f"{fmt_ns(r['t_fet_off'])} | {ms(r['t_release'])} | {ms(r['t_i0.6'])} | {ms(r['t_i0.9'])} | "
          f"{fmt_us(r['t_sense'])} | {(r['e_fet_on']+r['e_fet_off'])*1e6:.1f} |")
    s = R["solenoid_derived"]
    w("")
    w(f"FET conduction loss at 1.18 A: {s['p_cond_mw']:.0f} mW while on (typ) / {s['p_cond_worst_mw']:.0f} mW (worst); "
      f"average at SOLRUN 300/150 ms incl. switching: {s['p_avg_mw']:.0f} mW. "
      f"TVS (fast decay, 50 mH, worst): {s['e_tvs_max_mj']:.1f} mJ per pulse, {s['p_tvs_avg_mw']:.0f} mW average "
      f"at 300 ms; peak {s['p_tvs_pk_max']:.0f} W vs 400 W (10/1000 µs). Scope divider max "
      f"{s['vsc_max']:.2f} V (OPA365 input limit {LIMITS['scope_vin_max']} V).\n\n")

    # ---- rail
    w("### 4. 12 V rail\n")
    w("Adapter 12 V (0.1 or 0.3 Ω) + 470 µF, 1.5 m cable (1.2 µH, 60 mΩ), F2 at R1max 30 mΩ, F3 at 160 mΩ. "
      "Solenoid FET and EM switch on at the same instant.\n")
    w("| case | +12V min V | SOL_12V min V | +12V max V | F2 peak A | F3 peak A | F2 I²t A²s | F3 I²t A²s |")
    w("|---|---|---|---|---|---|---|---|")
    for r in R["rail"]:
        hot = r["params"].get("hot")
        vmin = "—" if hot else f"{r['v12_min']:.2f}"
        smin = "—" if hot else f"{r['sol12_min']:.2f}"
        w(f"| {r['case']} | {vmin} | {smin} | {r['v12_max']:.2f} | {r['f2_ipk']:.2f} | "
          f"{r['f3_ipk']:.2f} | {r['f2_i2t']:.3f} | {r['f3_i2t']:.3f} |")
    w("")
    w("Hot-plug rows (C51 at its nominal value and 30 mΩ): board capacitors start discharged, so the minimum is "
      "not meaningful; the peak current is the capacitor charge through the cable. Corners per case in "
      "\"Hot-plug\" below.\n")
    w("Polyfuse steady-state check (RMS, the PTCs respond in seconds):\n")
    w("| case | F2 RMS A | F2 Ihold 20 °C / 40 °C | F3 RMS A | F3 Ihold 25 °C / 40 °C |")
    w("|---|---|---|---|---|")
    for r in R["fuse_rms"]:
        w(f"| {r['case']} | {r['f2_rms']:.2f} | {F2['ihold'][20]:.2f} / {F2['ihold'][40]:.2f} | {r['f3_rms']:.2f} | "
          f"{F3['ihold'][25]:.2f} / {F3['ihold'][40]:.2f} |")
    w("\n")

    # ---- C51 corners
    rc = R["rail_c51"]
    w("#### C51 (DRV8871 VM bulk) corners\n")
    for part, P in C51_PARTS.items():
        w(f"- {P['name']}: {P['c'][0]}F / {P['c'][1]}F (± 20 %), ESR {P['esr'][0]:g} / {P['esr'][1]:g} Ω, "
          f"ripple rating {P['irated']:.2f} A rms at {P['frated']}, frequency multipliers "
          f"{' / '.join(f'{k:.2g}' for k in P['kf'])} (< 1 kHz / 1–10 kHz / 10–100 kHz / ≥ 100 kHz)")
    w("")
    w("Every rail case above at each corner of the chosen part (worst over the 14 cases), the other parts "
      "on the EM-chopping (weak adapter) and hot-plug cases. Ripple here is at ITRIP typ and 14 µs on; "
      "the ITRIP / on-time sweep is below.\n")
    w("| part | C51 | ESR Ω | +12V min V | +12V max V | hot-plug peak A | hot-plug I²t A²s | C51 peak A | "
      "C51 ripple A rms | ripple at 100 kHz eq. A | rating / eq. | D3 clamp peak W |")
    w("|---|---|---|---|---|---|---|---|---|---|---|---|")
    for part, P in C51_PARTS.items():
        for c, esr in itertools.product(P["c"], P["esr"]):
            rows = [r for r in rc["rail"] if r["part"] == part and r["c51"] == c and r["r51"] == esr]
            norm = [r for r in rows if not r["params"].get("hot")]
            hot = [r for r in rows if r["params"].get("hot")]
            chop = [r for r in norm if r["params"].get("em") == 1]
            irms = max(r["c51_irms"] for r in chop)
            ieq = max(r["c51_ieq"] for r in chop)
            w(f"| {part} | {c}F | {esr:g} | {min(r['v12_min'] for r in norm):.2f} | "
              f"{max(r['v12_max'] for r in rows):.2f} | {max(r['f2_ipk'] for r in hot):.1f} | "
              f"{max(r['f2_i2t'] for r in hot):.3f} | "
              f"{max(r['c51_ipk'] for r in rows):.1f} | {irms:.2f} | {ieq:.2f} | {P['irated'] / ieq:.2f} | "
              f"{max(r['d3_ppk'] for r in rows):.1f} |")
    w("")
    w("##### C51 ripple: ITRIP × chopping on/off time\n")
    w("DRV8871 ITRIP = A_ITRIP / R60 with A_ITRIP 59 / 64 / 69 kV (min / typ / max, SLVSCY9 6.5, specified at "
      "1 A and used as the spread at 2 A too) and R60 30 kΩ ± 1 %; tOFF 25 µs (typ) slow decay; the on-time "
      "depends on the EM coil (unknown) and is swept, 50 % duty (largest AC RMS) also at tOFF 20 / 30 µs. "
      "Solenoid on, adapter 0.1 and 0.3 Ω, every C51 corner. The capacitor current's spectrum is split "
      "into the datasheet's frequency bands and referred to the rated frequency "
      "(√Σ (I_band / multiplier)², equal ESR heating). Worst row per ITRIP case and on/off time:\n")
    w("| part | ITRIP | on / off µs | ITRIP A | worst corner | C51 A rms | 10–100 kHz A | ≥ 100 kHz A | "
      "at 100 kHz eq. A | rating / eq. |")
    w("|---|---|---|---|---|---|---|---|---|---|")
    groups = {}
    for r in rc["ripple"]:
        k = (r["part"], r["itrip_case"], r["params"]["emon"], r["params"]["emoff"])
        if k not in groups or r["c51_ieq"] > groups[k]["c51_ieq"]:
            groups[k] = r
    for (part, iname, on, off), r in groups.items():
        P = C51_PARTS[part]
        b = r["c51_band_rms"]
        w(f"| {part} | {iname} | {on[:-1]} / {off[:-1]} | {r['itrip']:.3f} | {r['c51']}F {r['r51']:g} Ω, "
          f"{r['params']['radp']} Ω adapter | {r['c51_irms']:.2f} | {b[2]:.2f} | {b[3]:.2f} | {r['c51_ieq']:.2f} | "
          f"{P['irated'] / r['c51_ieq']:.2f} |")
    w("")
    w("Solenoid clamp (fast decay, worst corner) at the chosen part's C51 corners:\n")
    w("| L | C51 | ESR Ω | Vds peak V | TVS P pk W | TVS E mJ |")
    w("|---|---|---|---|---|---|")
    for r in rc["solenoid"]:
        w(f"| {r['lsol']*1e3:.0f} mH | {r['c51']['c51']}F | {r['c51']['r51']} | {r['vds_max']:.1f} | "
          f"{r['p_tvs_pk']:.0f} | {r['e_tvs']*1e3:.1f} |")
    w("")
    w("##### Hot-plug (board plugged into a live adapter, all capacitors discharged)\n")
    w("Peak current and I²t per case and C51 corner. The plug contact closes in 10 ns at t = 10 µs; the pulse "
      "width is the full width at half maximum of the F2 / D2 current.\n")
    w("| part | C51 | ESR Ω | adapter / cable | peak A | FWHM µs | I²t A²s |")
    w("|---|---|---|---|---|---|---|")
    for r in rc["rail"]:
        if r["params"].get("hot"):
            w(f"| {r['part']} | {r['c51']}F | {r['r51']:g} | {r['params']['radp']} Ω / "
              f"{r['params'].get('lcab', '1.2u')[:-1]} µH | {r['f2_ipk']:.2f} | {r['f2_fwhm']*1e6:.1f} | "
              f"{r['f2_i2t']:.4f} |")
    w("")
    hot = [r for r in rc["rail"] if r["params"].get("hot") and r["part"] == C51_PART]
    hp = max(hot, key=lambda r: r["f2_ipk"])
    hi = max(hot, key=lambda r: r["f2_i2t"])
    w(f"Chosen part: largest peak {hp['f2_ipk']:.1f} A ({hp['c51']}F, {hp['r51']*1e3:.0f} mΩ, adapter "
      f"{hp['params']['radp']} Ω, cable {hp['params'].get('lcab', '1.2u')[:-1]} µH; {hp['f2_fwhm']*1e6:.0f} µs FWHM, "
      f"{hp['f2_i2t']:.3f} A²s); largest I²t {hi['f2_i2t']:.3f} A²s ({hi['c51']}F, {hi['r51']*1e3:.0f} mΩ, adapter "
      f"{hi['params']['radp']} Ω, cable {hi['params'].get('lcab', '1.2u')[:-1]} µH; {hi['f2_ipk']:.1f} A peak, "
      f"{hi['f2_fwhm']*1e6:.0f} µs FWHM). D2 SS34: IFSM 80 A for one 8.3 ms half sine "
      f"(I²t {D2_I2T:.1f} A²s). F2's 50 A Imax is its interrupt rating at 24 V; here F2 only conducts a short "
      f"charging pulse at ≤ 1.5 V and its I²t is far below the polyfuse trip energy (polyfuse I²t check), "
      f"so the 50 A rating neither qualifies nor disqualifies it. Bring-up order: plug the 12 V jack in "
      f"first, then switch the adapter on (its soft start charges the capacitors, no pulse); hot-plugging "
      f"into a live adapter stays within the numbers above for occasional use.\n\n")

    # ---- scope
    w("### 5. Scope buffer (OPA365, +5 V, R75 100 Ω)\n")
    w("| model | load | crossover MHz | phase margin ° | overshoot at OPA out % | overshoot at probe % | "
      "rise at probe ns | delay src→probe ns |")
    w("|---|---|---|---|---|---|---|---|")
    for r in R["scope"]:
        load = (f"lumped {r['ccab']*1e12:.0f} pF + {r['cprobe']*1e12:.0f} pF" if r["load"] == 0
                else f"1 m 50 Ω coax + {r['cprobe']*1e12:.0f} pF")
        w(f"| {r['models']['OPA365']} | {load} | {r['fc']/1e6:.0f} | {r['pm']:.1f} | {r['v(scope_buf)_ovs']:.1f} | "
          f"{r['v(prb)_ovs']:.1f} | {fmt_ns(r['v(prb)_tr'])} | {fmt_ns(r['delay_src_prb'])} |")
    w("")
    w("\n")

    # ---- checks
    w("### Checks\n")
    w("| # | check | value | limit | margin | result |")
    w("|---|---|---|---|---|---|")
    for c in R["checks"]:
        w(f"| {c['id']} | {c['name']} | {c['value']} | {c['limit']} | {c['margin']} | "
          f"{'PASS' if c['ok'] else '**FAIL**'} |")
    return "\n".join(L) + "\n"


def derive(R, board):
    """Reduce raw results to the numbers the summary and the checks use."""
    cl = R["closer"]
    res = cl["raw"]
    cl["summary"] = summarize_closer(res)
    press = [r for r in res if r["edge"] == 0 and r["j17"] == 0]
    tm = [(r["t_sw"] - r["t_cmd"]) * 1e9 for r in press if r["t_sw"] is not None]
    c0 = [r["lat"] for r in press if r["cdut"] == 0]
    typ_c0 = [r["lat"] for r in press if r["cdut"] == 0 and r["corner"] == "typ" and r["vdut"] == 3.3]
    offset = float(np.median(typ_c0))
    lats = [r["lat"] for r in press]
    by_key = {}
    for r in press:
        by_key.setdefault((r["vdut"], r["rpu"], r["corner"]), {})[r["cdut"]] = r["lat"]
    extra_c = max(v[100e-9] - v[0.0] for v in by_key.values())
    cl["press_breakdown"] = dict(tmux_on_ns=(min(tm), max(tm)), sense_c0_us=(min(c0) * 1e6, max(c0) * 1e6),
                                 extra_c_us=extra_c * 1e6, offset_us=offset * 1e6,
                                 var_lo_us=(min(lats) - offset) * 1e6, var_hi_us=(max(lats) - offset) * 1e6)
    # J17 shift
    def shift(edge):
        d = {}
        for r in res:
            if r["edge"] == edge and r["lat"] is not None:
                d.setdefault((r["vdut"], r["rpu"], r["cdut"], r["corner"]), {})[r["j17"]] = r["lat"]
        return max(abs(v[1] - v[0]) for v in d.values() if len(v) == 2)
    cl["j17_shift_press_ns"] = shift(0) * 1e9
    cl["j17_shift_release_us"] = shift(1) * 1e6
    cl["ipk_max"] = max(r["ipk"] for r in press)
    cl["i2t_max"] = max(r["i2t"] for r in press)
    rel = [r for r in res if r["edge"] == 1]
    leads = [r["t_vih"] - r["t_out"] for r in rel if r["t_vih"] is not None and r["t_out"] is not None]
    cl["release_vs_dut"] = dict(n=len(rel), never=sum(1 for r in rel if r["t_vih"] is None),  # noqa: E501
                                lead_min_us=min(leads) * 1e6, lead_max_us=max(leads) * 1e6,
                                late=sum(1 for x in leads if x < 0))
    idle = []
    for v in VDUTS:
        for rp in RPUS:
            rows = [r for r in res if r["vdut"] == v and r["rpu"] == rp and r["edge"] == 0]
            off = min(r["v_idle"] for r in rows if r["j17"] == 0)
            on = min(r["v_idle"] for r in rows if r["j17"] == 1)
            idle.append(dict(vdut=v, rpu=rp, off=off, on=on, ok=min(off, on) >= 0.7 * v))
    cl["idle"] = idle
    if cl["xcheck_raw"]:
        gen = {(r["edge"], r["vdut"], r["rpu"], r["cdut"]): r["lat"] for r in res
               if r["corner"] == "typ" and r["j17"] == 0}
        dp = [abs(r["lat"] - gen[(0, r["vdut"], r["rpu"], r["cdut"])]) * 1e9
              for r in cl["xcheck_raw"] if r["lat"] is not None and r["edge"] == 0]
        dr = [abs(r["lat"] / gen[(1, r["vdut"], r["rpu"], r["cdut"])] - 1) * 100
              for r in cl["xcheck_raw"] if r["lat"] is not None and r["edge"] == 1]
        cl["xcheck"] = dict(n=len(dp) + len(dr), max_diff_ns=max(dp), max_rel_release_pct=max(dr))

    mo = R["motion"]
    mres = mo["raw"]
    mo["summary"] = {}
    for j in (0, 1):
        rows = [r for r in mres if r["j17"] == j and r["d_start"] is not None]
        mo["summary"][str(j)] = dict(mid=(min(r["d_mid"] for r in rows) * 1e9, max(r["d_mid"] for r in rows) * 1e9),
                                     start=(min(r["d_start"] for r in rows) * 1e9,
                                            max(r["d_start"] for r in rows) * 1e9),
                                     missing=sum(1 for r in mres if r["j17"] == j and r["d_start"] is None))
    mo["idle_od_j17"] = min(r["v_idle"] for r in mres if r["od"] == 1 and r["j17"] == 1 and r["vio"] == 1.8)
    mo["typ_ns"] = [r["d_mid"] for r in mres if r["vio"] == 3.3 and r["tf"] == 50e-9 and r["ccab"] == 50e-12
                    and r["corner"] == "typ" and r["j17"] == 0 and r["od"] == 0][0] * 1e9
    if mo["xcheck_raw"]:
        gen = {(r["vio"], r["tf"], r["od"], r["ccab"]): r["d_mid"] for r in mres if r["corner"] == "typ" and r["j17"] == 0}
        mo["xcheck_ns"] = max(abs(r["d_mid"] - gen[(r["vio"], r["tf"], r["od"], r["ccab"])]) * 1e9
                              for r in mo["xcheck_raw"])

    sol = R["solenoid"]
    typ = [r for r in sol if r["corner"] == "typ"]
    worst = [r for r in sol if r["corner"] == "worst"]
    e_sw = max(r["e_fet_on"] + r["e_fet_off"] for r in sol)
    p_cond = max(r["p_fet_cond"] for r in typ)
    p_cond_w = max(r["p_fet_cond"] for r in worst)
    R["solenoid_derived"] = dict(
        p_cond_mw=p_cond * 1e3, p_cond_worst_mw=p_cond_w * 1e3,
        p_avg_mw=(p_cond_w * 0.150 + e_sw) / 0.300 * 1e3,
        e_tvs_max_mj=max(r["e_tvs"] for r in sol) * 1e3,
        p_tvs_avg_mw=max(r["e_tvs"] for r in sol) / 0.300 * 1e3,
        p_tvs_pk_max=max(r["p_tvs_pk"] for r in sol),
        vsc_max=max(r["vsc_div_max"] for r in sol),
        vds_max=max(r["vds_max"] for r in sol))

    # ---- checks
    C = []

    def add(name, value, limit, margin, ok):
        C.append(dict(id=len(C) + 1, name=name, value=value, limit=limit, margin=margin, ok=bool(ok)))

    p = cl["press_breakdown"]
    var = max(abs(p["var_lo_us"]), abs(p["var_hi_us"]))
    add("closer press: variable error after offset", f"±{var:.3f} µs", f"±{LIMITS['closer_press_variable_us']:.0f} µs",
        f"{LIMITS['closer_press_variable_us']-var:.2f} µs", var < LIMITS["closer_press_variable_us"])
    add("closer press: J17 (scope on A) shift", f"{cl['j17_shift_press_ns']:.1f} ns", "< 100 ns",
        f"{100/max(cl['j17_shift_press_ns'],0.01):.0f}×", cl["j17_shift_press_ns"] < 100)
    miss = sum(s["missing"] for s in cl["summary"].values())
    add("closer: SENSE1 edge seen in every corner (press and release)", f"{miss} missing", "0", "—", miss == 0)
    rv = cl["release_vs_dut"]
    lag = max(0.0, -rv["lead_min_us"])
    add("closer release: SENSE1 lag behind the DUT's 0.7·VDD crossing (worst)", f"{lag:.2f} µs",
        "≤ 1 µs", f"{1 - lag:.2f} µs", lag <= 1.0)
    worst_idle = min(min(r["off"], r["on"]) / r["vdut"] for r in cl["idle"])
    add("closer: DUT idle level, worst (100k pull-up, J17 on)", f"{worst_idle*100:.0f} % VDD",
        f"≥ {LIMITS['closer_idle_frac_min']*100:.0f} % VDD", f"{(worst_idle-LIMITS['closer_idle_frac_min'])*100:+.0f} pt",
        worst_idle >= LIMITS["closer_idle_frac_min"])
    ipk = cl["ipk_max"] * 5.25 / 5
    add("closer: TMUX1101 peak current, 100 nF DUT cap at 5.25 V (fast corner)", f"{ipk*1e3:.0f} mA",
        "≤ 300 mA (Ipeak)", f"{(0.3-ipk)*1e3:.0f} mA", ipk <= 0.3)
    ms = mo["summary"]
    mvar = max(s["start"][1] - s["start"][0] for s in ms.values()) / 1e3
    add("MOTION: delay spread (all corners, J17 on/off)", f"{mvar*1e3:.0f} ns", f"{LIMITS['motion_variable_us']*1e3:.0f} ns",
        f"{LIMITS['motion_variable_us']/mvar:.0f}×", mvar < LIMITS["motion_variable_us"])
    sd = R["solenoid_derived"]
    add("solenoid: peak drain voltage (fast decay, worst)", f"{sd['vds_max']:.1f} V", "48 V (80 % of 60 V)",
        f"{60-sd['vds_max']:.1f} V to rating", sd["vds_max"] < LIMITS["sol_vds_max_frac"] * 60)
    add("solenoid: TVS peak power per pulse", f"{sd['p_tvs_pk_max']:.0f} W", "400 W (10/1000 µs)",
        f"{400/max(sd['p_tvs_pk_max'],1e-3):.0f}×", sd["p_tvs_pk_max"] < 400)
    add("solenoid: TVS average power at SOLRUN 300 ms", f"{sd['p_tvs_avg_mw']:.0f} mW", "≤ 500 mW (SMA, derated)",
        f"{500/max(sd['p_tvs_avg_mw'],1e-3):.1f}×", sd["p_tvs_avg_mw"] < 500)
    add("solenoid: FET average dissipation", f"{sd['p_avg_mw']:.0f} mW", "≤ 500 mW (LFPAK33 on FR4)",
        f"{500/sd['p_avg_mw']:.0f}×", sd["p_avg_mw"] < 500)
    vmin = min(r["v12_min"] for r in R["rail"] if not r["params"].get("hot"))
    add("12 V rail: minimum during solenoid + EM start", f"{vmin:.2f} V", f"> {LIMITS['rail_min_v']} V (DRV8871 UVLO)",
        f"{vmin-LIMITS['rail_min_v']:.1f} V", vmin > LIMITS["rail_min_v"])
    vmax = max(r["v12_max"] for r in R["rail"])
    add("12 V rail: hot-plug overshoot", f"{vmax:.2f} V", "< 16.7 V (SMAJ15A VBR min), 25 V caps",
        f"{16.7-vmax:.1f} V", vmax < 16.7)
    f2rms = max(r["f2_rms"] for r in R["fuse_rms"] if "EM off" in r["case"])
    add("F2 RMS, worst solenoid duty, EM off", f"{f2rms:.2f} A", f"{F2['ihold'][40]:.2f} A hold @ 40 °C",
        f"{F2['ihold'][40]/f2rms:.1f}×", f2rms < F2["ihold"][40])
    f3rms = max(r["f3_rms"] for r in R["fuse_rms"])
    add("F3 RMS, worst solenoid duty (500/501 ms)", f"{f3rms:.2f} A", f"{F3['ihold'][40]:.2f} A hold @ 40 °C",
        f"{F3['ihold'][40]/f3rms:.2f}×", f3rms < F3["ihold"][40])
    i2t = max(max(r["f2_i2t"], r["f3_i2t"]) for r in R["rail"])
    add("polyfuse event I²t (hot-plug / start) vs F3 trip point 8 A × 0.5 s", f"{i2t:.3f} A²s", "32 A²s",
        f"{32/i2t:.0f}×", i2t < 32)
    rc = R["rail_c51"]
    mine = [r for r in rc["rail"] if r["part"] == C51_PART]
    P = C51_PARTS[C51_PART]
    corner = f"C51 {P['c'][0]}F/{P['c'][1]}F × ESR {P['esr'][0]:g}/{P['esr'][1]:g} Ω"
    v = min(r["v12_min"] for r in mine if not r["params"].get("hot"))
    add(f"12 V rail minimum, {corner}", f"{v:.2f} V", f"> {LIMITS['rail_min_v']} V (DRV8871 UVLO)",
        f"{v-LIMITS['rail_min_v']:.1f} V", v > LIMITS["rail_min_v"])
    v = max(r["v12_max"] for r in mine)
    add(f"12 V rail maximum incl. hot-plug, {corner}", f"{v:.2f} V", "< 16.7 V (SMAJ15A VBR min), 25 V caps",
        f"{16.7-v:.1f} V", v < 16.7)
    hot = [r for r in mine if r["params"].get("hot")]
    r = max(hot, key=lambda r: r["f2_ipk"])
    add(f"hot-plug peak current (SS34 D2), {corner}; {r['c51']}F {r['r51']*1e3:.0f} mΩ, "
        f"{r['params']['radp']} Ω / {r['params'].get('lcab', '1.2u')[:-1]} µH, {r['f2_fwhm']*1e6:.0f} µs FWHM",
        f"{r['f2_ipk']:.1f} A", f"{D2_IFSM:.0f} A (SS34 IFSM)", f"{D2_IFSM/r['f2_ipk']:.1f}×", r["f2_ipk"] < D2_IFSM)
    r = max(hot, key=lambda r: r["f2_i2t"])
    add(f"hot-plug I²t (SS34 D2), {corner}; {r['c51']}F {r['r51']*1e3:.0f} mΩ, "
        f"{r['params']['radp']} Ω / {r['params'].get('lcab', '1.2u')[:-1]} µH",
        f"{r['f2_i2t']:.3f} A²s", f"{D2_I2T:.1f} A²s (80 A, 8.3 ms half sine)", f"{D2_I2T/r['f2_i2t']:.0f}×",
        r["f2_i2t"] < D2_I2T)
    rip = [r for r in rc["ripple"] if r["part"] == C51_PART]
    r = max(rip, key=lambda r: r["c51_ieq"])
    m = P["irated"] / r["c51_ieq"]
    add(f"C51 ripple, worst of ITRIP 59–69 kV / R60 ± 1 % × on-time 5–400 µs × {corner}; "
        f"{r['itrip_case']}, on {r['params']['emon'][:-1]} / off {r['params']['emoff'][:-1]} µs, {r['c51']}F "
        f"{r['r51']*1e3:.0f} mΩ ({r['c51_irms']:.2f} A rms)",
        f"{r['c51_ieq']:.2f} A at 100 kHz eq.", f"{P['irated']:.2f} A ({P['frated']}) / {C51_MARGIN_MIN:.2f}",
        f"{m:.2f}×", m >= C51_MARGIN_MIN)
    v = max(r["d3_ppk"] for r in mine)
    add(f"D3 SMAJ15A clamp peak power, {corner}", f"{v:.1f} W", "400 W (10/1000 µs)", "—" if v < 1 else f"{400/v:.0f}×",
        v < 400)
    v = max(r["vds_max"] for r in rc["solenoid"])
    pk = max(r["p_tvs_pk"] for r in rc["solenoid"])
    add(f"solenoid clamp at {corner}: drain peak / TVS peak power", f"{v:.1f} V / {pk:.0f} W",
        "48 V / 400 W", f"{48-v:.1f} V", v < LIMITS["sol_vds_max_frac"] * 60 and pk < 400)
    pm = min(r["pm"] for r in R["scope"] if r["ccab"] <= 300e-12)
    add("scope buffer: phase margin, ≤ 300 pF + probe", f"{pm:.1f}°", f"≥ {LIMITS['scope_pm_min_deg']:.0f}°",
        f"{pm-LIMITS['scope_pm_min_deg']:+.1f}°", pm >= LIMITS["scope_pm_min_deg"])
    add("scope buffer: solenoid divider input (12 V + flyback)", f"{sd['vsc_max']:.2f} V",
        f"≤ {LIMITS['scope_vin_max']} V", f"{LIMITS['scope_vin_max']-sd['vsc_max']:.2f} V",
        sd["vsc_max"] <= LIMITS["scope_vin_max"])
    R["checks"] = C


# ---------------------------------------------------------------------------------------------
def plots(R, board):
    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
    except ImportError:
        print("matplotlib not installed: no plots")
        return
    plt.rcParams.update({"font.size": 9, "axes.grid": True, "grid.alpha": 0.3, "figure.dpi": 110})
    tag = "" if board == "current" else f"_{board.replace('.', '')}"

    # closer: latency vs C per DUT voltage (J17 off), typ corner + fast/slow band
    res = R["closer"]["raw"]
    fig, axs = plt.subplots(1, 2, figsize=(9, 3.4))
    colors = {1.8: "#4C78A8", 3.3: "#F58518", 5.0: "#54A24B"}
    for ax, edge, title in ((axs[0], 0, "press (node falls)"), (axs[1], 1, "release (node rises)")):
        for v in VDUTS:
            for rp, ls in zip(RPUS, ("-", "--", ":")):
                ys = [[r["lat"] * 1e6 for r in res if r["edge"] == edge and r["j17"] == 0 and r["vdut"] == v
                       and r["rpu"] == rp and r["cdut"] == c and r["corner"] == k][0] for c in CDUTS for k in ("typ",)]
                ax.plot([max(c * 1e9, 0.1) for c in CDUTS], ys, ls, color=colors[v],
                        label=f"{v} V, {rp}" if edge == 0 or True else None, marker="o", ms=3)
        ax.set_xscale("log")
        ax.set_yscale("log")
        ax.set_xlabel("DUT node capacitance, nF (0 plotted at 0.1)")
        ax.set_ylabel("CTRL1 → SENSE1, µs")
        ax.set_title(title)
    axs[1].legend(fontsize=7, ncol=1, loc="upper left")
    fig.tight_layout()
    fig.savefig(os.path.join(RES, f"closer_latency{tag}.png"))
    plt.close(fig)

    # closer waveform, worst press corner
    params = dict(edge=0, vdut=3.3, vsw=3.3, rpu="100k", cdut="100n", ron="9.5", ttran="17n", tpd="10n",
                  cpar="5p", j17=1, **BOARDS[board])
    vec, _ = simlib.run("closer_sense.cir", params, temp=70, tran=("0.2n", "8u", 0, "2n"), use_vendor=False)
    t = vec["time"] * 1e6
    fig, ax = plt.subplots(figsize=(7, 3.2))
    for k, lab in (("v(ctrl1)", "CTRL1"), ("v(node)", "DUT node / CH1_A"), ("v(sense1_d)", "SENSE1_D (IN−)"),
                   ("v(sense1)", "SENSE1 (to PA15)"), ("v(scope_out)", "J8 scope out")):
        ax.plot(t, vec[k], label=lab)
    ax.axhline(VTH, color="grey", lw=0.6, ls="--")
    ax.set_xlabel("µs")
    ax.set_ylabel("V")
    ax.set_title("Press, slow corner: 3.3 V DUT, 100k, 100 nF, Ron 9.5 Ω, 70 °C, J17 on")
    ax.legend(fontsize=7)
    fig.tight_layout()
    fig.savefig(os.path.join(RES, f"closer_wave{tag}.png"))
    plt.close(fig)

    if board != "current":
        return
    # MOTION waveform
    fig, ax = plt.subplots(figsize=(7, 3.0))
    for vio, tf in ((3.3, 50e-9), (1.8, 300e-9)):
        vec, _ = simlib.run("motion.cir", dict(vio=vio, tf=f"{tf:g}", j17=1), use_vendor=False)
        tt = vec["time"] * 1e9 - 1000
        ax.plot(tt, vec["v(pin)"], label=f"sensor pin {vio} V, tf {tf*1e9:.0f} ns")
        ax.plot(tt, vec["v(motion)"], "--", label=f"MOTION out ({vio} V)")
    ax.set_xlim(-50, 600)
    ax.axhline(VTHM, color="grey", lw=0.6, ls="--")
    ax.set_xlabel("ns from sensor edge start")
    ax.set_ylabel("V")
    ax.legend(fontsize=7)
    fig.tight_layout()
    fig.savefig(os.path.join(RES, "motion_wave.png"))
    plt.close(fig)

    # solenoid waveforms
    fig, axs = plt.subplots(1, 2, figsize=(9, 3.4))
    for jp5, ls in ((1, "-"), (0, "--")):
        d = simlib.tempfile.mkdtemp()
        solenoid_case((15e-3, jp5, "worst", d))
        vec = simlib.load_wrdata(os.path.join(d, "out.dat"))
        simlib.shutil.rmtree(d, ignore_errors=True)
        tt = vec["time"] * 1e3
        lab = "JP5 fitted (slow decay)" if jp5 else "JP5 open (fast decay)"
        axs[0].plot(tt, vec["i(visol)"], ls, label=lab)
        toff = 1 + max(10 * 15e-3 / 10.0, 5e-3) * 1e3     # ton + tdur in solenoid_case, ms
        m = (tt > toff - 0.05) & (tt < toff + 3)
        axs[1].plot(tt[m] - toff, vec["v(sol_sw)"][m], ls, label=lab)
    axs[0].set_xlabel("ms")
    axs[0].set_ylabel("coil current, A")
    axs[0].set_title("15 mH, worst corner")
    axs[0].legend(fontsize=7)
    axs[1].set_xlabel("ms after SOL_IN falls")
    axs[1].set_ylabel("drain (SOL_SW), V")
    axs[1].axhline(60, color="red", lw=0.6)
    axs[1].legend(fontsize=7)
    fig.tight_layout()
    fig.savefig(os.path.join(RES, "solenoid.png"))
    plt.close(fig)

    # rail droop
    fig, ax = plt.subplots(figsize=(7, 3.0))
    for kw, lab in ((dict(lsol="5m", em=1, radp=0.3, rf2=0.03, rf3=0.16), "5 mH + EM chopping, weak adapter"),
                    (dict(lsol="5m", em=2, radp=0.3, rf2=0.03, rf3=0.16), "5 mH + EM 2 A DC, weak adapter")):
        vec, _ = simlib.run("rail12.cir", kw, tran=("10n", "6m", 0, "0.5u"), use_vendor=False)
        tt = vec["time"] * 1e3
        ax.plot(tt, vec["v(+12v)"], label="+12V: " + lab)
        ax.plot(tt, vec["v(sol_12v)"], "--", label="SOL_12V: " + lab)
    ax.set_xlabel("ms")
    ax.set_ylabel("V")
    ax.legend(fontsize=7)
    fig.tight_layout()
    fig.savefig(os.path.join(RES, "rail12.png"))
    plt.close(fig)

    # scope step
    fig, ax = plt.subplots(figsize=(7, 3.0))
    for load, cc, cp, lab in ((0, 100e-12, 15e-12, "lumped 100 pF + 15 pF"), (1, 0, 15e-12, "1 m coax + 15 pF"),
                              (0, 1e-9, 15e-12, "lumped 1 nF + 15 pF")):
        vec, used = simlib.run("scope_buf.cir", dict(load=load, ccab=f"{cc:g}", cprobe=f"{cp:g}"),
                               use_vendor=simlib.vendor_available("OPA365"))
        tt = vec["time"] * 1e9
        ax.plot(tt, vec["v(prb)"], label=f"probe: {lab}")
        ax.plot(tt, vec["v(scope_buf)"], ":", label=f"OPA out: {lab}")
    ax.set_xlim(10, 120)
    ax.set_xlabel("ns")
    ax.set_ylabel("V")
    ax.set_title(f"1 → 2.5 V step through 220 Ω, OPA365 ({used['OPA365']} model)")
    ax.legend(fontsize=7)
    fig.tight_layout()
    fig.savefig(os.path.join(RES, "scope_step.png"))
    plt.close(fig)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--generic", action="store_true", help="generic models only (no vendor files)")
    ap.add_argument("--check", action="store_true", help="exit 1 when a check fails")
    ap.add_argument("--board", default="current", choices=sorted(BOARDS))
    ap.add_argument("--no-plots", action="store_true")
    ap.add_argument("--jobs", type=int, default=os.cpu_count())
    a = ap.parse_args()
    use_vendor = not a.generic
    os.makedirs(RES, exist_ok=True)
    R = {}
    with ProcessPoolExecutor(a.jobs) as pool:
        raw, xc = study_closer(pool, a.board, use_vendor)
        R["closer"] = dict(raw=raw, xcheck_raw=xc, tmux_check=tmux_vendor_check() if use_vendor else [])
        raw, xc = study_motion(pool, a.board, use_vendor)
        R["motion"] = dict(raw=raw, xcheck_raw=xc)
        R["solenoid"] = study_solenoid(pool)
        R["rail"] = study_rail(pool)
        R["rail_c51"] = study_rail_c51(pool)
        R["fuse_rms"] = fuse_rms()
        R["scope"] = study_scope(pool, use_vendor)
    derive(R, a.board)
    used = sorted({f"{k}={v}" for r in R["closer"]["raw"] + R["closer"]["xcheck_raw"] for k, v in r["models"].items()}
                  | {f"OPA365={r['models']['OPA365']}" for r in R["scope"]})
    note = ("generic models only" if not use_vendor or not simlib.vendor_available("TLV3501")
            else "corner sweeps on the generic models, cross-checked against TI vendor models (" + ", ".join(used) + ")")
    summary = write_summary(R, a.board, note)
    suffix = "" if a.board == "current" else "_" + a.board.replace(".", "")
    if not a.no_plots:
        plots(R, a.board)
    with open(os.path.join(RES, f"summary{suffix}.md"), "w") as f:
        f.write(summary)
    with open(os.path.join(RES, f"results{suffix}.json"), "w") as f:
        json.dump(R, f, indent=1, default=lambda o: float(o) if isinstance(o, np.floating) else str(o))
    if a.board == "current" and use_vendor and simlib.vendor_available("TLV3501"):
        readme = os.path.join(HERE, "README.md")
        if os.path.exists(readme):
            text = open(readme).read()
            b, e = "<!-- results:begin -->", "<!-- results:end -->"
            if b in text and e in text:
                text = text[: text.index(b) + len(b)] + "\n" + summary + text[text.index(e):]
                open(readme, "w").write(text)
    print(summary)
    failed = [c for c in R["checks"] if not c["ok"]]
    if a.check and failed:
        print("FAILED:", ", ".join(c["name"] for c in failed))
        sys.exit(1)


if __name__ == "__main__":
    main()
