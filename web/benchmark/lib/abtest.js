/* A/B "패턴 감지 의심" statistic for STIM AB / ABX runs (firmware 0.11.3+, firmware/h743/STIMULUS.md).
 * Pure functions; window.BenchAB in the browser, module.exports under node. The page uses it through
 * BenchExport.abResult (lib/export.js): the 치팅 검사 card and the ab_* export fields.
 *
 * Design. Cycles inside one block share whatever drifts slowly (temperature, the DUT's internal state, USB
 * frame phase), so they are not independent samples: a pooled per-cycle test treats a few blocks as
 * thousands of samples and flags shared per-block offsets as A/B differences. The unit of inference is
 * therefore the block. The firmware runs blocks in pairs (2p, 2p + 1), one A and one B, in an order drawn
 * per pair from the run's RNG. Each pair gives one difference d_p = stat(A block) - stat(B block), and the
 * test is the paired sign-flip randomization test on sum(d_p): under "A and B are treated the same" the
 * randomized order makes every sign pattern of the d_p equally likely, so the p value is exact whatever
 * the per-block offsets, drift or latency distribution are (only the pair order has to be random).
 *
 * Tests per series (click: press and release; sensor: motion -> report):
 *   mean: d_p = mean_A - mean_B                 (negative: A faster)
 *   sd:   d_p = ln max(sd_A, SD_FLOOR_US) - ln max(sd_B, SD_FLOOR_US)
 *                                               (negative: A narrower = higher 실 폴링레이트 in A)
 * The floor (1 µs, below the timestamp resolution that matters here) makes the spread statistic finite
 * and symmetric: two constant blocks give 0 (no difference), not ln 0 - ln 0 = NaN. Any non-finite pair
 * statistic left over makes the series "insufficient" (reason "nonfinite") instead of being tested.
 * one-sided both ways. The verdict combines m = 2 x (series) tests per direction with Bonferroni:
 * a test counts when p <= ALPHA / m, so the run-level false "의심" rate is <= ALPHA = 0.001. With K pairs
 * the smallest exact one-sided p is 2^-K, hence MIN_PAIRS = 12 (2^-12 < 0.001 / 4). */
