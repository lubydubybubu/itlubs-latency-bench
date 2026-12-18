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
    if (!(raw > 0)) return 1;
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
    let lo = Math.min(...v);
    let hi = Math.max(...v);
    const target = Math.min(maxBins, Math.max(minBins, Math.round(Math.sqrt(v.length))));
    const width = niceStep(hi > lo ? (hi - lo) / target : Math.max(1, Math.abs(lo) * 0.01));
    const start = Math.floor(lo / width) * width;
    const bins = Math.max(1, Math.floor((hi - start) / width) + 1);
    const counts = new Array(bins).fill(0);
    for (const x of v) counts[Math.min(bins - 1, Math.floor((x - start) / width))]++;
    return { start, width, counts };
  }

  // "실 폴링레이트" (effective polling rate) from latency samples alone. If the device reports on a fixed period T
  // and the stimulus is asynchronous to it, latency = fixed part + U(0, T), so its std σ = T / √12:
  //   T_eff = √12 · σ, hz = 1e6 / T_eff.
  // Cross-check from the spread: for U(0, T) the p1–p99 width is 0.98 T, so rangeHz = 1e6 · 0.98 / (p99 − p1).
  // Any other jitter (switch debounce, sensor frames, MCU work) adds variance, so hz reads LOW, never high.
  // values: valid (unflagged) latencies in µs; non-numbers are ignored. Fewer than minCount -> ok false.
  const SQRT12 = Math.sqrt(12);
  const EFF_MIN_COUNT = 30;
  function effectivePolling(values, minCount = EFF_MIN_COUNT) {
    const st = summarize(values);
    const out = { ok: false, count: st.count, meanUs: st.mean, stdUs: st.std, tEffUs: null, hz: null, p1Us: null, p99Us: null, rangeUs: null, rangeHz: null, reason: "" };
    if (st.count < minCount) return { ...out, reason: `표본 부족 (${st.count} < ${minCount})` };
    if (!(st.std > 0)) return { ...out, reason: "지연 흔들림이 0이라 계산할 수 없습니다" };
    const v = values.filter((x) => typeof x === "number" && Number.isFinite(x)).sort((a, b) => a - b);
    const p1 = percentile(v, 0.01);
    const p99 = percentile(v, 0.99);
    const tEff = SQRT12 * st.std;
    const range = p99 - p1;
    return { ...out, ok: true, tEffUs: tEff, hz: 1e6 / tEff, p1Us: p1, p99Us: p99, rangeUs: range, rangeHz: range > 0 ? (1e6 * 0.98) / range : null };
  }

  return { percentile, summarize, histogram, niceStep, effectivePolling, EFF_MIN_COUNT };
});
