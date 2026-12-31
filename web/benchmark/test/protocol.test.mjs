// lib/protocol.js: parsing of the firmware's real lines (strings copied from firmware/h743/test/test_ctl.c and the
// out() formats in src/ctl.c, main.c, usbh.c, guard.c), firmware check, run plans and the send gate.
// Run: node --test web/benchmark/test/
import { test } from "node:test";
import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { readFileSync } from "node:fs";

const require = createRequire(import.meta.url);
const P = require("../lib/protocol.js");

test("click RES lines (test_ctl.c expectations)", () => {
  const a = P.parseRes("RES;1,700,0;edge=press;onset=sense;onset_us=2.000;total_us=702.000;target=b1");
  assert.deepEqual(a, { mode: "click", index: 1, flag: 0, latencyUs: 700, rawLatencyUs: 700, totalUs: 702, edge: "press", onset: "sense", onsetUs: 2, target: "b1", stim: "fixed", blk: null, ivUs: null, holdUs: null, phaseUs: null, dtUs: null, gapUs: null });
  const b = P.parseRes("RES;1,1000,0;edge=press;onset=act;onset_us=0.000;total_us=1000.000;target=k4");
  assert.equal(b.onset, "act");
  assert.equal(b.target, "k4");
  assert.equal(b.onsetUs, 0);
  // flagged: the 0 latency is a placeholder, -1.000 means not measured
  const c = P.parseRes("RES;2,0,1;edge=press;onset=sense;onset_us=-1.000;total_us=-1.000;target=b1");
  assert.equal(c.flag, 1);
  assert.equal(c.latencyUs, null);
  assert.equal(c.onsetUs, null);
  assert.equal(c.totalUs, null);
  const d = P.parseRes("RES;1,0,2;edge=release;onset=act;onset_us=0.000;total_us=-1.000;target=k4");
  assert.equal(d.edge, "release");
  assert.equal(d.flag, 2);
});

test("sensor RES lines (test_ctl.c expectations)", () => {
  const a = P.parseRes("RES;1,1500,0;motion_us=10000.000;total_us=11500.000;drive=sense;drive_us=1.000");
  assert.deepEqual(a, { mode: "sensor", index: 1, flag: 0, latencyUs: 1500, rawLatencyUs: 1500, totalUs: 11500, edge: "", motionUs: 10000, drive: "sense", driveUs: 1, stim: "fixed", blk: null, ivUs: null, holdUs: null, phaseUs: null, dtUs: null, slide: "", slideUs: null, e2eUs: null, wakeUs: null, gapUs: null });
  const b = P.parseRes("RES;1,0,3;motion_us=10000.000;total_us=-1.000;drive=cmd;drive_us=-1.000");
  assert.equal(b.flag, 3);
  assert.equal(b.latencyUs, null);
  assert.equal(b.motionUs, 10000, "MOTION is still measured without a DUT");
  assert.equal(b.driveUs, null);
  assert.equal(b.drive, "cmd");
});

