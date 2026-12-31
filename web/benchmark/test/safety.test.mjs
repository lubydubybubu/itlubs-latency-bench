// Firmware 0.11.5 safety, page side: closer limits (CLOSERLIM SWITCH / HALL, per-closure maximum and rolling duty,
// RAND / AB worst cases), fail-safe stops (ERR;cmd=FAILSAFE;reason=...), the STATE tail, the heartbeat clock, and the
// virtual board's parity with the firmware (src/ctl.c click_limits, closer_cmd, safety_poll, link_lost).
// Run: node --test web/benchmark/test/
import { test } from "node:test";
import assert from "node:assert/strict";
import { createRequire } from "node:module";

const require = createRequire(import.meta.url);
const P = require("../lib/protocol.js");
const X = require("../lib/export.js");
const HB = require("../lib/heartbeat.js");
const { MockBoard, manualScheduler } = require("../lib/mock-board.js");

function rig(opts = {}) {
  const clock = manualScheduler(5000);
  const b = new MockBoard({ scheduler: clock, seed: 11, flagRate: 0, ...opts });
  const lines = [];
  b.onLine = (l) => lines.push(l);
  const send = (l) => {
    b.write(`${l}\r\n`);
    clock.advance(0);
    return lines.at(-1);
  };
  return { b, clock, lines, send };
}
const click = (o) => P.planClick({ target: "b1", wiring: "gnd", onset: "sense", count: 10, ...o });
const rand = (iv, hold, spread = 40) => ({ mode: "rand", ...P.stimRanges(iv, hold, spread) });

// ------------------------------------------------------------ protocol
test("STATE 0.11.5 tail, CLOSERLIM and HEARTBEAT replies parse; older STATE gives empty values", () => {
  const m = P.parseLine(
    "STATE;fw=itlubs-bench-0.11.5;tb_hz=200000000;ctl=3;run=0;drops=0;guard_latched=0;guard_crit_cyc=21;dut=configured;dut_vid=1209;dut_pid=7d00;dut_speed=full;dut_binterval=1;dut_period_us=1000;dut_lost=0;dut_resync=0;dut_hb=1;dut_report_period_us=1000;dut_pid_odd=0;dut_q_max=3;usbh_isr_max_cyc=900;usbh_isr_mean_cyc=310;rpt_max_cyc=1200;rptlog_skipped=0;tx_refused=0;closer_lim=hall;closer_max_ms=20;closer_duty_pct=10;closer_waits=3;hb_ms=10000;failsafes=2;failsafe=heartbeat;reset=iwdg",
  );
  assert.deepEqual([m.closerLim, m.closerMaxMs, m.closerDutyPct, m.closerWaits, m.hbMs, m.failsafes, m.failsafe, m.reset], ["hall", 20, 10, 3, 10000, 2, "heartbeat", "iwdg"]);
  const old = P.parseLine("STATE;fw=itlubs-bench-0.11.4;tb_hz=200000000;ctl=3;run=0;drops=0;guard_latched=0;guard_crit_cyc=21;dut=idle");
  assert.deepEqual([old.closerLim, old.closerMaxMs, old.hbMs, old.reset], ["", null, null, ""]);
  assert.deepEqual(P.parseLine("CLOSERLIM;profile=hall;max_ms=20;duty_pct=10"), { type: "closerlim", profile: "hall", maxMs: 20, dutyPct: 10 });
  assert.deepEqual(P.parseLine("HEARTBEAT;ms=3000"), { type: "heartbeat", ms: 3000 });
  const fs = P.parseLine("ERR;cmd=FAILSAFE;reason=port");
  assert.equal(fs.type, "err");
  assert.equal(fs.cmd, "FAILSAFE");
  assert.equal(fs.reason, "port");
  assert.equal(P.hasCloserLimits("itlubs-bench-0.11.5"), true);
  assert.equal(P.hasCloserLimits("itlubs-bench-0.11.4"), false);
  assert.equal(P.hasCloserLimits("itlubs-bench-0.12.0"), false);
});

test("planClick: the 50 % duty of the firmware (PR #23 page item 1), exact 50 % passes, with a valid suggestion", () => {
  assert.equal(P.LIMITS.click.maxDutyPct, 50);
  const bad = click({ intervalMs: 100, holdMs: 51 });
  assert.match(bad.error, /누름 유지\/간격\(듀티\) 51 %가 최대 50 %를 넘습니다 \(펌웨어 클로저 한계, 일반 스위치\)/);
  assert.equal(bad.closerError, "duty");
  assert.equal(bad.suggest.holdMs, 50);
  assert.equal(bad.suggest.intervalMs, 102);
  assert.match(bad.suggest.text, /누름 유지를 50 ms 이하로 줄이기 또는 간격을 102 ms 이상으로 늘리기/);
  // the suggested settings really pass
  assert.ok(!click({ intervalMs: 100, holdMs: 50 }).error);
  assert.ok(!click({ intervalMs: 102, holdMs: 51 }).error);
  // 0.11.x before 0.11.5 (no closer argument): the same SWITCH limits
  assert.match(click({ intervalMs: 100, holdMs: 90 }).error, /최대 50 %/);
  // the old 498 ms message stays first for holds over the guard
  assert.match(click({ intervalMs: 1000, holdMs: 600 }).error, /최대 498 ms/);
});

