// lib/mock-board.js: the virtual board answers like the firmware (argument checks, line formats), and every line
// it produces parses with lib/protocol.js. Manual clock, no real timers.
// Run: node --test web/benchmark/test/
import { test } from "node:test";
import assert from "node:assert/strict";
import { createRequire } from "node:module";

const require = createRequire(import.meta.url);
const { MockBoard, manualScheduler, parseClick } = require("../lib/mock-board.js");
const P = require("../lib/protocol.js");

function rig(opts = {}) {
  const clock = manualScheduler(5000);
  const b = new MockBoard({ scheduler: clock, seed: 7, ...opts });
  const lines = [];
  b.onLine = (l) => lines.push(l);
  const send = (l) => {
    b.write(`${l}\r\n`);
    clock.advance(0);
  };
  return { b, clock, lines, send };
}

test("STATUS -> STATE in the firmware format", () => {
  const { lines, send } = rig();
  send("STATUS");
  assert.equal(lines.length, 1);
  assert.match(lines[0], /^STATE;fw=itlubs-bench-0\.11\.10;tb_hz=200000000;ctl=\d+;run=0;drops=0;guard_latched=0;guard_crit_cyc=\d+;dut=configured;dut_vid=[0-9a-f]{4};dut_pid=[0-9a-f]{4};dut_speed=full;dut_binterval=1;dut_period_us=1000;dut_lost=0;dut_resync=0;dut_hb=1;dut_report_period_us=1000;dut_pid_odd=\d+;dut_q_max=\d+;usbh_isr_max_cyc=\d+;usbh_isr_mean_cyc=\d+;rpt_max_cyc=\d+;rptlog_skipped=\d+;tx_refused=\d+;closer_lim=switch;closer_max_ms=498;closer_duty_pct=50;closer_waits=0;hb_ms=10000;failsafes=0;failsafe=none;reset=por;sol_lim=default;sol_max_ms=100;sol_duty_pct=20;sol_waits=0$/);
  const m = P.parseLine(lines[0]);
  assert.ok(P.checkFirmware(m.fw).ok);
  assert.deepEqual([m.closerLim, m.closerMaxMs, m.closerDutyPct, m.closerWaits, m.hbMs, m.failsafes, m.failsafe, m.reset], ["switch", 498, 50, 0, 10000, 0, "none", "por"]);
});

test("argument checks like ctl.c", () => {
  const { lines, send } = rig();
  send("SOLRUN 1000 499 1");
  send("SOLRUN 100 100 1");
  send("CLICKRUN 100 40 1");
  send("CLICKCH b0");
  send("CLICKCH b1 gnd sense extra");
  send("CLICKCH off gnd");
  send("CLICKRUN 70000 10 1");
  send("FOO");
  send("X".repeat(64));
  assert.deepEqual(lines, [
    "ERR;cmd=SOLRUN;reason=args",
    "ERR;cmd=SOLRUN;reason=args",
    "ERR;cmd=CLICKRUN;reason=unconfigured",
    "ERR;cmd=CLICKCH;reason=args",
    "ERR;cmd=CLICKCH;reason=args",
    "ERR;cmd=CLICKCH;reason=args",
    "ERR;cmd=CLICKRUN;reason=args",
    "ERR;cmd=FOO;reason=unknown",
    "ERR;cmd=RX;reason=overflow;dropped=1",
  ]);
  assert.deepEqual(parseClick("k0x2C", "matrix", "act"), { kind: "k", target: "k44", wiring: "matrix", onset: "act" });
  assert.deepEqual(parseClick("b1"), { kind: "b", target: "b1", wiring: "gnd", onset: "sense" });
});

