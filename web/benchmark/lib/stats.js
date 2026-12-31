/* Statistics and histogram bins for latency samples (µs). Pure functions; window.BenchStats in the
 * browser, module.exports under node. */
(function (root, factory) {
  const api = factory();
  if (typeof module === "object" && module.exports) module.exports = api;
  else root.BenchStats = api;
})(typeof self !== "undefined" ? self : this, function () {
  "use strict";

  // linear interpolation between closest ranks (same as numpy's default / Excel PERCENTILE.INC)
  function percentile(sorted, p) {
    if (!sorted.length) return null;
    const i = (sorted.length - 1) * p;
    const lo = Math.floor(i);
    const hi = Math.ceil(i);
    return sorted[lo] + (sorted[hi] - sorted[lo]) * (i - lo);
  }

  // { count, min, mean, median, p95, p99, max, std }. std = sample standard deviation (n - 1); 0 for one value.
  // Non-finite values (null, NaN) are ignored. All null when there is no value.
  function summarize(values) {
    const v = values.filter((x) => typeof x === "number" && Number.isFinite(x)).sort((a, b) => a - b);
    const n = v.length;
    if (!n) return { count: 0, min: null, mean: null, median: null, p95: null, p99: null, max: null, std: null };
    let sum = 0;
    for (const x of v) sum += x;
    const mean = sum / n;
    let ss = 0;
    for (const x of v) ss += (x - mean) * (x - mean);
    return {
      count: n,
      min: v[0],
      mean,
      median: percentile(v, 0.5),
      p95: percentile(v, 0.95),
      p99: percentile(v, 0.99),
      max: v[n - 1],
      std: n > 1 ? Math.sqrt(ss / (n - 1)) : 0,
    };
  }

  // a "nice" step (1, 2, 2.5, 5 × 10^k) at or above raw
  function niceStep(raw) {
    if (!(raw > 0) || !Number.isFinite(raw)) return 1;
    const e = Math.pow(10, Math.floor(Math.log10(raw)));
    for (const m of [1, 2, 2.5, 5, 10]) if (m * e >= raw) return m * e;
    return 10 * e;
  }

  // Histogram with nice bin edges. Bin count ~ sqrt(n), clamped to [minBins, maxBins].
  // -> { start, width, counts[] }; bin i covers [start + i*width, start + (i+1)*width).
  function histogram(values, opts = {}) {
    const v = values.filter((x) => typeof x === "number" && Number.isFinite(x));
    if (!v.length) return { start: 0, width: 1, counts: [] };
    const minBins = opts.minBins || 5;
    const maxBins = opts.maxBins || 40;
    // a loop, not Math.min(...v): no argument-count limit on long series
    let lo = Infinity, hi = -Infinity;
    for (const x of v) {
      if (x < lo) lo = x;
      if (x > hi) hi = x;
    }
    const target = Math.min(maxBins, Math.max(minBins, Math.round(Math.sqrt(v.length))));
    const range = hi - lo;
    const width = Number.isFinite(range) && range > 0 ? niceStep(range / target) : niceStep(Math.max(1, Math.abs(lo) * 0.01));
    const start = Math.floor(lo / width) * width;
    // bounded bin count whatever the values (float extremes): never more than maxBins + 2 bins are allocated
    const raw = Math.floor((hi - start) / width) + 1;
    const bins = Number.isFinite(raw) ? Math.min(maxBins + 2, Math.max(1, raw)) : 1;
    const counts = new Array(bins).fill(0);
    for (const x of v) counts[Math.min(bins - 1, Math.max(0, Math.floor((x - start) / width) || 0))]++;
    return { start, width, counts };
  }

  // "실 폴링레이트" (effective polling rate) from latency samples alone. If the device reports on a fixed period T
  // and the stimulus is asynchronous to it, latency = fixed part + U(0, T), so its std σ = T / √12:
  //   T_eff = √12 · σ, hz = 1e6 / T_eff.
  // Cross-check from the spread: for U(0, T) the p1–p99 width is 0.98 T, so rangeHz = 1e6 · 0.98 / (p99 − p1).
  // Any other jitter (switch debounce, sensor frames, MCU work) adds variance, so hz reads LOW, as long as the onset
  // really is asynchronous to the reports. It reads HIGH when the onset is phase-locked to the report schedule: a
  // fixed stimulus on the USB frame grid (hence STIM RAND), or a MOTION edge that the mouse itself times to its report
  // (motion sync / frame sync, or firmware that triggers the sensor frame from its report tick; see
  // docs/firmware-behavior-notes.md). The host cannot poll faster than the declared rate, so hz above
  // maxHz x effOverFactor(n) cannot come from U(0, T): `over` is then set (the value stays, with a warning).
  // values: valid (unflagged) latencies in µs; non-numbers are ignored. Fewer than minCount -> ok false.
  // opts.maxHz: the DUT's declared polling rate (host polls per second), when known.
  const SQRT12 = Math.sqrt(12);
  const EFF_MIN_COUNT = 30;
  // How far above the bound counts: σ of U(0, T) from few samples scatters, and its inverse more so. Simulated (200000
  // runs per n, U(0, 1000)): the largest hz/bound seen was 1.71 at n = 30, 1.50 at 50, 1.26 at 100, 1.15 at 300, 1.08
  // at 1010. max(1.3, 1 + 4 / √n) is above all of those (1.73, 1.57, 1.40, 1.30, 1.30) and far above the board's own
  // timing error (< 2 %, hardware/README.md 3.7); a phase-locked onset reads many times the bound.
  const EFF_OVER_FACTOR = 1.3;
  const effOverFactor = (n) => Math.max(EFF_OVER_FACTOR, 1 + 4 / Math.sqrt(Math.max(1, n)));
  function effectivePolling(values, minCount = EFF_MIN_COUNT, opts = {}) {
    const st = summarize(values);
    const maxHz = Number(opts.maxHz) > 0 ? Number(opts.maxHz) : null;
    const out = { ok: false, count: st.count, meanUs: st.mean, stdUs: st.std, tEffUs: null, hz: null, p1Us: null, p99Us: null, rangeUs: null, rangeHz: null, maxHz, overFactor: effOverFactor(st.count), over: false, reason: "" };
    if (st.count < minCount) return { ...out, reason: `표본 부족 (${st.count} < ${minCount})` };
    if (!(st.std > 0)) return { ...out, reason: "지연 흔들림이 0이라 계산할 수 없습니다" };
    const v = values.filter((x) => typeof x === "number" && Number.isFinite(x)).sort((a, b) => a - b);
    const p1 = percentile(v, 0.01);
    const p99 = percentile(v, 0.99);
    const tEff = SQRT12 * st.std;
    const range = p99 - p1;
    const hz = 1e6 / tEff;
    return { ...out, ok: true, tEffUs: tEff, hz, p1Us: p1, p99Us: p99, rangeUs: range, rangeHz: range > 0 ? (1e6 * 0.98) / range : null, over: maxHz !== null && hz > maxHz * out.overFactor };
  }

  return { percentile, summarize, histogram, niceStep, effectivePolling, EFF_MIN_COUNT, EFF_OVER_FACTOR, effOverFactor };
});