test("planClick: RAND checks hold_max and the range mean like click_limits; the worst random cycle is a note", () => {
  // 60/100 fixed would be 60 %, the RAND range mean is (36 + 84) / (85 + 140) = 53.3 % -> duty
  const r = click({ intervalMs: 100, holdMs: 60, stim: rand(100, 60), stimSpread: 40 });
  assert.equal(r.closerError, "duty");
  assert.match(r.error, /무작위 범위의 평균 듀티 53[.,]3 %/);
  assert.match(r.suggest.text, /무작위 범위 ±% 그대로/);
  const fix = click({ intervalMs: 100, holdMs: r.suggest.holdMs, stim: rand(100, r.suggest.holdMs), stimSpread: 40 });
  assert.ok(!fix.error, fix.error);
  // default page settings (100 / 40, ±40 %) are 40 % mean: fine, and its worst cycle (56 / 60) gets a note
  const ok = click({ intervalMs: 100, holdMs: 40, stim: rand(100, 40), stimSpread: 40 });
  assert.ok(!ok.error);
  assert.equal(ok.notes.length, 1);
  assert.match(ok.notes[0], /56\/60 ms/);
  assert.match(ok.notes[0], /closer_waits/);
  // AB: both the fixed A pattern and the random B range
  const ab = click({ intervalMs: 100, holdMs: 49, stim: { ...rand(100, 70), mode: "ab", block: 200 }, stimSpread: 40 });
  assert.equal(ab.closerError, "duty");
  const abHold = P.closerCheck(100, 21, { ...rand(200, 10), mode: "ab", block: 10 }, P.CLOSER.hall);
  assert.equal(abHold.code, "hold");
  assert.match(abHold.error, /A\/B의 고정 블록/);
});

test("HALL: 20 ms / 10 %, CLOSERLIM HALL goes before CLICKCH, the send gate checks the run against the same limits", () => {
  const hall = P.CLOSER.hall;
  const r = click({ intervalMs: 100, holdMs: 40, closer: hall, closerCmd: "CLOSERLIM HALL" });
  assert.match(r.error, /누름 유지 40 ms가 클로저 한계\(홀 센서: 1회 최대 20 ms\)를 넘습니다/);
  assert.equal(r.suggest.holdMs, 10);
  assert.equal(r.suggest.intervalMs, null);
  const ok = click({ intervalMs: 200, holdMs: 20, closer: hall, closerCmd: "CLOSERLIM HALL", dutPoll: "binterval", stim: { mode: "fixed" } });
  assert.deepEqual(ok.lines, ["DUTPOLL BINTERVAL", "CLOSERLIM HALL", "CLICKCH b1 gnd sense", "STIM FIXED", "CLICKRUN 200 20 10"]);
  assert.deepEqual(ok.settings.closer, { profile: "hall", maxMs: 20, dutyPct: 10 });
  // random: hold_max 20 at ±40 % -> hold 14
  assert.ok(!click({ intervalMs: 200, holdMs: 14, closer: hall, stim: rand(200, 14), stimSpread: 40 }).error);
  assert.match(click({ intervalMs: 200, holdMs: 15, closer: hall, stim: rand(200, 15), stimSpread: 40 }).error, /무작위 유지 최대 21 ms/);
  // send gate
  assert.equal(P.checkCommand("CLOSERLIM HALL"), "");
  assert.equal(P.checkCommand("CLOSERLIM SWITCH"), "");
  assert.equal(P.checkCommand("CLOSERLIM 10 5"), "");
  assert.equal(P.checkCommand("CLOSERLIM 498 50"), "");
  for (const bad of ["CLOSERLIM", "CLOSERLIM 499 10", "CLOSERLIM 10 51", "CLOSERLIM 0 5", "CLOSERLIM 10 0", "CLOSERLIM +10 5", "CLOSERLIM 10", "CLOSERLIM 10 5 1", "CLOSERLIM hall"])
    assert.notEqual(P.checkCommand(bad), "", bad);
  assert.notEqual(P.checkCommand("HEARTBEAT 2000"), "");
  assert.notEqual(P.checkCommand("PULSE 20"), "");
  assert.equal(P.checkCommand("CLICKRUN 100 40 10"), "");
  assert.match(P.checkCommand("CLICKRUN 100 40 10", { closer: hall }), /클로저 한계 20 ms/);
  assert.match(P.checkCommand("CLICKRUN 100 51 10", { closer: P.CLOSER.switch, stim: null }), /최대 50 %/);
  assert.equal(P.checkCommand("CLICKRUN 200 20 10", { closer: hall, stim: { mode: "fixed" } }), "");
});