(function (root, factory) {
  const api = factory();
  if (typeof module === "object" && module.exports) module.exports = api;
  else root.BenchAB = api;
})(typeof self !== "undefined" ? self : this, function () {
  "use strict";

  const ALPHA = 1e-3;
  const MIN_PAIRS = 12;
  const MIN_ROWS_PER_BLOCK = 20; // flag-0 rows left after the warm-up, per block and series
  const EXACT_MAX_PAIRS = 32; // exact enumeration (meet in the middle) up to here, Monte Carlo above
  const MC_DRAWS = 200000;
  const SD_FLOOR_US = 1; // spreads below this count as equal (zero-spread blocks stay finite and symmetric)

  // cycles dropped at the start of each block (the switch from the other pattern)
  function warmup(block) {
    return Math.min(20, Math.floor(block / 10));
  }
  // rows of one block left for the test (at most; flagged rows drop more)
  const usableRows = (block) => block - warmup(block);
  // smallest block whose usable rows can reach MIN_ROWS_PER_BLOCK (22 with the constants above)
  const MIN_BLOCK = (() => {
    let b = 1;
    while (usableRows(b) < MIN_ROWS_PER_BLOCK) b++;
    return b;
  })();

  const mean = (a) => a.reduce((s, v) => s + v, 0) / a.length;
  function sd(a) {
    const m = mean(a);
    return Math.sqrt(a.reduce((s, v) => s + (v - m) * (v - m), 0) / (a.length - 1));
  }

  // rows of one series: [{ index (1-based cycle), blk, stim: "fixed"|"rand", latency (µs), flag }]
  // -> complete pairs [{ pair, a: [latency...], b: [...] }] and the number of pairs dropped
  function blockPairs(rows, block) {
    const w = warmup(block);
    const blocks = new Map(); // blk -> { rnd, v: [] }
    for (const r of rows) {
      if (r.flag !== 0 || !Number.isFinite(r.latency)) continue;
      if ((r.index - 1) % block < w) continue;
      let b = blocks.get(r.blk);
      if (!b) blocks.set(r.blk, (b = { rnd: r.stim === "rand", v: [] }));
      b.v.push(r.latency);
    }
    const pairs = [];
    let dropped = 0;
    // pairs (2p, 2p + 1) up to the last block seen, every one either tested or counted as dropped; walked over the
    // block numbers present (not 0..max), so a stray huge blk value cannot drive a long loop
    const nums = [...blocks.keys()].filter((k) => Number.isSafeInteger(k) && k >= 0);
    const maxBlk = nums.reduce((m, k) => (k > m ? k : m), -1);
    const totalPairs = maxBlk >= 1 ? Math.floor((maxBlk - 1) / 2) + 1 : 0;
    const present = [...new Set(nums.map((k) => Math.floor(k / 2)))].filter((p) => p < totalPairs).sort((a, b) => a - b);
    dropped += totalPairs - present.length; // pairs with neither block
    for (const p of present) {
      const x = blocks.get(2 * p), y = blocks.get(2 * p + 1);
      if (!x || !y || x.rnd === y.rnd || x.v.length < MIN_ROWS_PER_BLOCK || y.v.length < MIN_ROWS_PER_BLOCK) {
        dropped++;
        continue;
      }
      const [a, b] = x.rnd ? [y.v, x.v] : [x.v, y.v];
      pairs.push({ pair: p, a, b });
    }
    return { pairs, dropped };
  }

  // all 2^n signed sums of d (Float64Array)
  function signedSums(d) {
    let s = new Float64Array([0]);
    for (const v of d) {
      const t = new Float64Array(s.length * 2);
      for (let i = 0; i < s.length; i++) (t[i] = s[i] + v), (t[i + s.length] = s[i] - v);
      s = t;
    }
    return s;
  }

  // #{(i, j): x[i] + y[j] <= c}, x and y sorted ascending
  function countLe(x, y, c) {
    let n = 0, j = y.length - 1;
    for (let i = 0; i < x.length; i++) {
      while (j >= 0 && x[i] + y[j] > c) j--;
      if (j < 0) break;
      n += j + 1;
    }
    return n;
  }

  // 32 random bits per call (mulberry32)
  function mulberry32(a) {
    return function () {
      a |= 0;
      a = (a + 0x6d2b79f5) | 0;
      let t = Math.imul(a ^ (a >>> 15), 1 | a);
      t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
      return (t ^ (t >>> 14)) >>> 0;
    };
  }

  // Paired sign-flip randomization test on T = sum(d).
  // pLess = P(T* <= T) (d tends negative), pGreater = P(T* >= T); ties count as extreme (exact, valid).
  function signFlip(d) {
    const k = d.length;
    if (!k) return { k, pLess: 1, pGreater: 1, method: "none" };
    // never test NaN / ±Infinity: every comparison with them fails and would make both p values minimal
    if (!d.every(Number.isFinite)) return { k, pLess: 1, pGreater: 1, method: "nonfinite" };
    const T = d.reduce((s, v) => s + v, 0);
    const eps = 1e-9 * (d.reduce((s, v) => s + Math.abs(v), 0) || 1);
    if (k <= EXACT_MAX_PAIRS) {
      const h = k >> 1;
      const x = signedSums(d.slice(0, h)).sort(), y = signedSums(d.slice(h)).sort();
      const total = x.length * y.length;
      const le = countLe(x, y, T + eps);
      // T* >= T - eps  <=>  -T* <= -T + eps, and the sign-flip set is symmetric
      const ge = countLe(x, y, -T + eps);
      return { k, pLess: le / total, pGreater: ge / total, method: "exact" };
    }
    // Monte Carlo over random sign vectors (fixed seed: the same data give the same p); valid p = (1 + c) / (1 + N)
    const rnd = mulberry32(0x5eed1234);
    const dv = Float64Array.from(d);
    let le = 0, ge = 0;
    for (let n = 0; n < MC_DRAWS; n++) {
      let s = 0, bits = 0;
      for (let i = 0; i < k; i++) {
        if ((i & 31) === 0) bits = rnd();
        s += bits & 1 ? dv[i] : -dv[i];
        bits >>>= 1;
      }
      if (s <= T + eps) le++;
      if (s >= T - eps) ge++;
    }
    return { k, pLess: (1 + le) / (1 + MC_DRAWS), pGreater: (1 + ge) / (1 + MC_DRAWS), method: "mc" };
  }

  // One series: per-pair differences and both tests.
  function seriesTest(rows, block) {
    const { pairs, dropped } = blockPairs(rows, block);
    const dMean = pairs.map((p) => mean(p.a) - mean(p.b));
    const logSd = (a) => Math.log(Math.max(sd(a), SD_FLOOR_US));
    const dLogSd = pairs.map((p) => logSd(p.a) - logSd(p.b));
    const tm = signFlip(dMean), ts = signFlip(dLogSd);
    const all = (k) => pairs.flatMap((p) => p[k]);
    const a = all("a"), b = all("b");
    return {
      pairs: pairs.length,
      dropped,
      nA: a.length,
      nB: b.length,
      meanA: a.length ? mean(a) : null,
      meanB: b.length ? mean(b) : null,
      sdA: a.length > 1 ? sd(a) : null, // over the tested rows (same rows as meanA / meanB)
      sdB: b.length > 1 ? sd(b) : null,
      dMean: dMean.length ? mean(dMean) : null, // µs, A - B, averaged over pairs
      dMeanSd: dMean.length > 1 ? sd(dMean) : null, // spread of the pair differences (block-to-block noise)
      sdRatio: dLogSd.length ? Math.exp(mean(dLogSd)) : null, // geometric mean of sd_A / sd_B over pairs
      pFaster: tm.pLess, // A faster on average
      pSlower: tm.pGreater,
      pNarrower: ts.pLess, // A less spread (higher effective polling rate)
      pWider: ts.pGreater,
      method: tm.method, // "exact" (k <= 32 pairs) | "mc" (Monte Carlo) | "none" | "nonfinite"; mean and ln sd share k
      methodSd: ts.method,
      finite: tm.method !== "nonfinite" && ts.method !== "nonfinite",
    };
  }

  // series: { name: rows } (click: { press, release }; sensor: { motion }); block from the RUN line.
  // -> { verdict: "suspect" | "differs" | "none" | "insufficient", reason?, m, alphaPerTest, series }
  function abVerdict(series, block) {
    const names = Object.keys(series);
    const out = {};
    for (const n of names) out[n] = seriesTest(series[n], block);
    const m = 2 * names.length;
    const a = ALPHA / m;
    const res = { m, alphaPerTest: a, series: out };
    const short = names.filter((n) => out[n].pairs < MIN_PAIRS);
    if (!names.length || short.length) return { ...res, verdict: "insufficient", reason: "pairs" };
    if (names.some((n) => !out[n].finite)) return { ...res, verdict: "insufficient", reason: "nonfinite" };
    const better = names.some((n) => out[n].pFaster <= a || out[n].pNarrower <= a);
    const worse = names.some((n) => out[n].pSlower <= a || out[n].pWider <= a);
    return { ...res, verdict: better ? "suspect" : worse ? "differs" : "none" };
  }

  return { ALPHA, MIN_PAIRS, MIN_ROWS_PER_BLOCK, MIN_BLOCK, EXACT_MAX_PAIRS, MC_DRAWS, SD_FLOOR_US, warmup, usableRows, blockPairs, signFlip, seriesTest, abVerdict };
});