test("click run: RUN, press and release RES per cycle, DONE; all lines parse", () => {
  const { lines, send, clock } = rig({ flagRate: 0 });
  send("CLICKCH b1 gnd sense");
  assert.equal(lines.at(-1), "CLICKCH;target=b1;wiring=gnd;onset=sense");
  send("CLICKRUN 50 20 5");
  assert.equal(lines.at(-1), "RUN;mode=click;actuator=closer;interval_ms=50;duration_ms=20;count=5;target=b1;wiring=gnd;onset=sense;capture=board-host;stim=fixed");
  send("CLICKCH b2 gnd sense");
  assert.equal(lines.at(-1), "ERR;cmd=CLICKCH;reason=busy", "CLICKCH refused during a click run");
  clock.advance(400);
  const msgs = lines.map(P.parseLine);
  assert.ok(msgs.every((m) => m && m.type !== "other"), lines.filter((l, i) => msgs[i].type === "other").join("\n"));
  const res = msgs.filter((m) => m.type === "res").map((m) => m.sample);
  assert.equal(res.length, 10);
  assert.deepEqual(res.map((r) => `${r.index}${r.edge[0]}`), ["1p", "1r", "2p", "2r", "3p", "3r", "4p", "4r", "5p", "5r"]);
  for (const r of res) {
    assert.equal(r.flag, 0);
    assert.equal(r.onset, "sense");
    assert.equal(r.target, "b1");
    assert.ok(r.onsetUs > 0.5 && r.onsetUs < 1, `closer -> SENSE ${r.onsetUs}`);
    assert.ok(Math.abs(r.totalUs - r.onsetUs - r.latencyUs) <= 0.5, "latency = total - onset");
    assert.ok(r.latencyUs > 100 && r.latencyUs < 2000);
  }
  // node levels: gnd wiring closes low, opens high
  const ev = msgs.filter((m) => m.type === "ev");
  assert.deepEqual(ev.slice(0, 2).map((e) => e.node), ["low", "high"]);
  assert.equal(msgs.filter((m) => m.type === "act").length, 10);
  assert.equal(lines.at(-1).startsWith("DONE;count=5;capture=board-host;stim=fixed") || lines.some((l) => l === "DONE;count=5;capture=board-host;stim=fixed"), true);
  const done = lines.indexOf("DONE;count=5;capture=board-host;stim=fixed");
  assert.ok(done > lines.findLastIndex((l) => l.startsWith("RES;")), "DONE after the last result");
  send("STATUS");
  assert.match(lines.at(-1), /;run=0;/);
});

test("matrix release onset is always act; vcc wiring closes high", () => {
  let { lines, send, clock } = rig({ flagRate: 0 });
  send("CLICKCH k4 matrix sense");
  send("CLICKRUN 50 20 2");
  clock.advance(200);
  let res = lines.map(P.parseLine).filter((m) => m.type === "res").map((m) => m.sample);
  assert.deepEqual(res.map((r) => r.onset), ["sense", "act", "sense", "act"]);
  assert.match(lines.find((l) => l.startsWith("RUN;")), /mode=key/);
  ({ lines, send, clock } = rig({ flagRate: 0 }));
  send("CLICKCH b1 vcc sense");
  send("CLICKRUN 50 20 1");
  clock.advance(200);
  assert.deepEqual(lines.map(P.parseLine).filter((m) => m.type === "ev").map((e) => e.node), ["high", "low"]);
});

test("timeouts and no DUT give flagged rows with placeholder latency", () => {
  let { lines, send, clock } = rig({ flagRate: 1 });
  send("CLICKCH b1 gnd act");
  send("CLICKRUN 50 20 2");
  clock.advance(200);
  let res = lines.map(P.parseLine).filter((m) => m.type === "res").map((m) => m.sample);
  assert.ok(res.length === 4 && res.every((r) => r.flag === 2 && r.latencyUs === null && r.rawLatencyUs === 0 && r.totalUs === null));
  ({ lines, send, clock } = rig({ dut: "idle" }));
  send("SOLRUN 100 20 3");
  clock.advance(400);
  res = lines.map(P.parseLine).filter((m) => m.type === "res").map((m) => m.sample);
  assert.equal(res.length, 3);
  assert.ok(res.every((r) => r.flag === 3 && r.motionUs > 0), "MOTION measured without a DUT");
});

test("sensor run: SOL on/off inside the duration, RES fields, DONE", () => {
  const { lines, send, clock } = rig({ flagRate: 0 });
  send("SOLRUN 125 25 4");
  assert.equal(lines.at(-1), "RUN;mode=mouse-move-latch;actuator=solenoid;interval_ms=125;duration_ms=25;count=4;capture=board-host;stim=fixed");
  clock.advance(600);
  const msgs = lines.map(P.parseLine);
  assert.ok(msgs.every((m) => m.type !== "other"));
  const sol = msgs.filter((m) => m.type === "sol");
  assert.equal(sol.length, 8);
  for (let i = 0; i < sol.length; i += 2) {
    assert.ok(sol[i].on && !sol[i + 1].on);
    const onMs = (sol[i + 1].tUs - sol[i].tUs) / 1000;
    assert.ok(onMs <= 25 + 1e-6 && onMs < 498, `solenoid on ${onMs} ms`);
  }
  const res = msgs.filter((m) => m.type === "res").map((m) => m.sample);
  assert.deepEqual(res.map((r) => r.index), [1, 2, 3, 4]);
  for (const r of res) {
    assert.equal(r.mode, "sensor");
    assert.equal(r.drive, "sense");
    assert.ok(r.motionUs > 1000);
    assert.ok(Math.abs(r.totalUs - r.motionUs - r.latencyUs) <= 0.5);
  }
  assert.ok(lines.includes("DONE;count=4;capture=board-host;stim=fixed"));
});

