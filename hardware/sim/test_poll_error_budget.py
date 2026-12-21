#!/usr/bin/env python3
"""Tests for the high-bandwidth burst model in poll_error_budget.py (stdlib unittest).

    python3 -m unittest -v test_poll_error_budget     # from hardware/sim (CI sim job)
"""
import math
import random
import statistics
import unittest

import poll_error_budget as peb

DT = {2: peb.UFRAME_US / 2, 3: peb.UFRAME_US / 3}


def phases(n):
    """Device tick phases across both halves of (0, 125/n), plus the two ends."""
    dt = DT[n]
    return [0.0, 1e-6, 0.05 * dt, 10.0, 0.25 * dt, 0.49 * dt, 0.5 * dt, 0.51 * dt, 0.75 * dt,
            0.99 * dt, dt - 1e-6]


class BurstSlot(unittest.TestCase):
    def test_distinct_slots_every_phase(self):
        for n in (2, 3):
            for phi in phases(n):
                for svc_i in (8, 9, 40):  # services at 1000, 1125, 5000 us
                    svc = svc_i * peb.UFRAME_US
                    # the n device ticks in (svc - 125, svc]
                    first = phi + math.floor((svc - peb.UFRAME_US - phi) / DT[n] + 1e-9) * DT[n]
                    ticks = []
                    t = first
                    while len(ticks) < n:
                        if t > svc - peb.UFRAME_US + 1e-9 and t <= svc + 1e-9:
                            ticks.append(t)
                        t += DT[n]
                    got = [peb.burst_slot(t, n) for t in ticks]
                    with self.subTest(n=n, phi=phi, svc=svc):
                        self.assertEqual([g[0] for g in got], [svc] * n)
                        self.assertEqual([g[1] for g in got], list(range(n)))

    def test_review_repro_slots(self):
        # n = 2, phase 10 us: ticks at 1010 and 1072.5 us both belong to the 1125 us service
        self.assertEqual(peb.burst_slot(1010.0, 2), (1125.0, 0))
        self.assertEqual(peb.burst_slot(1072.5, 2), (1125.0, 1))

    def test_tick_on_service_is_last(self):
        self.assertEqual(peb.burst_slot(1125.0, 2), (1125.0, 1))
        self.assertEqual(peb.burst_slot(1062.5, 2), (1125.0, 0))
        self.assertEqual(peb.burst_slot(1125.0, 3), (1125.0, 2))


class _FixedRandom:
    """Stands in for the random module inside latency_hb/hb_bus: fixed phase, stuffing 1,
    fixed re-arm, stimuli taken from a list."""

    def __init__(self, phi, stimuli, rearm):
        self.phi, self.stimuli, self.rearm = phi, list(stimuli), rearm

    def uniform(self, a, b):
        if (a, b) == (1.0, 1.02):
            return 1.0
        if a == 1000.0:
            return self.stimuli.pop(0)
        if a == 0:
            return self.phi
        return self.rearm


class BurstLatency(unittest.TestCase):
    def data_ends(self, n, phi, stimuli, rearm=1.0):
        orig = peb.random
        peb.random = _FixedRandom(phi, stimuli, rearm)
        try:
            f = peb.latency_hb(n, rearm=(rearm, rearm))()
            return [u + f() for u in stimuli]
        finally:
            peb.random = orig

    def test_review_repro(self):
        # n = 2, phase 10 us, stuffing 1, stimuli 1005 and 1065 us: ticks 1010 and 1072.5 us
        a, b = self.data_ends(2, 10.0, [1005.0, 1065.0])
        d, rest = (8 * 8 * peb.BIT_US + 0.2 + 1032 * 8 * peb.BIT_US), 0.2 + 6 * 8 * peb.BIT_US
        self.assertAlmostEqual(a, 1125.0 + d, places=6)
        self.assertAlmostEqual(b - a, d + rest + 1.0, places=6)  # one transaction + re-arm later

    def test_both_halves_ordered(self):
        for n in (2, 3):
            dt = DT[n]
            for phi in phases(n)[1:-1]:
                # one stimulus just before each tick of the window served at 1125 us
                ticks = [phi + 1000.0 + k * dt for k in range(n + 1)]
                ticks = [t for t in ticks if 1000.0 < t <= 1125.0][:n]
                if len(ticks) < n:
                    continue
                stim = [t - 1e-3 for t in ticks]
                ends = self.data_ends(n, phi, stim)
                with self.subTest(n=n, phi=phi):
                    for x, y in zip(ends, ends[1:]):
                        self.assertGreater(y - x, 15.0)  # a whole transaction apart


class PhaseIndependence(unittest.TestCase):
    def test_estimate_does_not_follow_phase(self):
        # the latency-based estimate 1e6 / (sqrt(12) sigma) for a fixed phase, both halves of the
        # range: with every report in its own burst slot the phase moves it by under 0.5 %
        # (rounding the slot made it jump by about 30 % at half a tick)
        rng = random.Random(7)
        for n in (2, 3):
            dt = DT[n]
            est = []
            for fr in (0.02, 0.25, 0.49, 0.51, 0.75, 0.98):
                orig = peb.random
                peb.random = rng
                try:
                    real = rng.uniform
                    rng.uniform = lambda a, b, fr=fr, real=real: fr * dt if (a, b) == (0, dt) else real(a, b)
                    f = peb.latency_hb(n)()
                    del rng.uniform
                    xs = [f() for _ in range(60000)]
                finally:
                    peb.random = orig
                est.append(1e6 / (math.sqrt(12) * statistics.stdev(xs)))
            with self.subTest(n=n, est=[round(e) for e in est]):
                self.assertLess(max(est) / min(est) - 1, 0.01)


if __name__ == "__main__":
    unittest.main()
