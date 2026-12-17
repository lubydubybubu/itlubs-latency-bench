// Polling rate: lib/pollrate.js (analysis), the POLLRATE / PRD lines in lib/protocol.js (formats of
// firmware/h743/src/pollrate.c and test/test_pollrate.c), the virtual board's report streams and the export lines.
// Run: node --test web/benchmark/test/
import { test } from "node:test";
import assert from "node:assert/strict";
import { createRequire } from "node:module";

const require = createRequire(import.meta.url);
const R = require("../lib/pollrate.js");
const P = require("../lib/protocol.js");
const X = require("../lib/export.js");
const { MockBoard, manualScheduler } = require("../lib/mock-board.js");

const close = (a, b, tol, msg) => assert.ok(Math.abs(a - b) <= tol, `${msg}: ${a} vs ${b} (±${tol})`);

test("declared rate from bInterval and bus speed", () => {
  assert.equal(R.declaredHz("full", 1), 1000);
  assert.equal(R.declaredHz("full", 4), 250);
  assert.equal(R.declaredHz("full", 8), 125);
  assert.equal(R.declaredHz("low", 10), 100);
  assert.equal(R.declaredHz("high", 1), 8000);
  assert.equal(R.declaredHz("high", 2), 4000);
  assert.equal(R.declaredHz("high", 4), 1000);
  assert.equal(R.declaredHz("high", 0), null);
  assert.equal(R.declaredHz("high", 17), null);
  assert.equal(R.declaredHz("none", 1), null);
  assert.equal(R.declaredHz("full", null), null);
});

test("headline = 1e6 / mean interval; std and the rate spread from it", () => {
  // 1000 µs intervals, every tenth one 2000 µs (a poll with nothing new): mean 1100, median 1000
  const iv = Array.from({ length: 100 }, (_, i) => (i % 10 === 9 ? 2000 : 1000));
  const a = R.analyze(iv);
  assert.equal(a.ok, true);
  close(a.meanUs, 1100, 1e-9, "mean");
  close(a.hz, 1e6 / 1100, 1e-9, "hz from the mean");
  assert.equal(a.medianUs, 1000);
  assert.equal(a.medianHz, 1000);
  const std = Math.sqrt((90 * 100 * 100 + 10 * 900 * 900) / 99);
  close(a.stdUs, std, 1e-9, "sample std");
  close(a.hzSpread, (a.hz * std) / 1100, 1e-9, "spread = hz·std/mean");
  close(a.hzLow, 1e6 / (1100 + std), 1e-9, "low");
  close(a.hzHigh, 1e6 / (1100 - std), 1e-9, "high");
  assert.equal(a.minUs, 1000);
  assert.equal(a.maxUs, 2000);
  assert.equal(a.offNominal, 10);
  close(a.offNominalShare, 0.1, 1e-12, "off-nominal share");
  assert.equal(a.idleGaps, 0);
  assert.equal(a.used, 100);
});

test("idle gaps are left out before the mean, std and min/max", () => {
  // 125 µs polls in three strokes with 300 ms and 1.5 s pauses between them
  const iv = [...Array(200).fill(125), 300000, ...Array(200).fill(125), 1500000, ...Array(200).fill(125)];
  const a = R.analyze(iv);
  assert.equal(a.idleGaps, 2);
  assert.equal(a.used, 600);
  assert.equal(a.total, 602);
  assert.equal(a.meanUs, 125);
  assert.equal(a.hz, 8000);
  assert.equal(a.stdUs, 0);
  assert.equal(a.maxUs, 125);
  assert.equal(a.idleThresholdUs, R.IDLE_MIN_US); // 8 x 125 µs < 2 ms floor
  // at 125 Hz the threshold scales with the median (8 x 8 ms = 64 ms): a 16 ms double interval stays in
  const slow = R.analyze([...Array(50).fill(8000), 16000, 500000, ...Array(50).fill(8000)]);
  assert.equal(slow.idleThresholdUs, 64000);
  assert.equal(slow.idleGaps, 1);
  assert.equal(slow.offNominal, 1);
  assert.equal(slow.maxUs, 16000);
});

