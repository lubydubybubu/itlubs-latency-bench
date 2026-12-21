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
  assert.deepEqual(a, { mode: "click", index: 1, flag: 0, latencyUs: 700, rawLatencyUs: 700, totalUs: 702, edge: "press", onset: "sense", onsetUs: 2, target: "b1", stim: "fixed", blk: null, ivUs: null, holdUs: null, phaseUs: null, dtUs: null });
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
  assert.deepEqual(a, { mode: "sensor", index: 1, flag: 0, latencyUs: 1500, rawLatencyUs: 1500, totalUs: 11500, edge: "", motionUs: 10000, drive: "sense", driveUs: 1, stim: "fixed", blk: null, ivUs: null, holdUs: null, phaseUs: null, dtUs: null });
  const b = P.parseRes("RES;1,0,3;motion_us=10000.000;total_us=-1.000;drive=cmd;drive_us=-1.000");
  assert.equal(b.flag, 3);
  assert.equal(b.latencyUs, null);
  assert.equal(b.motionUs, 10000, "MOTION is still measured without a DUT");
  assert.equal(b.driveUs, null);
  assert.equal(b.drive, "cmd");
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

test("sensor plan: SOLRUN never beyond the 498 ms guard limit", () => {
  assert.deepEqual(P.planSensor({ intervalMs: 300, durationMs: 150, count: 110 }).lines, ["SOLRUN 300 150 110"]);
  assert.deepEqual(P.planSensor({ intervalMs: 300, durationMs: 150, count: 110, dutPoll: "frame" }).lines, ["DUTPOLL FRAME", "SOLRUN 300 150 110"]);
  assert.ok(!P.planSensor({ intervalMs: 1000, durationMs: 498, count: 1 }).error);
  assert.match(P.planSensor({ intervalMs: 1000, durationMs: 499, count: 1 }).error, /498/);
  assert.ok(P.planSensor({ intervalMs: 1000, durationMs: 500, count: 1 }).error);
  assert.ok(P.planSensor({ intervalMs: 100, durationMs: 100, count: 1 }).error);
  assert.ok(P.planSensor({ intervalMs: 100, durationMs: 50, count: 0 }).error);
});

test("send gate: only the page's commands, within firmware limits", () => {
  for (const ok of ["STATUS", "STOP", "DUTPOLL FRAME", "DUTPOLL BINTERVAL", "CLICKCH b1 gnd sense", "CLICKCH off", "CLICKRUN 100 40 10", "CLICKRUN 1000 498 1", "SOLRUN 300 150 110", "SOLRUN 1000 498 1"])
    assert.equal(P.checkCommand(ok), "", ok);
  for (const bad of ["SOLRUN 1000 499 1", "SOLRUN 1000 600 1", "SOLRUN 100 100 1", "CLICKRUN 1000 500 1", "CLICKRUN 70000 10 1", "EMRUN 300 150 1", "EMOUT FWD", "CLOSE", "OPEN", "PULSE 100", "RPTLOG ON", "STATUS x", "SOLRUN 300 150", "SOLRUN 300 -1 5", "CLICKCH b1 gnd", "STOP\nSOLRUN 1000 900 1", "X".repeat(64)])
    assert.notEqual(P.checkCommand(bad), "", bad);
});

test("onset basis", () => {
  assert.equal(P.basisOf({ mode: "click", onset: "sense" }, "gnd"), "node");
  assert.equal(P.basisOf({ mode: "click", onset: "sense" }, "vcc"), "node");
  assert.equal(P.basisOf({ mode: "click", onset: "sense" }, "matrix"), "scan");
  assert.equal(P.basisOf({ mode: "click", onset: "act" }, "matrix"), "cmd");
  assert.equal(P.basisOf({ mode: "sensor" }, ""), "motion");
});
