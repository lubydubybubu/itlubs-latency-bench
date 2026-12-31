// Stimulus timing (STIM, firmware 0.11.3), high-bandwidth DUT fields (0.11.2) and the A/B verdict wiring, page side:
// lib/protocol.js parsing / plans / send gate, lib/mock-board.js STIM and virtual DUTs, lib/pollrate.js declared rate,
// lib/export.js stim and A/B fields. Firmware strings are copied from firmware/h743/src/ctl.c, main.c and usbh.c.
// Run: node --test web/benchmark/test/
import { test } from "node:test";
import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { readFileSync } from "node:fs";

const require = createRequire(import.meta.url);
const P = require("../lib/protocol.js");
const PR = require("../lib/pollrate.js");
const X = require("../lib/export.js");
const { MockBoard, manualScheduler, stimParse, stimPlanner, fmtUs, PRESETS } = require("../lib/mock-board.js");

function rig(opts = {}) {
  const clock = manualScheduler(5000);
  const b = new MockBoard({ scheduler: clock, seed: 7, flagRate: 0, ...opts });
  const lines = [];
  b.onLine = (l) => lines.push(l);
  const send = (l) => {
    b.write(`${l}\r\n`);
    clock.advance(0);
  };
  return { b, clock, lines, send };
}

test("firmware has the STIM and high-bandwidth formats the page parses", () => {
  const root = new URL("../../../firmware/h743/src/", import.meta.url);
  const src = ["ctl.c", "main.c", "usbh.c"].map((f) => readFileSync(new URL(f, root), "utf8")).join("\n");
  for (const fmt of [
    '";stim=%s;blk=%lu;iv_us=%lu;hold_us=%lu;phase_us=%lu;dt_us=%.3f"',
    'out("STIM;mode=fixed")',
    'out("STIM;mode=%s;block=%lu;iv_min_ms=%lu;iv_max_ms=%lu;hold_min_ms=%lu;hold_max_ms=%lu;phase_max_us=%u;seed=%s;"',
    'out("ERR;cmd=STIM;reason=args")',
    'out("ERR;cmd=STIM;reason=busy")',
    '";stim=%s;seed=0x%08lx;seed_src=%s;block=%lu;iv_min_ms=%lu;iv_max_ms=%lu;hold_min_ms=%lu;"',
    '";stim=%s;seed=0x%08lx"',
    'out("ERR;cmd=CLICKRUN;reason=hold")',
    '";dut_hb=%s;dut_report_period_us=%s;dut_pid_odd=%lu;dut_q_max=%lu;usbh_isr_max_cyc=%lu;"',
    'out("DUTIF;if=%u;ep=0x%02x;mps=%u;mult=%u;binterval=%u;period_us=%s;svc_us=%lu;hb=%s;proto=%s;',
    '";hb=%u;report_period_us=%s"',
  ])
    assert.ok(src.includes(fmt), `firmware format missing: ${fmt}`);
  const stimh = readFileSync(new URL("../include/stim.h", root), "utf8");
  assert.match(stimh, /#define STIM_PHASE_MAX_US 999u/);
  assert.match(stimh, /#define STIM_BLOCK_MAX 100000u/);
  assert.equal(P.LIMITS.stim.maxHoldMs, P.LIMITS.maxOnMs - P.LIMITS.guardMarginMs);
});

test("hasStim: 0.11.3+ only (0.11.x still supported)", () => {
  for (const v of ["0.11.0", "0.11.1", "0.11.2"]) {
    assert.equal(P.checkFirmware(`itlubs-bench-${v}`).ok, true, v);
    assert.equal(P.hasStim(`itlubs-bench-${v}`), false, v);
  }
  assert.equal(P.hasStim("itlubs-bench-0.11.3"), true);
  assert.equal(P.hasStim("itlubs-bench-0.11.9"), true);
  assert.equal(P.hasStim("itlubs-bench-0.12.3"), false);
  assert.equal(P.hasStim(""), false);
});

test("RES cycle fields, RUN / DONE stim fields and the STIM echo", () => {
  const r = P.parseRes("RES;3,700,0;edge=press;onset=sense;onset_us=0.600;total_us=700.600;target=b1;stim=rand;blk=4;iv_us=92359;hold_us=26249;phase_us=428;dt_us=92787.000");
  assert.deepEqual([r.stim, r.blk, r.ivUs, r.holdUs, r.phaseUs, r.dtUs], ["rand", 4, 92359, 26249, 428, 92787]);
  const first = P.parseRes("RES;1,1500,0;motion_us=1.000;total_us=2.000;drive=sense;drive_us=1.000;stim=fixed;blk=0;iv_us=100000;hold_us=40000;phase_us=0;dt_us=-1.000");
  assert.equal(first.mode, "sensor");
  assert.equal(first.stim, "fixed");
  assert.equal(first.dtUs, null, "-1 on the first cycle");
  const run = P.parseLine("RUN;mode=click;actuator=closer;interval_ms=100;duration_ms=40;count=6400;target=b1;wiring=gnd;onset=sense;capture=board-host;stim=ab;seed=0x0000beef;seed_src=hw;block=200;iv_min_ms=60;iv_max_ms=140;hold_min_ms=20;hold_max_ms=60;phase_max_us=999;clamped=0");
  assert.deepEqual(
    { stim: run.stim, seed: run.seed, seedSrc: run.seedSrc, block: run.block, ivMinMs: run.ivMinMs, holdMaxMs: run.holdMaxMs, phaseMaxUs: run.phaseMaxUs, clamped: run.clamped, count: run.count },
    { stim: "ab", seed: "0x0000beef", seedSrc: "hw", block: 200, ivMinMs: 60, holdMaxMs: 60, phaseMaxUs: 999, clamped: false, count: 6400 },
  );
  assert.equal(P.parseLine("RUN;mode=click;actuator=closer;interval_ms=100;duration_ms=40;count=2;target=b1;wiring=gnd;onset=sense;capture=board-host").stim, "");
  assert.deepEqual(P.parseLine("DONE;count=6400;capture=board-host;stim=ab;seed=0x0000beef"), { type: "done", count: 6400, stim: "ab", seed: "0x0000beef" });
  const echo = P.parseLine("STIM;mode=rand;block=0;iv_min_ms=499;iv_max_ms=60000;hold_min_ms=1;hold_max_ms=498;phase_max_us=999;seed=hw;clamped=1");
  assert.equal(echo.type, "stim");
  assert.equal(echo.clamped, true);
  assert.equal(echo.ivMinMs, 499);
  assert.equal(P.parseLine("STIM;mode=fixed").mode, "fixed");
});

test("high-bandwidth STATE / DUTIF / DUTRATE fields (0.11.2+)", () => {
  const st = P.parseLine(
    "STATE;fw=itlubs-bench-0.11.2;tb_hz=200000000;ctl=3;run=0;drops=0;guard_latched=0;guard_crit_cyc=21;dut=configured;dut_vid=1209;dut_pid=7d00;dut_speed=high;dut_binterval=1;dut_period_us=125;dut_lost=0;dut_resync=0;dut_hb=2;dut_report_period_us=62.5;dut_pid_odd=1;dut_q_max=160;usbh_isr_max_cyc=9000;usbh_isr_mean_cyc=310;rpt_max_cyc=1200;rptlog_skipped=4;tx_refused=0",
  );
  assert.equal(st.dutPeriodUs, 125);
  assert.equal(st.dutHb, "2");
  assert.equal(st.dutReportPeriodUs, 62.5);
  assert.deepEqual(st.diag, { pidOdd: 1, qMax: 160, isrMaxCyc: 9000, isrMeanCyc: 310, rptMaxCyc: 1200, rptlogSkipped: 4, txRefused: 0 });
  const old = P.parseLine("STATE;fw=itlubs-bench-0.11.1;tb_hz=200000000;ctl=3;run=0;drops=0;guard_latched=0;guard_crit_cyc=21;dut=configured;dut_vid=046d;dut_pid=c547;dut_speed=full;dut_binterval=1;dut_period_us=1000;dut_lost=0;dut_resync=0");
  assert.equal(old.dutHb, "");
  assert.equal(old.dutReportPeriodUs, null);
  const ifc = P.parseLine("DUTIF;if=0;ep=0x81;mps=1024;mult=2;binterval=1;period_us=41.666;svc_us=125;hb=3;proto=report;polled=1;xy=1;buttons=1;keys=0;ids=0");
  assert.deepEqual([ifc.periodUs, ifc.svcUs, ifc.hb, ifc.mult, ifc.polled], [41.666, 125, "3", 2, true]);
  assert.equal(P.parseLine("DUTIF;if=0;ep=0x81;mps=1024;mult=1;binterval=1;period_us=125;svc_us=125;hb=unsupported;proto=report;polled=1;xy=1;buttons=1;keys=0;ids=0").hb, "unsupported");
  const rate = P.parseLine("DUTRATE;if=0;n=16000;mean_us=62.501;min_us=17;max_us=108;period_us=125;hb=2;report_period_us=62.5");
  assert.deepEqual([rate.periodUs, rate.hb, rate.reportPeriodUs], [125, "2", 62.5]);
});

test("declared rate uses mult (hb) and decimal periods", () => {
  assert.equal(PR.declaredHz("high", 1, 2), 16000);
  assert.equal(PR.declaredHz("high", 1, 3), 24000);
  assert.equal(PR.declaredHz("high", 2, 2), 8000);
  assert.equal(PR.declaredHz("high", 1, "unsupported"), 8000);
  assert.equal(PR.declaredHz("full", 1, 2), 1000, "mult only exists at high speed");
  assert.equal(PR.declaredHz("high", 1), 8000);
  assert.equal(PR.declaredHzOf({ speed: "high", binterval: 1, hb: "2", periodUs: 62.5 }), 16000);
  assert.equal(PR.declaredHzOf({ periodUs: 62.5 }), 16000);
  const sum = PR.summary({ dut: { speed: "high", binterval: 1, hb: "3", periodUs: 41.666, svcUs: 125 } });
  assert.equal(sum.declaredHz, 24000);
  assert.equal(sum.hb, 3);
});

test("high-bandwidth POLLRATE: mean-based rate, off-nominal against the service interval, not the bimodal median", () => {
  const us = [];
  for (let i = 0; i < 2000; i++) us.push(18, 107);
  const plain = PR.analyze(us);
  assert.ok(plain.offNominalShare > 0.4, "the median rule misfires on bimodal intervals");
  const a = PR.analyze(us, { hb: 2, svcUs: 125 });
  assert.ok(Math.abs(a.hz - 16000) < 1);
  assert.equal(a.offNominal, 0);
  assert.equal(a.offRef, "svc");
  // a lost microframe (250 µs) counts
  const b = PR.analyze([...us, 250], { hb: 2, svcUs: 125 });
  assert.equal(b.offNominal, 1);
});

test("stimulus ranges from the run's interval / hold stay inside the firmware clamps", () => {
  assert.deepEqual(P.stimRanges(100, 40, 40), { ivMin: 60, ivMax: 140, holdMin: 24, holdMax: 56 });
  assert.deepEqual(P.stimRanges(12, 4, 40), { ivMin: 7, ivMax: 17, holdMin: 2, holdMax: 6 });
  for (const [iv, hold, s] of [[2, 1, 90], [1000, 498, 90], [60000, 498, 90], [499, 498, 5], [10, 9, 50], [3, 2, 40]]) {
    const r = P.stimRanges(iv, hold, s);
    const c = P.stimClamp({ ...r, block: null });
    assert.equal(c.clamped, false, JSON.stringify([iv, hold, s, r]));
    assert.ok(r.holdMin >= 1 && r.holdMax <= 498 && r.ivMin > r.holdMax && r.ivMax <= 60000);
    assert.equal(P.checkStim(["RAND", r.ivMin, r.ivMax, r.holdMin, r.holdMax].map(String)), "");
  }
  // the page's clamp model is the firmware's (STIMULUS.md example)
  assert.deepEqual(P.stimClamp({ ivMin: 4295465, ivMax: 4295465, holdMin: 498, holdMax: 498, block: null }), { ivMin: 60000, ivMax: 60000, holdMin: 498, holdMax: 498, block: null, clamped: true });
});

test("plans: STIM right before CLICKRUN / SOLRUN, within the 4-line cmdq; errors for bad ranges", () => {
  const stim = { mode: "rand", ...P.stimRanges(100, 40, 40), seed: 0x1234 };
  const c = P.planClick({ target: "b1", wiring: "gnd", onset: "sense", intervalMs: 100, holdMs: 40, count: 50, dutPoll: "binterval", stim });
  assert.deepEqual(c.lines, ["DUTPOLL BINTERVAL", "CLICKCH b1 gnd sense", "STIM RAND 60 140 24 56 0x00001234", "CLICKRUN 100 40 50"]);
  assert.equal(c.settings.stim.seed, "0x00001234");
  assert.ok(Math.abs(c.settings.cycleMs - 100.4995) < 1e-9);
  const s = P.planSensor({ intervalMs: 600, durationMs: 60, count: 10, dutPoll: "frame", pollN: 4000, stim: { mode: "ab", ...P.stimRanges(600, 60, 30), block: 200 } });
  assert.deepEqual(s.lines, ["DUTPOLL FRAME", "POLLRATE 4000", "STIM AB 200 420 780 42 78", "SOLRUN 600 60 10"]);
  assert.ok(s.lines.length <= 4);
  assert.deepEqual(P.planClick({ target: "b1", wiring: "gnd", onset: "sense", intervalMs: 50, holdMs: 20, count: 1, stim: { mode: "fixed" } }).lines, ["CLICKCH b1 gnd sense", "STIM FIXED", "CLICKRUN 50 20 1"]);
  assert.deepEqual(P.planClick({ target: "b1", wiring: "gnd", onset: "sense", intervalMs: 50, holdMs: 20, count: 1, stim: null }).lines, ["CLICKCH b1 gnd sense", "CLICKRUN 50 20 1"], "firmware without STIM: nothing sent");
  for (const bad of [
    { mode: "rand", ivMin: 60, ivMax: 50, holdMin: 10, holdMax: 20 },
    { mode: "rand", ivMin: 20, ivMax: 50, holdMin: 10, holdMax: 20 },
    { mode: "rand", ivMin: 600, ivMax: 900, holdMin: 10, holdMax: 499 },
    { mode: "rand", ivMin: 600, ivMax: 60001, holdMin: 10, holdMax: 20 },
    { mode: "rand", ivMin: 0, ivMax: 50, holdMin: 10, holdMax: 20 },
    { mode: "rand", ivMin: 60, ivMax: 90, holdMin: 10, holdMax: 20, seed: 2 ** 32 },
    { mode: "ab", ivMin: 60, ivMax: 90, holdMin: 10, holdMax: 20, block: 0 },
    { mode: "ab", ivMin: 60, ivMax: 90, holdMin: 10, holdMax: 20, block: 100001 },
    { mode: "evil" },
  ])
    assert.ok(P.planClick({ target: "b1", wiring: "gnd", onset: "sense", intervalMs: 100, holdMs: 40, count: 5, stim: bad }).error, JSON.stringify(bad));
  assert.equal(P.parseSeed(""), null);
  assert.equal(P.parseSeed("0xffffffff"), 0xffffffff);
  assert.equal(P.parseSeed("4294967295"), 0xffffffff);
  assert.ok(Number.isNaN(P.parseSeed("4294967296")));
  assert.ok(Number.isNaN(P.parseSeed("0x1g")));
  assert.ok(Number.isNaN(P.parseSeed("-1")));
});

test("send gate: STIM forms within the firmware limits only", () => {
  for (const ok of ["STIM OFF", "STIM FIXED", "STIM RAND 60 140 20 56", "STIM RAND 60 140 20 56 0xdeadbeef", "STIM RAND 499 60000 1 498 4294967295", "STIM AB 200 60 140 20 56", "STIM ABX 100000 60000 60000 498 498 0xffffffff"])
    assert.equal(P.checkCommand(ok), "", ok);
  for (const bad of ["STIM", "STIM RAND", "STIM RAND 60 140 20", "STIM RAND 140 60 20 56", "STIM RAND 60 140 20 60", "STIM RAND 60 140 20 499", "STIM RAND 600 60001 20 56", "STIM RAND 0 140 20 56", "STIM AB 0 60 140 20 56", "STIM AB 100001 60 140 20 56", "STIM RAND 60 140 20 56 0x100000000", "STIM RAND 60 140 20 56 1 2", "STIM XYZ 1 2 3 4", "STIM RAND -1 140 20 56", "STIM OFF 1"])
    assert.notEqual(P.checkCommand(bad), "", bad);
  assert.ok(P.stimMatches({ type: "stim", mode: "rand", block: 0 }, { mode: "rand" }));
  assert.ok(!P.stimMatches({ type: "stim", mode: "fixed" }, { mode: "rand" }));
  assert.ok(P.stimMatches({ type: "stim", mode: "ab", block: 200 }, { mode: "ab", block: 200 }));
});

test("virtual board STIM draws are the firmware's, bit for bit (src/stim.c, seed 0xdeadbeef)", () => {
  // printed by a host build of firmware/h743/src/stim.c: STIM AB 3 60 140 20 56 0xdeadbeef, CLICKRUN 100 40
  const want = "995 0/0/100000/40000/428 0/0/100000/40000/438 0/0/100000/40000/497 1/1/116103/55932/210 1/1/110249/29956/85 1/1/128642/45282/114 1/2/123836/28784/262 1/2/124555/34683/330 1/2/124326/33563/180 0/3/100000/40000/662 0/3/100000/40000/214 0/3/100000/40000/259";
  const c = stimParse(["AB", "3", "60", "140", "20", "56", "0xdeadbeef"]);
  const p = stimPlanner(c, 100, 40, c.seed);
  const got = [p.phase0];
  for (let i = 1; i <= 12; i++) {
    const x = p.next(i);
    got.push([x.rnd, x.blk, x.ivUs, x.holdUs, x.phaseUs].join("/"));
  }
  assert.equal(got.join(" "), want);
});

test("virtual board STIM: echo, clamp, one-shot, busy, STOP disarms, hold rule, old firmware", () => {
  const { lines, send, clock } = rig();
  send("STIM");
  assert.equal(lines.at(-1), "STIM;mode=fixed");
  send("STIM RAND 60 140 20 60 0x1234");
  assert.equal(lines.at(-1), "STIM;mode=rand;block=0;iv_min_ms=61;iv_max_ms=140;hold_min_ms=20;hold_max_ms=60;phase_max_us=999;seed=0x00001234;clamped=1");
  send("STIM RAND 4295465 4295465 498 498");
  assert.match(lines.at(-1), /iv_min_ms=60000;iv_max_ms=60000;hold_min_ms=498;hold_max_ms=498;.*seed=hw;clamped=1$/);
  send("STIM RAND 140 60 20 56");
  assert.equal(lines.at(-1), "ERR;cmd=STIM;reason=args");
  send("STIM AB 200 60 140 20 56");
  send("CLICKCH b1 gnd sense");
  send("CLICKRUN 1000 499 2");
  assert.equal(lines.at(-1), "ERR;cmd=CLICKRUN;reason=hold", "AB base hold over 498 ms");
  send("STOP");
  send("STIM");
  assert.equal(lines.at(-1), "STIM;mode=fixed", "STOP disarms");
  send("STIM RAND 30 50 10 20 7");
  send("CLICKRUN 40 15 3");
  assert.match(lines.at(-1), /;stim=rand;seed=0x00000007;seed_src=cmd;block=0;iv_min_ms=30;iv_max_ms=50;hold_min_ms=10;hold_max_ms=20;phase_max_us=999;clamped=0$/);
  send("STIM FIXED");
  assert.equal(lines.at(-1), "ERR;cmd=STIM;reason=busy");
  clock.advance(500);
  assert.ok(lines.includes("DONE;count=3;capture=board-host;stim=rand;seed=0x00000007"));
  send("STIM");
  assert.equal(lines.at(-1), "STIM;mode=fixed", "one-shot: the run took it");
  const res = lines.filter((l) => l.startsWith("RES")).map((l) => P.parseRes(l));
  assert.equal(res.length, 6);
  assert.ok(res.every((r) => r.stim === "rand" && r.ivUs >= 30000 && r.ivUs <= 50000 && r.holdUs >= 10000 && r.holdUs <= 20000));
  assert.equal(res[0].dtUs, null);
  assert.equal(res[2].dtUs, res[0].ivUs + res[0].phaseUs, "dt = previous interval + phase");
  // replay: the same STIM line and seed give the same plan
  const again = rig({ seed: 99 });
  again.send("CLICKCH b1 gnd sense");
  again.send("STIM RAND 30 50 10 20 7");
  again.send("CLICKRUN 40 15 3");
  again.clock.advance(500);
  const res2 = again.lines.filter((l) => l.startsWith("RES")).map((l) => P.parseRes(l));
  assert.deepEqual(res2.map((r) => [r.ivUs, r.holdUs, r.phaseUs]), res.map((r) => [r.ivUs, r.holdUs, r.phaseUs]));
  // firmware before 0.11.3: no STIM, no suffixes
  const old = rig({ fw: "0.11.2" });
  old.send("STIM RAND 30 50 10 20");
  assert.equal(old.lines.at(-1), "ERR;cmd=STIM;reason=unknown");
  old.send("CLICKCH b1 gnd sense");
  old.send("CLICKRUN 40 15 1");
  old.clock.advance(200);
  assert.ok(old.lines.every((l) => !l.includes("stim=")));
});

test("virtual DUT presets: decimal report period, hb, paired POLLRATE timing for high-bandwidth", () => {
  assert.equal(fmtUs(62.5), "62.5");
  assert.equal(fmtUs(125 / 3), "41.666");
  assert.equal(fmtUs(1000), "1000");
  for (const [preset, svc, per, hb] of [["hs-hb2", 125, "62.5", "2"], ["hs-hb3", 125, "41.666", "3"], ["hs-8k", 125, "125", "1"], ["hs-4k", 250, "250", "1"]]) {
    const { lines, send, b } = rig({ preset });
    assert.ok(PRESETS[preset].label);
    send("STATUS");
    const st = P.parseLine(lines.at(-1));
    assert.equal(st.dutPeriodUs, svc, preset);
    assert.equal(String(st.dutReportPeriodUs), per, preset);
    assert.equal(st.dutHb, hb, preset);
    const ifc = P.parseLine(b.dutif());
    assert.equal(ifc.hb, hb);
    assert.equal(ifc.svcUs, svc);
  }
  const { lines, send, clock } = rig({ preset: "hs-hb2", pollStandaloneMs: 10 });
  send("POLLRATE 400");
  clock.advance(2000);
  const col = PR.collector();
  for (const l of lines) col.add(P.parseLine(l));
  assert.ok(col.done);
  const sum = PR.summary({ dut: { speed: "high", binterval: 1, hb: "2", svcUs: 125, periodUs: 62.5 }, capture: col.result() });
  assert.ok(Math.abs(sum.analysis.hz - 16000) / 16000 < 0.01, String(sum.analysis.hz));
  assert.ok(sum.analysis.minUs < 25, "pairs ~18 µs apart inside a microframe");
  assert.equal(sum.declaredHz, 16000);
});

test("benchmark-detecting virtual DUT: fast only after identical whole-ms cycles, never on random ones", () => {
  const mean = (a) => a.reduce((s, v) => s + v, 0) / a.length;
  const run = (stimLine, detect) => {
    const { lines, send, clock } = rig({ detect, seed: 5 });
    send("CLICKCH b1 gnd sense");
    if (stimLine) send(stimLine);
    send("CLICKRUN 12 4 200");
    clock.advance(4000);
    return lines.filter((l) => l.startsWith("RES")).map((l) => P.parseRes(l)).filter((r) => r.edge === "press" && r.index > 20).map((r) => r.latencyUs);
  };
  assert.ok(mean(run("", true)) < mean(run("", false)) - 200, "fixed pattern detected");
  assert.ok(Math.abs(mean(run("STIM RAND 7 17 2 6 9", true)) - mean(run("STIM RAND 7 17 2 6 9", false))) < 1e-9, "random cycles never trigger it");
});

// a synthetic AB session: per pair one A and one B block, latencies from a uniform poll wait
function abSession({ pairs, block, aShift = 0, periodUs = 1000, mode = "ab", sensor = false, latFn = null }) {
  let seed = 12345;
  const rnd = () => ((seed = (seed * 1103515245 + 12345) & 0x7fffffff) / 0x7fffffff);
  const samples = [];
  for (let p = 0; p < pairs; p++) {
    const aFirst = rnd() < 0.5;
    for (const k of [0, 1]) {
      const blk = 2 * p + k;
      const isA = (k === 0) === aFirst;
      for (let j = 0; j < block; j++) {
        const index = blk * block + j + 1;
        const base = { index, flag: 0, stim: isA ? "fixed" : "rand", blk, ivUs: 12000, holdUs: 4000, phaseUs: 0, dtUs: null };
        const lat = () => (latFn ? latFn(isA, j) : Math.round(300 + rnd() * periodUs + (isA ? aShift : 0)));
        if (sensor) samples.push({ mode: "sensor", edge: "", latencyUs: lat(), motionUs: 5000, ...base });
        else samples.push({ mode: "click", edge: "press", latencyUs: lat(), ...base }, { mode: "click", edge: "release", latencyUs: lat(), ...base });
      }
    }
  }
  return {
    settings: sensor ? { mode: "sensor", intervalMs: 12, durationMs: 4, count: samples.length } : { mode: "click", intervalMs: 12, holdMs: 4, count: samples.length / 2, target: "b1", wiring: "gnd", onset: "sense" },
    stim: { stim: mode, seed: "0x000000ab", seedSrc: "cmd", block, ivMinMs: 7, ivMaxMs: 17, holdMinMs: 2, holdMaxMs: 6, phaseMaxUs: 999, clamped: false },
    dut: { periodUs },
    board: { fw: "0.11.3" },
    samples,
  };
}

test("export: A/B verdicts (suspect / none / 표본 부족 / slow DUT / ABX reference) and the fields", () => {
  const sus = X.abResult(abSession({ pairs: 13, block: 30, aShift: -300 }));
  assert.equal(sus.verdict, "suspect");
  assert.equal(sus.text, "패턴 감지 의심");
  assert.equal(sus.m, 4);
  assert.ok(sus.series.press.pFaster <= sus.alphaPerTest);
  assert.ok(sus.series.press.effA.ok && sus.series.press.effB.ok);
  const none = X.abResult(abSession({ pairs: 13, block: 30 }));
  assert.equal(none.verdict, "none");
  assert.equal(none.text, "차이 없음");
  const few = X.abResult(abSession({ pairs: 5, block: 30, aShift: -300 }));
  assert.equal(few.verdict, "insufficient");
  assert.equal(few.text, "표본 부족");
  assert.equal(few.reason, "pairs");
  assert.equal(X.abResult(abSession({ pairs: 13, block: 30, aShift: -300, periodUs: 2000 })).reason, "slowpoll");
  assert.equal(X.abResult(abSession({ pairs: 13, block: 30, aShift: -300, mode: "abx" })).verdict, "reference");
  assert.equal(X.abResult(abSession({ pairs: 13, block: 30, sensor: true })).m, 2);
  assert.equal(X.abResult({ ...abSession({ pairs: 2, block: 30 }), stim: { stim: "rand" } }), null);

  const s = abSession({ pairs: 13, block: 30, aShift: -300 });
  const csv = X.toCsv(s);
  const meta = Object.fromEntries(csv.split("\r\n").filter((l) => l.startsWith("# ")).map((l) => [l.slice(2, l.indexOf(",")), l.slice(l.indexOf(",") + 1)]));
  for (const k of ["stim_mode", "stim_seed", "stim_seed_src", "stim_block", "stim_iv_min_ms", "stim_iv_max_ms", "stim_hold_min_ms", "stim_hold_max_ms", "stim_clamped", "ab_verdict"]) assert.ok(k in meta, k);
  for (const k of ["n_a", "n_b", "mean_a_us", "mean_b_us", "sd_a_us", "sd_b_us", "pairs", "p_faster", "p_slower", "p_narrower", "p_wider", "verdict"]) {
    assert.ok(`press_ab_${k}` in meta, k);
    assert.ok(`release_ab_${k}` in meta, k);
  }
  assert.equal(meta.ab_verdict, "suspect");
  assert.equal(meta.eff_poll_rows, "B (randomized) blocks only");
  const head = csv.split("\r\n").find((l) => l.startsWith("index,"));
  assert.ok(head.includes(",target,stim,blk,iv_us,hold_us,phase_us,dt_us,") && head.endsWith(",dt_us,slide,slide_us,e2e_us,wake_us,gap_us,gap_check"), "new columns appended, old names kept");
  const j = JSON.parse(X.toJson(s));
  assert.equal(j.ab.verdict, "suspect");
  assert.equal(j.stim.block, 30);
  assert.equal(j.stats.press.ab.pairs, 13);
  // 실 폴링레이트 of an AB run uses only the B rows
  const eff = X.effPolling(s);
  assert.equal(eff.press.count, s.samples.filter((x) => x.edge === "press" && x.stim === "rand").length);
});

test("continuous AB / ABX: the run warm-up and gap-failed rows are out of the A/B groups and the verdict; block indices and raw rows stay", () => {
  // warm-up rows (index <= CONTINUOUS.warmup) carry wild outliers; the result must not depend on them
  const cont = (warmLat, extra = (s) => s) => {
    const s = abSession({ pairs: 13, block: 30, aShift: -300 });
    s.settings.measure = "continuous";
    s.samples = s.samples.map((x) => ({ ...x, gapUs: 20000, latencyUs: x.index <= P.CONTINUOUS.warmup ? warmLat : x.latencyUs }));
    return extra(s);
  };
  const a = cont(50000), b = cont(1);
  const ra = X.abResult(a), rb = X.abResult(b);
  assert.deepEqual(ra.series.press, rb.series.press, "verdict inputs do not see the warm-up rows");
  assert.equal(ra.verdict, rb.verdict);
  const g = X.abGroups(a), sr = X.seriesOf(a);
  assert.equal(g.press.a.count + g.press.b.count, sr.press.length, "pooled A+B = the card's rows");
  assert.equal(g.press.a.meanUs < 40000 && g.press.b.meanUs < 40000, true);
  const rows = X.abRows(a).press;
  assert.equal(rows.length, a.samples.filter((x) => x.edge === "press").length, "every row keeps its place");
  assert.ok(rows.filter((x) => x.index <= P.CONTINUOUS.warmup).every((x) => x.latency === null && Number.isInteger(x.blk)));
  // a delayed cycle (measured gap 56 ms) leaves the A/B groups too, and is reported
  const late = cont(1, (s) => {
    s.samples = s.samples.map((x) => (x.index === 200 ? { ...x, gapUs: 56000, latencyUs: 90000 } : x));
    return s;
  });
  const gl = X.abGroups(late);
  assert.equal(gl.press.a.count + gl.press.b.count, X.abGroups(b).press.a.count + X.abGroups(b).press.b.count - 1);
  assert.ok(gl.press.a.meanUs < 40000 && gl.press.b.meanUs < 40000);
  const meta = Object.fromEntries(X.metadata(late).map(([k, v]) => [k, String(v)]));
  assert.equal(meta.continuous_gap_over_rows, "2", "press and release rows of the late cycle");
  assert.match(meta.continuous_qualified, /^no/);
  assert.equal(JSON.parse(X.toJson(late)).samples.length, late.samples.length, "raw rows unchanged");
});

const csvMetaOf = (csv) => Object.fromEntries(csv.split("\r\n").filter((l) => l.startsWith("# ")).map((l) => [l.slice(2, l.indexOf(",")), l.slice(l.indexOf(",") + 1)]));

test("export: AB pooled stats keep the same meaning in CSV and JSON, with separate A / B fields (review case 500/501 vs 1000/1001 µs)", () => {
  const s = abSession({ pairs: 13, block: 40, latFn: (isA, j) => (isA ? 500 : 1000) + (j % 2) });
  const meta = csvMetaOf(X.toCsv(s));
  const j = JSON.parse(X.toJson(s));
  for (const k of ["press", "release"]) {
    // <s>_mean_us / _std_us / _count = JSON stats.<s> (A + B pooled)
    assert.equal(j.stats[k].mean, 750.5);
    assert.equal(Number(meta[`${k}_mean_us`]), 750.5, `${k} CSV mean pooled like JSON`);
    assert.equal(Number(meta[`${k}_std_us`]), Math.round(j.stats[k].std * 1000) / 1000);
    assert.equal(Number(meta[`${k}_count`]), j.stats[k].count);
    assert.equal(j.stats[k].count, 13 * 2 * 40);
    // 실 폴링레이트 rows (B) with their own mean / std
    assert.equal(Number(meta[`${k}_eff_poll_mean_us`]), 1000.5);
    assert.equal(Number(meta[`${k}_eff_poll_count`]), 13 * 40);
    assert.equal(j.stats[k].effPolling.meanUs, 1000.5);
    assert.equal(Number(meta[`${k}_eff_poll_hz`]), Math.round(j.stats[k].effPolling.hz * 1000) / 1000);
    // per block type
    assert.equal(Number(meta[`${k}_a_mean_us`]), 500.5);
    assert.equal(Number(meta[`${k}_b_mean_us`]), 1000.5);
    assert.equal(Number(meta[`${k}_a_count`]), 13 * 40);
    assert.ok(Number(meta[`${k}_a_eff_poll_hz`]) > 0 && Number(meta[`${k}_b_eff_poll_hz`]) > 0);
    assert.equal(Number(meta[`${k}_b_eff_poll_hz`]), Number(meta[`${k}_eff_poll_hz`]), "B block rate = the card's rate");
    assert.equal(j.stats[k].rows, "A+B");
    assert.equal(j.stats[k].blockA.meanUs, 500.5);
    assert.equal(j.stats[k].blockB.meanUs, 1000.5);
    // the tested rows (warm-up dropped): mean and sd from the same rows
    assert.equal(Number(meta[`${k}_ab_mean_a_us`]), 500.5);
    assert.equal(Number(meta[`${k}_ab_mean_b_us`]), 1000.5);
    assert.ok(Math.abs(Number(meta[`${k}_ab_sd_b_us`]) - 0.5) < 0.01);
    assert.equal(meta[`${k}_ab_p_method`], "exact");
  }
  assert.match(meta.stats_rows, /A \+ B pooled/);
  assert.deepEqual(j.ab.methods, { press: { method: "exact", pairs: 13 }, release: { method: "exact", pairs: 13 } });
  // a non-AB run keeps the old keys and adds no split
  const fixed = csvMetaOf(X.toCsv({ ...s, stim: { stim: "rand" } }));
  assert.equal(fixed.press_eff_poll_mean_us, undefined);
  assert.equal(fixed.press_a_mean_us, undefined);
  assert.equal(fixed.stats_rows, "all valid rows");
});

test("export: p method per series (exact up to 32 pairs, Monte Carlo above)", () => {
  const ab = X.abResult(abSession({ pairs: 33, block: 30 }));
  assert.equal(ab.series.press.method, "mc");
  assert.equal(ab.series.press.pairs, 33);
  const meta = csvMetaOf(X.toCsv(abSession({ pairs: 33, block: 30 })));
  assert.equal(meta.press_ab_p_method, "monte carlo (200000 draws)");
});
