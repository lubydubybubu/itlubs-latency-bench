#!/usr/bin/env python3
"""Error budget of the latency-derived polling rate (실 폴링레이트) at 1-24 kHz.

The page computes T_eff = sqrt(12) * sigma(latency) and 1e6 / T_eff (Hz): a device that
reports every T with a stimulus unrelated to its clock adds a U(0, T) wait, sigma = T/sqrt(12).
Board measurement noise e (onset input, report stamp, TIM2 quantisation) is independent of the
wait, so the variances add:

    sigma_meas^2 = T^2/12 + sigma_e^2     ->     f_est = f / sqrt(1 + 12 sigma_e^2 / T^2)

i.e. noise only ever lowers the estimate. This script states the noise terms (from the
simulation in run.py / README and the firmware), gives the analytic bias and checks it with a
Monte Carlo of whole runs (N = 1010 like a full run, N = 30 = the page's minimum), and shows
what a high-bandwidth endpoint (2 or 3 transactions per microframe) looks like through the
same estimator. Pure stdlib, about 10 s.

    python3 poll_error_budget.py            # print the tables, write results/poll_error_budget.md
    python3 poll_error_budget.py --check    # also exit 1 if a limit below fails (CI, sim job)
"""
import argparse
import math
import os
import random
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "results", "poll_error_budget.md")

TICK_US = 0.005  # TIM2 at 200 MHz: every stamp is an integer number of 5 ns ticks
UFRAME_US = 125.0


# --------------------------------------------------------------------------- noise terms
# Each term: (name, sampler() -> us, sigma in us, where the number comes from)
def two_point(lo, hi):
    """Worst case sigma for a bounded error: all mass at the two ends."""
    return (lambda: lo if random.random() < 0.5 else hi), (hi - lo) / 2


def uniform(lo, hi):
    return (lambda: random.uniform(lo, hi)), (hi - lo) / math.sqrt(12)


# closer -> SENSE1 variable error after the fixed 0.67 us offset: -0.45 / +4.81 us over every
# DUT condition and corner (run.py, README 5.1). Within one run (one DUT, one temperature) it is
# nearly constant; treating the whole span as per-sample noise, all of it at the two ends, is the
# largest sigma it can have.
CLOSER = two_point(-0.45, 4.81)
# MOTION input: spread within 0.25 us (run.py motion study)
MOTION = two_point(0.0, 0.25)
# Report stamp: TIM2 read right after the GRXSTSP pop (usbh.c). Delay after the packet is in the
# FIFO: IRQ entry + whatever the OTG_HS handler is doing (SOF, HAL, another packet's drain:
# a 1024-byte packet is 256 FIFO word reads, about 6.4 us at 400 MHz worst) and the TIM2/EXTI
# capture handlers that preempt it (a few hundred ns). ASSUMPTION, not measured: U(0.1, 1.0) us
# typical, U(0, 6.5) us as a bound. The real distribution comes from the board (STATUS
# usbh_isr_max_cyc / usbh_isr_mean_cyc and an analyzer, hardware/README.md 4.3.6).
STAMP_TYP = uniform(0.1, 1.0)
STAMP_WORST = uniform(0.0, 6.5)

MODES = {
    # name: (onset term, stamp term)
    "sensor (MOTION), typ stamp": (MOTION, STAMP_TYP),
    "click/key (closer), worst": (CLOSER, STAMP_WORST),
    "stress: sigma_e = 5 us": (two_point(-5.0, 5.0), (lambda: 0.0, 0.0)),
}


def sigma_e(mode):
    (_, s_on), (_, s_st) = MODES[mode]
    q = TICK_US / math.sqrt(12) * math.sqrt(2)  # two quantised stamps
    return math.sqrt(s_on ** 2 + s_st ** 2 + q ** 2)


def analytic_hz(t_us, se):
    return 1e6 / (t_us * math.sqrt(1 + 12 * se * se / (t_us * t_us)))