test("closerLimits: the tighter of the page's choice and the board's active limits; never looser than the board", () => {
  assert.deepEqual(P.closerLimits("switch", null), P.CLOSER.switch);
  assert.deepEqual(P.closerLimits("hall", { profile: "switch", maxMs: 498, dutyPct: 50 }), P.CLOSER.hall);
  assert.deepEqual(P.closerLimits("switch", { profile: "hall", maxMs: 20, dutyPct: 10 }), P.CLOSER.hall);
  assert.deepEqual(P.closerLimits("hall", { profile: "custom", maxMs: 10, dutyPct: 5 }), { profile: "custom", maxMs: 10, dutyPct: 5 });
  assert.deepEqual(P.closerLimits("hall", { profile: "custom", maxMs: 100, dutyPct: 5 }), { profile: "custom", maxMs: 20, dutyPct: 5 });
});

test("failsafeMessage: every reason has a Korean message and a next step; a leftover from an earlier connection is info", () => {
  for (const r of ["heartbeat", "usb", "port", "dut", "guard"]) {
    const m = P.failsafeMessage(r, { hbMs: 10000 });
    assert.equal(m.kind, "error");
    assert.match(m.text, /멈췄습니다/);
    assert.match(m.text, /모든 출력이 꺼졌습니다/);
    assert.match(m.text, /→ /, r);
  }
  assert.match(P.failsafeMessage("heartbeat", { hbMs: 10000 }).text, /^PC 응답 없음으로 보드가 측정을 멈췄습니다 \(하트비트 10 s\)\. 모든 출력이 꺼졌습니다/);
  const stale = P.failsafeMessage("port", { stale: true });
  assert.equal(stale.kind, "info");
  assert.match(stale.text, /^이전 연결에서: 시리얼 포트가 닫혀/);
  assert.match(P.failsafeMessage("weird").text, /FAILSAFE weird/);
});