test("too little continuous activity: no measured rate, with the reason", () => {
  assert.equal(R.analyze([]).ok, false);
  const few = R.analyze([...Array(10).fill(1000), 400000, ...Array(5).fill(1000)]);
  assert.equal(few.ok, false);
  assert.equal(few.used, 15);
  assert.match(few.reason, /15개/);
});

test("POLLRATE and PRD lines (firmware formats)", () => {
  assert.deepEqual(P.parseLine("POLLRATE;state=armed;n=4000"), { type: "pollrate", state: "armed", n: 4000, want: null, skipped: 0, ifc: "", tbHz: null });
  assert.deepEqual(P.parseLine("POLLRATE;state=done;n=30;want=200;skipped=1;if=2;tb_hz=200000000"), { type: "pollrate", state: "done", n: 30, want: 200, skipped: 1, ifc: "2", tbHz: 200000000 });
  assert.equal(P.parseLine("POLLRATE;state=dumping").state, "dumping");
  assert.deepEqual(P.parseLine("PRD;i=20;d=25000,25001,24999"), { type: "prd", i: 20, d: [25000, 25001, 24999] });
  assert.equal(P.parseLine("PRD;i=;d=1").type, "other");
  assert.equal(P.parseLine("PRD;i=0;d=").type, "other");
  // the page's send gate
  assert.equal(P.checkCommand("POLLRATE 4000"), "");
  assert.equal(P.checkCommand("POLLRATE 10"), "");
  assert.equal(P.checkCommand("POLLRATE OFF"), "");
  assert.notEqual(P.checkCommand("POLLRATE 9"), "");
  assert.notEqual(P.checkCommand("POLLRATE 4001"), "");
  assert.notEqual(P.checkCommand("POLLRATE"), "");
  assert.notEqual(P.checkCommand("POLLRATE 100 5"), "");
  // POLLRATE exists from 0.11.1
  assert.equal(P.hasPollrate("itlubs-bench-0.11.0"), false);
  assert.equal(P.hasPollrate("itlubs-bench-0.11.1"), true);
  assert.equal(P.hasPollrate("0.11.3"), true);
  assert.equal(P.hasPollrate("itlubs-bench-0.12.1"), false);
  assert.equal(P.hasPollrate(""), false);
});

test("sensor plan arms POLLRATE before SOLRUN only when asked", () => {
  assert.deepEqual(P.planSensor({ intervalMs: 300, durationMs: 150, count: 1010, dutPoll: "binterval", pollN: 4000 }).lines, ["DUTPOLL BINTERVAL", "POLLRATE 4000", "SOLRUN 300 150 1010"]);
  assert.deepEqual(P.planSensor({ intervalMs: 300, durationMs: 150, count: 1010, dutPoll: "binterval", pollN: 0 }).lines, ["DUTPOLL BINTERVAL", "SOLRUN 300 150 1010"]);
  assert.ok(P.planSensor({ intervalMs: 300, durationMs: 150, count: 10, pollN: 5 }).error);
});

test("collector: chunks in any order, completeness checked against n", () => {
  const c = R.collector();
  c.add(P.parseLine("PRD;i=2;d=30,40"));
  c.add(P.parseLine("PRD;i=0;d=10,20"));
  assert.equal(c.done, false);
  assert.equal(c.add(P.parseLine("POLLRATE;state=done;n=4;want=10;skipped=0;if=0;tb_hz=200000000")), true);
  assert.deepEqual(c.result(), { ticks: [10, 20, 30, 40], n: 4, want: 10, skipped: 0, ifc: "0", tbHz: 200000000, complete: true });
  const lost = R.collector();
  lost.add(P.parseLine("PRD;i=0;d=10,20"));
  lost.add(P.parseLine("PRD;i=4;d=50"));
  lost.add(P.parseLine("POLLRATE;state=done;n=5;want=5;skipped=0;if=0;tb_hz=200000000"));
  assert.equal(lost.result().complete, false);
  assert.deepEqual(lost.result().ticks, [10, 20]);
  const s = R.summary({ dut: { speed: "full", binterval: 1 }, capture: lost.result() });
  assert.match(s.note, /일부만/);
});