# --------------------------------------------------------------------------- devices
def q(t):
    return math.floor(t / TICK_US) * TICK_US


def latency_plain(t_us):
    """Reports every t_us (phase unrelated to the stimulus): wait U(0, T)."""
    return lambda: random.uniform(0, t_us)


BIT_US = 1.0 / 480.0  # HS bit time


def hb_bus(mps):
    """One high-bandwidth IN transaction on the HS bus, in us: IN token (SYNC 32 bits + PID +
    address/endpoint/CRC5 + EOP = 8 bytes), turnaround, DATA packet (SYNC + PID + payload +
    CRC16 + EOP = payload + 8 bytes, times a bit-stuffing factor), turnaround, ACK (6 bytes).
    Returns (token start -> DATA end, DATA end -> transaction end)."""
    turn = 0.2  # bus turnaround / inter-packet delay, assumption (USB 2.0 allows up to 192 bit times)
    stuff = random.uniform(1.0, 1.02)  # typical data; worst case all ones would be 7/6
    data_end = 8 * 8 * BIT_US + turn + (mps + 8) * 8 * BIT_US * stuff
    return data_end, turn + 6 * 8 * BIT_US


def hb_bus_nominal(mps):
    """token start -> ACK end of one transaction without stuffing, us"""
    return 8 * 8 * BIT_US + 0.2 + (mps + 8) * 8 * BIT_US + 0.2 + 6 * 8 * BIT_US


def burst_slot(tau, n):
    """Service and burst place of a report formed at device tick tau (us).

    The service at svc carries the n ticks in (svc - 125, svc]; the tick's position in that
    window, (tau - (svc - 125)) / (125 / n), lies in (0, n] and is fractional whenever the
    device's phase is not a multiple of 125/n. Its slot is ceil(position) - 1 (0 = oldest = first
    on the bus): position 0.16 and 1.16 (phase 10 us, n = 2) are slots 0 and 1, a tick exactly on
    the service (position n) is slot n - 1. Rounding the position instead put both reports of a
    phase below half a tick in slot 0. Returns (svc, slot)."""
    eps = 1e-9
    svc = math.ceil(tau / UFRAME_US - eps) * UFRAME_US  # first service at/after the tick
    pos = (tau - (svc - UFRAME_US)) / (UFRAME_US / n)
    k = math.ceil(pos - eps) - 1
    return svc, min(max(k, 0), n - 1)


def latency_hb(n, mps=1024, rearm=(0.3, 2.0)):
    """High-bandwidth endpoint, n transactions per microframe (mult = n-1).

    The device forms a report every 125/n us at a phase phi to the host's microframe that is
    fixed within a run (its own clock) and random between runs. The host serves the endpoint
    once per microframe (service S): all n reports formed in (S-125, S] leave back to back,
    oldest first (chronological). Packet k ends at
        S + k * (bus transaction + re-arm) + token->DATA end of one transaction,
    with the bus time of hb_bus(mps) and a software re-arm between transactions (slave mode:
    usbh.c re-enables the channel at the GRXSTSP pop of the previous packet; ISR entry + pop is
    an ASSUMED U(rearm) us, not measured). The report stamp is the DATA end (plus the stamp
    term of the noise mode). Returns a factory: one sampler per run (one phi)."""
    dt = UFRAME_US / n

    def make():
        phi = random.uniform(0, dt)

        def f():
            u = random.uniform(1000.0, 1000.0 + UFRAME_US)
            tau = phi + math.ceil((u - phi) / dt) * dt  # first device tick at/after the stimulus
            svc, k = burst_slot(tau, n)
            t = svc
            for _ in range(k):
                d, rest = hb_bus(mps)
                t += d + rest + random.uniform(*rearm)
            d, _ = hb_bus(mps)
            return t + d - u

        return f

    make.per_run = True
    return make