test("sensor RES slide-start fields (firmware 0.11.8, test_ctl.c expectations)", () => {
  const cyc = "stim=fixed;blk=0;iv_us=300000;hold_us=50000;phase_us=0;dt_us=-1.000";
  const a = P.parseRes(`RES;1,1000,0;motion_us=10000.000;total_us=11000.000;drive=cmd;drive_us=-1.000;${cyc};slide=contact;slide_us=8000.000;e2e_us=3000.000;wake_us=2000.000`);
  assert.deepEqual([a.slide, a.slideUs, a.e2eUs, a.wakeUs, a.latencyUs], ["contact", 8000, 3000, 2000, 1000]);
  assert.equal(a.e2eUs, a.latencyUs + a.wakeUs, "e2e = MOTION-based latency + wake");
  // timeout: slide known, no e2e, and no wake (the difference is paired: both latencies valid only)
  const t = P.parseRes(`RES;1,0,2;motion_us=9500.000;total_us=-1.000;drive=cmd;drive_us=-1.000;${cyc};slide=contact;slide_us=7000.000;e2e_us=-1.000;wake_us=2500.000`);
  assert.deepEqual([t.slideUs, t.e2eUs, t.wakeUs], [7000, null, null]);
  // NO_DUT over NO_ONSET: the -1 wake placeholder never becomes a value
  const nd = P.parseRes(`RES;1,0,3;motion_us=-1.000;total_us=-1.000;drive=cmd;drive_us=-1.000;${cyc};slide=contact;slide_us=7000.000;e2e_us=-1.000;wake_us=-1.000`);
  assert.equal(nd.wakeUs, null);
  // slide=ambiguous (no measured home, a transient before the departure, a missed edge): no e2e, latency kept
  const amb = P.parseRes(`RES;1,1000,0;motion_us=10000.000;total_us=11000.000;drive=cmd;drive_us=-1.000;${cyc};slide=ambiguous;slide_us=-1.000;e2e_us=-1.000;wake_us=-1.000;gap_us=-1.000`);
  assert.deepEqual([amb.slide, amb.slideUs, amb.e2eUs, amb.wakeUs, amb.latencyUs], ["ambiguous", null, null, null, 1000]);
  // MOTION before the slide start: wake is signed
  const n = P.parseRes(`RES;1,500,0;motion_us=100.000;total_us=600.000;drive=cmd;drive_us=-1.000;${cyc};slide=contact;slide_us=150.000;e2e_us=450.000;wake_us=-50.000`);
  assert.equal(n.wakeUs, -50);
  // no contact (J21 not wired, board v1.0): all null
  const z = P.parseRes(`RES;1,1000,0;motion_us=10000.000;total_us=11000.000;drive=cmd;drive_us=-1.000;${cyc};slide=none;slide_us=-1.000;e2e_us=-1.000;wake_us=-1.000`);
  assert.deepEqual([z.slide, z.slideUs, z.e2eUs, z.wakeUs], ["none", null, null, null]);
  assert.ok(P.hasSlide("itlubs-bench-0.11.8") && !P.hasSlide("itlubs-bench-0.11.7"));
});

test("gap_us (0.11.8): measured idle gap per row and the continuous-use check against it", () => {
  const cyc = "stim=rand;blk=0;iv_us=45000;hold_us=20000;phase_us=0;dt_us=61000.000";
  const late = P.parseRes(`RES;2,700,0;edge=press;onset=sense;onset_us=1.000;total_us=701.000;target=b1;${cyc};gap_us=56000.000`);
  assert.equal(late.gapUs, 56000);
  assert.equal(P.gapStatus(late), "over", "a delayed cycle: the plan said 25 ms, the board measured 56 ms");
  assert.equal(P.gapStatus({ gapUs: 24999 }), "ok");
  assert.equal(P.gapStatus({ gapUs: 50000 }), "over");
  const first = P.parseRes(`RES;1,700,0;edge=press;onset=sense;onset_us=1.000;total_us=701.000;target=b1;${cyc};gap_us=-1.000`);
  assert.equal(P.gapStatus(first), "unverified");
  assert.equal(P.gapStatus(P.parseRes("RES;1,700,0;edge=press;onset=sense;onset_us=2.000;total_us=702.000;target=b1")), "unverified", "no field: cannot be verified");
});

test("continuous-use runs: every idle gap under 50 ms (docs/firmware-behavior-notes.md F5)", () => {
  const C = P.CONTINUOUS;
  const click = P.planClick({ target: "b1", wiring: "gnd", onset: "sense", intervalMs: C.click.intervalMs, holdMs: C.click.holdMs, count: 1010, measure: "continuous", stim: { mode: "rand", ...P.stimRanges(C.click.intervalMs, C.click.holdMs, C.spreadPct) } });
  assert.ok(!click.error, click.error);
  assert.equal(click.settings.measure, "continuous");
  assert.equal(click.settings.count, 1010, "count stays 1010 (owner decision)");
  const sensor = P.planSensor({ intervalMs: C.sensor.intervalMs, durationMs: C.sensor.durationMs, count: 1010, measure: "continuous", sol: P.SOLENOID, stim: { mode: "rand", ...P.stimRanges(C.sensor.intervalMs, C.sensor.durationMs, C.spreadPct, P.SOLENOID) } });
  assert.ok(!sensor.error, sensor.error);
  assert.ok(P.solWaitFree(C.sensor.intervalMs, C.sensor.durationMs, P.SOLENOID.dutyPct), "sensor preset never waits for solenoid credit");
  // the default rest-then-press settings are refused as continuous, and stay "rest" otherwise
  assert.match(P.planSensor({ intervalMs: 300, durationMs: 50, count: 1010, measure: "continuous", stim: null }).error, /50 ms/);
  assert.match(P.planClick({ target: "b1", wiring: "gnd", onset: "sense", intervalMs: 45, holdMs: 20, count: 1010, measure: "continuous", stim: { mode: "rand", ...P.stimRanges(45, 20, 40) } }).error, /50 ms/);
  assert.equal(P.planSensor({ intervalMs: 300, durationMs: 50, count: 1010, stim: null }).settings.measure, "rest");
  // the press itself counts as a gap in click runs
  assert.equal(P.idleGapMs("click", 200, 60, null), 140);
  assert.equal(P.idleGapMs("click", 70, 55, null), 55);
});