function rig(opts = {}) {
  const clock = manualScheduler(5000);
  const b = new MockBoard({ scheduler: clock, seed: 3, ...opts });
  const lines = [];
  b.onLine = (l) => lines.push(l);
  const send = (l) => {
    b.write(`${l}\r\n`);
    clock.advance(0);
  };
  return { b, clock, lines, send };
}
function capture(lines) {
  const c = R.collector();
  for (const l of lines) c.add(P.parseLine(l));
  return c;
}

for (const [hz, speed, binterval, periodUs] of [
  [1000, "full", 1, 1000],
  [4000, "high", 2, 250],
  [8000, "high", 1, 125],
]) {
  test(`virtual board: stand-alone capture at ${hz} Hz with jitter and idle gaps`, () => {
    const { lines, send, clock } = rig({ dutSpeed: speed, dutBinterval: binterval, dutPeriodUs: periodUs });
    send("POLLRATE 4000");
    assert.equal(lines[0], "POLLRATE;state=armed;n=4000");
    clock.advance(3000);
    const prd = lines.filter((l) => l.startsWith("PRD;"));
    assert.equal(prd.length, 200);
    for (const l of prd) assert.ok(l.length <= 253);
    assert.equal(lines.at(-1), "POLLRATE;state=done;n=4000;want=4000;skipped=0;if=0;tb_hz=200000000");
    const c = capture(lines);
    const s = R.summary({ dut: { speed, binterval }, capture: c.result() });
    assert.equal(s.complete, true);
    assert.equal(s.declaredHz, hz);
    const a = s.analysis;
    assert.equal(a.ok, true);
    close(a.medianHz, hz, hz * 0.002, "median");
    // mean-based rate: a little below nominal (polls with nothing to send are two periods)
    assert.ok(a.hz < hz && a.hz > hz * 0.97, `hz ${a.hz}`);
    assert.ok(a.stdUs > 0 && a.stdUs < periodUs * 0.2, `std ${a.stdUs}`);
    assert.ok(a.offNominalShare > 0 && a.offNominalShare < 0.05);
    assert.equal(a.used + a.idleGaps, 4000);
    if (hz === 1000) assert.ok(a.idleGaps >= 1, "strokes with pauses at 1 kHz");
  });
}

test("virtual board: POLLRATE errors, OFF, STOP discards, 0.11.0 does not know it", () => {
  let r = rig();
  r.send("POLLRATE 5");
  r.send("POLLRATE OFF");
  assert.deepEqual(r.lines, ["ERR;cmd=POLLRATE;reason=args", "POLLRATE;state=idle"]);
  r = rig({ dut: "idle" });
  r.send("POLLRATE 100");
  assert.deepEqual(r.lines, ["ERR;cmd=POLLRATE;reason=nodut"]);
  r = rig({ fw: "0.11.0" });
  r.send("POLLRATE 100");
  assert.deepEqual(r.lines, ["ERR;cmd=POLLRATE;reason=unknown"]);
  // OFF mid-way prints what is in
  r = rig({ pollStandaloneMs: 5000 });
  r.send("POLLRATE 4000");
  r.clock.advance(400);
  r.send("POLLRATE OFF");
  r.clock.advance(10);
  assert.ok(r.lines.includes("POLLRATE;state=dumping"));
  const done = P.parseLine(r.lines.at(-1));
  assert.equal(done.state, "done");
  assert.equal(done.n, 4000); // the simulated strokes were already in; the dump comes at once on OFF
  // STOP: nothing more
  r = rig();
  r.send("POLLRATE 4000");
  r.clock.advance(400);
  r.send("STOP");
  r.clock.advance(5000);
  assert.ok(!r.lines.some((l) => l.startsWith("PRD;") || l.startsWith("POLLRATE;state=done")));
});

