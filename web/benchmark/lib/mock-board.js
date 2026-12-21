/* Virtual itlubs-bench v0.9 board ("가상 보드") for the page and its tests.
 *
 * It speaks the firmware's line protocol, built from the real format strings (firmware/h743/src/ctl.c,
 * main.c, usbh.c, guard.c; expected lines in test/test_ctl.c), with the firmware's argument checks:
 *   STATUS -> STATE;fw=itlubs-bench-0.11.1;...
 *   CLICKCH <b<n>|k<usage>|off> [gnd|vcc|matrix] [sense|act] -> CLICKCH;target=..;wiring=..;onset=..  | ERR;cmd=CLICKCH;reason=args|busy
 *   CLICKRUN <interval> <hold> <count> -> RUN;mode=click|key;... ACT/EV lines, RES per edge, DONE  | ERR;cmd=CLICKRUN;reason=args|unconfigured
 *   SOLRUN (EMRUN) <interval> <duration> <count> -> RUN;mode=mouse-move-latch;... SOL/EV lines, RES, DONE  | ERR;cmd=SOLRUN;reason=args
 *   POLLRATE <n>|OFF (fw 0.11.1+, src/pollrate.c) -> POLLRATE;state=armed;n=..  then PRD;i=..;d=<ticks>,.. lines and
 *     POLLRATE;state=done;...  | ERR;cmd=POLLRATE;reason=args|nodut  (fw 0.11.0: reason=unknown)
 *     Report streams: every poll period (DUTPOLL, dutPeriodUs) plus timestamp jitter (pollJitterUs) and an
 *     occasional poll with nothing to send (pollMissRate: that interval is two periods). A stand-alone capture
 *     simulates a user moving the mouse in strokes with idle gaps between them; during SOLRUN each solenoid push
 *     makes one short burst of reports. The dump waits while a run is active, STOP discards the capture.
 *   DUTPOLL FRAME|BINTERVAL, RPTLOG ON|OFF, EMOUT, CLOSE, OPEN, PULSE, STOP -> STOPPED, unknown -> ERR;cmd=X;reason=unknown
 * The latencies are made up (seeded PRNG): this is a protocol double, not a model of any real mouse.
 *
 * scheduler: { now() ms, setTimeout(fn, ms), clearTimeout(id) }; the browser uses real timers, the unit
 * tests a manual clock. window.BenchMockBoard in the browser, module.exports under node. */
