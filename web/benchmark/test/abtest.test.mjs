// A/B statistic (lib/abtest.js, firmware/h743/STIMULUS.md): exact sign-flip p values, block pairing with the
// warm-up dropped, and a small calibration / power check (the full table: tools/abtest-sim.mjs).
// Run: node --test web/benchmark/test/
import { test } from "node:test";
import assert from "node:assert/strict";
import { createRequire } from "node:module";

const require = createRequire(import.meta.url);
const AB = require("../lib/abtest.js");

function rng(seed) {
  let a = seed;
  return () => {
    a |= 0;
    a = (a + 0x6d2b79f5) | 0;
    let t = Math.imul(a ^ (a >>> 15), 1 | a);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

function bruteForce(d) {
  const T = d.reduce((s, v) => s + v, 0);
  let le = 0, ge = 0;
  const n = 1 << d.length;
  for (let m = 0; m < n; m++) {
    let s = 0;
    for (let i = 0; i < d.length; i++) s += m & (1 << i) ? -d[i] : d[i];
    if (s <= T + 1e-9) le++;
    if (s >= T - 1e-9) ge++;
  }
  return { pLess: le / n, pGreater: ge / n };
}

test("sign-flip p is the exact enumeration", () => {
  const r = rng(1);
  for (let k = 1; k <= 13; k++) {
    const d = Array.from({ length: k }, () => r() * 200 - 100);
    const got = AB.signFlip(d), want = bruteForce(d);
    assert.equal(got.method, "exact");
    assert.ok(Math.abs(got.pLess - want.pLess) < 1e-12, `k ${k} pLess ${got.pLess} ${want.pLess}`);
    assert.ok(Math.abs(got.pGreater - want.pGreater) < 1e-12, `k ${k} pGreater`);
  }
  // every pair the same way: the smallest p, 2^-K
  assert.equal(AB.signFlip(new Array(12).fill(-3)).pLess, 2 ** -12);
  assert.equal(AB.signFlip(new Array(12).fill(-3)).pGreater, 1);
});

test("sign-flip Monte Carlo above the exact limit: deterministic and close", () => {
  const r = rng(2);
  const d = Array.from({ length: 40 }, () => r() * 100 - 45);
  const a = AB.signFlip(d), b = AB.signFlip(d);
  assert.equal(a.method, "mc");
  assert.deepEqual(a, b);
  // normal approximation of the sign-flip distribution: z = T / sqrt(sum d^2)
  const T = d.reduce((s, v) => s + v, 0), z = T / Math.sqrt(d.reduce((s, v) => s + v * v, 0));
  const phi = (x) => 0.5 * (1 + Math.tanh(0.7978845608 * (x + 0.044715 * x ** 3)));
  assert.ok(Math.abs(a.pGreater - (1 - phi(z))) < 0.02, `${a.pGreater} vs ${1 - phi(z)}`);
  assert.ok(Math.abs(a.pLess + a.pGreater - 1) < 1e-3);
});

test("blocks pair up as one A and one B, warm-up and flagged rows dropped", () => {
  const rows = [];
  const block = 40; // warm-up 4
  const order = [0, 1, 1, 0]; // pair 0: A then B; pair 1: B then A
  for (let blk = 0; blk < 4; blk++)
    for (let c = 0; c < block; c++) {
      const index = blk * block + c + 1;
      const isB = order[blk] === 1;
      rows.push({ index, blk, stim: isB ? "rand" : "fixed", latency: isB ? 1000 : 500 + c, flag: c === 10 ? 2 : 0 });
    }
  const { pairs, dropped } = AB.blockPairs(rows, block);
  assert.equal(dropped, 0);
  assert.equal(pairs.length, 2);
  for (const p of pairs) {
    assert.equal(p.a.length, block - 4 - 1);
    assert.ok(p.a.every((v) => v >= 504 && v !== 510) && p.b.every((v) => v === 1000));
  }
  // a pair with too few rows in one block, or two blocks of the same kind, is dropped
  const cut = rows.filter((r) => !(r.blk === 3 && r.index % block > 10));
  assert.equal(AB.blockPairs(cut, block).dropped, 1);
  const same = rows.map((r) => (r.blk === 1 ? { ...r, stim: "fixed" } : r));
  assert.equal(AB.blockPairs(same, block).dropped, 1);
});

// click-like run: press and release share a per-block offset (cycles within a block are not independent)
function run(r, { pairs, offset = 0, aShift = 0, aPeriod = 1000, block = 100 }) {
  const s = { press: [], release: [] };
  for (let p = 0; p < pairs; p++) {
    const bFirst = r() < 0.5;
    for (let j = 0; j < 2; j++) {
      const blk = 2 * p + j, isA = (j === 0) !== bFirst, off = (2 * r() - 1) * offset;
      for (let c = 0; c < block; c++)
        for (const k of ["press", "release"])
          s[k].push({
            index: blk * block + c + 1,
            blk,
            stim: isA ? "fixed" : "rand",
            latency: 300 + off + r() * (isA ? aPeriod : 1000) + (isA ? aShift : 0),
            flag: 0,
          });
    }
  }
  return s;
}

test("verdict: too few pairs, calibrated null with shared block offsets, power", () => {
  const r = rng(3);
  assert.equal(AB.abVerdict(run(r, { pairs: 11 }), 100).verdict, "insufficient");
  const v = AB.abVerdict(run(r, { pairs: 12 }), 100);
  assert.equal(v.m, 4);
  assert.equal(v.alphaPerTest, 0.001 / 4);
  let suspect = 0;
  for (let i = 0; i < 300; i++) if (AB.abVerdict(run(r, { pairs: 16, offset: 150 }), 100).verdict === "suspect") suspect++;
  assert.ok(suspect <= 2, `null false flags ${suspect} / 300`);
  for (let i = 0; i < 20; i++) assert.equal(AB.abVerdict(run(r, { pairs: 16, aPeriod: 125 }), 100).verdict, "suspect");
  let hit = 0;
  for (let i = 0; i < 20; i++)
    if (AB.abVerdict(run(r, { pairs: 16, aShift: -50, block: 200 }), 200).verdict === "suspect") hit++;
  assert.ok(hit >= 18, `50 µs shift found ${hit} / 20`);
  // A slower: "differs", not "suspect"
  assert.equal(AB.abVerdict(run(r, { pairs: 16, aShift: 200 }), 100).verdict, "differs");
});

// identical constant A and B blocks (e.g. quantized latencies): spreads of 0 used to give
// ln 0 - ln 0 = NaN, both Monte Carlo comparisons failed and identical A/B was flagged "suspect"
function constRun(pairs, block, valueA = 300, valueB = 300) {
  const rows = [];
  for (let p = 0; p < pairs; p++)
    for (let j = 0; j < 2; j++) {
      const blk = 2 * p + j, isA = j === p % 2; // order alternates per pair
      for (let c = 0; c < block; c++)
        rows.push({ index: blk * block + c + 1, blk, stim: isA ? "fixed" : "rand", latency: isA ? valueA : valueB, flag: 0 });
    }
  return rows;
}

test("zero spread: identical constant blocks are no difference (exact and Monte Carlo)", () => {
  for (const pairs of [33, 16]) {
    // 25 cycles per block: warm-up 2, 23 rows left (>= MIN_ROWS_PER_BLOCK)
    const v = AB.abVerdict({ press: constRun(pairs, 25), release: constRun(pairs, 25) }, 25);
    const s = v.series.press;
    assert.equal(s.pairs, pairs);
    assert.equal(s.method, pairs > 32 ? "mc" : "exact");
    assert.equal(s.sdRatio, 1);
    assert.ok(s.pNarrower > 0.5 && s.pWider > 0.5 && s.pFaster > 0.5 && s.pSlower > 0.5, JSON.stringify(s));
    assert.equal(v.verdict, "none", `${pairs} pairs: ${v.verdict}`);
  }
});

test("zero spread: one constant block per pair is finite and symmetric", () => {
  const r = rng(7);
  // A constant, B spread over a 1 ms poll: A narrower -> "suspect"; swapped -> "differs"
  const mk = (aConst) => {
    const rows = [];
    for (let p = 0; p < 33; p++) {
      const bFirst = r() < 0.5;
      for (let j = 0; j < 2; j++) {
        const blk = 2 * p + j, isA = (j === 0) !== bFirst;
        for (let c = 0; c < 25; c++)
          rows.push({
            index: blk * 25 + c + 1,
            blk,
            stim: isA ? "fixed" : "rand",
            latency: isA === aConst ? 800 : 300 + r() * 1000,
            flag: 0,
          });
      }
    }
    return rows;
  };
  const a = AB.seriesTest(mk(true), 25), b = AB.seriesTest(mk(false), 25);
  assert.ok(a.finite && b.finite && a.pairs === 33 && a.method === "mc");
  assert.ok(Number.isFinite(a.sdRatio) && a.sdRatio < 0.05 && a.pNarrower < 1e-4 && a.pWider > 0.99, JSON.stringify(a));
  assert.ok(Number.isFinite(b.sdRatio) && b.sdRatio > 20 && b.pWider < 1e-4 && b.pNarrower > 0.99, JSON.stringify(b));
});

test("non-finite pair statistics are never tested", () => {
  for (const n of [12, 40]) {
    const d = new Array(n).fill(-1);
    d[3] = NaN;
    const t = AB.signFlip(d);
    assert.equal(t.method, "nonfinite");
    assert.equal(t.pLess, 1);
    assert.equal(t.pGreater, 1);
    d[3] = -Infinity;
    assert.equal(AB.signFlip(d).method, "nonfinite");
  }
});

test("usable rows per block: block - warm-up, and the smallest block that can ever give a pair", () => {
  assert.equal(AB.usableRows(20), 18);
  assert.equal(AB.usableRows(21), 19);
  assert.equal(AB.usableRows(22), 20);
  assert.equal(AB.MIN_BLOCK, 22);
  for (let b = 1; b < AB.MIN_BLOCK; b++) assert.ok(AB.usableRows(b) < AB.MIN_ROWS_PER_BLOCK, String(b));
  // block 20, 16 pairs, no flags: every pair is dropped
  const rows = [];
  for (let i = 1; i <= 2 * 16 * 20; i++) {
    const blk = Math.floor((i - 1) / 20);
    rows.push({ index: i, blk, stim: blk % 2 ? "rand" : "fixed", latency: 500, flag: 0 });
  }
  const r = AB.blockPairs(rows, 20);
  assert.equal(r.pairs.length, 0);
  assert.equal(r.dropped, 16);
  assert.equal(AB.blockPairs(rows.map((x) => ({ ...x, blk: Math.floor((x.index - 1) / 22) })), 22).pairs.length > 0, true);
});
