// 실 폴링레이트 (latency-derived effective polling rate): lib/stats.js effectivePolling, its CSV / JSON export,
// and the virtual board's latency jitter following the configured DUT polling.
// Run: node --test web/benchmark/test/
import { test } from "node:test";
import assert from "node:assert/strict";
import { createRequire } from "node:module";

const require = createRequire(import.meta.url);
const S = require("../lib/stats.js");
const X = require("../lib/export.js");
const P = require("../lib/protocol.js");
const { MockBoard, manualScheduler } = require("../lib/mock-board.js");

// deterministic PRNG (mulberry32)
function rng(seed) {
  let a = seed >>> 0;
  return () => {
    a = (a + 0x6d2b79f5) >>> 0;
    let t = Math.imul(a ^ (a >>> 15), 1 | a);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}
// latency = fixed part + U(0, T): what a device reporting every T µs gives for an asynchronous stimulus
const latencies = (hz, n, seed, fixedUs = 350) => {
  const r = rng(seed);
  const T = 1e6 / hz;
  return Array.from({ length: n }, () => fixedUs + r() * T);
};
const within = (got, want, pct, what) => assert.ok(Math.abs(got / want - 1) <= pct / 100, `${what}: ${got} vs ${want} (> ${pct} %)`);

for (const hz of [1000, 4000, 8000]) {
  test(`uniform jitter at ${hz} Hz -> 실 폴링레이트 within 3 %, range cross-check within 3 %`, () => {
    for (const seed of [1, 2, 3]) {
      const e = S.effectivePolling(latencies(hz, 1000, seed));
      assert.equal(e.ok, true);
      assert.equal(e.count, 1000);
      within(e.hz, hz, 3, "std-based");
      within(e.tEffUs, 1e6 / hz, 3, "T_eff");
      assert.ok(Math.abs(e.hz - 1e6 / (Math.sqrt(12) * e.stdUs)) < 1e-9, "hz = 1e6 / (sqrt(12) std)");
      within(e.rangeHz, hz, 3, "range-based");
      assert.ok(Math.abs(e.rangeUs - (e.p99Us - e.p1Us)) < 1e-9);
    }
  });
}

test("the fixed part of the latency does not matter; only the spread does", () => {
  const a = S.effectivePolling(latencies(1000, 1000, 9, 200));
  const b = S.effectivePolling(latencies(1000, 1000, 9, 5000));
  assert.ok(Math.abs(a.hz - b.hz) < 1e-6);
  assert.ok(Math.abs(b.meanUs - a.meanUs - 4800) < 1e-6);
});

test("extra jitter (debounce, sensor frames) makes it read low, never high", () => {
  const r = rng(5);
  const v = latencies(1000, 2000, 5).map((x) => x + r() * 500);
  const e = S.effectivePolling(v);
  assert.ok(e.hz < 1000 * 0.95, `${e.hz}`);
});

test("fewer than 30 valid samples -> 표본 부족; no spread -> not ok; non-numbers ignored", () => {
  const few = S.effectivePolling(latencies(1000, 29, 1));
  assert.equal(few.ok, false);
  assert.equal(few.hz, null);
  assert.match(few.reason, /^표본 부족/);
  assert.equal(S.effectivePolling(latencies(1000, 30, 1)).ok, true);
  assert.equal(S.EFF_MIN_COUNT, 30);
  const flat = S.effectivePolling(Array(40).fill(500));
  assert.equal(flat.ok, false);
  assert.equal(flat.hz, null);
  const mixed = S.effectivePolling([...latencies(1000, 30, 1), null, NaN]);
  assert.equal(mixed.count, 30);
});

const session = (mode, lines) => ({
  page: "web/benchmark",
  deviceName: "test",
  startedAt: "2026-12-18T01:02:03.000Z",
  board: { fw: "0.11.1", tbHz: 200000000 },
  dut: {},
  settings: mode === "sensor" ? { mode: "sensor", intervalMs: 300, durationMs: 150, count: lines.length } : { mode: "click", target: "b1", wiring: "gnd", onset: "sense", intervalMs: 100, holdMs: 40, count: lines.length },
  samples: lines.map((l) => ({ ...P.parseRes(l), basis: mode === "sensor" ? "motion" : "node" })),
});
const csvMeta = (text) =>
  Object.fromEntries(
    text
      .split("\r\n")
      .filter((l) => l.startsWith("# "))
      .map((l) => {
        const i = l.indexOf(",");
        return [l.slice(2, i), l.slice(i + 1)];
      }),
  );

test("CSV / JSON carry mean, std, T_eff, 실 폴링레이트 and the range value per series, valid samples only", () => {
  const lat = latencies(4000, 200, 4).map(Math.round);
  const lines = [];
  lat.forEach((v, i) => {
    lines.push(`RES;${i + 1},${v},0;edge=press;onset=sense;onset_us=0.700;total_us=${v}.700;target=b1`);
    lines.push(`RES;${i + 1},${v + 60},0;edge=release;onset=sense;onset_us=0.600;total_us=${v + 60}.600;target=b1`);
  });
  lines.push("RES;201,0,2;edge=press;onset=sense;onset_us=0.650;total_us=-1.000;target=b1"); // flagged: left out
  const s = session("click", lines);
  const want = S.effectivePolling(lat);
  const r3 = (v) => Math.round(v * 1000) / 1000;
  const meta = csvMeta(X.toCsv(s));
  assert.equal(meta.press_count, "200");
  assert.equal(Number(meta.press_mean_us), r3(want.meanUs));
  assert.equal(Number(meta.press_std_us), r3(want.stdUs));
  assert.equal(Number(meta.press_t_eff_us), r3(want.tEffUs));
  assert.equal(Number(meta.press_eff_poll_hz), r3(want.hz));
  assert.equal(Number(meta.press_eff_poll_range_hz), r3(want.rangeHz));
  assert.ok(Number(meta.release_eff_poll_hz) > 0);
  assert.equal(meta.latency_eff_poll_hz, undefined, "click has no sensor series");
  assert.match(meta.eff_poll_method, /sqrt\(12\)/);
  within(Number(meta.press_eff_poll_hz), 4000, 4, "CSV press");
  const j = JSON.parse(X.toJson(s));
  assert.equal(j.stats.press.effPolling.hz, want.hz);
  assert.equal(j.stats.press.effPolling.count, 200);
  assert.equal(j.stats.release.effPolling.ok, true);
  assert.equal(j.meta.press_eff_poll_hz, r3(want.hz));
});

test("sensor export: latency series only (drive -> MOTION is not a polling quantity); too few -> note", () => {
  const s = session("sensor", ["RES;1,1500,0;motion_us=10000.000;total_us=11500.000;drive=sense;drive_us=1.000"]);
  const meta = csvMeta(X.toCsv(s));
  assert.equal(meta.latency_count, "1");
  assert.equal(meta.latency_eff_poll_hz, "");
  assert.equal(meta.latency_eff_poll_note, "insufficient samples (1 < 30)");
  assert.equal(meta.motion_eff_poll_hz, undefined);
  const j = JSON.parse(X.toJson(s));
  assert.equal(j.stats.latency.effPolling.ok, false);
  assert.equal(j.stats.motion.effPolling, undefined);
});

// virtual board: the latency wait is U(0, poll period) of the configured DUT polling
function runMock(opts, cmds, ms) {
  const clock = manualScheduler(5000);
  const b = new MockBoard({ scheduler: clock, seed: 3, flagRate: 0, ...opts });
  const lines = [];
  b.onLine = (l) => lines.push(l);
  // a 12 s run with no host bytes in between: keep the 0.11.5 heartbeat (10 s) out of the way
  b.write("HEARTBEAT 60000\r\n");
  for (const c of cmds) {
    b.write(`${c}\r\n`);
    clock.advance(0);
  }
  clock.advance(ms);
  return lines.map(P.parseLine).filter((m) => m && m.type === "res").map((m) => m.sample);
}

for (const [label, opts, cmds, hz] of [
  ["click, full-speed 1 kHz", {}, ["DUTPOLL BINTERVAL", "CLICKCH b1 gnd sense", "CLICKRUN 10 4 600"], 1000],
  ["click, high-speed bInterval 4 (1 kHz) polled every microframe (8 kHz)", { dutSpeed: "high", dutBinterval: 4, dutPeriodUs: 1000 }, ["DUTPOLL FRAME", "CLICKCH b1 gnd sense", "CLICKRUN 10 4 600"], 8000],
  ["click, high-speed 4 kHz", { dutSpeed: "high", dutBinterval: 2, dutPeriodUs: 250 }, ["DUTPOLL BINTERVAL", "CLICKCH b1 gnd sense", "CLICKRUN 10 4 600"], 4000],
  ["sensor, high-speed 8 kHz", { dutSpeed: "high", dutBinterval: 1, dutPeriodUs: 125 }, ["DUTPOLL BINTERVAL", "SOLRUN 40 8 600"], 8000], // 20 %: the 0.11.6 solenoid duty limit
]) {
  test(`virtual board latency jitter follows the DUT polling: ${label} -> 실 폴링레이트 ≈ ${hz} Hz`, () => {
    const res = runMock(opts, cmds, cmds.at(-1).startsWith("SOLRUN") ? 30000 : 15000);
    assert.equal(res.length, cmds.at(-1).startsWith("SOLRUN") ? 600 : 1200);
    const series = cmds.at(-1).startsWith("SOLRUN") ? [res] : [res.filter((r) => r.edge === "press"), res.filter((r) => r.edge === "release")];
    for (const v of series) {
      const e = S.effectivePolling(v.filter((r) => r.flag === 0).map((r) => r.latencyUs));
      assert.equal(e.ok, true);
      within(e.hz, hz, 6, label);
      assert.ok(e.hz < hz * 1.06);
    }
  });
}

// docs/firmware-behavior-notes.md (F1): a MOTION edge (or any onset) that the mouse times to its own report — motion
// sync, frame sync, a sensor frame triggered from the report tick — leaves the latency nearly constant, so σ is far
// below T/√12 and the 실 폴링레이트 reads HIGH. The host never polls faster than the declared rate, so a value above
// max(1.3, 1 + 4/√n) x that rate is flagged (`over`); a genuine U(0, T) device stays under it even at the minimum count.
const PR = require("../lib/pollrate.js");
test("실 폴링레이트 above 1.3 x the host polling rate is flagged (phase-locked onset), U(0, T) never is", () => {
  // phase-locked: a 1 kHz device whose MOTION edge sits 40 ± 15 µs before the report it lands in
  const r = rng(11);
  const locked = Array.from({ length: 1010 }, () => 400 + (r() - 0.5) * 30);
  const e = S.effectivePolling(locked, undefined, { maxHz: 1000 });
  assert.equal(e.ok, true);
  assert.ok(e.hz > 10000, `phase-locked σ reads as ${e.hz} Hz`);
  assert.equal(e.over, true);
  assert.equal(e.maxHz, 1000);
  assert.equal(S.effectivePolling(locked).over, false, "no bound known: no flag");
  // genuine uniform devices at the bound, 30 (minimum) and 1010 samples, many seeds: never flagged
  for (const hz of [1000, 4000, 8000])
    for (const n of [30, 1010])
      for (let seed = 1; seed <= 2000; seed++) {
        const u = S.effectivePolling(latencies(hz, n, seed * 7 + n), undefined, { maxHz: hz });
        assert.equal(u.over, false, `${hz} Hz n=${n} seed=${seed}: ${u.hz}`);
      }
});

test("host polling bound: declared rate, every (micro)frame under DUTPOLL FRAME", () => {
  assert.equal(PR.hostPollHz({ speed: "full", binterval: 1 }), 1000);
  assert.equal(PR.hostPollHz({ speed: "full", binterval: 4 }), 250);
  assert.equal(PR.hostPollHz({ speed: "full", binterval: 4 }, "frame"), 1000);
  assert.equal(PR.hostPollHz({ speed: "high", binterval: 4 }), 1000);
  assert.equal(PR.hostPollHz({ speed: "high", binterval: 4 }, "frame"), 8000);
  assert.equal(PR.hostPollHz({ speed: "high", binterval: 1, hb: "2" }, "frame"), 16000);
  assert.equal(PR.hostPollHz({}), null);
});

test("export: eff_poll_bound_hz always, <s>_eff_poll_warn only when the value is above 1.3 x the bound", () => {
  const r = rng(12);
  const lines = Array.from({ length: 100 }, (_, i) => `RES;${i + 1},${Math.round(900 + r() * 20)},0;motion_us=10000.000;total_us=11000.000;drive=sense;drive_us=1.000`);
  const s = { ...session("sensor", lines), dut: { state: "configured", speed: "full", binterval: 1, periodUs: 1000 } };
  const meta = csvMeta(X.toCsv(s));
  assert.equal(meta.eff_poll_bound_hz, "1000");
  assert.match(meta.latency_eff_poll_warn, /phase-locked/);
  assert.equal(JSON.parse(X.toJson(s)).stats.latency.effPolling.over, true);
  const ok = session("sensor", latencies(1000, 100, 13).map((v, i) => `RES;${i + 1},${Math.round(v)},0;motion_us=10000.000;total_us=11000.000;drive=sense;drive_us=1.000`));
  ok.dut = { state: "configured", speed: "full", binterval: 1, periodUs: 1000 };
  assert.equal(csvMeta(X.toCsv(ok)).latency_eff_poll_warn, undefined);
});