def run(lat, mode, n):
    (on, _), (st, _) = MODES[mode]
    if getattr(lat, "per_run", False):
        lat = lat()
    xs = []
    for _ in range(n):
        onset = q(1000.0 + on())
        report = q(1000.0 + 300.0 + lat() + st())  # 300 us fixed device part
        xs.append(report - onset)
    s = statistics.stdev(xs)
    return 1e6 / (math.sqrt(12) * s)


def mc(lat, mode, n, trials):
    est = sorted(run(lat, mode, n) for _ in range(trials))
    return statistics.fmean(est), est[int(0.05 * trials)], est[int(0.95 * trials) - 1]


# --------------------------------------------------------------------------- main
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--trials", type=int, default=150)
    a = ap.parse_args()
    random.seed(20261221)
    lines, fails = [], []

    lines.append("# 실 폴링레이트 error budget (generated by poll_error_budget.py)\n")
    lines.append("sigma_meas^2 = T^2/12 + sigma_e^2, f_est = f / sqrt(1 + 12 sigma_e^2 / T^2): noise only lowers the estimate.\n")
    lines.append("| measurement noise | sigma_e (us) |")
    lines.append("|---|---|")
    for m in MODES:
        lines.append(f"| {m} | {sigma_e(m):.2f} |")
    lines.append("")
    lines.append("Terms: TIM2 5 ns quantisation (2 stamps, 0.002 us); MOTION input spread 0.25 us; closer -> SENSE1 "
                 "variable error -0.45/+4.81 us taken as two-point worst case (2.63 us); report stamp after the GRXSTSP "
                 "pop U(0.1, 1.0) us typical, U(0, 6.5) us bound (1.88 us): the stamp-delay distributions are ASSUMED (not "
                 "measured on a board yet).\n")

    devices = [
        ("1 kHz (T 1000 us)", 1000.0, latency_plain(1000.0), 1000.0),
        ("4 kHz (T 250 us)", 250.0, latency_plain(250.0), 4000.0),
        ("8 kHz (T 125 us, bInterval 1)", 125.0, latency_plain(125.0), 8000.0),
        ("16 kHz if evenly spaced (T 62.5 us)", 62.5, latency_plain(62.5), 16000.0),
        ("32 kHz if evenly spaced (T 31.25 us)", 31.25, latency_plain(31.25), 32000.0),
        ("HB 2 x 1024 B ('16 kHz', mult 1), re-arm 0.3-2 us (assumed)", None, latency_hb(2), 16000.0),
        ("HB 3 x 1024 B ('24 kHz', mult 2), re-arm 0.3-2 us (assumed)", None, latency_hb(3), 24000.0),
        ("HB 2 x 1024 B, re-arm 2-8 us (slow ISR, assumed)", None, latency_hb(2, rearm=(2.0, 8.0)), 16000.0),
        ("HB 2 x 513 B (smallest mult-1 MPS), re-arm 0.3-2 us (assumed)", None, latency_hb(2, mps=513), 16000.0),
        ("HB 3 x 683 B (smallest mult-2 MPS), re-arm 0.3-2 us (assumed)", None, latency_hb(3, mps=683), 24000.0),
    ]
    lines.append(f"Monte Carlo: {a.trials} runs per cell; mean estimate and 5-95 % of single runs. High-bandwidth rows: "
                 "expected = the nominal report rate (n x 8000), each run draws the device's tick phase to the host "
                 "microframe once (fixed within a run); the phase moves the estimate by under 0.5 %, so their 5-95 % "
                 "is the sample count, as for the other rows.\n")
    lines.append("| device | expected Hz | noise | analytic Hz | bias | N=1010 mean | N=1010 5-95 % | N=30 5-95 % |")
    lines.append("|---|---|---|---|---|---|---|---|")
    hb = {}
    for name, t, lat, want in devices:
        for m in MODES:
            se = sigma_e(m)
            an = f"{analytic_hz(t, se):.0f}" if t else "-"
            mean, lo, hi = mc(lat, m, 1010, a.trials)
            _, lo30, hi30 = mc(lat, m, 30, a.trials)
            bias = (mean / want - 1) * 100
            if t is None:
                hb.setdefault(name, []).append((mean, lo, hi))
            lines.append(f"| {name} | {want:.0f} | {m} | {an} | {bias:+.2f} % | {mean:.0f} | {lo:.0f}-{hi:.0f} | {lo30:.0f}-{hi30:.0f} |")
            # limits: within the supported range (to 8 kHz service, 16 kHz spacing), the bias of the
            # worst real board case stays under 2 %; a high-bandwidth endpoint reads as its 8 kHz service
            if m != "stress: sigma_e = 5 us" and t is not None and t >= 62.5 and abs(bias) > 2.0:
                fails.append(f"{name} / {m}: bias {bias:+.2f} %")
            # a high-bandwidth endpoint never reads as its nominal report rate, and not below its service
            if t is None and not (0.9 * 8000 <= mean <= 0.8 * want):
                fails.append(f"{name} / {m}: HB reads {mean:.0f} Hz (nominal {want:.0f})")
    lines.append("")
    def b(t, m):
        return (analytic_hz(t, sigma_e(m)) * t / 1e6 - 1) * 100

    sens, clk = "sensor (MOTION), typ stamp", "click/key (closer), worst"
    lines.append(f"Reading: the board's own noise lowers the estimate by {-b(125, sens):.2f} % (sensor) / {-b(125, clk):.2f} % "
                 f"(click/key, worst case) at 8 kHz and {-b(62.5, sens):.2f} % / {-b(62.5, clk):.2f} % at an evenly spaced "
                 f"16 kHz ({-b(31.25, clk):.1f} % at 32 kHz, click/key worst). Run-to-run spread from the sample count alone is "
                 "1.4 % (1 sd; +-2.3 % for 5-95 %) at N = 1010 (sd of the sample sd of a uniform: sqrt(0.8 / (4N))) and "
                 "8 % (+-13 %) at N = 30, as large as or larger than the board noise everywhere up to 16 kHz.")
    def rng(key):
        v = [x for k, r in hb.items() if k.startswith(key) for x in r]
        return min(x[0] for x in v), max(x[0] for x in v), min(x[1] for x in v), max(x[2] for x in v)

    m2, M2, l2, h2 = rng("HB 2 x 1024 B ('16")
    m3, M3, l3, h3 = rng("HB 3 x 1024 B ('24")
    lines.append("")
    lines.append(f"High-bandwidth (model, ASSUMED re-arm and stamp delay; verify on the board): a '16 kHz' endpoint (2 x 1024 B) "
                 f"reads {m2 / 1000:.1f}-{M2 / 1000:.1f} kHz on average ({l2 / 1000:.1f}-{h2 / 1000:.1f} kHz for single runs at N = 1010; "
                 f"the device's tick phase to the host microframe moves it by under 0.5 %), a '24 kHz' one (3 x 1024 B) "
                 f"{m3 / 1000:.1f}-{M3 / 1000:.1f} kHz ({l3 / 1000:.1f}-{h3 / 1000:.1f} kHz). All transactions of a microframe "
                 "leave back to back at the 125 us service, oldest report first, each 1024-byte transaction about "
                 f"{hb_bus_nominal(1024):.1f} us on the bus plus the re-arm. A stimulus waits for the next device tick, then "
                 "for the service, then for its place in the burst; the burst place partly offsets the tick-to-service wait, "
                 "so the spread is narrower than U(0, 125 us) but much wider than U(0, 125/n us). More reports per second do "
                 "not give n x 8 kHz in latency terms, and the "
                 "latency of such a device is not U(0, T): 1e6/(sqrt(12) sigma) is then only a summary number, not a period. "
                 "The report interval capture (POLLRATE) shows the burst (short + long intervals, mean 125/n us).")
    text = "\n".join(lines) + "\n"
    print(text)
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8") as fh:
        fh.write(text)
    if fails:
        print("FAIL:\n  " + "\n  ".join(fails))
        if a.check:
            sys.exit(1)
    else:
        print("all limits pass")


if __name__ == "__main__":
    main()
