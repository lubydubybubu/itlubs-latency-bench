/* Virtual itlubs-bench v0.9 board ("가상 보드") for the page and its tests.
 *
 * It speaks the firmware's line protocol, built from the real format strings (firmware/h743/src/ctl.c,
 * main.c, usbh.c, guard.c; expected lines in test/test_ctl.c), with the firmware's argument checks:
 *   STATUS -> STATE;fw=itlubs-bench-0.11.3;...  (0.11.2+: dut_hb, dut_report_period_us and the diagnostics fields)
 *   CLICKCH <b<n>|k<usage>|off> [gnd|vcc|matrix] [sense|act] -> CLICKCH;target=..;wiring=..;onset=..  | ERR;cmd=CLICKCH;reason=args|busy
 *   CLICKRUN <interval> <hold> <count> -> RUN;mode=click|key;... ACT/EV lines, RES per edge, DONE  | ERR;cmd=CLICKRUN;reason=args|unconfigured
 *   SOLRUN (EMRUN) <interval> <duration> <count> -> RUN;mode=mouse-move-latch;... SOL/EV lines, RES, DONE  | ERR;cmd=SOLRUN;reason=args
 *   POLLRATE <n>|OFF (fw 0.11.1+, src/pollrate.c) -> POLLRATE;state=armed;n=..  then PRD;i=..;d=<ticks>,.. lines and
 *     POLLRATE;state=done;...  | ERR;cmd=POLLRATE;reason=args|nodut  (fw 0.11.0: reason=unknown)
 *     Report streams: every poll period (DUTPOLL, dutPeriodUs) plus timestamp jitter (pollJitterUs) and an
 *     occasional poll with nothing to send (pollMissRate: that interval is two periods). A stand-alone capture
 *     simulates a user moving the mouse in strokes with idle gaps between them; during SOLRUN each solenoid push
 *     makes one short burst of reports. The dump waits while a run is active, STOP discards the capture.
 *   MCAP <ms>|OFF (fw 0.11.7+, src/mcap.c, include/mcap.h) -> MCAP;state=armed;..  then, after a simulated hand
 *     movement (strokes of reports at the DUT's report interval, pauses, some zero-motion reports, a button press),
 *     MCAP;state=capture, packed MCD lines (the firmware's encoding) and MCAP;state=done  | ERR;cmd=MCAP;reason=
 *     args|busy|nodut. Runs and POLLRATE are refused (busy) while it is busy; STOP discards it.
 *   STIM [OFF|FIXED | RAND a b c d [seed] | AB|ABX block a b c d [seed]] (fw 0.11.3+, src/stim.c): same parsing,
 *     clamp, one-shot arming, STOP disarm and busy rule; the same splitmix64 / xorshift64* draws in the same order,
 *     so a seed replays the firmware's schedule. RES lines get ;stim=;blk=;iv_us=;hold_us=;phase_us=;dt_us=, RUN and
 *     DONE the stim / seed fields. Older fw: ERR;cmd=STIM;reason=unknown and no suffixes.
 *   DUTINFO (fw 0.11.9+; 0.11.10: serial=present|none; 0.11.11: no product that repeats the serial) -> DUTDESC / DUTRAW... / DUTINFO;state=done (also sent after attachDut) | ERR;cmd=DUTINFO;reason=args|nodut|busy
 *   DUTPOLL FRAME|BINTERVAL, RPTLOG ON|OFF, EMOUT, CLOSE, OPEN, PULSE, STOP -> STOPPED, unknown -> ERR;cmd=X;reason=unknown
 *   Closer limits and fail-safe stops (fw 0.11.5+, src/ctl.c, hardware/README.md 4.1):
 *     CLOSERLIM [SWITCH|HALL|<max_ms> <duty_pct>] -> CLOSERLIM;profile=;max_ms=;duty_pct=  | ERR;cmd=CLOSERLIM;reason=args|busy
 *     HEARTBEAT [<ms 2000..60000>] -> HEARTBEAT;ms=  | ERR;cmd=HEARTBEAT;reason=args
 *     CLICKRUN checks click_limits (hold <= max_ms, hold/interval and the RAND range mean <= duty) -> reason=hold|duty;
 *     PULSE 1..max_ms (reason=hold_ms;max_ms=), CLOSE = PULSE max_ms, busy during a run, reason=duty;wait_ms= from the
 *     rolling duty credit (refills duty x elapsed, drains while closed, capped at one worst-case closure); a run cycle
 *     without credit waits (STATE closer_waits).
 *     Fail-safe: ERR;cmd=FAILSAFE;reason=<why> then STOPPED, after a STOP-like stop: heartbeat (no byte from the host
 *     for hb_ms while a run or closure is active), port (detach() while active: DTR drop), usb (usbDrop()), dut
 *     (detachDut() during a run that had the DUT), guard (tripGuard() while active). Lines the host cannot take yet
 *     are held and sent first when it attaches again. STATE gets the 0.11.5 tail (closer_lim ... reset=).
 *   Solenoid limits (fw 0.11.6+, src/ctl.c run_limits / SOLLIM): SOLRUN duration <= max_ms (100) and duration/interval
 *     (RAND: the range mean, AB/ABX: both) <= duty_pct (20), else ERR;cmd=SOLRUN;reason=hold|duty;max_ms=;duty_pct=;
 *     SOLLIM [DEFAULT|<max_ms 1..100> <duty_pct 1..20>] -> SOLLIM;profile=default|custom;max_ms=;duty_pct=  |
 *     ERR;cmd=SOLLIM;reason=args|busy. STATE ends with ;sol_lim=;sol_max_ms=;sol_duty_pct=;sol_waits=. The firmware's
 *     per-pulse credit wait is not modelled (the page only meets it through STATE sol_waits).
 * Virtual DUTs (opts.preset, PRESETS below): 1 kHz full speed, 4 / 8 kHz high speed and high-bandwidth 16 / 24 kHz
 * (2 or 3 transactions per microframe: reports in pairs / triples ~18 µs apart, latency U(0, 125 µs)).
 * opts.detect = a "benchmark-detecting" DUT: after DETECT_RUN cycles with the same whole-ms interval and hold it
 * answers faster and tighter (as if it switched to a faster mode); randomized cycles never trigger it.
 * opts.slide (fw 0.11.8+, default true) = the sensor jig's slide-start contact on J21: sensor runs emit EV;src=slide and
 *   the RES slide / slide_us / e2e_us / wake_us fields (wake = sensor wake + frame, or the wait for the DUT's own report
 *   tick with motionSync); false = no contact (slide=none, -1).
 * opts.motionSync = a DUT whose MOTION edge is timed to its own report (motion sync / frame sync): sensor runs then see
 * a near-constant MOTION -> report wait (40 ± 15 µs) instead of U(0, period), so the 실 폴링레이트 reads far above
 * the polling rate (the page flags it: docs/firmware-behavior-notes.md). Click runs are unchanged.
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
  // closer limits (include/ctl.h): SWITCH 498 ms / 50 %, HALL 20 ms / 10 %; worst physical closure = hold + 2 ms + 20 µs
  const CLOSER_PROFILES = { switch: [498, 50], hall: [20, 10] };
  const CLOSER_SLACK_MS = GUARD_MARGIN_MS + 0.02;
  const HB_MS = 10000, HB_MIN_MS = 2000, HB_MAX_MS = 60000; // CTL_HB_MS, CTL_HB_MIN_MS, CTL_HB_MAX_MS
  // ctl.c arg_u32: plain decimal digits only, at most 10 of them, <= max
  function argU32(a, max) {
    if (!a || !/^\d{1,10}$/.test(a)) return null;
    const v = Number(a);
    return v <= max ? v : null;
  }

  // virtual DUTs: descriptor values the board would report (DUTIF / STATE)
  const PRESETS = {
    "fs-1k": { label: "1 kHz (full speed)", dutSpeed: "full", dutBinterval: 1, dutPeriodUs: 1000, dutHb: 1, dutMps: 8 },
    "hs-4k": { label: "4 kHz (high speed, bInterval 2)", dutSpeed: "high", dutBinterval: 2, dutPeriodUs: 250, dutHb: 1, dutMps: 16 },
    "hs-8k": { label: "8 kHz (high speed)", dutSpeed: "high", dutBinterval: 1, dutPeriodUs: 125, dutHb: 1, dutMps: 16 },
    "hs-hb2": { label: "16 kHz 고대역 2× (high speed, mult 1)", dutSpeed: "high", dutBinterval: 1, dutPeriodUs: 62.5, dutHb: 2, dutMps: 1024 },
    "hs-hb3": { label: "24 kHz 고대역 3× (high speed, mult 2)", dutSpeed: "high", dutBinterval: 1, dutPeriodUs: 125 / 3, dutHb: 3, dutMps: 1024 },
  };
  const HB_GAP_US = 18; // one 1024-byte transaction + re-arm inside a microframe (PR #18 error budget)
  const DETECT_RUN = 8; // benchmark-detecting DUT: identical whole-ms cycles before it "notices"

  // usbh_fmt_us: µs with up to 3 decimals (truncated), no trailing zeros (62.5, 41.666, 1000)
  function fmtUs(us) {
    const t = Math.floor(us * 1000 + 1e-6) / 1000;
    return String(t);
  }

  // ---- STIM (src/stim.c): parsing, clamp and the seeded draws, bit for bit
  const STIM_HOLD_MAX_MS = MAX_ON_MS - GUARD_MARGIN_MS;
  const STIM_IV_MAX_MS = 60000;
  const STIM_PHASE_MAX_US = 999;
  const STIM_BLOCK_MAX = 100000;
  const M64 = (1n << 64n) - 1n;
  function parseU32(s, base) {
    if (!s || s[0] === "-" || s[0] === "+") return null;
    const ok = base === 10 ? /^\d+$/.test(s) : /^(0x[0-9a-f]+|0[0-7]*|[1-9]\d*)$/i.test(s);
    if (!ok) return null;
    const v = /^0x/i.test(s) ? parseInt(s, 16) : base === 0 && /^0\d/.test(s) ? parseInt(s, 8) : parseInt(s, 10);
    return v <= 0xffffffff ? v : null;
  }
  function stimParse(args) {
    const c = { mode: "fixed", block: 0, ivMin: 0, ivMax: 0, holdMin: 0, holdMax: 0, seed: 0, seedGiven: false, clamped: 0 };
    if (!args.length) return null;
    if (args[0] === "OFF" || args[0] === "FIXED") return args.length === 1 ? c : null;
    let i = 1;
    if (args[0] === "RAND") c.mode = "rand";
    else if (args[0] === "AB" || args[0] === "ABX") {
      c.mode = args[0].toLowerCase();
      c.block = parseU32(args[1], 10);
      if (args.length < 2 || c.block === null || c.block < 1) return null;
      i = 2;
    } else return null;
    if (args.length !== i + 4 && args.length !== i + 5) return null;
    const v = args.slice(i, i + 4).map((a) => parseU32(a, 10));
    if (v.some((x) => x === null)) return null;
    [c.ivMin, c.ivMax, c.holdMin, c.holdMax] = v;
    if (c.ivMin < 1 || c.holdMin < 1 || c.ivMin > c.ivMax || c.holdMin > c.holdMax) return null;
    if (args.length === i + 5) {
      const sd = parseU32(args[i + 4], 0);
      if (sd === null) return null;
      c.seed = sd;
      c.seedGiven = true;
    }
    let hmin = c.holdMin, hmax = c.holdMax, imin = c.ivMin, imax = c.ivMax, blk = c.block;
    hmin = Math.min(Math.max(hmin, 1), STIM_HOLD_MAX_MS);
    hmax = Math.min(hmax, STIM_HOLD_MAX_MS);
    imin = Math.min(imin, STIM_IV_MAX_MS);
    imax = Math.min(imax, STIM_IV_MAX_MS);
    if (hmin > hmax) hmin = hmax;
    if (imin <= hmax) imin = hmax + 1;
    if (imin > imax) imax = imin;
    if (c.mode !== "rand" && blk > STIM_BLOCK_MAX) blk = STIM_BLOCK_MAX;
    if (hmin !== c.holdMin || hmax !== c.holdMax || imin !== c.ivMin || imax !== c.ivMax || blk !== c.block) c.clamped = 1;
    Object.assign(c, { holdMin: hmin, holdMax: hmax, ivMin: imin, ivMax: imax, block: blk });
    return c;
  }
  function splitmix64(x) {
    x = (BigInt(x) + 0x9e3779b97f4a7c15n) & M64;
    x = ((x ^ (x >> 30n)) * 0xbf58476d1ce4e5b9n) & M64;
    x = ((x ^ (x >> 27n)) * 0x94d049bb133111ebn) & M64;
    return x ^ (x >> 31n);
  }
  class StimRng {
    constructor(seed) {
      this.s = splitmix64(seed >>> 0) || 0x9e3779b97f4a7c15n;
    }
    u32() {
      let x = this.s;
      x ^= x >> 12n;
      x = (x ^ (x << 25n)) & M64;
      x ^= x >> 27n;
      this.s = x;
      return Number(((x * 0x2545f4914f6cdd1dn) & M64) >> 32n);
    }
    // Lemire's unbiased range (stim_range)
    range(lo, hi) {
      const span = hi - lo + 1;
      for (;;) {
        const x = this.u32();
        if (span > 0xffffffff) return x;
        const m = BigInt(x) * BigInt(span);
        const l = Number(m & 0xffffffffn);
        if (l < span) {
          const t = (0x100000000 - span) % span;
          if (l < t) continue;
        }
        return lo + Number(m >> 32n);
      }
    }
  }
  // stim_start / stim_next: plan of cycle index (1-based) -> { rnd, blk, ivUs, holdUs, phaseUs }
  function stimPlanner(c, ivMs, holdMs, seed) {
    const g = new StimRng(seed);
    const fixedIv = Math.min(ivMs, STIM_IV_MAX_MS) * 1000, fixedHold = Math.min(holdMs, STIM_IV_MAX_MS) * 1000;
    const phase0 = c.mode !== "fixed" ? g.range(0, STIM_PHASE_MAX_US) : 0;
    let bFirst = 0;
    const ab = c.mode === "ab" || c.mode === "abx";
    return {
      phase0,
      next(index) {
        const o = { rnd: 0, blk: 0, ivUs: 0, holdUs: 0, phaseUs: 0 };
        if (ab && c.block) {
          o.blk = Math.floor((index - 1) / c.block);
          if ((index - 1) % c.block === 0 && !(o.blk & 1)) bFirst = g.range(0, 1);
          o.rnd = (o.blk & 1) ^ bFirst;
        }
        if (c.mode === "rand") o.rnd = 1;
        if (!o.rnd) {
          o.ivUs = fixedIv;
          o.holdUs = fixedHold;
          if (c.mode === "ab") o.phaseUs = g.range(0, STIM_PHASE_MAX_US);
          return o;
        }
        o.ivUs = g.range(c.ivMin * 1000, c.ivMax * 1000);
        o.holdUs = g.range(c.holdMin * 1000, c.holdMax * 1000);
        o.phaseUs = g.range(0, STIM_PHASE_MAX_US);
        return o;
      },
    };
  }
  // include/ctl.h CTL_SOL_MAX_MS / CTL_SOL_DUTY_PCT (0.11.6)
  const SOL_DEFAULT = { prof: "default", maxMs: 100, duty: 20 };
  // include/mcap.h packed sample: flags, uvarint dt, [zigzag dx, dy], [buttons], [zigzag wheel]
  function mcapPack(s, withBtn) {
    const uv = (v, o) => {
      while (v >= 0x80) {
        o.push((v & 0x7f) | 0x80);
        v = Math.floor(v / 128);
      }
      o.push(v);
    };
    const zz = (v) => (v < 0 ? -2 * v - 1 : 2 * v);
    let f = s.flags & 0x03;
    if (withBtn) f |= 0x04;
    if (s.wheel) f |= 0x08;
    if (s.dx || s.dy) f |= 0x10;
    const o = [f];
    uv(s.dt, o);
    if (f & 0x10) {
      uv(zz(s.dx), o);
      uv(zz(s.dy), o);
    }
    if (f & 0x04) o.push(s.buttons & 0xff);
    if (f & 0x08) uv(zz(s.wheel), o);
    return o;
  }
  const B64C = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  function base64(bytes) {
    let s = "";
    for (let i = 0; i < bytes.length; i += 3) {
      const v = (bytes[i] << 16) | ((bytes[i + 1] || 0) << 8) | (bytes[i + 2] || 0);
      s += B64C[(v >> 18) & 63] + B64C[(v >> 12) & 63] + (i + 1 < bytes.length ? B64C[(v >> 6) & 63] : "=") + (i + 2 < bytes.length ? B64C[v & 63] : "=");
    }
    return s;
  }

  const hex8 = (n) => `0x${(n >>> 0).toString(16).padStart(8, "0")}`;

  class MockBoard {
    constructor(opts = {}) {
      const preset = PRESETS[opts.preset] || {};
      this.o = {
        fw: "0.11.11",
        reset: "por", // STATE reset= (0.11.5+)
        linkFailsafe: true, // 0.11.5+: detach() while a run or closure is active = DTR drop -> FAILSAFE port
        seed: 1,
        dut: "configured", // STATE dut=: off | idle | enum | configured | error
        dutVid: "1209",
        dutPid: "7d00",
        dutSpeed: "full",
        dutBinterval: 1,
        dutPeriodUs: 1000, // report period polled for (svc / hb)
        dutHb: 1, // transactions per service interval (high-bandwidth: 2 or 3); "unsupported" also allowed
        dutMps: 8,
        dutProduct: "Virtual Mouse", // fw 0.11.9+ DUTDESC product string (iProduct); "" = the device has none
        dutBcd: "0105", // DUTDESC bcd_dev (4 hex digits)
        dutSerial: "", // the device's serial number string (iSerialNumber 3); "" = none. fw 0.11.10+ sends serial=present,
        // fw 0.11.9 sent its UTF-16LE hex (what the page must never keep)
        dutProductIsSerial: false, // iProduct = iSerialNumber: 0.11.9 firmware without the PR #43 fix sent the serial as the product
        detect: false, // benchmark-detecting DUT (see DETECT_RUN)
        motionSync: false, // sensor runs: MOTION edge phase-locked to the report (see the header)
        slide: true, // fw 0.11.8+: the jig's slide-start contact is wired to J21 (EV;src=slide, RES slide fields); false = slide=none; "ambiguous" = slide=ambiguous on every row (contact signal uncertain)
        flagRate: 0.04, // share of windows that time out (flag 2)
        replyDelayMs: {}, // tests: { CLICKCH: 800 } delivers lines with that tag late (already sent, STOP cannot recall them)
        dropReplies: [], // tests: ["RUN"] loses lines with that tag on the way (the board still does the work)
        pollJitterUs: null, // report timestamp jitter (µs, ~ uniform ±); null = 0.4 % of the period + 0.3 µs
        pollMissRate: 0.01, // share of polls with nothing new to send (that interval is two periods)
        latencyJitterUs: 4, // extra MCU jitter on top of the U(0, poll period) wait (µs, uniform 0..x)
        pollStandaloneMs: 1200, // stand-alone capture: deliver the dump after at most this long (a test double)
        mcapDeliverMs: 1500, // MCAP: deliver the stream after at most this long (a test double)
        mcapHoldLines: 0, // tests: MCD lines (by order) the "host" never receives: the page must count them as missing
        mcapDrop: 0, // tests: samples the board reports as dropped (ring full) in its done line, flagged on one sample
        mcapCutTail: 0, // tests: the last MCD lines the "host" never receives (lost tail; the done line still arrives)
        dutComposite: "", // "kbd-first" | "mouse-first": a composite DUT with a 1 ms keyboard interface next to the mouse
        ...preset,
        ...opts,
      };
      delete this.o.label;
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
      this.mc = null; // MCAP capture { ms }
      this.sent = []; // every line received (tests)
      this.stim = null; // armed STIM config (one-shot), null = fixed
      this.hbSlot = 0;
      // 0.11.5 closer limiter and fail-safe state (src/ctl.c cl / fs)
      this.cl = { prof: "switch", maxMs: 498, duty: 50, credit: 498 + CLOSER_SLACK_MS, t: this.sched.now(), on: false, cutAt: 0, waits: 0, rel: null };
      this.fs = { hbMs: HB_MS, hbT: this.sched.now(), count: 0, last: null, dutSeen: false };
      this.held = []; // fail-safe lines not yet taken by a host (sent first on attach)
      this.sl = { ...SOL_DEFAULT, waits: 0 }; // 0.11.6 solenoid limits (src/ctl.c sl)
    }

    // ---- 0.11.5 closer limits
    hasCloser() {
      return this.fwPatch() >= 5;
    }
    hasSol() {
      return this.fwPatch() >= 6;
    }
    sollimCmd(args) {
      const c = this.sl;
      const reply = () => this.emit(`SOLLIM;profile=${c.prof};max_ms=${c.maxMs};duty_pct=${c.duty}`);
      if (!args.length) return reply();
      const def = args.length === 1 && args[0] === "DEFAULT";
      const mx = args.length === 2 ? argU32(args[0], SOL_DEFAULT.maxMs) : null, dt = args.length === 2 ? argU32(args[1], SOL_DEFAULT.duty) : null;
      if (!def && !(mx && dt)) return this.emit(`ERR;cmd=SOLLIM;reason=args;max_ms=${SOL_DEFAULT.maxMs};duty_pct=${SOL_DEFAULT.duty}`);
      if (this.run) return this.emit("ERR;cmd=SOLLIM;reason=busy");
      if (def) Object.assign(c, SOL_DEFAULT);
      else Object.assign(c, { prof: "custom", maxMs: mx, duty: dt });
      reply();
    }
    clCap() {
      return this.cl.maxMs + CLOSER_SLACK_MS;
    }
    // ctl.c cl_update: signed credit (ms of on-time), refilled at duty x elapsed and charged the physical on-time
    // since the last update: while closed, up to the release or the guard cutoff (cutAt), whichever comes first.
    // Nothing saturates it at zero; it is capped at one worst-case maximum closure.
    clUpdate(now = this.sched.now()) {
      const c = this.cl;
      if (now <= c.t) return;
      const dt = now - c.t;
      const on = c.on && c.cutAt > c.t ? Math.min(dt, Math.min(now, c.cutAt) - c.t) : 0;
      c.t = now;
      c.credit = Math.min(this.clCap(), c.credit + (dt * c.duty) / 100 - on);
    }
    // worst-case physical on-time of a closure commanded for hold ms (ctl.c cl_worst)
    clWorst(hold) {
      return Math.min(hold, this.cl.maxMs) + CLOSER_SLACK_MS;
    }
    // ms until a closure of hold ms is covered by the credit (0 = now)
    clWait(hold, now = this.sched.now()) {
      this.clUpdate(now);
      const need = this.clWorst(hold);
      return this.cl.credit >= need ? 0 : Math.ceil(((need - this.cl.credit) * 100) / this.cl.duty);
    }
    // ctl.c closer_set: the closer closes at t for hold ms (the cutoff only ever moves earlier) / opens at t; the
    // credit is charged the time it really stayed closed (OPEN, STOP, release), not the time requested
    clClose(t, hold) {
      const c = this.cl;
      this.clUpdate(t);
      const cut = t + this.clWorst(hold);
      if (!c.on || cut < c.cutAt) c.cutAt = cut;
      c.on = true;
    }
    clOpen(t) {
      this.clUpdate(t);
      this.cl.on = false;
    }
    // ctl.c run_limits for the armed STIM: null ok, else "hold" | "duty" (the closer's or, lim given, the solenoid's)
    clickLimits(iv, du, lim = this.cl) {
      const c = this.stim || { mode: "fixed" };
      const fixed = c.mode === "fixed", ab = c.mode === "ab" || c.mode === "abx";
      const { maxMs, duty } = lim;
      if ((fixed || ab) && du > maxMs) return "hold";
      if (!fixed && c.holdMax > maxMs) return "hold";
      if ((fixed || ab) && du * 100 > duty * iv) return "duty";
      if (!fixed && (c.holdMin + c.holdMax) * 100 > duty * (c.ivMin + c.ivMax)) return "duty";
      return null;
    }
    closerlimCmd(args) {
      const c = this.cl;
      const reply = () => this.emit(`CLOSERLIM;profile=${c.prof};max_ms=${c.maxMs};duty_pct=${c.duty}`);
      if (!args.length) return reply();
      const named = args.length === 1 && (args[0] === "SWITCH" || args[0] === "HALL");
      const mx = args.length === 2 ? argU32(args[0], 498) : null, dt = args.length === 2 ? argU32(args[1], 50) : null;
      const custom = !!mx && !!dt;
      if (!named && !custom) return this.emit("ERR;cmd=CLOSERLIM;reason=args;max_ms=498;duty_pct=50");
      if (this.run || c.on) return this.emit("ERR;cmd=CLOSERLIM;reason=busy");
      this.clUpdate();
      if (named) [c.maxMs, c.duty] = CLOSER_PROFILES[args[0].toLowerCase()];
      else [c.maxMs, c.duty] = [mx, dt];
      c.prof = named ? args[0].toLowerCase() : "custom";
      c.credit = Math.min(c.credit, this.clCap());
      reply();
    }
    heartbeatCmd(args) {
      if (args.length) {
        const v = args.length === 1 ? argU32(args[0], HB_MAX_MS) : null;
        if (v === null || v < HB_MIN_MS) return this.emit("ERR;cmd=HEARTBEAT;reason=args");
        this.fs.hbMs = v;
      }
      this.emit(`HEARTBEAT;ms=${this.fs.hbMs}`);
    }
    // CLOSE | OPEN | PULSE <ms> (0.11.5 closer_cmd)
    closerCmd(cmd, args) {
      const c = this.cl;
      const pulse = cmd === "PULSE", open = cmd === "OPEN";
      if (args.length > 1 || (!pulse && args.length) || (pulse && !args.length)) return this.emit(`ERR;cmd=${cmd};reason=args`);
      let ms = c.maxMs;
      if (pulse) {
        ms = argU32(args[0], 0xffffffff);
        if (!ms || ms > c.maxMs) return this.emit(`ERR;cmd=PULSE;reason=hold_ms;max_ms=${c.maxMs}`);
      }
      if (this.run) return this.emit(`ERR;cmd=${cmd};reason=busy`);
      const now = this.sched.now();
      if (open) return this.closerOpen(now);
      if (this.guardLatched) return this.emit(`ERR;cmd=${cmd};reason=guard`);
      if (c.on) this.closerOpen(now);
      const wait = this.clWait(ms, now);
      if (wait) return this.emit(`ERR;cmd=${cmd};reason=duty;wait_ms=${wait}`);
      this.clClose(now, ms);
      this.emit(`ACT;on=1;t_us=${f3(this.tUs(now))}`);
      this.activate();
      c.rel = this.at(now + ms, () => this.closerOpen(now + ms));
    }
    closerOpen(t) {
      const c = this.cl;
      if (c.rel) this.sched.clearTimeout(c.rel), this.timers.delete(c.rel);
      c.rel = null;
      if (!c.on) return;
      this.clOpen(t);
      this.emit(`ACT;on=0;t_us=${f3(this.tUs(t))}`);
    }

    // ---- 0.11.5 fail-safe stops (src/ctl.c safety_poll / link_lost)
    active() {
      return !!this.run || this.cl.on;
    }
    // something became active: the heartbeat counts from now; watch it while anything stays active
    activate() {
      if (!this.hasCloser()) return;
      const now = this.sched.now();
      if (!this.hbWatching) this.fs.hbT = now;
      if (this.hbWatching) return;
      this.hbWatching = true;
      const tick = () => {
        if (!this.active()) return void (this.hbWatching = false);
        if (this.sched.now() - this.fs.hbT > this.fs.hbMs) {
          this.hbWatching = false;
          return this.failsafe("heartbeat");
        }
        this.hbTimer = this.at(this.sched.now() + 50, tick);
      };
      this.hbTimer = this.at(now + 50, tick);
    }
    failsafe(why) {
      this.stopCore();
      this.hbWatching = false;
      this.fs.count++;
      this.fs.last = why;
      this.emitHeld(`ERR;cmd=FAILSAFE;reason=${why}`);
      this.emitHeld("STOPPED");
    }
    // a line the firmware retries until sent: held while no host is attached
    emitHeld(line) {
      if (this.onLine) this.emit(line);
      else this.held.push(line);
    }
    // a host opened the port: lines held from before go out first
    attach(fn) {
      this.onLine = fn;
      const held = this.held;
      this.held = [];
      for (const l of held) this.emit(l);
    }
    // test hooks: the CONTROL USB link drops (unplug, suspend) / the board resets (power, NRST, IWDG...)
    usbDrop() {
      this.onLine = null;
      if (this.hasCloser() && this.active()) this.failsafe("usb");
      this.rx = "";
    }
    reboot(cause = "pin") {
      for (const id of [...this.timers, ...this.late]) this.sched.clearTimeout(id);
      this.timers.clear();
      this.late.clear();
      this.run = null;
      this.stim = null;
      this.pr = null;
      this.held = [];
      this.hbWatching = false;
      this.guardLatched = 0;
      this.o.reset = cause;
      const now = this.sched.now();
      this.cl = { prof: "switch", maxMs: 498, duty: 50, credit: 498 + CLOSER_SLACK_MS, t: now, on: false, cutAt: 0, waits: 0, rel: null };
      this.fs = { hbMs: HB_MS, hbT: now, count: 0, last: null, dutSeen: false };
      this.sl = { ...SOL_DEFAULT, waits: 0 };
      this.boot = now;
    }

    // switch the virtual DUT (page: the 가상 DUT select) while no run is active
    setDut(opts) {
      if (this.run) return false;
      const preset = PRESETS[opts.preset] || {};
      Object.assign(this.o, preset, opts);
      delete this.o.label;
      return true;
    }

    // ---- host side
    write(data) {
      const text = typeof data === "string" ? data : new TextDecoder().decode(data);
      if (text.length) this.fs.hbT = this.sched.now(); // any byte from the host refreshes the heartbeat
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
    // host port closed. Up to 0.11.4 the board keeps doing whatever it was doing (a run continues), lines go nowhere;
    // 0.11.5+ sees the DTR drop: an active run or closure stops (FAILSAFE port, held for the next host), queued and
    // half-received lines are dropped. Nothing active: no line (outputs off).
    detach() {
      this.onLine = null;
      if (!this.hasCloser() || !this.o.linkFailsafe) return;
      this.rx = "";
      if (this.active()) this.failsafe("port");
    }

    // ---- test hooks
    attachDut() {
      this.o.dut = "configured";
      this.emit("DUT;state=attached");
      this.at(this.sched.now() + 200, () => {
        this.emit(`DUT;state=configured;vid=${this.o.dutVid};pid=${this.o.dutPid};speed=${this.o.dutSpeed};ifaces=${this.o.dutComposite ? 2 : 1};poll=${this.dutPoll}`);
        for (const l of this.dutifs()) this.emit(l);
        if (this.fwPatch() >= 9) for (const l of this.devinfoLines()) this.emit(l);
      });
    }
    detachDut() {
      this.o.dut = "idle";
      this.emit("DUT;state=detached");
      if (this.hasCloser() && this.run && this.fs.dutSeen) this.failsafe("dut");
    }
    tripGuard(reason = "max_on") {
      this.trips[reason] = (this.trips[reason] || 0) + 1;
      this.emit(`ERR;cmd=GUARD;reason=${reason};trips=${this.trips[reason]}`);
      if (this.hasCloser() && this.active()) this.failsafe("guard");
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
    fwPatch() {
      const m = /^0\.11\.(\d+)/.exec(this.o.fw);
      return m ? Number(m[1]) : -1;
    }
    hasStim() {
      return this.fwPatch() >= 3;
    }
    hb() {
      const h = Number(this.o.dutHb);
      return Number.isInteger(h) && h > 1 ? h : 1;
    }
    // service interval (µs): bInterval period; high-bandwidth: period x hb
    svcUs() {
      return Math.round(this.o.dutPeriodUs * this.hb());
    }
    // what the latency waits for: one service interval (all reports of a microframe go out together)
    pollPeriodUs() {
      return this.dutPoll === "frame" ? (this.o.dutSpeed === "high" ? 125 : 1000) : this.svcUs();
    }
    // report period (POLLRATE / DUTRATE)
    reportPeriodUs() {
      return this.dutPoll === "frame" && this.o.dutSpeed !== "high" ? 1000 : this.dutPoll === "frame" ? 125 / this.hb() : this.o.dutPeriodUs;
    }
    // composite DUT (dutComposite): interface number of the mouse; the keyboard (1 ms, hb 1) takes the other one
    mouseIf() {
      return this.o.dutComposite === "kbd-first" ? 1 : 0;
    }
    // STATE describes the first polled interface (src/main.c): the keyboard when it comes first
    kbdFirst() {
      return this.o.dutComposite === "kbd-first";
    }
    dutif() {
      const hb = this.o.dutHb === "unsupported" ? "unsupported" : String(this.hb());
      const mult = this.o.dutHb === "unsupported" ? 1 : this.hb() - 1;
      const n = this.mouseIf();
      if (this.fwPatch() < 2)
        return `DUTIF;if=${n};ep=0x8${n + 1};mps=${this.o.dutMps};mult=${mult};binterval=${this.o.dutBinterval};period_us=${this.o.dutPeriodUs};proto=report;polled=1;xy=1;buttons=1;keys=0;ids=0`;
      return `DUTIF;if=${n};ep=0x8${n + 1};mps=${this.o.dutMps};mult=${mult};binterval=${this.o.dutBinterval};period_us=${fmtUs(this.o.dutPeriodUs)};svc_us=${this.svcUs()};hb=${hb};proto=report;polled=1;xy=1;buttons=1;keys=0;ids=0`;
    }
    kbdif() {
      const n = this.mouseIf() ? 0 : 1;
      const bi = this.o.dutSpeed === "high" ? 4 : 1;
      return `DUTIF;if=${n};ep=0x8${n + 1};mps=8;mult=0;binterval=${bi};period_us=1000;svc_us=1000;hb=1;proto=report;polled=1;xy=0;buttons=0;keys=1;ids=0`;
    }
    // DUTINFO lines (fw 0.11.9+, src/devinfo.c): DUTDESC, raw device / configuration / report descriptors, done.
    // The descriptors are synthetic but well-formed: a 5-button mouse with 16-bit X/Y, a wheel and a vendor-defined
    // collection (plus a boot keyboard interface for a composite DUT).
    devinfoLines() {
      const hex = (a) => a.map((b) => b.toString(16).padStart(2, "0")).join("");
      const le16 = (h) => [parseInt(h.slice(2), 16), parseInt(h.slice(0, 2), 16)];
      const u16 = (t) => {
        const a = [];
        for (const ch of t) a.push(ch.charCodeAt(0) & 255, ch.charCodeAt(0) >> 8);
        return a;
      };
      const ser = this.o.dutSerial;
      const prodText = this.o.dutProductIsSerial && ser ? ser : this.o.dutProduct;
      const prod = u16(prodText);
      const iSer = ser ? 3 : 0;
      const iProd = this.o.dutProductIsSerial && ser ? 3 : prodText ? 2 : 0;
      const serField = !ser ? "none" : this.fwPatch() >= 10 ? "present" : hex(u16(ser));
      // 0.11.10: a product read from the serial's index is not sent; 0.11.11: nor one that repeats the serial under the
      // DUT string rule (firmware/h743/include/strnorm.h; this double uses a plain-text copy: trim, collapse, ASCII case)
      const norm = (t) => t.replace(/[ ]+/g, " ").trim().replace(/[A-Z]/g, (c) => c.toLowerCase());
      const repeats = !!ser && norm(ser) !== "" && (norm(prodText) === norm(ser) || (norm(ser).length >= 4 && norm(prodText).indexOf(norm(ser)) >= 0));
      const prodField = !prodText || (this.fwPatch() >= 10 && this.o.dutProductIsSerial && ser) || (this.fwPatch() >= 11 && repeats) ? "none" : hex(prod);
      const hs = this.o.dutSpeed === "high";
      const dev = [18, 1, 0x00, 0x02, 0, 0, 0, 64].concat(le16(this.o.dutVid), le16(this.o.dutPid), le16(this.o.dutBcd), [1, iProd, iSer, 1]);
      const mouse = [0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x05, 0x15, 0x00, 0x25, 0x01, 0x95, 0x05, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x03, 0x81, 0x01, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x16, 0x00, 0x80, 0x26, 0xff, 0x7f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x06, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06, 0xc0, 0xc0, 0x06, 0x00, 0xff, 0x09, 0x01, 0xa1, 0x01, 0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x08, 0x09, 0x01, 0xb1, 0x02, 0xc0];
      const kbd = [0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xc0];
      const ifs = [{ n: this.mouseIf(), rd: mouse, bi: this.o.dutBinterval, mps: this.o.dutMps }];
      if (this.o.dutComposite) ifs.push({ n: this.mouseIf() ? 0 : 1, rd: kbd, bi: hs ? 4 : 1, mps: 8 });
      ifs.sort((a, b) => a.n - b.n);
      let cfg = [];
      for (const f of ifs) cfg = cfg.concat([9, 4, f.n, 0, 1, 3, 0, 0, 0], [9, 0x21, 0x11, 0x01, 0, 1, 0x22, f.rd.length, 0], [7, 5, 0x81 + f.n, 3, f.mps & 255, f.mps >> 8, f.bi]);
      cfg = [9, 2, (cfg.length + 9) & 255, (cfg.length + 9) >> 8, ifs.length, 1, 0, 0xa0, 50].concat(cfg);
      const lines = [
        `DUTDESC;vid=${this.o.dutVid};pid=${this.o.dutPid};bcd_usb=0200;bcd_dev=${this.o.dutBcd};class=0;subclass=0;protocol=0;mps0=64;ncfg=1;i_mfr=1;i_product=${iProd};i_serial=${iSer};speed=${this.o.dutSpeed};cfg_attr=160;max_power=50;cfg_total=${cfg.length};langid=0409;product=${prodField};serial=${serField}`,
        `DUTRAW;kind=dev;len=18;off=0;hex=${hex(dev)}`,
      ];
      const chunks = (head, a) => {
        for (let off = 0; off < a.length; off += 128) lines.push(`${head};off=${off};hex=${hex(a.slice(off, off + 128))}`);
      };
      chunks(`DUTRAW;kind=cfg;len=${cfg.length};total=${cfg.length}`, cfg);
      for (const f of ifs) chunks(`DUTRAW;kind=rdesc;if=${f.n};len=${f.rd.length};adv=${f.rd.length}`, f.rd);
      lines.push(`DUTINFO;state=done;lines=${lines.length}`);
      return lines;
    }
    // DUTIF lines in interface order
    dutifs() {
      if (!this.o.dutComposite) return [this.dutif()];
      return this.kbdFirst() ? [this.kbdif(), this.dutif()] : [this.dutif(), this.kbdif()];
    }

    state() {
      const ok = this.dutReady();
      let line =
        `STATE;fw=itlubs-bench-${this.o.fw};tb_hz=200000000;ctl=3;run=${this.run ? 1 : 0};drops=0;guard_latched=${this.guardLatched};guard_crit_cyc=21;` +
        `dut=${this.o.dut};dut_vid=${ok ? this.o.dutVid : "0000"};dut_pid=${ok ? this.o.dutPid : "0000"};dut_speed=${ok ? this.o.dutSpeed : "none"};` +
        `dut_binterval=${ok ? (this.kbdFirst() ? (this.o.dutSpeed === "high" ? 4 : 1) : this.o.dutBinterval) : 0};dut_period_us=${ok ? (this.kbdFirst() ? 1000 : this.svcUs()) : 0};dut_lost=${this.lost};dut_resync=0`;
      if (this.fwPatch() >= 2) {
        const hb = !ok ? "0" : this.kbdFirst() ? "1" : this.o.dutHb === "unsupported" ? "unsupported" : String(this.hb());
        line += `;dut_hb=${hb};dut_report_period_us=${ok ? (this.kbdFirst() ? "1000" : fmtUs(this.o.dutPeriodUs)) : "0"};dut_pid_odd=0;dut_q_max=3;usbh_isr_max_cyc=900;usbh_isr_mean_cyc=310;rpt_max_cyc=1200;rptlog_skipped=0;tx_refused=0`;
      }
      if (this.hasCloser()) {
        const c = this.cl, f = this.fs;
        line += `;closer_lim=${c.prof};closer_max_ms=${c.maxMs};closer_duty_pct=${c.duty};closer_waits=${c.waits};hb_ms=${f.hbMs};failsafes=${f.count};failsafe=${f.last || "none"};reset=${this.o.reset}`;
      }
      if (this.hasSol()) line += `;sol_lim=${this.sl.prof};sol_max_ms=${this.sl.maxMs};sol_duty_pct=${this.sl.duty};sol_waits=${this.sl.waits}`;
      return line;
    }

    command(line) {
      const [cmd, a1, a2, a3, a4] = line.split(" ").filter(Boolean);
      if (!cmd) return;
      if (cmd === "STIM" && this.hasStim()) return this.stimCmd(line.split(" ").filter(Boolean).slice(1));
      const atol = (s) => (s === undefined ? 0 : parseInt(s, 10) || 0);
      if (cmd === "STOP") return this.stop();
      if (cmd === "STATUS") return this.emit(this.state());
      if (cmd === "SOLRUN" || cmd === "EMRUN") {
        const iv = atol(a1), du = atol(a2), n = atol(a3);
        if (iv <= 0 || iv > 60000 || du <= 0 || du >= iv || du > MAX_ON_MS - GUARD_MARGIN_MS || n <= 0 || n > 100000) return this.emit(`ERR;cmd=${cmd};reason=args`);
        const lim = this.hasSol() ? this.clickLimits(iv, du, this.sl) : null;
        if (!this.stimBaseOk(du) || lim) {
          if (!this.hasSol()) return this.emit(`ERR;cmd=${cmd};reason=hold`);
          return this.emit(`ERR;cmd=${cmd};reason=${lim || "hold"};max_ms=${this.sl.maxMs};duty_pct=${this.sl.duty}`);
        }
        if (this.mc) return this.emit(`ERR;cmd=${cmd};reason=busy`);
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
        const lim = this.hasCloser() ? this.clickLimits(iv, du) : null;
        if (!this.stimBaseOk(du) || lim === "hold") return this.emit("ERR;cmd=CLICKRUN;reason=hold");
        if (lim) return this.emit(`ERR;cmd=CLICKRUN;reason=duty;duty_pct=${this.cl.duty};max_ms=${this.cl.maxMs}`);
        if (this.hasCloser() && this.guardLatched) return this.emit("ERR;cmd=CLICKRUN;reason=guard");
        if (this.mc) return this.emit("ERR;cmd=CLICKRUN;reason=busy");
        return this.startClick(iv, du, n);
      }
      if (cmd === "EMOUT") {
        if (!["FWD", "REV", "OFF"].includes(a1)) return this.emit("ERR;cmd=EMOUT;reason=args");
        // 0.11.6: no EM drive during a sensor run (SOL and EM share TIM1); OFF always works.
        // Not modelled: SOLRUN reason=em_on while EM OUT is driven (the page never sends EMOUT).
        if (a1 !== "OFF" && this.hasSol() && this.run && this.run.kind === "sensor") return this.emit("ERR;cmd=EMOUT;reason=busy");
        return this.emit(`EMOUT;state=${a1}`);
      }
      if (cmd === "DUTPOLL") {
        if (a1 !== "FRAME" && a1 !== "BINTERVAL") return this.emit("ERR;cmd=DUTPOLL;reason=args");
        this.dutPoll = a1 === "FRAME" ? "frame" : "binterval";
        return this.emit(`DUTPOLL;mode=${this.dutPoll}`);
      }
      if (cmd === "MCAP" && this.fwPatch() >= 7) return this.mcap(a1, a2);
      if (cmd === "POLLRATE" && this.hasPollrate()) {
        if (this.mc && a1 !== "OFF") return this.emit("ERR;cmd=POLLRATE;reason=busy");
        return this.pollrate(a1, a2);
      }
      if (cmd === "DUTINFO" && this.fwPatch() >= 9) {
        if (a1) return this.emit("ERR;cmd=DUTINFO;reason=args");
        if (!this.dutReady()) return this.emit("ERR;cmd=DUTINFO;reason=nodut");
        if (this.run || this.mc || this.pr) return this.emit("ERR;cmd=DUTINFO;reason=busy");
        for (const l of this.devinfoLines()) this.emit(l);
        return;
      }
      if (cmd === "RPTLOG") {
        this.rptLog = a1 === "ON";
        return this.emit(`RPTLOG;on=${this.rptLog ? 1 : 0}`);
      }
      if (this.hasCloser() && (cmd === "CLOSE" || cmd === "OPEN" || cmd === "PULSE")) return this.closerCmd(cmd, line.split(" ").filter(Boolean).slice(1));
      if (cmd === "CLOSERLIM" && this.hasCloser()) return this.closerlimCmd(line.split(" ").filter(Boolean).slice(1));
      if (cmd === "SOLLIM" && this.hasSol()) return this.sollimCmd(line.split(" ").filter(Boolean).slice(1));
      if (cmd === "HEARTBEAT" && this.hasCloser()) return this.heartbeatCmd(line.split(" ").filter(Boolean).slice(1));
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

    // ---- STIM (src/ctl.c stim_reply, command "STIM")
    stimCmd(args) {
      if (!args.length) return this.stimReply(this.stim || { mode: "fixed" });
      const c = stimParse(args);
      if (!c) return this.emit("ERR;cmd=STIM;reason=args");
      // tests: a tighter interval limit than the firmware's, to see the page handle clamped=1
      if (this.o.stimIvMaxMs && c.mode !== "fixed" && c.ivMax > this.o.stimIvMaxMs) {
        c.ivMax = Math.max(c.ivMin, this.o.stimIvMaxMs);
        c.clamped = 1;
      }
      if (this.run) return this.emit("ERR;cmd=STIM;reason=busy");
      this.stim = c.mode === "fixed" ? null : c;
      this.stimReply(c);
    }
    stimReply(c) {
      if (c.mode === "fixed") return this.emit("STIM;mode=fixed");
      this.emit(
        `STIM;mode=${c.mode};block=${c.block};iv_min_ms=${c.ivMin};iv_max_ms=${c.ivMax};hold_min_ms=${c.holdMin};hold_max_ms=${c.holdMax};phase_max_us=${STIM_PHASE_MAX_US};seed=${c.seedGiven ? hex8(c.seed) : "hw"};clamped=${c.clamped}`,
      );
    }
    stimBaseOk(du) {
      return !this.stim || this.stim.mode === "rand" || du <= STIM_HOLD_MAX_MS;
    }
    // a run takes the armed STIM (one-shot): -> { c, seed, seedSrc, plan }
    takeStim(iv, du) {
      const c = this.stim || { mode: "fixed" };
      this.stim = null;
      const seed = c.mode === "fixed" ? 0 : c.seedGiven ? c.seed : Math.floor(this.rng() * 0x100000000) >>> 0;
      return { c, seed, seedSrc: c.seedGiven ? "cmd" : "hw", plan: stimPlanner(c, iv, du, seed) };
    }
    stimRunFields(st, full) {
      if (!this.hasStim()) return "";
      const c = st.c;
      if (c.mode === "fixed") return ";stim=fixed";
      if (!full) return `;stim=${c.mode};seed=${hex8(st.seed)}`;
      return `;stim=${c.mode};seed=${hex8(st.seed)};seed_src=${st.seedSrc};block=${c.block};iv_min_ms=${c.ivMin};iv_max_ms=${c.ivMax};hold_min_ms=${c.holdMin};hold_max_ms=${c.holdMax};phase_max_us=${STIM_PHASE_MAX_US};clamped=${c.clamped}`;
    }
    // RES suffix of a cycle: plan + measured onset-to-onset (dt, -1 on the first)
    resCycle(cy) {
      if (!this.hasStim()) return "";
      return `;stim=${cy.rnd ? "rand" : "fixed"};blk=${cy.blk};iv_us=${cy.ivUs};hold_us=${cy.holdUs};phase_us=${cy.phaseUs};dt_us=${cy.dtUs === null ? "-1.000" : f3(cy.dtUs)}`;
    }
    // 0.11.8 gap_us (last RES field): measured idle time before the window's actuator edge (-1 on the first cycle)
    gapTail(us) {
      return this.fwPatch() >= 8 ? `;gap_us=${us === null || us === undefined ? "-1.000" : f3(us)}` : "";
    }
    // test hook (o.lateCycles = { <cycle>: <ms> }): that cycle starts late by ms, like a stalled main loop
    lateMs(i) {
      return (this.o.lateCycles && Number(this.o.lateCycles[i])) || 0;
    }
    // benchmark-detecting DUT: after DETECT_RUN identical whole-ms cycles it answers in its fast mode
    detected(r, cy) {
      if (!this.o.detect) return false;
      const key = `${cy.dtUs === null ? "x" : Math.floor(cy.dtUs / 1000)}/${Math.floor(cy.holdUs / 1000)}`;
      r.seen = r.seen || [];
      r.seen.push(key);
      if (r.seen.length > DETECT_RUN) r.seen.shift();
      return r.seen.length === DETECT_RUN && r.seen.every((k) => k === key && !k.startsWith("x"));
    }
    // plan of the next cycle of run r, with dt from the previous onset
    cyclePlan(r, T, planned = null) {
      const p = planned || r.st.plan.next(r.index);
      const cy = { ...p, dtUs: r.lastT === null ? null : (T - r.lastT) * 1000 };
      r.lastT = T;
      cy.fast = this.detected(r, cy);
      return cy;
    }

    // everything a STOP does except the STOPPED line (ctl_stop): also the fail-safe stops
    stopCore() {
      this.stim = null; // STOP disarms STIM
      for (const id of this.timers) this.sched.clearTimeout(id);
      this.timers.clear();
      this.pr = null; // STOP discards a POLLRATE capture or dump
      this.mc = null; // ... and an MCAP capture or its stream
      const r = this.run;
      this.run = null;
      const now = this.sched.now();
      if (this.cl.on) this.clOpen(now); // the credit keeps what it had (signed), only the time really closed is charged
      this.cl.rel = null;
      this.hbWatching = false;
      const t = f3(this.tUs(now));
      if (r && r.solOn) this.emit(`SOL;n=${Math.min(r.index, 255)};on=0;t_us=${t}`);
      this.emit(`ACT;on=0;t_us=${t}`); // port_stop_board opens the closer
    }
    stop() {
      this.stopCore();
      this.emit("STOPPED");
    }

    finish(r, t) {
      this.at(t, () => {
        if (this.run !== r) return;
        this.run = null;
        this.emit(`DONE;count=${r.count};capture=board-host${this.stimRunFields(r.st, false)}`);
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
    // one report interval (µs) at the current poll period. High-bandwidth: the hb reports of a microframe go out
    // back to back (~HB_GAP_US apart), then the rest of the 125 µs service interval
    reportIntervalUs() {
      const hb = this.dutPoll === "frame" && this.o.dutSpeed !== "high" ? 1 : this.hb();
      if (hb > 1) {
        const svc = this.reportPeriodUs() * hb;
        const slot = this.hbSlot++ % hb;
        const j = this.o.pollJitterUs ?? 0.3;
        const base = slot < hb - 1 ? HB_GAP_US : svc - HB_GAP_US * (hb - 1);
        return base + (this.uniform(-j, j) + this.uniform(-j, j)) / 2;
      }
      const p = this.reportPeriodUs();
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

    // ---- MCAP (src/mcap.c): the stream is built here with the firmware's encoding (include/mcap.h)
    mcap(a1, a2) {
      if (a1 === "OFF" && a2 === undefined) {
        const mc = this.mc;
        if (mc && !mc.started) this.mc = null;
        else if (mc) mc.off = true; // the simulated movement is already in: it is delivered as it is
        return this.emit(`MCAP;state=${this.mc ? "ending" : "idle"}`);
      }
      const ms = a1 !== undefined && /^\d+$/.test(a1) ? parseInt(a1, 10) : NaN;
      if (!(ms >= 100 && ms <= 20000) || a2 !== undefined) return this.emit("ERR;cmd=MCAP;reason=args");
      if (this.run || this.pr) return this.emit("ERR;cmd=MCAP;reason=busy");
      if (!this.dutReady()) return this.emit("ERR;cmd=MCAP;reason=nodut");
      const mc = { ms, started: false, off: false };
      this.mc = mc;
      this.emit(`MCAP;state=armed;ms=${ms};max=400000;tb_hz=200000000`);
      // a person starts moving the mouse a moment later
      this.at(this.sched.now() + 300, () => this.mc === mc && this.mcapUser(mc));
    }
    // simulated hand movement for ms of board time: strokes (a loop at a varying speed) and pauses (no reports:
    // the device NAKs), about 2 % zero-motion reports while moving, button 1 held in the middle third
    mcapUser(mc) {
      mc.started = true;
      const tick = 200; // TIM2 ticks per µs
      const endUs = mc.ms * 1000;
      const samples = [];
      let t = 0, phase = 0;
      while (t < endUs && samples.length < 400000) {
        const strokeEnd = t + this.uniform(250e3, 900e3);
        const speed = this.uniform(0.3, 1.5); // counts per µs scale
        for (; t < strokeEnd && t < endUs; t += this.reportIntervalUs()) {
          phase += 0.00002 * this.reportPeriodUs();
          const zero = this.rng() < 0.02;
          const k = speed * this.reportPeriodUs() * 0.05;
          samples.push({
            tUs: t,
            dx: zero ? 0 : Math.round(k * Math.cos(phase)) || 1,
            dy: zero ? 0 : Math.round(k * Math.sin(phase * 1.3)),
            wheel: this.rng() < 0.002 ? (this.rng() < 0.5 ? -1 : 1) : 0,
            buttons: t > endUs / 3 && t < (2 * endUs) / 3 ? 1 : 0,
          });
        }
        t += this.uniform(60e3, 300e3);
      }
      const dropAt = this.o.mcapDrop ? Math.floor(samples.length / 2) : -1;
      // pack like src/mcap.c (whole samples per line, <= 528 bytes, buttons on the first sample of a line)
      const lines = [];
      let i = 0, prevT = 0;
      while (i < samples.length) {
        const bytes = [];
        const first = i;
        let prevBtn = -1, tFirst = 0;
        for (; i < samples.length; i++) {
          const s = samples[i];
          const dt = i ? Math.round((s.tUs - samples[i - 1].tUs) * tick) : 0;
          const b = mcapPack({ ...s, dt, flags: i === dropAt ? 0x02 : 0 }, s.buttons !== prevBtn);
          if (bytes.length + b.length > 528) break;
          if (i === first) tFirst = prevT + dt;
          prevT += dt;
          for (let k = 0; k < b.length; k++) bytes.push(b[k]);
          prevBtn = s.buttons;
        }
        lines.push(`MCD;s=${lines.length};i=${first};n=${i - first};t=${tFirst};b=${base64(bytes)}`);
      }
      const durUs = Math.round(prevT / tick);
      this.at(this.sched.now() + Math.min(mc.ms, this.o.mcapDeliverMs), () => {
        if (this.mc !== mc) return;
        // the captured interface (the mouse of a composite DUT) with its period and hb, like src/mcap.c
        const ifc = `if=${this.mouseIf()};tb_hz=200000000;period_ns=${Math.round(this.o.dutPeriodUs * 1000)};hb=${this.hb()}`;
        this.emit(`MCAP;state=capture;${ifc}`);
        const hold = this.o.mcapHoldLines || 0;
        const cut = this.o.mcapCutTail || 0;
        lines.forEach((l, k) => {
          if (k > 0 && k <= hold) return; // lost on the host side (tests)
          if (k >= lines.length - cut) return; // lost tail (tests)
          this.emit(l);
        });
        this.emit(`MCAP;state=done;n=${samples.length};lines=${lines.length};drop=${this.o.mcapDrop || 0};lost=0;clip=0;${ifc};dur_us=${durUs};why=${mc.off ? "off" : "time"}`);
        this.mc = null;
      });
    }

    // DUTRATE once a second while a run keeps the DUT reporting
    rate(r) {
      const tick = () => {
        if (this.run !== r) return;
        if (this.dutReady()) {
          const p = this.reportPeriodUs();
          const tail = this.fwPatch() >= 2 ? `;hb=${this.hb()};report_period_us=${fmtUs(this.o.dutPeriodUs)}` : "";
          const lo = this.hb() > 1 ? HB_GAP_US - 1 : Math.floor(p - 1), hi = this.hb() > 1 ? Math.ceil(125 * this.hb() - HB_GAP_US * (this.hb() - 1) + 1) : Math.ceil(p + 1);
          this.emit(`DUTRATE;if=0;n=${Math.round(1e6 / p / 4)};mean_us=${f3(p + this.uniform(-0.05, 0.05))};min_us=${lo};max_us=${hi};period_us=${this.svcUs()}${tail}`);
        }
        this.at(this.sched.now() + 1000, tick);
      };
      this.at(this.sched.now() + 1000, tick);
    }

    // latency of a DUT report after an onset: MCU work + wait for the next poll. The wait is U(0, period) of the
    // configured DUT polling (DUTPOLL: bInterval or every (micro)frame), so the page's latency-derived
    // 실 폴링레이트 (sqrt(12) * std) comes out near that rate; latencyJitterUs is the small extra MCU jitter.
    // fast: the benchmark-detecting DUT in its fast mode (wait U(0, period / 8), 60 µs less MCU work)
    reportDelayUs(extra = 0, fast = false) {
      const period = fast ? Math.max(this.pollPeriodUs() / 8, 15) : this.pollPeriodUs();
      return (fast ? 120 : 180) + extra + this.uniform(0, period) + this.uniform(0, this.o.latencyJitterUs);
    }

    startClick(iv, du, n) {
      const c = this.cfg;
      const st = this.takeStim(iv, du);
      const r = { kind: "click", count: n, index: 0, interval: iv, hold: du, st, lastT: null };
      this.run = r;
      const mode = c.kind === "k" ? "key" : "click";
      this.emit(`RUN;mode=${mode};actuator=closer;interval_ms=${iv};duration_ms=${du};count=${n};target=${c.target};wiring=${c.wiring};onset=${c.onset};capture=board-host${this.stimRunFields(st, true)}`);
      this.runStarted();
      this.rate(r);
      const first = this.sched.now() + 10 + st.plan.phase0 / 1000;
      const cycle = (T0) => {
        if (this.run !== r) return;
        if (r.index >= n) return;
        if (this.hasCloser() && this.dutReady()) this.fs.dutSeen = true;
        r.index++;
        const i = r.index;
        let T = T0;
        const p = r.st.plan.next(r.index);
        // 0.11.5: the hold is capped at max_ms, and a cycle whose closure the duty credit cannot cover waits for it
        // (STATE closer_waits)
        if (this.hasCloser()) {
          p.holdUs = Math.min(p.holdUs, this.cl.maxMs * 1000);
          const w = this.clWait(p.holdUs / 1000, T);
          if (w) {
            this.cl.waits++;
            T += w;
          }
        }
        const cy = this.cyclePlan(r, T, p);
        const hold = cy.holdUs / 1000, next = (cy.ivUs + cy.phaseUs) / 1000;
        if (this.hasCloser()) {
          this.at(T, () => this.run === r && this.clClose(T, hold));
          this.at(T + hold, () => this.run === r && this.clOpen(T + hold));
        }
        const gapPress = r.tOffPrev === undefined ? null : (T - r.tOffPrev) * 1000;
        r.tOffPrev = T + hold;
        this.clickPhase(r, c, i, "press", T, hold, cy, gapPress);
        this.clickPhase(r, c, i, "release", T + hold, next - hold, cy, hold * 1000);
        if (hold >= MAX_ON_MS) this.at(T + MAX_ON_MS, () => this.run === r && (this.guardLatched = 1, this.tripGuard("max_on")));
        if (i < n) this.at(T + next + this.lateMs(i + 1), () => cycle(T + next + this.lateMs(i + 1)));
        else this.finish(r, T + next);
      };
      this.at(first, () => cycle(first));
    }

    // one window: command at T (ms), window length win (ms)
    clickPhase(r, c, i, edge, T, win, cy, gapUs) {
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
      const lat = this.reportDelayUs(press ? 0 : 60, cy.fast);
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
          this.emit(`RES;${i},${Math.round(tr - onsetUs)},0;edge=${edge};onset=${onsetName};onset_us=${f3(onsetUs - actUs)};total_us=${f3(tr - actUs)};${target}${this.resCycle(cy)}${this.gapTail(gapUs)}`);
        });
      } else {
        const flag = this.dutReady() ? 2 : 3;
        this.at(T + win, () => {
          if (this.run !== r) return;
          this.emit(`RES;${i},0,${flag};edge=${edge};onset=${onsetName};onset_us=${f3(onsetUs - actUs)};total_us=-1.000;${target}${this.resCycle(cy)}${this.gapTail(gapUs)}`);
        });
      }
    }

    // a run became active: heartbeat watch (0.11.5), DUT seen during the run
    runStarted() {
      this.fs.dutSeen = false;
      this.activate();
    }

    startSensor(iv, du, n) {
      if (this.run && this.run.kind === "click") this.emit(`ACT;on=0;t_us=${f3(this.tUs(this.sched.now()))}`);
      const st = this.takeStim(iv, du);
      const r = { kind: "sensor", count: n, index: 0, interval: iv, duration: du, solOn: false, st, lastT: null };
      this.run = r;
      this.emit(`RUN;mode=mouse-move-latch;actuator=solenoid;interval_ms=${iv};duration_ms=${du};count=${n};capture=board-host${this.stimRunFields(st, true)}`);
      this.runStarted();
      this.rate(r);
      const first = this.sched.now() + 10 + st.plan.phase0 / 1000;
      const cycle = (T) => {
        if (this.run !== r || r.index >= n) return;
        if (this.hasCloser() && this.dutReady()) this.fs.dutSeen = true;
        r.index++;
        const i = r.index;
        const cy = this.cyclePlan(r, T);
        const du = cy.holdUs / 1000, iv = (cy.ivUs + cy.phaseUs) / 1000;
        const cmdUs = this.tUs(T);
        const driveUs = 0.8 + this.uniform(0, 0.6); // gate -> drain SW low
        const lat = this.o.motionSync ? 180 + 25 + this.uniform(0, 30) : this.reportDelayUs(0, cy.fast);
        // plate travel + sensor detection: a few ms, always inside the window. 0.11.8: the slide starts after the
        // solenoid's mechanical delay; MOTION follows after the sensor wake / frame (or, motion sync, the DUT's own
        // report tick): wake = MOTION - slide start
        const wakeUs = this.o.motionSync ? 40 + this.uniform(0, this.o.dutPeriodUs || 1000) : 30 + this.uniform(0, 220);
        const mechUs = Math.min(iv * 1000 * 0.6, 3800 + this.uniform(0, 3000) + wakeUs);
        const slideRel = Math.max(0, mechUs - wakeUs); // drive start -> slide start
        const motionUs = cmdUs + driveUs + mechUs;
        const slideAt = cmdUs + driveUs + slideRel;
        const slideAmb = this.o.slide === "ambiguous";
        const slideOn = this.fwPatch() >= 8 && this.o.slide && !slideAmb;
        const slideTail = (ok) => (this.fwPatch() < 8 ? "" : slideAmb ? ";slide=ambiguous;slide_us=-1.000;e2e_us=-1.000;wake_us=-1.000" : slideOn ? `;slide=contact;slide_us=${f3(slideRel)};e2e_us=${ok ? f3(motionUs + lat - slideAt) : "-1.000"};wake_us=${f3(motionUs - slideAt)}` : ";slide=none;slide_us=-1.000;e2e_us=-1.000;wake_us=-1.000");
        if (slideOn) {
          this.at(this.boot + slideAt / 1000, () => this.run === r && this.emit(`EV;src=slide;node=open;t_us=${f3(slideAt)}`));
          // back on the home stop a few ms after the pulse
          this.at(T + du + 3, () => this.run === r && this.emit(`EV;src=slide;node=closed;t_us=${f3(this.tUs(T + du + 3))}`));
        }
        const timeout = this.rng() < this.o.flagRate || !this.dutReady();
        const reportUs = motionUs + lat;
        const gap = this.gapTail(r.tOffPrev === undefined ? null : (T - r.tOffPrev) * 1000);
        r.tOffPrev = T + du;
        this.at(T, () => {
          if (this.run !== r) return;
          r.solOn = true;
          this.emit(`SOL;n=${Math.min(i, 255)};on=1;t_us=${f3(cmdUs)}`);
        });
        this.at(T + driveUs / 1000, () => this.run === r && this.emit(`EV;src=sol;node=low;t_us=${f3(cmdUs + driveUs)}`));
        this.at(this.boot + motionUs / 1000, () => this.run === r && this.emit(`EV;src=motion;node=low;t_us=${f3(motionUs)}`));
        const tail = `drive=sense;drive_us=${f3(driveUs)}${this.resCycle(cy)}`;
        if (!timeout && reportUs < cmdUs + iv * 1000) {
          this.at(this.boot + reportUs / 1000, () => {
            if (this.run !== r) return;
            this.prBurst(reportUs);
            this.emit(`RES;${i},${Math.round(lat)},0;motion_us=${f3(mechUs)};total_us=${f3(reportUs - cmdUs - driveUs)};${tail}${slideTail(true)}${gap}`);
            this.at(this.boot + (reportUs + 300) / 1000, () => this.run === r && this.emit(`EV;src=motion;node=high;t_us=${f3(reportUs + 300)}`));
          });
        } else {
          const flag = this.dutReady() ? 2 : 3;
          this.at(T + iv, () => this.run === r && this.emit(`RES;${i},0,${flag};motion_us=${f3(mechUs)};total_us=-1.000;${tail}${slideTail(false)}${gap}`));
        }
        this.at(T + du, () => {
          if (this.run !== r) return;
          r.solOn = false;
          this.emit(`SOL;n=${Math.min(i, 255)};on=0;t_us=${f3(this.tUs(T + du))}`);
          this.emit(`EV;src=sol;node=high;t_us=${f3(this.tUs(T + du) + 2)}`);
        });
        if (i < n) this.at(T + iv + this.lateMs(i + 1), () => cycle(T + iv + this.lateMs(i + 1)));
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

  return { MockBoard, manualScheduler, parseClick, PRESETS, stimParse, stimPlanner, fmtUs, mcapPack, base64 };
});