test("STOP: outputs off, STOPPED, nothing after it", () => {
  const { lines, send, clock } = rig({ flagRate: 0 });
  send("SOLRUN 250 50 100");
  clock.advance(30); // first pulse on (starts at +10 ms)
  send("STOP");
  const tail = lines.slice(-3);
  assert.match(tail[0], /^SOL;n=1;on=0;t_us=/);
  assert.match(tail[1], /^ACT;on=0;t_us=/);
  assert.equal(tail[2], "STOPPED");
  const n = lines.length;
  clock.advance(1000);
  assert.equal(lines.length, n, "nothing after STOPPED");
  assert.equal(clock.pending(), 0);
});

test("hold of 500 ms or more trips the MARKER max-on guard (why the page caps hold at 498 ms; up to 0.11.4)", () => {
  const { lines, send, clock } = rig({ flagRate: 0, fw: "0.11.4" });
  send("CLICKCH b1 gnd sense");
  send("CLICKRUN 1000 600 1");
  clock.advance(700);
  assert.ok(lines.includes("ERR;cmd=GUARD;reason=max_on;trips=1"));
  send("STATUS");
  assert.match(lines.at(-1), /guard_latched=1/);
});

test("DUT attach / detach lines", () => {
  const { b, lines, clock } = rig();
  b.detachDut();
  b.attachDut();
  clock.advance(300);
  // 0.11.9: the DUT information lines follow the DUTIF lines (DUTDESC, raw descriptors, DUTINFO done)
  assert.deepEqual(lines.map((l) => P.parseLine(l).type), ["dut", "dut", "dut", "dutif", "dutdesc", "dutraw", "dutraw", "dutraw", "dutinfo"]);
  assert.match(lines[2], /^DUT;state=configured;vid=[0-9a-f]{4};pid=[0-9a-f]{4};speed=full;ifaces=1;poll=binterval$/);
});

test("test options: delayed replies survive STOP, dropped RUN still runs, detach keeps the run going (up to 0.11.4)", () => {
  let { b, lines, send, clock } = rig({ flagRate: 0, replyDelayMs: { CLICKCH: 500 } });
  send("CLICKCH b1 gnd sense");
  assert.equal(lines.length, 0);
  send("STOP");
  assert.equal(lines.at(-1), "STOPPED");
  clock.advance(600);
  assert.equal(lines.at(-1), "CLICKCH;target=b1;wiring=gnd;onset=sense", "already sent before the STOP");
  ({ b, lines, send, clock } = rig({ flagRate: 0, dropReplies: ["RUN"], fw: "0.11.4" }));
  send("SOLRUN 50 20 100");
  assert.ok(!lines.some((l) => l.startsWith("RUN;")));
  b.detach();
  clock.advance(200);
  assert.ok(b.run, "run continues while nobody listens");
  const out = [];
  b.onLine = (l) => out.push(l);
  send("STATUS");
  assert.match(out.at(-1), /;run=1;/);
  send("STOP");
  assert.equal(out.at(-1), "STOPPED");
  assert.equal(b.run, null);
});

test("sensor run with the slide-start contact (fw 0.11.8): EV;src=slide and RES e2e = latency + wake", async () => {
  for (const [opts, contact] of [[{}, true], [{ slide: false }, false], [{ slide: "ambiguous" }, "ambiguous"], [{ fw: "0.11.7" }, null]]) {
    const { clock, lines, send } = rig(opts);
    send("SOLRUN 200 40 40"); // 8 s: inside the 10 s heartbeat
    clock.advance(200 * 41 + 100);
    const res = lines.filter((l) => l.startsWith("RES;")).map((l) => P.parseRes(l));
    assert.equal(res.length, 40);
    if (contact === null) {
      assert.ok(res.every((x) => x.slide === "" && x.e2eUs === null), "0.11.7: no slide fields");
      assert.ok(!lines.some((l) => l.startsWith("EV;src=slide")));
      continue;
    }
    if (contact === "ambiguous") {
      assert.ok(res.every((x) => x.slide === "ambiguous" && x.e2eUs === null && x.wakeUs === null));
      assert.ok(!lines.some((l) => l.startsWith("EV;src=slide")));
      continue;
    }
    if (!contact) {
      assert.ok(res.every((x) => x.slide === "none" && x.e2eUs === null && x.wakeUs === null));
      continue;
    }
    assert.ok(lines.some((l) => l.startsWith("EV;src=slide;node=open")));
    for (const x of res.filter((x) => x.flag === 0)) {
      assert.equal(x.slide, "contact");
      assert.ok(Math.abs(x.e2eUs - (x.latencyUs + x.wakeUs)) <= 1, `e2e ${x.e2eUs} = latency ${x.latencyUs} + wake ${x.wakeUs}`);
      assert.ok(x.wakeUs > 0 && x.slideUs > 0 && Math.abs(x.slideUs + x.wakeUs - x.motionUs) < 0.01);
    }
  }
});