test("malformed RES lines are rejected", () => {
  for (const l of ["RES;", "RES;1,2", "RES;a,1,0;motion_us=1", "RES;1,1,0", "RES;1,1,0;edge=press;onset=maybe;target=b1", "XRES;1,1,0;motion_us=1"]) assert.equal(P.parseRes(l), null, l);
});

test("STATE line (main.c STATUS format)", () => {
  const m = P.parseLine("STATE;fw=itlubs-bench-0.11.0;tb_hz=200000000;ctl=3;run=0;drops=0;guard_latched=0;guard_crit_cyc=21;dut=configured;dut_vid=046d;dut_pid=c547;dut_speed=full;dut_binterval=1;dut_period_us=1000;dut_lost=2;dut_resync=1");
  assert.equal(m.type, "state");
  assert.equal(m.fw, "itlubs-bench-0.11.0");
  assert.equal(m.tbHz, 200000000);
  assert.equal(m.guardLatched, 0);
  assert.equal(m.dut, "configured");
  assert.equal(m.dutVid, "046d");
  assert.equal(m.dutPeriodUs, 1000);
  assert.equal(m.dutLost, 2);
  assert.equal(m.dutResync, 1);
});

test("other board lines", () => {
  assert.deepEqual(P.parseLine("STOPPED"), { type: "stopped" });
  assert.equal(P.parseLine("DONE;count=2;capture=board-host").count, 2);
  const run = P.parseLine("RUN;mode=click;actuator=closer;interval_ms=100;duration_ms=40;count=2;target=b1;wiring=gnd;onset=sense;capture=board-host");
  assert.equal(run.type, "run");
  assert.equal(run.durationMs, 40);
  assert.equal(P.parseLine("RUN;mode=mouse-move-latch;actuator=solenoid;interval_ms=300;duration_ms=150;count=110;capture=board-host").actuator, "solenoid");
  const g = P.parseLine("ERR;cmd=GUARD;reason=max_on;trips=1");
  assert.equal(g.cmd, "GUARD");
  assert.equal(g.reason, "max_on");
  assert.equal(g.trips, 1);
  assert.equal(P.parseLine("ERR;cmd=RX;reason=overflow;dropped=3").dropped, 3);
  assert.deepEqual(P.parseLine("CLICKCH;target=k4;wiring=matrix;onset=act"), { type: "clickch", target: "k4", wiring: "matrix", onset: "act" });
  assert.equal(P.parseLine("DUT;state=configured;vid=046d;pid=c547;speed=high;ifaces=2;poll=binterval").speed, "high");
  assert.equal(P.parseLine("DUT;state=error;step=cfg;reason=stall").reason, "stall");
  assert.equal(P.parseLine("DUTRATE;if=0;n=1000;mean_us=1000.012;min_us=998;max_us=1002;period_us=1000").meanUs, 1000.012);
  assert.equal(P.parseLine("DUTIF;if=0;ep=0x81;mps=8;mult=0;binterval=1;period_us=1000;proto=report;polled=1;xy=1;buttons=1;keys=0;ids=0").fields.polled, "1");
  assert.equal(P.parseLine("EV;src=motion;node=low;t_us=12.500").src, "motion");
  assert.equal(P.parseLine("ACT;on=1;t_us=1.000").on, true);
  assert.equal(P.parseLine("SOL;n=3;on=0;t_us=1.000").n, 3);
  assert.equal(P.parseLine("garbage").type, "other");
  assert.equal(P.parseLine("   "), null);
});