test("export: closer limits and the fail-safe reason are added after the existing keys", () => {
  const session = {
    page: "t",
    deviceName: "d",
    startedAt: "2026-01-01T00:00:00Z",
    finishedAt: "2026-01-01T00:00:01Z",
    end: "stopped",
    failsafe: "heartbeat",
    board: { fw: "0.11.5", tbHz: 200000000 },
    dut: { state: "configured", vid: "1209", pid: "7d00", speed: "full", binterval: 1, periodUs: 1000 },
    settings: { mode: "click", target: "b1", wiring: "gnd", onset: "sense", intervalMs: 200, holdMs: 20, count: 1, closer: { profile: "hall", maxMs: 20, dutyPct: 10 } },
    samples: [],
    polling: null,
  };
  const keys = X.metadata(session).map(([k]) => k);
  // 0.11.9 기기 정보 keys (dut_manufacturer ... dut_interfaces, 9 of them) come after these
  assert.deepEqual(keys.slice(-13, -9), ["closer_profile", "closer_max_ms", "closer_duty_pct", "failsafe"]);
  assert.equal(keys.at(-9), "dut_manufacturer");
  assert.ok(keys.indexOf("closer_offset_note") < keys.indexOf("closer_profile"));
  const meta = JSON.parse(X.toJson(session)).meta;
  assert.equal(meta.closer_profile, "hall");
  assert.equal(meta.closer_max_ms, 20);
  assert.equal(meta.failsafe, "heartbeat");
  const csv = X.toCsv({ ...session, failsafe: undefined });
  assert.match(csv, /# failsafe,\r\n/);
});

// ------------------------------------------------------------ heartbeat clock
test("heartbeat: a worker clock when the browser starts one, the main-thread timer always, fallback on worker failure", () => {
  const intervals = [];
  const env = (Worker) => ({ setInterval: (f, ms) => (intervals.push({ f, ms }), intervals.length), clearInterval: () => {}, Worker });
  class GoodWorker {
    constructor(url) {
      this.url = url;
      GoodWorker.last = this;
    }
    postMessage(m) {
      if (m.every) this.onmessage({ data: { started: m.every } });
      this.every = m.every;
    }
    terminate() {
      this.dead = true;
    }
  }
  const beats = [];
  const hb = HB.start((src) => beats.push(src), 2000, env(GoodWorker));
  assert.equal(hb.kind, "worker");
  assert.equal(GoodWorker.last.url, "lib/heartbeat-worker.js");
  assert.equal(GoodWorker.last.every, 2000);
  assert.equal(intervals.at(-1).ms, 2000);
  GoodWorker.last.onmessage({ data: { tick: 1 } });
  intervals.at(-1).f();
  assert.deepEqual(beats, ["worker", "timer"]);
  hb.stop();
  assert.ok(GoodWorker.last.dead);
  // file:// page: the constructor throws -> timer only
  const hb2 = HB.start(() => {}, 2000, env(class { constructor() { throw new Error("SecurityError"); } }));
  assert.equal(hb2.kind, "timer");
  assert.match(hb2.error, /SecurityError/);
  // a worker that fails later (script blocked): back to the timer, its ticks are ignored
  class LateFail extends GoodWorker {
    postMessage() {}
  }
  const b3 = [];
  const hb3 = HB.start((s) => b3.push(s), 2000, env(LateFail));
  assert.equal(hb3.kind, "timer");
  const w = LateFail.last;
  w.onerror({ message: "blocked", preventDefault() {} });
  w.onmessage({ data: { tick: 1 } });
  assert.deepEqual(b3, []);
  assert.equal(hb3.error, "blocked");
  assert.equal(HB.start(() => {}, 2000, env(null)).kind, "timer");
});

// ------------------------------------------------------------ virtual board parity (0.11.5)
test("closerPlan: the component-wise minimum of the chosen profile and the board; tighter board limits are kept", () => {
  const plan = (sel, board) => P.closerPlan(sel, board);
  const sw = P.CLOSER.switch, hall = P.CLOSER.hall;
  // unknown board: the named profile
  assert.deepEqual(plan("hall", null), { cmd: "CLOSERLIM HALL", target: hall });
  // board looser than the choice in both: the named profile
  assert.deepEqual(plan("hall", sw), { cmd: "CLOSERLIM HALL", target: hall });
  assert.deepEqual(plan("hall", { profile: "custom", maxMs: 100, dutyPct: 30 }), { cmd: "CLOSERLIM HALL", target: hall });
  // board at least as tight in both: nothing sent, the board's own limits stay (CLOSERLIM 10 5 is never loosened to HALL)
  assert.deepEqual(plan("hall", { profile: "custom", maxMs: 10, dutyPct: 5 }), { cmd: "", target: { profile: "custom", maxMs: 10, dutyPct: 5 } });
  assert.deepEqual(plan("hall", hall), { cmd: "", target: hall });
  assert.deepEqual(plan("switch", hall), { cmd: "", target: hall });
  assert.deepEqual(plan("switch", sw), { cmd: "", target: sw });
  // tighter in one value only: custom values that keep both
  assert.deepEqual(plan("hall", { profile: "custom", maxMs: 10, dutyPct: 30 }), { cmd: "CLOSERLIM 10 10", target: { profile: "custom", maxMs: 10, dutyPct: 10 } });
  assert.deepEqual(plan("hall", { profile: "custom", maxMs: 100, dutyPct: 5 }), { cmd: "CLOSERLIM 20 5", target: { profile: "custom", maxMs: 20, dutyPct: 5 } });
  for (const b of [null, sw, hall, { maxMs: 10, dutyPct: 30 }, { maxMs: 100, dutyPct: 5 }]) {
    const p = plan("hall", b);
    if (p.cmd) assert.equal(P.checkCommand(p.cmd), "", p.cmd);
    assert.ok(p.target.maxMs <= 20 && p.target.dutyPct <= 10);
    if (b) assert.ok(p.target.maxMs <= b.maxMs && p.target.dutyPct <= b.dutyPct);
  }
  assert.ok(P.closerSatisfies({ maxMs: 10, dutyPct: 5 }, hall));
  assert.ok(!P.closerSatisfies(sw, hall));
  assert.ok(!P.closerSatisfies({ maxMs: 20, dutyPct: 30 }, hall));
  assert.ok(!P.closerSatisfies(null, hall));
});

test("virtual board: CLICKRUN hold / duty like click_limits, CLOSERLIM profiles and busy, PULSE / CLOSE limits", () => {
  const { b, clock, lines, send } = rig();
  send("CLICKCH b1 gnd act");
  assert.equal(send("CLICKRUN 100 51 1"), "ERR;cmd=CLICKRUN;reason=duty;duty_pct=50;max_ms=498");
  assert.equal(send("CLICKRUN 1000 499 1"), "ERR;cmd=CLICKRUN;reason=hold");
  assert.match(send("CLICKRUN 100 50 1"), /^RUN;/);
  assert.equal(send("CLOSERLIM HALL"), "ERR;cmd=CLOSERLIM;reason=busy");
  assert.equal(send("PULSE 10"), "ERR;cmd=PULSE;reason=busy");
  send("STOP");
  assert.equal(send("CLOSERLIM"), "CLOSERLIM;profile=switch;max_ms=498;duty_pct=50");
  assert.equal(send("CLOSERLIM 499 10"), "ERR;cmd=CLOSERLIM;reason=args;max_ms=498;duty_pct=50");
  assert.equal(send("CLOSERLIM 10 51"), "ERR;cmd=CLOSERLIM;reason=args;max_ms=498;duty_pct=50");
  assert.equal(send("CLOSERLIM +10 5"), "ERR;cmd=CLOSERLIM;reason=args;max_ms=498;duty_pct=50");
  assert.equal(send("CLOSERLIM 10 5"), "CLOSERLIM;profile=custom;max_ms=10;duty_pct=5");
  assert.equal(send("CLOSERLIM HALL"), "CLOSERLIM;profile=hall;max_ms=20;duty_pct=10");
  assert.equal(send("CLICKRUN 200 21 1"), "ERR;cmd=CLICKRUN;reason=hold");
  assert.equal(send("CLICKRUN 100 11 1"), "ERR;cmd=CLICKRUN;reason=duty;duty_pct=10;max_ms=20");
  assert.equal(send("PULSE 21"), "ERR;cmd=PULSE;reason=hold_ms;max_ms=20");
  assert.equal(send("PULSE 0"), "ERR;cmd=PULSE;reason=hold_ms;max_ms=20");
  assert.equal(send("PULSE 1x"), "ERR;cmd=PULSE;reason=hold_ms;max_ms=20");
  assert.equal(send("CLOSE 5"), "ERR;cmd=CLOSE;reason=args");
  // the custom profile left 12 ms of credit: a full HALL closure (20 + 2.02 ms worst case) waits for the rest
  assert.equal(send("CLOSE"), "ERR;cmd=CLOSE;reason=duty;wait_ms=100");
  clock.advance(100);
  // CLOSE = PULSE max: opens by itself; a second one right away has no credit
  assert.match(send("CLOSE"), /^ACT;on=1;/);
  clock.advance(25);
  assert.match(lines.at(-1), /^ACT;on=0;/);
  assert.match(send("CLOSE"), /^ERR;cmd=CLOSE;reason=duty;wait_ms=\d+$/);
  const wait = Number(/wait_ms=(\d+)/.exec(lines.at(-1))[1]);
  assert.ok(wait > 150 && wait <= 222, `wait ${wait}`);
  clock.advance(wait);
  assert.match(send("PULSE 20"), /^ACT;on=1;/);
  clock.advance(30);
  send("STATUS");
  assert.match(lines.at(-1), /;closer_lim=hall;closer_max_ms=20;closer_duty_pct=10;closer_waits=0;hb_ms=10000;failsafes=0;failsafe=none;reset=por;sol_lim=default;sol_max_ms=100;sol_duty_pct=20;sol_waits=0$/);
  assert.equal(b.run, null);
});

test("virtual board: the credit is charged the time really closed (early OPEN, STOP) and kept, signed, across STOP and profile changes (ctl.c cl_update)", () => {
  const { b, clock, lines, send } = rig();
  send("CLOSERLIM HALL");
  // PULSE 20, OPEN after 1 ms: only that 1 ms is charged, so another PULSE 20 is admitted 9 ms later
  assert.match(send("PULSE 20"), /^ACT;on=1;/);
  clock.advance(1);
  assert.match(send("OPEN"), /^ACT;on=0;/);
  clock.advance(9);
  assert.match(send("PULSE 20"), /^ACT;on=1;/, lines.at(-1));
  clock.advance(25); // opens by itself after 20 ms: 20 ms charged
  assert.match(lines.at(-1), /^ACT;on=0;/);
  const c0 = b.cl.credit; // 22.02 + 2 refilled - 20 closed
  assert.ok(Math.abs(c0 - 4.02) < 1e-9, `credit ${c0}`);
  // a profile change keeps the credit (only capped): SWITCH does not refill it
  send("CLOSERLIM SWITCH");
  assert.ok(Math.abs(b.cl.credit - (c0 + 0.5)) < 1e-9, `credit ${b.cl.credit}`); // + 5 ms open at 10 %
  assert.match(send("PULSE 100"), /^ERR;cmd=PULSE;reason=duty;wait_ms=\d+$/);
  send("CLOSERLIM HALL");
  clock.advance(1000); // back to the HALL cap
  b.clUpdate();
  assert.ok(Math.abs(b.cl.credit - 22.02) < 1e-9, `credit ${b.cl.credit}`);
  // a run stopped 5 ms into a closure: 5 ms charged, the credit kept (not reset) by STOP
  send("CLICKCH b1 gnd act");
  send("STIM FIXED");
  assert.match(send("CLICKRUN 1000 20 10"), /^RUN;/);
  clock.advance(11); // first closure at +10 ms + phase (< 1 ms)
  assert.ok(b.cl.on, `closed ${lines.slice(-3).join(" / ")}`);
  clock.advance(4);
  send("STOP");
  assert.equal(b.cl.on, false);
  // full (capped) at the close, then 4-5 ms closed with a tenth of that refilled
  assert.ok(b.cl.credit > 22.02 - 5 + 0.4 - 1e-9 && b.cl.credit < 22.02 - 4 + 0.5 + 1e-9, `credit ${b.cl.credit}`);
});

test("virtual board: HALL click run 200 / 20 runs to DONE (a 30 s run kept alive by STATUS every 2 s)", () => {
  const { clock, lines, send } = rig();
  send("CLOSERLIM HALL");
  send("CLICKCH k4 gnd act");
  send("STIM FIXED");
  assert.match(send("CLICKRUN 200 20 150"), /^RUN;mode=key;/);
  for (let t = 0; t < 32000; t += 2000) {
    clock.advance(2000);
    send("STATUS");
  }
  assert.ok(lines.includes("DONE;count=150;capture=board-host;stim=fixed"));
  assert.ok(!lines.some((l) => l.startsWith("ERR;cmd=FAILSAFE")));
});

test("virtual board: fail-safe stops (heartbeat, port, usb, dut, guard): ERR;cmd=FAILSAFE then STOPPED, outputs off", () => {
  // heartbeat: no byte for hb_ms while a run is active
  let { b, clock, lines, send } = rig();
  assert.equal(send("HEARTBEAT 1999"), "ERR;cmd=HEARTBEAT;reason=args");
  assert.equal(send("HEARTBEAT 3000"), "HEARTBEAT;ms=3000");
  send("CLICKCH b1 gnd act");
  send("CLICKRUN 100 40 1000");
  clock.advance(2900);
  assert.ok(b.run, "still running before hb_ms");
  send(""); // an empty line is a byte too
  clock.advance(2900);
  assert.ok(b.run);
  clock.advance(300);
  assert.equal(b.run, null);
  const at = lines.indexOf("ERR;cmd=FAILSAFE;reason=heartbeat");
  assert.ok(at > 0);
  assert.equal(lines[at + 1], "STOPPED");
  const n = lines.length;
  clock.advance(5000);
  assert.ok(lines.slice(n).every((l) => !l.startsWith("RES") && !l.startsWith("ACT;on=1")), "nothing moves after the stop");
  send("STATUS");
  assert.match(lines.at(-1), /;failsafes=1;failsafe=heartbeat;/);
  // an idle board never stops on silence
  ({ b, clock, lines, send } = rig());
  clock.advance(60000);
  assert.deepEqual(lines, []);

  // port: the host closes the port during a run -> held until the next host attaches, sent first
  ({ b, clock, lines, send } = rig());
  send("CLICKCH b1 gnd sense");
  send("CLICKRUN 100 40 1000");
  clock.advance(500);
  b.detach();
  clock.advance(100);
  assert.equal(b.run, null);
  const got = [];
  b.attach((l) => got.push(l));
  b.write("STATUS\r\n");
  clock.advance(0);
  assert.deepEqual(got.slice(0, 2), ["ERR;cmd=FAILSAFE;reason=port", "STOPPED"]);
  assert.match(got[2], /^STATE;.*;run=0;.*;failsafes=1;failsafe=port;/);
  // idle detach: no line
  ({ b, clock, lines, send } = rig());
  b.detach();
  const none = [];
  b.attach((l) => none.push(l));
  clock.advance(100);
  assert.deepEqual(none, []);

  // usb, dut, guard
  for (const [why, act] of [
    ["usb", (x) => x.usbDrop()],
    ["dut", (x) => x.detachDut()],
    ["guard", (x) => x.tripGuard("pulse")],
  ]) {
    ({ b, clock, lines, send } = rig());
    send("SOLRUN 200 40 1000");
    clock.advance(300);
    act(b);
    if (why === "usb") b.attach((l) => lines.push(l));
    clock.advance(10);
    assert.equal(b.run, null, why);
    const i = lines.indexOf(`ERR;cmd=FAILSAFE;reason=${why}`);
    assert.ok(i >= 0, why);
    assert.equal(lines[i + 1], "STOPPED", why);
  }
  // 0.11.4 boards keep the old behaviour: no FAILSAFE at all
  ({ b, clock, lines, send } = rig({ fw: "0.11.4" }));
  send("SOLRUN 100 40 1000");
  clock.advance(15000);
  b.tripGuard("pulse");
  clock.advance(10);
  assert.ok(!lines.some((l) => l.includes("FAILSAFE")));
  assert.equal(send("CLOSERLIM HALL"), "ERR;cmd=CLOSERLIM;reason=unknown");
});

test("virtual board: reboot sets the reset cause and the closer profile back to SWITCH", () => {
  const { b, send } = rig();
  send("CLOSERLIM HALL");
  b.reboot("iwdg");
  assert.match(send("STATUS"), /;closer_lim=switch;closer_max_ms=498;closer_duty_pct=50;closer_waits=0;hb_ms=10000;failsafes=0;failsafe=none;reset=iwdg;sol_lim=default;sol_max_ms=100;sol_duty_pct=20;sol_waits=0$/);
});

// The page and the board must agree: every click plan the page accepts, the virtual board (a mirror of click_limits)
// accepts, and every one the page refuses for a closer reason the board refuses too.
test("parity: planClick accepts exactly what the board's click_limits accepts (SWITCH and HALL, fixed / rand / ab)", () => {
  let seed = 7;
  const rnd = () => ((seed = (seed * 1103515245 + 12345) >>> 0) / 2 ** 32);
  let accepted = 0, refused = 0;
  for (let k = 0; k < 1500; k++) {
    const prof = rnd() < 0.5 ? "switch" : "hall";
    const iv = 2 + Math.floor(rnd() * (prof === "hall" ? 400 : 1200));
    const hold = 1 + Math.floor(rnd() * Math.min(iv - 1, prof === "hall" ? 40 : 498));
    const mode = ["fixed", "rand", "ab"][Math.floor(rnd() * 3)];
    const spread = 5 + Math.floor(rnd() * 86);
    const stim = mode === "fixed" ? { mode } : { mode, ...P.stimRanges(iv, hold, spread), block: mode === "ab" ? 50 : null };
    const plan = click({ intervalMs: iv, holdMs: hold, stim, stimSpread: spread, closer: P.CLOSER[prof], closerCmd: prof === "hall" ? "CLOSERLIM HALL" : "" });
    if (plan.error && !plan.closerError) continue; // a non-closer form error (e.g. interval range): not sent either way
    const { b, send } = rig();
    if (prof === "hall") send("CLOSERLIM HALL");
    send("CLICKCH b1 gnd act");
    const st = P.planStim(stim, iv, hold);
    if (st.line) send(st.line);
    const reply = send(`CLICKRUN ${iv} ${hold} 1`);
    b.close();
    const boardOk = reply.startsWith("RUN;");
    assert.equal(!plan.error, boardOk, `${prof} ${mode} ${iv}/${hold} ±${spread}: page ${plan.error || "ok"} board ${reply}`);
    if (plan.error) {
      assert.equal(reply.split(";")[2], `reason=${plan.closerError}`, `${prof} ${mode} ${iv}/${hold}`);
      refused++;
      // the suggested setting passes the board too
      if (plan.suggest.holdMs) {
        const h = plan.suggest.holdMs;
        const st2 = mode === "fixed" ? stim : { ...stim, ...P.stimRanges(iv, h, spread) };
        const r2 = rig();
        if (prof === "hall") r2.send("CLOSERLIM HALL");
        r2.send("CLICKCH b1 gnd act");
        const l2 = P.planStim(st2, iv, h).line;
        if (l2) r2.send(l2);
        assert.match(r2.send(`CLICKRUN ${iv} ${h} 1`), /^RUN;/, `suggested hold ${h} for ${prof} ${mode} ${iv}/${hold}`);
        r2.b.close();
      }
    } else accepted++;
  }
  assert.ok(accepted > 200 && refused > 200, `${accepted} accepted, ${refused} refused`);
});

// ------------------------------------------------------------ solenoid limits (firmware 0.11.6)
test("virtual board: SOLRUN hold / duty like run_limits, SOLLIM tighter only, busy, reboot back to default; 0.11.5 has none", () => {
  let { b, send, clock } = rig();
  assert.equal(send("SOLRUN 300 150 110"), "ERR;cmd=SOLRUN;reason=hold;max_ms=100;duty_pct=20");
  assert.equal(send("EMRUN 499 100 1"), "ERR;cmd=EMRUN;reason=duty;max_ms=100;duty_pct=20");
  assert.equal(send("SOLRUN 1000 499 1"), "ERR;cmd=SOLRUN;reason=args");
  send("STIM RAND 200 300 40 70 7");
  assert.equal(send("SOLRUN 250 50 1"), "ERR;cmd=SOLRUN;reason=duty;max_ms=100;duty_pct=20");
  assert.equal(send("SOLLIM"), "SOLLIM;profile=default;max_ms=100;duty_pct=20");
  for (const bad of ["SOLLIM 101 20", "SOLLIM 100 21", "SOLLIM 0 5", "SOLLIM 50", "SOLLIM default", "SOLLIM -1 5"])
    assert.equal(send(bad), "ERR;cmd=SOLLIM;reason=args;max_ms=100;duty_pct=20", bad);
  assert.equal(send("SOLLIM 50 10"), "SOLLIM;profile=custom;max_ms=50;duty_pct=10");
  assert.equal(send("SOLRUN 500 60 1"), "ERR;cmd=SOLRUN;reason=hold;max_ms=50;duty_pct=10"); // RAND 40-70 still armed (refusals keep it)
  send("STIM FIXED");
  assert.equal(send("SOLRUN 500 60 1"), "ERR;cmd=SOLRUN;reason=hold;max_ms=50;duty_pct=10");
  assert.match(send("SOLRUN 500 50 3"), /^RUN;mode=mouse-move-latch;/);
  assert.equal(send("SOLLIM DEFAULT"), "ERR;cmd=SOLLIM;reason=busy");
  // no EM drive during a sensor run (SOL and EM share TIM1); OFF is always answered
  assert.equal(send("EMOUT FWD"), "ERR;cmd=EMOUT;reason=busy");
  assert.equal(send("EMOUT REV"), "ERR;cmd=EMOUT;reason=busy");
  assert.equal(send("EMOUT OFF"), "EMOUT;state=OFF");
  clock.advance(2000);
  assert.equal(send("EMOUT FWD"), "EMOUT;state=FWD");
  send("EMOUT OFF");
  assert.match(send("STATUS"), /;sol_lim=custom;sol_max_ms=50;sol_duty_pct=10;sol_waits=0$/);
  b.reboot("pin");
  assert.match(send("STATUS"), /;sol_lim=default;sol_max_ms=100;sol_duty_pct=20;sol_waits=0$/);
  ({ send } = rig({ fw: "0.11.5" }));
  assert.match(send("SOLRUN 300 150 1"), /^RUN;/, "0.11.5: no solenoid limit on the board (the page keeps it)");
  assert.equal(send("SOLLIM"), "ERR;cmd=SOLLIM;reason=unknown");
  assert.doesNotMatch(send("STATUS"), /sol_lim/);
});

// every sensor plan the page accepts the board accepts, every one it refuses for a solenoid reason the board refuses
// with the same reason, and the suggested setting passes the board
// The page is the board plus one rule of its own: random / A-B runs must be wait-free (solWaitFree), so it may refuse
// (code "wait") what the board would accept; everything else is the board's run_limits exactly.
test("parity: planSensor accepts only what the board's solenoid run_limits accepts, refuses with the board's reason or wait (default and SOLLIM 50 10, fixed / rand / ab)", () => {
  let seed = 11;
  const rnd = () => ((seed = (seed * 1103515245 + 12345) >>> 0) / 2 ** 32);
  let accepted = 0, refused = 0, waitRefused = 0, narrowed = 0;
  for (let k = 0; k < 1500; k++) {
    const custom = rnd() < 0.3;
    const lim = custom ? { profile: "custom", maxMs: 50, dutyPct: 10 } : P.SOLENOID;
    const iv = 2 + Math.floor(rnd() * 1200);
    const du = 1 + Math.floor(rnd() * Math.min(iv - 1, 200));
    const mode = ["fixed", "rand", "ab"][Math.floor(rnd() * 3)];
    const spread = 5 + Math.floor(rnd() * 86);
    const stim = mode === "fixed" ? { mode } : { mode, ...P.stimRanges(iv, du, spread, lim), block: mode === "ab" ? 50 : null };
    if (stim.narrowed) narrowed++;
    const plan = P.planSensor({ intervalMs: iv, durationMs: du, count: 1, stim, stimSpread: spread, sol: lim });
    if (plan.error && !plan.solError) continue;
    const { b, send } = rig();
    if (custom) send("SOLLIM 50 10");
    const st = P.planStim(stim, iv, du);
    if (st.line) send(st.line);
    const reply = send(`SOLRUN ${iv} ${du} 1`);
    b.close();
    const what = `${custom ? "custom" : "default"} ${mode} ${iv}/${du} ±${spread}: page ${plan.error || "ok"} board ${reply}`;
    if (plan.solError === "wait") {
      assert.notEqual(mode, "fixed", what);
      waitRefused++;
      continue;
    }
    assert.equal(!plan.error, reply.startsWith("RUN;"), what);
    if (!plan.error) {
      if (mode !== "fixed") assert.ok(P.solWaitFree(stim.ivMin, stim.holdMax, lim.dutyPct), `wait-free ${what}`);
      if (mode === "ab") assert.ok(P.solWaitFree(iv, du, lim.dutyPct), `A block wait-free ${what}`);
      assert.equal(P.checkCommand(`SOLRUN ${iv} ${du} 1`, { sol: plan.settings.sol, stim: plan.settings.stim }), "", "send gate");
      accepted++;
      continue;
    }
    assert.equal(reply.split(";")[2], `reason=${plan.solError}`, `${mode} ${iv}/${du}`);
    refused++;
    for (const [h, i] of [[plan.suggest.holdMs, iv], [du, plan.suggest.intervalMs]]) {
      if (!h || !i) continue;
      const st2 = mode === "fixed" ? stim : { ...stim, ...P.stimRanges(i, h, spread, lim) };
      const r2 = rig();
      if (custom) r2.send("SOLLIM 50 10");
      const l2 = P.planStim(st2, i, h).line;
      if (l2) r2.send(l2);
      assert.match(r2.send(`SOLRUN ${i} ${h} 1`), /^RUN;/, `suggested ${i}/${h} for ${mode} ${iv}/${du}`);
      r2.b.close();
    }
  }
  assert.ok(accepted > 100 && refused > 100 && narrowed > 50, `accepted ${accepted} refused ${refused} wait ${waitRefused} narrowed ${narrowed}`);
});