(function (root, factory) {
  const api = factory();
  if (typeof module === "object" && module.exports) module.exports = api;
  else root.BenchMockBoard = api;
})(typeof self !== "undefined" ? self : this, function () {
  "use strict";

  const realScheduler = {
    now: () => (typeof performance !== "undefined" ? performance.now() : Date.now()),
    setTimeout: (fn, ms) => setTimeout(fn, ms),
    clearTimeout: (id) => clearTimeout(id),
  };

  function mulberry32(seed) {
    let a = seed >>> 0;
    return function () {
      a = (a + 0x6d2b79f5) >>> 0;
      let t = a;
      t = Math.imul(t ^ (t >>> 15), t | 1);
      t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
      return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
    };
  }

  const f3 = (x) => x.toFixed(3); // printf %.3f
  const MAX_ON_MS = 500; // CTL_MAX_ON_MS
  const GUARD_MARGIN_MS = 2; // CTL_GUARD_MARGIN_MS
  const LINE_MAX = 63; // CMDQ_LINE_MAX - 1

  class MockBoard {
    constructor(opts = {}) {
      this.o = {
        fw: "0.11.1",
        seed: 1,
        dut: "configured", // STATE dut=: off | idle | enum | configured | error
        dutVid: "1209",
        dutPid: "7d00",
        dutSpeed: "full",
        dutBinterval: 1,
        dutPeriodUs: 1000,
        flagRate: 0.04, // share of windows that time out (flag 2)
        replyDelayMs: {}, // tests: { CLICKCH: 800 } delivers lines with that tag late (already sent, STOP cannot recall them)
        dropReplies: [], // tests: ["RUN"] loses lines with that tag on the way (the board still does the work)
        pollJitterUs: null, // report timestamp jitter (µs, ~ uniform ±); null = 0.4 % of the period + 0.3 µs
        pollMissRate: 0.01, // share of polls with nothing new to send (that interval is two periods)
        latencyJitterUs: 4, // extra MCU jitter on top of the U(0, poll period) wait (µs, uniform 0..x)
        pollStandaloneMs: 1200, // stand-alone capture: deliver the dump after at most this long (a test double)
        ...opts,
      };
      this.sched = this.o.scheduler || realScheduler;
      this.boot = this.sched.now() - 1000; // board has been up for a second
      this.rng = mulberry32(this.o.seed);
      this.onLine = null;
      this.rx = "";
      this.cfg = null; // CLICKCH config { kind, target, wiring, onset }
      this.run = null;
      this.timers = new Set();
      this.late = new Set(); // delayed replies (replyDelayMs), not cancelled by STOP
      this.dutPoll = "binterval";
      this.rptLog = false;
      this.dropped = 0;
      this.trips = { pulse: 0, max_on: 0 };
      this.guardLatched = 0;
      this.lost = 0;
      this.pr = null; // POLLRATE capture { state: armed|capture|dump, want, d: ticks[], lastUs, pending }
      this.sent = []; // every line received (tests)
    }

    // ---- host side
    write(data) {
      const text = typeof data === "string" ? data : new TextDecoder().decode(data);
      for (const c of text) {
        if (c !== "\r" && c !== "\n") {
          this.rx += c;
          continue;
        }
        const line = this.rx;
        this.rx = "";
        if (!line) continue;
        if (line.length > LINE_MAX) {
          this.dropped++;
          this.emit(`ERR;cmd=RX;reason=overflow;dropped=${this.dropped}`);
          continue;
        }
        this.sent.push(line);
        this.command(line);
      }
    }
    close() {
      for (const id of [...this.timers, ...this.late]) this.sched.clearTimeout(id);
      this.timers.clear();
      this.late.clear();
      this.run = null;
      this.onLine = null;
    }
    // host port closed: the board keeps doing whatever it was doing (a run continues), lines go nowhere
    detach() {
      this.onLine = null;
    }

    // ---- test hooks
    attachDut() {
      this.o.dut = "configured";
      this.emit("DUT;state=attached");
      this.at(this.sched.now() + 200, () => {
        this.emit(`DUT;state=configured;vid=${this.o.dutVid};pid=${this.o.dutPid};speed=${this.o.dutSpeed};ifaces=1;poll=${this.dutPoll}`);
        this.emit(`DUTIF;if=0;ep=0x81;mps=8;mult=0;binterval=${this.o.dutBinterval};period_us=${this.o.dutPeriodUs};proto=report;polled=1;xy=1;buttons=1;keys=0;ids=0`);
      });
    }
    detachDut() {
      this.o.dut = "idle";
      this.emit("DUT;state=detached");
    }
    tripGuard(reason = "max_on") {
      this.trips[reason] = (this.trips[reason] || 0) + 1;
      this.emit(`ERR;cmd=GUARD;reason=${reason};trips=${this.trips[reason]}`);
    }

    // ---- internals
    tUs(ms) {
      return (ms - this.boot) * 1000;
    }
    emit(line) {
      const tag = line.split(";")[0];
      if ((this.o.dropReplies || []).includes(tag)) return;
      const delay = (this.o.replyDelayMs || {})[tag] || 0;
      const set = delay ? this.late : this.timers;
      const id = this.sched.setTimeout(() => {
        set.delete(id);
        if (this.onLine) this.onLine(line);
      }, delay);
      set.add(id);
    }
    at(ms, fn) {
      const id = this.sched.setTimeout(() => {
        this.timers.delete(id);
        fn();
      }, Math.max(0, ms - this.sched.now()));
      this.timers.add(id);
      return id;
    }
    uniform(a, b) {
      return a + (b - a) * this.rng();
    }
    dutReady() {
      return this.o.dut === "configured";
    }
    pollPeriodUs() {
      return this.dutPoll === "frame" ? (this.o.dutSpeed === "high" ? 125 : 1000) : this.o.dutPeriodUs;
    }

    state() {
      const ok = this.dutReady();
      return (
        `STATE;fw=itlubs-bench-${this.o.fw};tb_hz=200000000;ctl=3;run=${this.run ? 1 : 0};drops=0;guard_latched=${this.guardLatched};guard_crit_cyc=21;` +
        `dut=${this.o.dut};dut_vid=${ok ? this.o.dutVid : "0000"};dut_pid=${ok ? this.o.dutPid : "0000"};dut_speed=${ok ? this.o.dutSpeed : "none"};` +
        `dut_binterval=${ok ? this.o.dutBinterval : 0};dut_period_us=${ok ? this.o.dutPeriodUs : 0};dut_lost=${this.lost};dut_resync=0`
      );
    }

    command(line) {
      const [cmd, a1, a2, a3, a4] = line.split(" ").filter(Boolean);
      if (!cmd) return;
      const atol = (s) => (s === undefined ? 0 : parseInt(s, 10) || 0);
      if (cmd === "STOP") return this.stop();
      if (cmd === "STATUS") return this.emit(this.state());
      if (cmd === "SOLRUN" || cmd === "EMRUN") {
        const iv = atol(a1), du = atol(a2), n = atol(a3);
        if (iv <= 0 || iv > 60000 || du <= 0 || du >= iv || du > MAX_ON_MS - GUARD_MARGIN_MS || n <= 0 || n > 100000) return this.emit(`ERR;cmd=${cmd};reason=args`);
        return this.startSensor(iv, du, n);
      }
      if (cmd === "CLICKCH") {
        const c = a1 && a1 !== "off" ? parseClick(a1, a2, a3) : null;
        if (!a1 || (a1 !== "off" && !c) || a4 || (a1 === "off" && a2)) return this.emit("ERR;cmd=CLICKCH;reason=args");
        if (this.run && this.run.kind === "click") return this.emit("ERR;cmd=CLICKCH;reason=busy");
        if (a1 === "off") {
          this.cfg = null;
          return this.emit("CLICKCH;target=off");
        }
        this.cfg = c;
        return this.emit(`CLICKCH;target=${c.target};wiring=${c.wiring};onset=${c.onset}`);
      }
      if (cmd === "CLICKRUN") {
        const iv = atol(a1), du = atol(a2), n = atol(a3);
        if (iv <= 0 || iv > 60000 || du <= 0 || du >= iv || n <= 0 || n > 100000 || a4) return this.emit("ERR;cmd=CLICKRUN;reason=args");
        if (!this.cfg) return this.emit("ERR;cmd=CLICKRUN;reason=unconfigured");
        return this.startClick(iv, du, n);
      }
      if (cmd === "EMOUT") {
        if (!["FWD", "REV", "OFF"].includes(a1)) return this.emit("ERR;cmd=EMOUT;reason=args");
        return this.emit(`EMOUT;state=${a1}`);
      }
      if (cmd === "DUTPOLL") {
        if (a1 !== "FRAME" && a1 !== "BINTERVAL") return this.emit("ERR;cmd=DUTPOLL;reason=args");
        this.dutPoll = a1 === "FRAME" ? "frame" : "binterval";
        return this.emit(`DUTPOLL;mode=${this.dutPoll}`);
      }
      if (cmd === "POLLRATE" && this.hasPollrate()) return this.pollrate(a1, a2);
      if (cmd === "RPTLOG") {
        this.rptLog = a1 === "ON";
        return this.emit(`RPTLOG;on=${this.rptLog ? 1 : 0}`);
      }
      if (cmd === "CLOSE" || cmd === "OPEN") {
        if (a1) return this.emit(`ERR;cmd=${cmd};reason=args`);
        return this.emit(`ACT;on=${cmd === "CLOSE" ? 1 : 0};t_us=${f3(this.tUs(this.sched.now()))}`);
      }
      if (cmd === "PULSE") {
        const ms = atol(a1);
        if (ms <= 0 || ms > 5000) return this.emit("ERR;cmd=PULSE;reason=hold_ms");
        const t = this.sched.now();
        this.emit(`ACT;on=1;t_us=${f3(this.tUs(t))}`);
        this.at(t + ms, () => this.emit(`ACT;on=0;t_us=${f3(this.tUs(t + ms))}`));
        return;
      }
      this.emit(`ERR;cmd=${cmd};reason=unknown`);
    }

    stop() {
      for (const id of this.timers) this.sched.clearTimeout(id);
      this.timers.clear();
      this.pr = null; // STOP discards a POLLRATE capture or dump
      const r = this.run;
      this.run = null;
      const t = f3(this.tUs(this.sched.now()));
      if (r && r.solOn) this.emit(`SOL;n=${Math.min(r.index, 255)};on=0;t_us=${t}`);
      this.emit(`ACT;on=0;t_us=${t}`); // port_stop_board opens the closer
      this.emit("STOPPED");
    }

    finish(r, t) {
      this.at(t, () => {
        if (this.run !== r) return;
        this.run = null;
        this.emit(`DONE;count=${r.count};capture=board-host`);
        if (this.pr && this.pr.state === "dump") this.prDump(); // held while the run was active
      });
    }

    // ---- POLLRATE (src/pollrate.c)
    hasPollrate() {
      const m = /^(\d+)\.(\d+)\.(\d+)/.exec(this.o.fw);
      return !!m && Number(m[1]) === 0 && Number(m[2]) === 11 && Number(m[3]) >= 1;
    }
    pollrate(a1, a2) {
      if (a1 === "OFF" && a2 === undefined) {
        const pr = this.pr;
        if (pr && (pr.state === "armed" || pr.state === "capture")) {
          pr.state = "dump";
          this.emit("POLLRATE;state=dumping");
          if (!this.run) this.prDump();
          return;
        }
        if (pr && pr.state === "dump" && pr.hold) {
          pr.hold = false; // the simulated strokes are already in: print them now
          this.emit("POLLRATE;state=dumping");
          if (!this.run) this.prDump();
          return;
        }
        return this.emit(`POLLRATE;state=${pr && pr.state === "dump" ? "dumping" : "idle"}`);
      }
      const n = a1 !== undefined && /^\d+$/.test(a1) ? parseInt(a1, 10) : NaN;
      if (!(n >= 10 && n <= 4000) || a2 !== undefined) return this.emit("ERR;cmd=POLLRATE;reason=args");
      if (!this.dutReady()) return this.emit("ERR;cmd=POLLRATE;reason=nodut");
      const pr = { state: "armed", want: n, d: [], lastUs: 0 };
      this.pr = pr;
      this.emit(`POLLRATE;state=armed;n=${n}`);
      // nobody started a run a moment later: a person is moving the mouse by hand
      this.at(this.sched.now() + 300, () => this.pr === pr && pr.state === "armed" && !this.run && this.prUser(pr));
    }
    // one report interval (µs) at the current poll period
    reportIntervalUs() {
      const p = this.pollPeriodUs();
      const j = this.o.pollJitterUs ?? p * 0.004 + 0.3;
      const k = this.rng() < this.o.pollMissRate ? 2 : 1;
      return k * p + (this.uniform(-j, j) + this.uniform(-j, j)) / 2;
    }
    // a report at tUs (board clock) while a capture may be running
    prAdd(pr, tUs) {
      if (this.pr !== pr) return;
      if (pr.state === "armed") {
        pr.state = "capture";
        pr.lastUs = tUs;
        return;
      }
      if (pr.state !== "capture") return;
      pr.d.push(Math.max(1, Math.round((tUs - pr.lastUs) * 200))); // TIM2 ticks, 200 MHz
      pr.lastUs = tUs;
      if (pr.d.length >= pr.want) {
        pr.state = "dump";
        if (!this.run && !pr.hold) this.prDump();
      }
    }
    // a burst of reports from tUs: one solenoid push moves the sensor for a few ms
    prBurst(tUs) {
      const pr = this.pr;
      if (!pr || (pr.state !== "armed" && pr.state !== "capture") || !this.dutReady()) return;
      const end = tUs + this.uniform(8000, 20000);
      for (let t = tUs; t < end && this.pr === pr && pr.state !== "dump"; t += this.reportIntervalUs()) this.prAdd(pr, t);
    }
    // stand-alone: strokes of 0.4-1.2 s with 80-400 ms pauses until the capture is full; the dump comes after the
    // simulated time, capped at pollStandaloneMs so the page tests stay quick
    prUser(pr) {
      let t = this.tUs(this.sched.now());
      const t0 = t;
      pr.hold = true;
      while (pr.state !== "dump") {
        const end = t + this.uniform(400e3, 1200e3);
        for (; t < end && pr.state !== "dump"; t += this.reportIntervalUs()) this.prAdd(pr, t);
        t += this.uniform(80e3, 400e3);
      }
      // delivered later, as if the strokes took that long
      const ms = Math.min((t - t0) / 1000, this.o.pollStandaloneMs);
      this.at(this.sched.now() + ms, () => {
        if (this.pr !== pr) return;
        pr.hold = false;
        if (!this.run) this.prDump();
      });
    }
    prDump() {
      const pr = this.pr;
      if (!pr) return;
      const n = Math.min(pr.d.length, pr.want);
      for (let i = 0; i < n; i += 20) this.emit(`PRD;i=${i};d=${pr.d.slice(i, Math.min(n, i + 20)).join(",")}`);
      this.emit(`POLLRATE;state=done;n=${n};want=${pr.want};skipped=0;if=0;tb_hz=200000000`);
      this.pr = null;
    }

    // DUTRATE once a second while a run keeps the DUT reporting
    rate(r) {
      const tick = () => {
        if (this.run !== r) return;
        if (this.dutReady()) {
          const p = this.pollPeriodUs();
          this.emit(`DUTRATE;if=0;n=${Math.round(1e6 / p / 4)};mean_us=${f3(p + this.uniform(-0.05, 0.05))};min_us=${p - 1};max_us=${p + 1};period_us=${this.o.dutPeriodUs}`);
        }
        this.at(this.sched.now() + 1000, tick);
      };
      this.at(this.sched.now() + 1000, tick);
    }

    // latency of a DUT report after an onset: MCU work + wait for the next poll. The wait is U(0, period) of the
    // configured DUT polling (DUTPOLL: bInterval or every (micro)frame), so the page's latency-derived
    // 실 폴링레이트 (sqrt(12) * std) comes out near that rate; latencyJitterUs is the small extra MCU jitter.
    reportDelayUs(extra = 0) {
      return 180 + extra + this.uniform(0, this.pollPeriodUs()) + this.uniform(0, this.o.latencyJitterUs);
    }

    startClick(iv, du, n) {
      const c = this.cfg;
      const r = { kind: "click", count: n, index: 0, interval: iv, hold: du };
      this.run = r;
      const mode = c.kind === "k" ? "key" : "click";
      this.emit(`RUN;mode=${mode};actuator=closer;interval_ms=${iv};duration_ms=${du};count=${n};target=${c.target};wiring=${c.wiring};onset=${c.onset};capture=board-host`);
      this.rate(r);
      const first = this.sched.now() + 10;
      const cycle = (T) => {
        if (this.run !== r) return;
        if (r.index >= n) return;
        r.index++;
        const i = r.index;
        this.clickPhase(r, c, i, "press", T, du);
        this.clickPhase(r, c, i, "release", T + du, iv - du);
        if (du >= MAX_ON_MS) this.at(T + MAX_ON_MS, () => this.run === r && (this.guardLatched = 1, this.tripGuard("max_on")));
        if (i < n) this.at(T + iv, () => cycle(T + iv));
        else this.finish(r, T + iv);
      };
      this.at(first, () => cycle(first));
    }

    // one window: command at T (ms), window length win (ms)
    clickPhase(r, c, i, edge, T, win) {
      const press = edge === "press";
      const act = c.onset === "act" || (c.wiring === "matrix" && !press);
      // SENSE node level after the edge: gnd/matrix nodes go low when closed, vcc nodes high
      const closedLow = c.wiring !== "vcc";
      const nodeLow = press ? closedLow : !closedLow;
      // closer command -> SENSE edge: ~0.67 us (simulation); matrix press: first scan of the row (0..1 ms)
      const senseUs = c.wiring === "matrix" && press ? this.uniform(5, 1000) : 0.55 + this.uniform(0, 0.3);
      const actUs = this.tUs(T);
      const senseSeen = !(c.wiring === "matrix" && !press);
      const onsetUs = act ? actUs : actUs + senseUs;
      const timeout = this.rng() < this.o.flagRate || !this.dutReady();
      const lat = this.reportDelayUs(press ? 0 : 60);
      const winUs = win * 1000;
      const matched = !timeout && onsetUs - actUs + lat < winUs;
      this.at(T, () => {
        if (this.run !== r) return;
        this.emit(`ACT;on=${press ? 1 : 0};t_us=${f3(actUs)}`);
        if (senseSeen) this.at(T + senseUs / 1000, () => this.run === r && this.emit(`EV;src=sense;node=${nodeLow ? "low" : "high"};t_us=${f3(actUs + senseUs)}`));
      });
      const target = `target=${c.target}`;
      const onsetName = act ? "act" : "sense";
      if (matched) {
        const tr = onsetUs + lat;
        this.at(this.boot + tr / 1000, () => {
          if (this.run !== r) return;
          this.emit(`RES;${i},${Math.round(tr - onsetUs)},0;edge=${edge};onset=${onsetName};onset_us=${f3(onsetUs - actUs)};total_us=${f3(tr - actUs)};${target}`);
        });
      } else {
        const flag = this.dutReady() ? 2 : 3;
        this.at(T + win, () => {
          if (this.run !== r) return;
          this.emit(`RES;${i},0,${flag};edge=${edge};onset=${onsetName};onset_us=${f3(onsetUs - actUs)};total_us=-1.000;${target}`);
        });
      }
    }

    startSensor(iv, du, n) {
      if (this.run && this.run.kind === "click") this.emit(`ACT;on=0;t_us=${f3(this.tUs(this.sched.now()))}`);
      const r = { kind: "sensor", count: n, index: 0, interval: iv, duration: du, solOn: false };
      this.run = r;
      this.emit(`RUN;mode=mouse-move-latch;actuator=solenoid;interval_ms=${iv};duration_ms=${du};count=${n};capture=board-host`);
      this.rate(r);
      const first = this.sched.now() + 10;
      const cycle = (T) => {
        if (this.run !== r || r.index >= n) return;
        r.index++;
        const i = r.index;
        const cmdUs = this.tUs(T);
        const driveUs = 0.8 + this.uniform(0, 0.6); // gate -> drain SW low
        // plate travel + sensor detection: a few ms, always inside the window
        const mechUs = Math.min(iv * 1000 * 0.6, 4000 + this.uniform(0, 3000));
        const motionUs = cmdUs + driveUs + mechUs;
        const timeout = this.rng() < this.o.flagRate || !this.dutReady();
        const lat = this.reportDelayUs();
        const reportUs = motionUs + lat;
        this.at(T, () => {
          if (this.run !== r) return;
          r.solOn = true;
          this.emit(`SOL;n=${Math.min(i, 255)};on=1;t_us=${f3(cmdUs)}`);
        });
        this.at(T + driveUs / 1000, () => this.run === r && this.emit(`EV;src=sol;node=low;t_us=${f3(cmdUs + driveUs)}`));
        this.at(this.boot + motionUs / 1000, () => this.run === r && this.emit(`EV;src=motion;node=low;t_us=${f3(motionUs)}`));
        const tail = `drive=sense;drive_us=${f3(driveUs)}`;
        if (!timeout && reportUs < cmdUs + iv * 1000) {
          this.at(this.boot + reportUs / 1000, () => {
            if (this.run !== r) return;
            this.prBurst(reportUs);
            this.emit(`RES;${i},${Math.round(lat)},0;motion_us=${f3(mechUs)};total_us=${f3(reportUs - cmdUs - driveUs)};${tail}`);
            this.at(this.boot + (reportUs + 300) / 1000, () => this.run === r && this.emit(`EV;src=motion;node=high;t_us=${f3(reportUs + 300)}`));
          });
        } else {
          const flag = this.dutReady() ? 2 : 3;
          this.at(T + iv, () => this.run === r && this.emit(`RES;${i},0,${flag};motion_us=${f3(mechUs)};total_us=-1.000;${tail}`));
        }
        this.at(T + du, () => {
          if (this.run !== r) return;
          r.solOn = false;
          this.emit(`SOL;n=${Math.min(i, 255)};on=0;t_us=${f3(this.tUs(T + du))}`);
          this.emit(`EV;src=sol;node=high;t_us=${f3(this.tUs(T + du) + 2)}`);
        });
        if (i < n) this.at(T + iv, () => cycle(T + iv));
        else this.finish(r, T + iv);
      };
      this.at(first, () => cycle(first));
    }
  }

  // ctl.c click_cfg_parse
  function parseClick(tg, wiring, onset) {
    if (!tg || (tg[0] !== "b" && tg[0] !== "k") || !tg[1]) return null;
    const body = tg.slice(1);
    const v = /^0x[0-9a-f]+$/i.test(body) ? parseInt(body, 16) : /^\d+$/.test(body) ? parseInt(body, 10) : NaN;
    if (!Number.isFinite(v) || (tg[0] === "b" && (v < 1 || v > 32)) || (tg[0] === "k" && (v < 4 || v > 255))) return null;
    const w = wiring === undefined ? "gnd" : wiring;
    if (!["gnd", "vcc", "matrix"].includes(w)) return null;
    if (onset !== undefined && onset !== "sense" && onset !== "act") return null;
    return { kind: tg[0], target: `${tg[0]}${v}`, wiring: w, onset: onset === "act" ? "act" : "sense" };
  }

  // manual clock for unit tests: advance(ms) runs every timer due, in time order
  function manualScheduler(start = 0) {
    let now = start;
    let seq = 0;
    const q = new Map();
    return {
      now: () => now,
      setTimeout(fn, ms) {
        const id = ++seq;
        q.set(id, { t: now + Math.max(0, ms || 0), fn, id });
        return id;
      },
      clearTimeout(id) {
        q.delete(id);
      },
      advance(ms) {
        const end = now + ms;
        for (;;) {
          let next = null;
          for (const e of q.values()) if (e.t <= end && (!next || e.t < next.t || (e.t === next.t && e.id < next.id))) next = e;
          if (!next) break;
          q.delete(next.id);
          now = Math.max(now, next.t);
          next.fn();
        }
        now = end;
      },
      pending: () => q.size,
    };
  }

  return { MockBoard, manualScheduler, parseClick };
});