test("every line format the page parses exists in the firmware source", () => {
  const root = new URL("../../../firmware/h743/src/", import.meta.url);
  const src = ["ctl.c", "main.c", "usbh.c", "guard.c"].map((f) => readFileSync(new URL(f, root), "utf8")).join("\n");
  for (const fmt of [
    'out("RES;%lu,%ld,%d;motion_us=%.3f;total_us=%.3f;drive=%s;drive_us=%.3f"',
    'out("RES;%lu,%ld,%d;edge=%s;onset=%s;onset_us=%.3f;total_us=%.3f;target=%c%u"',
    'out("DONE;count=%lu;capture=board-host"',
    'out("STOPPED")',
    'out("CLICKCH;target=%c%u;wiring=%s;onset=%s"',
    '"STATE;fw=itlubs-bench-%s;tb_hz=%lu;ctl=%d;run=%d;drops=%lu;guard_latched=%lu;guard_crit_cyc=%lu;"',
    '"dut=%s;dut_vid=%04x;dut_pid=%04x;dut_speed=%s;dut_binterval=%u;dut_period_us=%lu;dut_lost=%lu;dut_resync=%lu"',
    'out("ERR;cmd=GUARD;reason=max_on;trips=%lu"',
    'out("DUTPOLL;mode=%s"',
    'out("DUTRATE;if=%u;n=%lu;mean_us=%.3f;min_us=%lu;max_us=%lu;period_us=%lu"',
    'out("DUT;state=configured;vid=%04x;pid=%04x;speed=%s;ifaces=%u;poll=%s"',
  ])
    assert.ok(src.includes(fmt), `firmware format missing: ${fmt}`);
  // limits the page enforces are the firmware's
  const ctlh = readFileSync(new URL("../include/ctl.h", root), "utf8");
  assert.match(ctlh, /#define CTL_MAX_ON_MS 500u/);
  assert.match(ctlh, /#define CTL_GUARD_MARGIN_MS 2u/);
  assert.equal(P.LIMITS.sensor.maxDurationMs, P.LIMITS.maxOnMs - P.LIMITS.guardMarginMs);
  const main = readFileSync(new URL("main.c", root), "utf8");
  assert.match(main, /#define FW_VERSION "0\.11\.\d+"/, "page supports FW 0.11.x; update FW_SUPPORTED with the protocol");
});

test("firmware check", () => {
  assert.equal(P.checkFirmware("itlubs-bench-0.11.0").ok, true);
  assert.equal(P.checkFirmware("itlubs-bench-0.11.7").ok, true);
  assert.equal(P.checkFirmware("itlubs-bench-0.10.2").ok, false);
  assert.equal(P.checkFirmware("itlubs-bench-1.11.0").ok, false);
  assert.equal(P.checkFirmware("xlat-1.4.0").ok, false);
  assert.equal(P.checkFirmware("").ok, false);
  assert.equal(P.checkFirmware(null).ok, false);
});

test("click plan: CLICKCH then CLICKRUN, firmware limits", () => {
  const ok = P.planClick({ target: "b1", wiring: "gnd", onset: "sense", intervalMs: 100, holdMs: 40, count: 50, dutPoll: "binterval" });
  assert.deepEqual(ok.lines, ["DUTPOLL BINTERVAL", "CLICKCH b1 gnd sense", "CLICKRUN 100 40 50"]);
  assert.equal(ok.settings.holdMs, 40);
  assert.deepEqual(P.planClick({ target: "k44", wiring: "matrix", onset: "act", intervalMs: 50, holdMs: 20, count: 1 }).lines, ["CLICKCH k44 matrix act", "CLICKRUN 50 20 1"]);
  const bad = [
    { target: "b0" },
    { target: "b33" },
    { target: "k3" },
    { target: "k256" },
    { target: "x1" },
    { wiring: "gpio" },
    { onset: "edge" },
    { holdMs: 100 },
    { holdMs: 0 },
    { holdMs: 499, intervalMs: 1000 },
    { holdMs: 500, intervalMs: 1000 },
    { intervalMs: 60001, holdMs: 10 },
    { count: 0 },
    { count: 100001 },
    { count: 1.5 },
  ];
  for (const b of bad) assert.ok(P.planClick({ target: "b1", wiring: "gnd", onset: "sense", intervalMs: 100, holdMs: 40, count: 5, ...b }).error, JSON.stringify(b));
  assert.ok(!P.planClick({ target: "b1", wiring: "gnd", onset: "sense", intervalMs: 1000, holdMs: 498, count: 5 }).error);
});

test("sensor plan: SOLRUN within the solenoid limit (0.11.6: 100 ms, 20 %) and never beyond the 498 ms guard limit", () => {
  assert.deepEqual(P.planSensor({ intervalMs: 300, durationMs: 50, count: 110 }).lines, ["SOLRUN 300 50 110"]);
  assert.deepEqual(P.planSensor({ intervalMs: 300, durationMs: 50, count: 110, dutPoll: "frame" }).lines, ["DUTPOLL FRAME", "SOLRUN 300 50 110"]);
  assert.ok(!P.planSensor({ intervalMs: 500, durationMs: 100, count: 1 }).error);
  assert.match(P.planSensor({ intervalMs: 300, durationMs: 150, count: 110 }).error, /솔레노이드 구동 150 ms가 솔레노이드 한계\(1회 최대 100 ms\)를 넘습니다/);
  assert.match(P.planSensor({ intervalMs: 1000, durationMs: 498, count: 1 }).error, /1회 최대 100 ms/);
  assert.match(P.planSensor({ intervalMs: 1000, durationMs: 499, count: 1 }).error, /498/);
  assert.ok(P.planSensor({ intervalMs: 1000, durationMs: 500, count: 1 }).error);
  assert.ok(P.planSensor({ intervalMs: 100, durationMs: 100, count: 1 }).error);
  assert.ok(P.planSensor({ intervalMs: 100, durationMs: 50, count: 0 }).error);
});

test("send gate: only the page's commands, within firmware limits", () => {
  for (const ok of ["STATUS", "STOP", "DUTPOLL FRAME", "DUTPOLL BINTERVAL", "CLICKCH b1 gnd sense", "CLICKCH off", "CLICKRUN 100 40 10", "CLICKRUN 1000 498 1", "SOLRUN 300 50 110", "SOLRUN 500 100 1"])
    assert.equal(P.checkCommand(ok), "", ok);
  for (const bad of ["SOLRUN 300 150 110", "SOLRUN 1000 498 1", "SOLRUN 499 100 1", "SOLRUN 1000 499 1", "SOLLIM 50 10", "SOLLIM DEFAULT", "SOLRUN 1000 600 1", "SOLRUN 100 100 1", "CLICKRUN 1000 500 1", "CLICKRUN 70000 10 1", "EMRUN 300 150 1", "EMOUT FWD", "CLOSE", "OPEN", "PULSE 100", "RPTLOG ON", "STATUS x", "SOLRUN 300 150", "SOLRUN 300 -1 5", "CLICKCH b1 gnd", "STOP\nSOLRUN 1000 900 1", "X".repeat(64)])
    assert.notEqual(P.checkCommand(bad), "", bad);
});

test("onset basis", () => {
  assert.equal(P.basisOf({ mode: "click", onset: "sense" }, "gnd"), "node");
  assert.equal(P.basisOf({ mode: "click", onset: "sense" }, "vcc"), "node");
  assert.equal(P.basisOf({ mode: "click", onset: "sense" }, "matrix"), "scan");
  assert.equal(P.basisOf({ mode: "click", onset: "act" }, "matrix"), "cmd");
  assert.equal(P.basisOf({ mode: "sensor" }, ""), "motion");
});

// ------------------------------------------------------------ solenoid limits (firmware 0.11.6, src/ctl.c run_limits)
test("solenoid limits: STATE sol_* and SOLLIM parsed; 0.11.6 detection; board limits never loosened", () => {
  const st = P.parseLine("STATE;fw=itlubs-bench-0.11.6;tb_hz=200000000;ctl=3;run=0;drops=0;guard_latched=0;guard_crit_cyc=21;dut=off;closer_lim=switch;closer_max_ms=498;closer_duty_pct=50;closer_waits=0;hb_ms=10000;failsafes=0;failsafe=none;reset=por;sol_lim=custom;sol_max_ms=50;sol_duty_pct=10;sol_waits=3");
  assert.equal(st.solLim, "custom");
  assert.equal(st.solMaxMs, 50);
  assert.equal(st.solDutyPct, 10);
  assert.equal(st.solWaits, 3);
  const old = P.parseLine("STATE;fw=itlubs-bench-0.11.5;run=0;closer_lim=switch;reset=por");
  assert.equal(old.solLim, "");
  assert.equal(old.solMaxMs, null);
  assert.deepEqual(P.parseLine("SOLLIM;profile=default;max_ms=100;duty_pct=20"), { type: "sollim", profile: "default", maxMs: 100, dutyPct: 20 });
  assert.equal(P.hasSolLimits("itlubs-bench-0.11.6"), true);
  assert.equal(P.hasSolLimits("itlubs-bench-0.11.5"), false);
  assert.equal(P.hasSolLimits("itlubs-bench-0.12.0"), false);
  assert.deepEqual(P.SOLENOID, { profile: "default", maxMs: 100, dutyPct: 20 });
  // unknown board (older firmware, not connected): the default limits, never looser
  assert.deepEqual(P.solLimits(null), { profile: "default", maxMs: 100, dutyPct: 20 });
  assert.deepEqual(P.solLimits({ maxMs: 400, dutyPct: 50 }), { profile: "default", maxMs: 100, dutyPct: 20 });
  assert.deepEqual(P.solLimits({ maxMs: 50, dutyPct: 10 }), { profile: "custom", maxMs: 50, dutyPct: 10 });
  assert.deepEqual(P.solLimits({ maxMs: 0, dutyPct: 10 }), { profile: "default", maxMs: 100, dutyPct: 20 });
});

test("solenoid limits: boundaries the firmware refuses are refused before sending, in Korean, with a valid setting", () => {
  const D = P.SOLENOID;
  assert.ok(P.solCheck(500, 100, null, D).ok, "exactly 100 ms and exactly 20 %");
  assert.ok(P.solCheck(300, 60, null, D).ok);
  assert.ok(P.solCheck(60000, 100, null, D).ok);
  const hold = P.solCheck(600, 101, null, D);
  assert.equal(hold.code, "hold");
  assert.match(hold.error, /솔레노이드 구동 101 ms가 솔레노이드 한계\(1회 최대 100 ms\)를 넘습니다\. TSN0101B 코일 발열과 폴리퓨즈 F3 보호/);
  const duty = P.solCheck(499, 100, null, D);
  assert.equal(duty.code, "duty");
  assert.match(duty.error, /구동 시간\/간격\(듀티\) 20[.,]04 %가 솔레노이드 한계 20 %를 넘습니다/);
  assert.match(P.solCheck(300, 61, null, D).error, /듀티\) 20[.,]3 %/);
  // RAND: per-pulse on hold_max, duty on the range mean; a worst cycle that could wait for credit is refused (wait)
  assert.equal(P.solCheck(500, 80, { mode: "rand", ivMin: 400, ivMax: 600, holdMin: 50, holdMax: 101 }, D).code, "hold");
  assert.match(P.solCheck(250, 50, { mode: "rand", ivMin: 200, ivMax: 300, holdMin: 40, holdMax: 70 }, D).error, /무작위 범위의 평균 듀티 22 %/);
  const rnd = P.solCheck(500, 80, { mode: "rand", ivMin: 400, ivMax: 600, holdMin: 60, holdMax: 100 }, D);
  assert.equal(rnd.code, "wait");
  assert.match(rnd.error, /가장 짧은 무작위 간격 400 ms에 가장 긴 구동 100 ms가 오면 .*무작위 간격 최소를 515 ms 이상으로/);
  assert.ok(P.solCheck(500, 80, { mode: "rand", ivMin: 515, ivMax: 600, holdMin: 60, holdMax: 100 }, D).ok, "515 x 20 % = 103 = 100 + 3");
  assert.equal(P.solCheck(500, 80, { mode: "rand", ivMin: 514, ivMax: 600, holdMin: 60, holdMax: 100 }, D).code, "wait");
  // AB: the fixed A block must be wait-free too; fixed alone only gets a note
  assert.equal(P.solCheck(250, 50, { mode: "ab", ivMin: 300, ivMax: 300, holdMin: 50, holdMax: 50, block: 4 }, D).code, "wait");
  assert.ok(P.solCheck(265, 50, { mode: "ab", ivMin: 265, ivMax: 335, holdMin: 50, holdMax: 50, block: 4 }, D).ok);
  const fx = P.solCheck(250, 50, null, D);
  assert.ok(fx.ok);
  assert.match(fx.notes[0], /간격을 265 ms 이상으로/);
  assert.deepEqual(P.solCheck(265, 50, null, D).notes, []);
  // the page's default (300 / 50 ms, ±40 %) is narrowed to a wait-free range with the same means
  assert.deepEqual(P.stimRanges(300, 50, 40, D), { ivMin: 265, ivMax: 335, holdMin: 50, holdMax: 50, narrowed: true });
  assert.deepEqual(P.stimRanges(300, 50, 10, D), { ivMin: 270, ivMax: 330, holdMin: 49, holdMax: 51, narrowed: true });
  assert.deepEqual(P.stimRanges(300, 50, 5, D), { ivMin: 285, ivMax: 315, holdMin: 48, holdMax: 53, narrowed: false });
  const dp = P.planSensor({ intervalMs: 300, durationMs: 50, count: 1010, sol: D, stim: { mode: "rand", ...P.stimRanges(300, 50, 40, D) }, stimSpread: 40 });
  assert.ok(!dp.error);
  assert.equal(dp.lines.at(-2), "STIM RAND 265 335 50 50");
  assert.match(dp.notes.join(" "), /크레딧 대기가 없도록 무작위 범위를 좁혔습니다: 간격 265–335 ms, 구동 50 ms 고정/);
  // un-narrowed ±40 % (e.g. an older page or a hand-made range) is refused before sending
  assert.equal(P.planSensor({ intervalMs: 300, durationMs: 50, count: 1010, sol: D, stim: { mode: "rand", ...P.stimRanges(300, 50, 40) }, stimSpread: 40 }).solError, "wait");
  // AB: the fixed A block and the random B range both
  assert.equal(P.solCheck(500, 101, { mode: "ab", ivMin: 500, ivMax: 600, holdMin: 50, holdMax: 60, block: 4 }, D).code, "hold");
  assert.equal(P.solCheck(500, 50, { mode: "ab", ivMin: 300, ivMax: 300, holdMin: 70, holdMax: 80, block: 4 }, D).code, "duty");
  // a tighter board (terminal SOLLIM 50 10)
  const c = P.solLimits({ profile: "custom", maxMs: 50, dutyPct: 10 });
  assert.match(P.solCheck(500, 60, null, c).error, /솔레노이드 한계\(보드 사용자 값\)\(1회 최대 50 ms\)/);
  assert.equal(P.solCheck(400, 50, null, c).code, "duty");
  assert.ok(P.solCheck(500, 50, null, c).ok);
  // plan: the error and a suggestion that passes
  const p = P.planSensor({ intervalMs: 300, durationMs: 150, count: 110, sol: D });
  assert.equal(p.solError, "hold");
  assert.equal(p.suggest.holdMs, 60);
  assert.match(p.suggest.text, /솔레노이드 구동을 60 ms 이하로 줄이기/);
  const q = P.planSensor({ intervalMs: 300, durationMs: 80, count: 110, sol: D });
  assert.equal(q.solError, "duty");
  assert.equal(q.suggest.holdMs, 60);
  assert.equal(q.suggest.intervalMs, 400);
  assert.ok(!P.planSensor({ intervalMs: q.suggest.intervalMs, durationMs: 80, count: 110, sol: D }).error);
  const r = P.planSensor({ intervalMs: 500, durationMs: 50, count: 10, sol: c });
  assert.deepEqual(r.settings.sol, { profile: "custom", maxMs: 50, dutyPct: 10 });
  assert.match(P.planSensor({ intervalMs: 500, durationMs: 60, count: 10, sol: c }).error, /1회 최대 50 ms/);
  // random spread suggestion stays valid with its derived ranges
  assert.equal(P.planSensor({ intervalMs: 300, durationMs: 80, count: 10, sol: D, stim: { mode: "rand", ...P.stimRanges(300, 80, 40, D) }, stimSpread: 40 }).solError, "hold"); // 80 + 40 % = 112 ms
  const sg = P.planSensor({ intervalMs: 300, durationMs: 80, count: 10, sol: D, stim: { mode: "rand", ...P.stimRanges(300, 80, 20, D) }, stimSpread: 20 });
  assert.equal(sg.solError, "duty");
  assert.ok(sg.suggest.holdMs >= 1 && sg.suggest.intervalMs > 300);
  assert.match(sg.suggest.text, /무작위 범위 ±% 그대로/);
  assert.ok(!P.planSensor({ intervalMs: 300, durationMs: sg.suggest.holdMs, count: 10, sol: D, stim: { mode: "rand", ...P.stimRanges(300, sg.suggest.holdMs, 20, D) } }).error);
  assert.ok(!P.planSensor({ intervalMs: sg.suggest.intervalMs, durationMs: 80, count: 10, sol: D, stim: { mode: "rand", ...P.stimRanges(sg.suggest.intervalMs, 80, 20, D) } }).error);
});

test("solenoid limits: the send gate checks SOLRUN against the run's limits (ctx) or the default as a fixed pattern", () => {
  assert.equal(P.checkCommand("SOLRUN 500 100 1"), "");
  assert.match(P.checkCommand("SOLRUN 500 101 1"), /1회 최대 100 ms/);
  assert.match(P.checkCommand("SOLRUN 499 100 1"), /20 %/);
  const c = { profile: "custom", maxMs: 50, dutyPct: 10 };
  assert.match(P.checkCommand("SOLRUN 500 60 1", { sol: c, stim: null }), /1회 최대 50 ms/);
  assert.equal(P.checkCommand("SOLRUN 500 50 1", { sol: c, stim: null }), "");
  // RAND: the line's own duration is only the base; the gate checks the armed range like the firmware does
  const stim = { mode: "rand", ivMin: 520, ivMax: 600, holdMin: 60, holdMax: 100 };
  assert.equal(P.checkCommand("SOLRUN 450 99 10", { sol: P.SOLENOID, stim }), "");
  assert.match(P.checkCommand("SOLRUN 450 99 10", { sol: P.SOLENOID, stim: { ...stim, ivMin: 400 } }), /STATE sol_waits/);
  assert.match(P.checkCommand("SOLRUN 450 99 10", { sol: P.SOLENOID, stim: { ...stim, holdMax: 120 } }), /무작위 구동 최대 120 ms/);
  // the page never sends SOLLIM or EMOUT
  for (const bad of ["SOLLIM", "SOLLIM 50 10", "SOLLIM DEFAULT", "EMOUT FWD", "EMOUT OFF"]) assert.notEqual(P.checkCommand(bad), "", bad);
});

// docs/firmware-behavior-notes.md (F4, F6): rests of a second or more can put wireless mice into lower-activity
// states before every sample; presses shorter than a debounce window can be missed. Notes only, never errors.
test("timing notes: long rests (>= 1 s) and short presses (< 20 ms)", () => {
  assert.deepEqual(P.timingNotes("click", 100, 40, null), []);
  assert.deepEqual(P.timingNotes("sensor", 300, 50, { mode: "rand", ivMin: 180, ivMax: 420, holdMin: 30, holdMax: 70 }), []);
  assert.match(P.timingNotes("sensor", 1100, 50, { mode: "fixed" })[0], /쉬는 시간이 최대 약 1050 ms/);
  assert.match(P.timingNotes("sensor", 800, 50, { mode: "rand", ivMin: 480, ivMax: 1120, holdMin: 30, holdMax: 70 })[0], /약 1091 ms/);
  assert.match(P.timingNotes("click", 100, 10, null)[0], /가장 짧은 누름 10 ms/);
  assert.equal(P.timingNotes("sensor", 100, 10, null).length, 0, "short drives are not a debounce question");
  assert.match(P.timingNotes("click", 100, 40, { mode: "ab", ivMin: 60, ivMax: 140, holdMin: 12, holdMax: 56, block: 200 })[0], /가장 짧은 누름 12 ms/);
  const plan = P.planClick({ target: "b1", wiring: "gnd", onset: "sense", intervalMs: 2000, holdMs: 40, count: 10, stim: { mode: "fixed" } });
  assert.ok(plan.lines && plan.notes.some((n) => /쉬는 시간/.test(n)), "planClick carries the note and still plans the run");
  const sp = P.planSensor({ intervalMs: 1500, durationMs: 50, count: 10, stim: { mode: "fixed" } });
  assert.ok(sp.lines && sp.notes.some((n) => /쉬는 시간/.test(n)));
});

test("continuous use needs firmware 0.11.8+ (measured gap_us): Korean refusal before, nothing on 0.11.8 or with no board", () => {
  for (const fw of ["itlubs-bench-0.11.8", "0.11.8", "itlubs-bench-0.11.9"]) assert.equal(P.continuousFwError(fw), "", fw);
  assert.equal(P.continuousFwError(""), "");
  assert.equal(P.continuousFwError(null), "");
  for (const fw of ["itlubs-bench-0.11.7", "itlubs-bench-0.11.0"]) {
    const m = P.continuousFwError(fw);
    assert.match(m, /연속 사용 측정에는 펌웨어 0\.11\.8 이상이 필요합니다/, fw);
    assert.match(m, new RegExp(`지금 ${fw.slice("itlubs-bench-".length).replace(/\./g, "\\.")}`));
    assert.match(m, /gap_us/);
  }
});
