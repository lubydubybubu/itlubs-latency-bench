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

  return { percentile, summarize, histogram, niceStep };
});
