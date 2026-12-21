// Calibration and power of the A/B statistic (lib/abtest.js) by simulation. Run:
//   node web/benchmark/tools/abtest-sim.mjs [scale]      (scale 1 = the published table, ~10 min on 4 cores)
// Output is the table in firmware/h743/STIMULUS.md. Deterministic (fixed seeds).
//
// Model of one click run (two series, press and release): blocks of B cycles in pairs, one A and one B in a
// random order per pair (as the firmware does). Latency of a cycle = 300 µs + block offset (shared by every
// cycle and both series of that block) + drift(t) + U(0, T) (USB poll phase) + N(0, 10 µs). The device under
// test polls every T = 1000 µs unless the scenario changes A.
import { createRequire } from "node:module";
const require = createRequire(import.meta.url);
const AB = require("../lib/abtest.js");

function mulberry32(a) {
  return () => {
    a |= 0;
    a = (a + 0x6d2b79f5) | 0;
    let t = Math.imul(a ^ (a >>> 15), 1 | a);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}
function gauss(r) {
  return Math.sqrt(-2 * Math.log(1 - r())) * Math.cos(2 * Math.PI * r());
}

// sc: { pairs, block, offset (half width of the uniform per-block offset, µs), drift (µs over the run),
//       aShift (µs added to A), aPeriod (A poll period µs), aLock (ABX: A onset phase-locked, fraction of T) }
function simRun(sc, r) {
  const { pairs, block } = sc;
  const rows = { press: [], release: [] };
  const nBlk = 2 * pairs, total = nBlk * block;
  for (let p = 0; p < pairs; p++) {
    const bFirst = r() < 0.5;
    for (let j = 0; j < 2; j++) {
      const blk = 2 * p + j;
      const isA = (j === 0) !== bFirst;
      const off = (2 * r() - 1) * sc.offset;
      const lockPhase = r(); // ABX: where the slowly drifting lock sits during this block
      for (let c = 0; c < block; c++) {
        const index = blk * block + c + 1;
        const drift = ((sc.drift || 0) * index) / total;
        for (const s of ["press", "release"]) {
          const T = isA && sc.aPeriod ? sc.aPeriod : 1000;
          let u = r() * T;
          if (isA && sc.aLock) u = ((lockPhase + sc.aLock * r()) % 1) * T;
          const lat = 300 + off + drift + u + 10 * gauss(r) + (isA ? sc.aShift || 0 : 0);
          rows[s].push({ index, blk, stim: isA ? "fixed" : "rand", latency: lat, flag: 0 });
        }
      }
    }
  }
  return rows;
}

function rate(sc, runs, seed) {
  const r = mulberry32(seed);
  const n = { suspect: 0, differs: 0, none: 0, insufficient: 0 };
  for (let i = 0; i < runs; i++) n[AB.abVerdict(simRun(sc, r), sc.block).verdict]++;
  return n;
}

// one-sided 95 % upper bound of a binomial rate with x events (Clopper-Pearson; x = 0 -> 3/n rule)
function upper95(x, n) {
  if (x === 0) return 1 - Math.pow(0.05, 1 / n);
  let lo = x / n, hi = 1;
  for (let k = 0; k < 60; k++) {
    const p = (lo + hi) / 2;
    let cdf = 0, term = Math.pow(1 - p, n);
    for (let j = 0; j <= x; j++) {
      cdf += term;
      term *= ((n - j) / (j + 1)) * (p / (1 - p));
    }
    if (cdf > 0.05) lo = p;
    else hi = p;
  }
  return hi;
}

// worker mode: one scenario per process (node's own parallelism is per process)
const [mode, json] = process.argv.slice(2);
if (mode === "--one") {
  const { sc, runs, seed } = JSON.parse(json);
  process.stdout.write(JSON.stringify(rate(sc, runs, seed)));
  process.exit(0);
}
const scale = +(process.argv[2] || 1); // 1 = the published table
const N0 = Math.round(20000 * scale), N0L = Math.round(5000 * scale), NP = Math.round(1000 * scale), NPL = Math.round(200 * scale);
const jobs = [];
const job = (sec, label, sc, runs) => jobs.push({ sec, label, sc, runs, seed: 1 + jobs.length * 7919 });
for (const sc of [
  { pairs: 12, offset: 0 },
  { pairs: 16, offset: 0 },
  { pairs: 16, offset: 150 },
  { pairs: 16, offset: 150, drift: 300 },
  { pairs: 16, offset: 150, drift: 3000 },
  { pairs: 32, offset: 150 },
])
  job("null", `pairs ${sc.pairs}, offset ±${sc.offset}${sc.drift ? `, drift ${sc.drift} µs` : ""}`, { block: 200, ...sc }, sc.pairs > 16 ? N0L : N0);
// the review's case: 8 alternating blocks of 230 retained rows (block 250), offset U(-150, 150): 4 pairs
job("null", "review case: block 250, 4 pairs, offset ±150", { block: 250, pairs: 4, offset: 150 }, NP);
for (const [label, eff] of [
  ["A 50 µs faster (1 kHz)", { aShift: -50 }],
  ["A 20 µs faster (1 kHz)", { aShift: -20 }],
  ["A polls 2 kHz", { aPeriod: 500 }],
  ["A polls 8 kHz", { aPeriod: 125 }],
])
  for (const [pairs, offset] of [[16, 0], [16, 20], [16, 50], [16, 150], [32, 150], [128, 150]])
    job("power", `${label} | pairs ${pairs}, offset ±${offset}`, { block: 200, pairs, offset, ...eff }, pairs > 32 ? NPL : NP);
job("abx", "ABX, A phase-locked (lock spans 1/4 T), no detection, 16 pairs", { block: 200, pairs: 16, offset: 0, aLock: 0.25 }, NP);

const { spawn } = await import("node:child_process");
const { availableParallelism, cpus } = await import("node:os");
const par = (availableParallelism ? availableParallelism() : cpus().length) || 2;
const self = new URL(import.meta.url).pathname;
const results = new Array(jobs.length);
let next = 0;
async function worker() {
  while (next < jobs.length) {
    const i = next++;
    const j = jobs[i];
    results[i] = await new Promise((res, rej) => {
      const c = spawn(process.execPath, [self, "--one", JSON.stringify(j)]);
      let o = "";
      c.stdout.on("data", (b) => (o += b));
      c.on("close", (code) => (code ? rej(new Error(`job ${i} exit ${code}`)) : res(JSON.parse(o))));
    });
  }
}
await Promise.all(Array.from({ length: par }, worker));
let sec = "";
jobs.forEach((j, i) => {
  const n = results[i];
  if (j.sec !== sec) console.log(`\n## ${(sec = j.sec)}`);
  if (j.sec === "null")
    console.log(n.insufficient ? `| ${j.label} | 판정 불가 ${n.insufficient} / ${j.runs} |` : `| ${j.label} | 의심 ${n.suspect} / ${j.runs} (95 % 상한 ${(upper95(n.suspect, j.runs) * 1000).toFixed(2)}‰), 차이 ${n.differs} |`);
  else console.log(`| ${j.label} | 의심 ${n.suspect} / ${j.runs}, 차이 ${n.differs}, 없음 ${n.none} |`);
});