test("virtual board: sensor run streams a burst per push; the dump waits for the end of the run", () => {
  const { lines, send, clock } = rig({ flagRate: 0 });
  send("POLLRATE 4000");
  send("SOLRUN 40 15 30");
  clock.advance(30 * 40 + 50);
  const doneAt = lines.findIndex((l) => l.startsWith("DONE;"));
  assert.ok(doneAt > 0);
  assert.ok(!lines.slice(0, doneAt).some((l) => l.startsWith("PRD;")), "no dump during the run");
  send("POLLRATE OFF");
  clock.advance(10);
  const c = capture(lines);
  const res = c.result();
  assert.equal(res.complete, true);
  assert.ok(res.n > 200 && res.n < 4000, `n ${res.n}`);
  const a = R.analyze(R.ticksToUs(res.ticks, 200000000));
  assert.equal(a.ok, true);
  assert.equal(a.idleGaps, 29); // one gap between each pair of pushes
  close(a.medianHz, 1000, 2, "median at 1 kHz");
});

test("export: polling-rate lines in CSV and JSON", () => {
  const iv = Array.from({ length: 100 }, (_, i) => (i % 10 === 9 ? 250 : 125));
  const polling = R.summary({ dut: { speed: "high", binterval: 1 }, capture: { ticks: iv.map((u) => u * 200), n: 100, skipped: 2, tbHz: 200000000, complete: true }, source: "standalone", measuredAt: "2026-12-18T01:00:00.000Z" });
  const session = {
    page: "test",
    deviceName: "m",
    startedAt: "2026-12-18T01:02:03.000Z",
    end: "done",
    board: { fw: "0.11.1", tbHz: 200000000 },
    dut: { state: "configured", vid: "046d", pid: "c547", speed: "high", binterval: 1, periodUs: 125 },
    settings: { mode: "sensor", intervalMs: 300, durationMs: 150, count: 1, dutPoll: "binterval", pollN: 4000 },
    samples: [{ ...P.parseRes("RES;1,500,0;motion_us=4000.000;total_us=4500.000;drive=sense;drive_us=1.000"), basis: "motion" }],
    polling,
  };
  const meta = Object.fromEntries(
    X.toCsv(session)
      .split("\r\n")
      .filter((l) => l.startsWith("# "))
      .map((l) => l.slice(2).split(",")),
  );
  const a = polling.analysis;
  assert.equal(Number(meta.poll_measured_hz), Math.round(a.hz * 1000) / 1000);
  close(Number(meta.poll_measured_hz), 1e6 / 137.5, 0.001, "csv hz from the mean");
  assert.equal(Number(meta.poll_interval_mean_us), 137.5);
  assert.equal(Number(meta.poll_interval_std_us), Math.round(a.stdUs * 1000) / 1000);
  assert.equal(Number(meta.poll_hz_spread), Math.round(a.hzSpread * 1000) / 1000);
  assert.equal(Number(meta.poll_interval_median_us), 125);
  assert.equal(Number(meta.poll_off_nominal_pct), 10);
  assert.equal(meta.poll_intervals_used, "100");
  assert.equal(meta.poll_idle_gaps_excluded, "0");
  assert.equal(meta.poll_skipped_lost, "2");
  assert.equal(meta.poll_source, "standalone");
  assert.equal(meta.poll_declared_hz, "8000");
  const j = JSON.parse(X.toJson(session));
  assert.equal(j.polling.analysis.hz, a.hz);
  assert.equal(j.polling.analysis.stdUs, a.stdUs);
  assert.equal(j.polling.intervalsUs.length, 100);
  assert.equal(j.meta.poll_measured_hz, Math.round(a.hz * 1000) / 1000);
  // unavailable (0.11.0 board): the reason goes out instead of numbers
  const old = X.toCsv({ ...session, polling: R.summary({ dut: session.dut, note: "펌웨어 0.11.0에는 POLLRATE가 없어 실측 폴링레이트를 낼 수 없습니다" }) });
  assert.match(old, /# poll_measured_hz,\r\n/);
  assert.match(old, /# poll_note,펌웨어 0\.11\.0에는 POLLRATE가 없어/);
  assert.match(X.toCsv({ ...session, polling: null }), /# poll_note,not measured/);
});
