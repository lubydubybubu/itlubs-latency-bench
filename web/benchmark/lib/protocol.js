/* itlubs-bench v0.9 serial protocol (firmware/h743, FW 0.11.x), page side.
 *
 * Source of truth: the comment block at the top of firmware/h743/src/main.c, the out() format
 * strings in src/ctl.c, src/main.c, src/usbh.c, src/pollrate.c and src/guard.c, and the expected lines in
 * test/test_ctl.c and test/test_pollrate.c. Nothing here invents a command: the page sends only
 *   STATUS, CLICKCH, CLICKRUN, SOLRUN, DUTPOLL, POLLRATE (0.11.1+), STIM (0.11.3+), CLOSERLIM SWITCH|HALL|<max_ms> <duty_pct> (0.11.5+),
 *   MCAP <ms>|OFF (0.11.7+, 모션 플롯 tab, src/mcap.c), STOP
 * (never SOLLIM: the page reads the board's solenoid limits from STATE and keeps every sensor run inside them)
 * and every one of them passes checkCommand() (firmware limits) before it is written.
 *
 * Classic script (no modules) so the page also works opened from disk: in the browser it sets
 * window.BenchProtocol, under node it is module.exports. */
(function (root, factory) {
  const api = factory();
  if (typeof module === "object" && module.exports) module.exports = api;
  else root.BenchProtocol = api;
})(typeof self !== "undefined" ? self : this, function () {
  "use strict";

  // Firmware versions this page understands (STATE;fw=itlubs-bench-<ver>). Same major.minor = same protocol.
  const FW_PREFIX = "itlubs-bench-";
  const FW_SUPPORTED = { major: 0, minor: 11 };
  // POLLRATE (polling-rate capture, src/pollrate.c) arrived in 0.11.1; 0.11.0 answers ERR;cmd=POLLRATE;reason=unknown
  const POLLRATE_SINCE_PATCH = 1;
  // STIM (randomized / A-B stimulus timing, src/stim.c, firmware/h743/STIMULUS.md) arrived in 0.11.3; older
  // firmware answers ERR;cmd=STIM;reason=unknown and always runs the fixed pattern
  const STIM_SINCE_PATCH = 3;
  // Closer limits (CLOSERLIM, per-closure maximum and rolling duty on every closer path), fail-safe stops
  // (ERR;cmd=FAILSAFE;reason=heartbeat|usb|port|dut|guard + STOPPED), the heartbeat and STATE reset= arrived in 0.11.5
  const CLOSER_SINCE_PATCH = 5;
  // Solenoid limits (SOLLIM, STATE sol_lim / sol_max_ms / sol_duty_pct / sol_waits; per-pulse maximum and rolling duty
  // on every SOLRUN pulse, ERR;cmd=SOLRUN;reason=hold|duty;max_ms=;duty_pct=) arrived in 0.11.6. Older firmware has no
  // solenoid limit at all: the page keeps the 0.11.6 default limits for it too (hardware/sensor-jig/README.md 4.1).
  const SOL_SINCE_PATCH = 6;
  // Motion capture stream (MCAP <ms>|OFF -> MCAP;state=... and packed MCD lines, src/mcap.c, include/mcap.h) arrived
  // in 0.11.7: the 모션 플롯 tab. Older firmware answers ERR;cmd=MCAP;reason=unknown.
  const MCAP_SINCE_PATCH = 7;
  // Slide-start contact (board v1.1 J21 -> PA1 TIM2_CH2, src/slide.c) and the sensor RES fields slide / slide_us /
  // e2e_us / wake_us arrived in 0.11.8: the end-to-end sensor latency from the moment the slide starts moving
  // (hardware/README.md 3.8). Older firmware sends neither; the page then shows the MOTION-based latency only.
  const SLIDE_SINCE_PATCH = 8;
  // DUT information lines (DUTDESC / DUTRAW / DUTINFO and the DUTINFO command, src/devinfo.c) arrived in 0.11.9: the
  // descriptors the enumeration already read (nothing extra is asked of the DUT). Older firmware: ERR;cmd=DUTINFO;reason=unknown.
  const DEVINFO_SINCE_PATCH = 9;
  // 0.11.10: DUTDESC carries serial=present|none instead of the serial number's hex (it identifies one unit). The page
  // never keeps the serial text from any firmware: scrubDutDesc below drops it as the line is parsed.
  const SERIAL_PRESENCE_SINCE_PATCH = 10;

  // DUTDESC fields with the serial number's text taken out, right where the line is parsed: serial = "present" | "none"
  // (0.11.9 sent the UTF-16LE hex), and product = "none" when it repeats the serial (same text after the control
  // characters, trailing NULs and spaces are dropped). Nothing past this function sees the serial.
  function serialText(hex) {
    if (typeof hex !== "string" || !hex || hex.length % 4 || !/^[0-9a-f]+$/i.test(hex)) return null;
    let s = "";
    for (let i = 0; i < hex.length; i += 4) {
      const u = parseInt(hex.slice(i + 2, i + 4) + hex.slice(i, i + 2), 16);
      if (u >= 0x20 && !(u >= 0x7f && u < 0xa0)) s += String.fromCharCode(u);
    }
    return s.trim();
  }
  // a board line as the page log shows it: the DUT information lines are summarized by the page (never logged as
  // sent), and any serial=<value> is masked, whatever line carries it
  function logText(line) {
    const s = String(line).trim();
    if (/^DUT(DESC|RAW|INFO)(;|$)/.test(s)) return "";
    return s.replace(/(^|;)serial=[^;]*/gi, "$1serial=(가림)");
  }
  function scrubDutDesc(f) {
    const out = Object.assign({}, f);
    const ser = f.serial;
    const has = ser !== undefined && ser !== "" && ser !== "none";
    if (has && ser !== "present") {
      const st = serialText(ser), pt = serialText(f.product);
      if (f.product !== undefined && (String(f.product).toLowerCase() === String(ser).toLowerCase() || (st && pt !== null && pt === st))) out.product = "none";
    }
    out.serial = has ? "present" : "none";
    return out;
  }

  // Continuous-use measurement (owner decision on docs/firmware-behavior-notes.md F5): stimuli close enough together
  // that the device never reaches an inactivity timer, reported apart from the rest-then-press latency (the headline).
  // The shortest such threshold in the analyzed firmware is VAXEE's 50,000 (50 ms if the unit is µs, F5), so every
  // idle gap between two inputs of the run (press -> release, release -> next press; slide return -> next push) must
  // stay under maxGapMs. Presets: click 45 / 20 ms (gaps 20-25 ms, closer duty 49 % incl. the 2 ms guard margin under
  // the 50 % SWITCH limit); sensor 40 / 5 ms (the 2 mm stroke takes a few ms, hardware/sensor-jig/README.md 4.1; 5 ms
  // is the longest pulse the 20 % solenoid duty allows wait-free at 40 ms). The random spread is narrowed to 10 %, and
  // the first `warmup` rows (the device may still be waking from the setup pause) stay out of the statistics; the
  // count stays 1010 (owner decision), so 1000 rows are counted.
  const CONTINUOUS = { maxGapMs: 50, warmup: 10, spreadPct: 10, click: { intervalMs: 45, holdMs: 20 }, sensor: { intervalMs: 40, durationMs: 5 } };
  const MEASURE_NAME = { rest: "휴지 후 입력", continuous: "연속 사용" };
  // Continuous use is checked against what happened, not the plan: every row's measured idle gap (RES gap_us, 0.11.8:
  // the firmware's own actuator command timestamps, late polls and duty waits included; press / sensor push = previous
  // actuator off -> this on, release = the hold as it happened) must be < CONTINUOUS.maxGapMs. -> "ok" | "over" |
  // "unverified" (no gap_us: first cycle, older firmware).
  function gapStatus(x) {
    const g = x && x.gapUs;
    if (g === null || g === undefined || !Number.isFinite(g)) return "unverified";
    return g < CONTINUOUS.maxGapMs * 1000 ? "ok" : "over";
  }

  // Firmware limits (src/ctl.h, src/ctl.c command()).
  //   CTL_MAX_ON_MS 500: hardware guard (guard.c) cuts every actuator output after 500 ms on.
  //   CTL_GUARD_MARGIN_MS 2: SOLRUN duration <= 500 - 2 = 498 ms, else ERR;cmd=SOLRUN;reason=args.
  //   CLICKRUN: interval <= 60000 ms, hold < interval, count <= 100000. Since 0.11.5 the closer itself is a guarded
  //   output (guard.c) and every closure goes through the closer limiter (src/ctl.c click_limits, hardware/README.md
  //   4.1 클로저 한계): hold <= max_ms and hold/interval <= duty_pct (RAND: the range mean (hold_min + hold_max) /
  //   (iv_min + iv_max); AB/ABX: both), else ERR;cmd=CLICKRUN;reason=hold|duty. The page checks the same limits
  //   first (closerCheck) and applies the SWITCH limits to older 0.11.x firmware too.
  //   SOLRUN (0.11.6, src/ctl.c run_limits with the solenoid limits, include/ctl.h CTL_SOL_MAX_MS / CTL_SOL_DUTY_PCT):
  //   duration <= max_ms (default 100) and duration/interval <= duty_pct (default 20; RAND: the range mean, AB/ABX: both),
  //   else ERR;cmd=SOLRUN;reason=hold|duty. The page checks the same first (solCheck), for older firmware as well.
  const LIMITS = {
    maxOnMs: 500,
    guardMarginMs: 2,
    sensor: { maxDurationMs: 498, maxCount: 100000, minIntervalMs: 1, maxIntervalMs: 60000 },
    click: { maxHoldMs: 498, maxDutyPct: 50, maxCount: 100000, minIntervalMs: 1, maxIntervalMs: 60000 },
    lineMax: 63, // CMDQ_LINE_MAX 64 incl. the terminator
    pollrate: { min: 10, max: 4000 }, // PR_MIN, PR_MAX (src/pollrate.h)
    mcap: { minMs: 100, maxMs: 20000 }, // MCAP_MIN_MS, MCAP_MAX_MS (include/mcap.h)
    // STIM ranges (include/stim.h): hold 1..498 ms (STIM_HOLD_MAX_MS), interval <= 60000 ms (STIM_IV_MAX_MS) and
    // iv_min > hold_max (every cycle >= 1 ms off), block 1..100000 (STIM_BLOCK_MAX), phase U(0..999) µs, seed 32 bit
    stim: { maxHoldMs: 498, maxIntervalMs: 60000, maxBlock: 100000, phaseMaxUs: 999, maxSeed: 0xffffffff },
  };
  const STIM_MODES = ["fixed", "rand", "ab", "abx"];

  // Closer profiles (include/ctl.h CTL_CLOSER_MAX_MS / CTL_CLOSER_DUTY_PCT, CTL_HALL_MAX_MS / CTL_HALL_DUTY_PCT).
  // SWITCH is the boot default; HALL is for a push-pull hall output forced through R76 (hardware/README.md 4.4.7).
  // A custom profile (CLOSERLIM <max_ms> <duty_pct>, terminal only) can only be tighter than SWITCH.
  const CLOSER = {
    switch: { profile: "switch", maxMs: 498, dutyPct: 50 },
    hall: { profile: "hall", maxMs: 20, dutyPct: 10 },
  };
  // worst-case physical time a closure takes from the duty credit: hold + guard margin 2 ms + 20 µs cutoff slack
  const CLOSER_WORST_EXTRA_MS = 2.02;
  // Solenoid default limits (include/ctl.h, 0.11.6): TSN0101B 12 V / 1.2 A (~10 Ω, 14.4 W on), 20 % = 2.9 W mean and
  // F3 RMS 0.53 A (hold 1.23 A at 40 °C); SOLLIM <max_ms> <duty_pct> (terminal) can only make them tighter.
  const SOLENOID = { profile: "default", maxMs: 100, dutyPct: 20 };
  // Wait-free margin (ms) per pulse: the firmware charges the physical on-time, at most the pulse + its 2 ms guard
  // margin + 20 us cutoff slack (TIM1 cuts it there); 3 ms covers that with ~1 ms to spare. A cycle with
  // interval x duty >= hold + SOL_WAIT_MARGIN_MS refills at least what it spends, so a run whose shortest random
  // interval and longest random hold meet it (and the A cycles of A/B) never waits for credit (STATE sol_waits),
  // whatever order the random cycles come in.
  const SOL_WAIT_MARGIN_MS = 3;
  const solWaitFree = (intervalMs, holdMs, dutyPct) => intervalMs * dutyPct >= 100 * (holdMs + SOL_WAIT_MARGIN_MS);
  // shortest interval that keeps a hold wait-free
  const solWaitFreeIv = (holdMs, dutyPct) => Math.ceil((100 * (holdMs + SOL_WAIT_MARGIN_MS)) / dutyPct);
  // STATE reset= (main.c reset_cause)
  const RESET_CAUSES = {
    por: "전원 투입 (POR)",
    pin: "리셋 핀·버튼 (NRST)",
    bor: "전원 전압 강하 (BOR)",
    sw: "소프트웨어 리셋",
    iwdg: "워치독 (IWDG): 펌웨어가 멈춰 재시작됨",
    wwdg: "윈도 워치독 (WWDG)",
    lpwr: "저전력 리셋",
    other: "알 수 없음",
  };
  // ERR;cmd=FAILSAFE;reason= (src/ctl.c failsafe): what happened and what to do next
  const FAILSAFE = {
    heartbeat: {
      what: "PC 응답 없음으로 보드가 측정을 멈췄습니다 (하트비트)",
      next: "페이지가 하트비트 시간 넘게 아무것도 보내지 못했습니다. PC가 절전·최대 절약 모드였거나 브라우저가 이 탭을 멈췄을 수 있습니다. → PC 절전을 끄고 측정 중에는 브라우저를 최소화하지 말고 다시 측정하세요. 멈춘 데까지의 결과는 저장할 수 있습니다.",
    },
    usb: {
      what: "보드의 PC 연결(USB)이 끊겨 보드가 측정을 멈췄습니다",
      next: "USB 케이블이 빠졌거나 허브·PC 절전으로 연결이 끊겼습니다. → 케이블과 허브를 확인하고(가능하면 PC에 직결) 다시 연결한 뒤 측정하세요.",
    },
    port: {
      what: "시리얼 포트가 닫혀 보드가 측정을 멈췄습니다",
      next: "이 페이지나 다른 프로그램이 포트를 닫았습니다(탭 닫기, 새로 고침, 연결 해제). → 다시 연결한 뒤 측정하세요. 다른 탭·시리얼 모니터가 같은 보드를 쓰고 있지 않은지 확인하세요.",
    },
    dut: {
      what: "측정 중 DUT(J6)가 분리되어 보드가 측정을 멈췄습니다",
      next: "측정 기기의 USB 연결이 끊겼습니다. → J6의 케이블을 확인하고, DUT가 다시 ‘준비됨’이 되면 측정하세요.",
    },
    guard: {
      what: "안전 가드가 작동해 보드가 측정을 멈췄습니다",
      next: "출력이 가드 시간(500 ms)을 넘겼거나 펌웨어가 늦었습니다. → 누름 유지·솔레노이드 구동 시간과 솔레노이드 걸림을 확인하세요. 가드가 풀리면(가드: 정상) 다시 측정할 수 있습니다.",
    },
  };
  // A fail-safe stop -> { kind, text } for the page's alert. ms: the board's hb_ms (heartbeat), if known.
  // stale: the line is a leftover of an earlier connection (no run of this page was active), e.g. the port stop
  // the board sends first after a reconnect.
  function failsafeMessage(reason, { hbMs = null, stale = false } = {}) {
    const f = FAILSAFE[reason];
    let what = f ? f.what : `보드가 스스로 측정을 멈췄습니다 (FAILSAFE ${reason || "?"})`;
    if (reason === "heartbeat" && hbMs) what = what.replace("(하트비트)", `(하트비트 ${hbMs / 1000} s)`);
    if (stale) return { kind: "info", text: `이전 연결에서: ${what}. 보드는 안전하게 멈춰 있습니다. 측정을 다시 시작하면 됩니다.` };
    return { kind: "error", text: `${what}. 모든 출력이 꺼졌습니다.\n${f ? f.next : "→ 보드 연결과 배선을 확인하고 다시 측정하세요."}` };
  }

  // RES flags (src/match.h)
  const FLAGS = {
    0: "정상",
    1: "온셋 엣지 없음",
    2: "리포트 없음 (시간 초과)",
    3: "DUT 없음",
    4: "리포트 손실 가능",
    5: "이미 그 상태 (온셋 전)",
  };

  // USB IDs of the CONTROL port (src/usbd_desc.c, placeholder pid.codes PID)
  const USB_IDS = { usbVendorId: 0x1209, usbProductId: 0x0001 };

  const BUTTONS = [
    ["b1", "L · 버튼 1"],
    ["b2", "R · 버튼 2"],
    ["b3", "M · 버튼 3"],
    ["b4", "BACK · 버튼 4"],
    ["b5", "FWD · 버튼 5"],
  ];
  const WIRINGS = ["gnd", "vcc", "matrix"];
  const ONSETS = ["sense", "act"];

  // "TAG;a=1;b=2" -> { tag: "TAG", f: { a: "1", b: "2" }, parts: ["a=1", "b=2"] }
  function splitLine(line) {
    const parts = String(line).trim().split(";");
    const tag = parts.shift();
    const f = {};
    for (const p of parts) {
      const i = p.indexOf("=");
      if (i < 0) f[p] = "";
      else f[p.slice(0, i)] = p.slice(i + 1);
    }
    return { tag, f, parts };
  }

  const num = (v) => {
    if (v === undefined || v === "") return null;
    const n = Number(v);
    return Number.isFinite(n) ? n : null;
  };
  // the firmware writes -1.000 for "not measured" (no onset, no report, no sensed drive edge)
  const measured = (v) => {
    const n = num(v);
    return n === null || n < 0 ? null : n;
  };

  // "itlubs-bench-0.11.0" -> { raw, version, major, minor, patch } or null
  function parseFw(raw) {
    if (!raw) return null;
    const s = String(raw);
    const version = s.startsWith(FW_PREFIX) ? s.slice(FW_PREFIX.length) : s;
    const m = /^(\d+)\.(\d+)\.(\d+)/.exec(version);
    if (!m) return { raw: s, version, major: null, minor: null, patch: null };
    return { raw: s, version, major: Number(m[1]), minor: Number(m[2]), patch: Number(m[3]) };
  }

  // { ok, message }: ok = the page may run measurements against this firmware
  function checkFirmware(raw) {
    const fw = parseFw(raw);
    const want = `${FW_SUPPORTED.major}.${FW_SUPPORTED.minor}.x`;
    if (!fw) return { ok: false, fw: null, message: "펌웨어 버전을 받지 못했습니다 (STATUS 응답 없음). 측정을 막습니다." };
    if (!String(raw).startsWith(FW_PREFIX)) return { ok: false, fw, message: `itlubs-bench 펌웨어가 아닙니다 (${fw.raw}). 측정을 막습니다.` };
    if (fw.major !== FW_SUPPORTED.major || fw.minor !== FW_SUPPORTED.minor)
      return { ok: false, fw, message: `펌웨어 ${fw.version}은(는) 이 페이지가 아는 프로토콜(${want})이 아닙니다. 측정을 막습니다. 펌웨어나 페이지를 맞추세요.` };
    return { ok: true, fw, message: `펌웨어 ${fw.version} (지원: ${want})` };
  }

  // Does this (supported) firmware have POLLRATE?
  function hasPollrate(raw) {
    const fw = parseFw(raw);
    return !!fw && fw.major === FW_SUPPORTED.major && fw.minor === FW_SUPPORTED.minor && fw.patch >= POLLRATE_SINCE_PATCH;
  }
  // Does this (supported) firmware have STIM (0.11.3+)?
  function hasStim(raw) {
    const fw = parseFw(raw);
    return !!fw && fw.major === FW_SUPPORTED.major && fw.minor === FW_SUPPORTED.minor && fw.patch >= STIM_SINCE_PATCH;
  }

  // Does this (supported) firmware enforce the closer limits / fail-safe stops (0.11.5+, CLOSERLIM)?
  function hasCloserLimits(raw) {
    const fw = parseFw(raw);
    return !!fw && fw.major === FW_SUPPORTED.major && fw.minor === FW_SUPPORTED.minor && fw.patch >= CLOSER_SINCE_PATCH;
  }
  // Does this (supported) firmware have the motion capture stream (MCAP, 0.11.7+)?
  function hasSlide(raw) {
    const fw = parseFw(raw);
    return !!fw && fw.major === FW_SUPPORTED.major && fw.minor === FW_SUPPORTED.minor && fw.patch >= SLIDE_SINCE_PATCH;
  }
  // Continuous use is checked per row on the measured idle gap (gap_us), which the firmware sends from 0.11.8 (with
  // the slide start). On older firmware every row would be "unverified" and leave the statistics, so the page
  // refuses to start a continuous run there. "" = allowed (or no board yet: Start is blocked for other reasons then).
  function continuousFwError(raw) {
    if (!raw || hasSlide(raw)) return "";
    const fw = parseFw(raw);
    return `연속 사용 측정에는 펌웨어 ${FW_SUPPORTED.major}.${FW_SUPPORTED.minor}.${SLIDE_SINCE_PATCH} 이상이 필요합니다 (지금 ${fw ? fw.version : raw}). ${FW_SUPPORTED.major}.${FW_SUPPORTED.minor}.${SLIDE_SINCE_PATCH}부터 보드가 입력 사이 실제 쉬는 시간(gap_us)을 재서 보내며, 그 값 없이는 연속 사용 조건(${CONTINUOUS.maxGapMs} ms 미만)을 확인할 수 없습니다. 펌웨어를 올리거나 ‘측정 방식’을 휴지 후 입력으로 두세요.`;
  }
  function hasDevInfo(raw) {
    const fw = parseFw(raw);
    return !!fw && fw.major === FW_SUPPORTED.major && fw.minor === FW_SUPPORTED.minor && fw.patch >= DEVINFO_SINCE_PATCH;
  }
  function hasMcap(raw) {
    const fw = parseFw(raw);
    return !!fw && fw.major === FW_SUPPORTED.major && fw.minor === FW_SUPPORTED.minor && fw.patch >= MCAP_SINCE_PATCH;
  }
  function hasSolLimits(raw) {
    const fw = parseFw(raw);
    return !!fw && fw.major === FW_SUPPORTED.major && fw.minor === FW_SUPPORTED.minor && fw.patch >= SOL_SINCE_PATCH;
  }

  // RES cycle suffix (0.11.3+): stim=<fixed|rand>;blk=;iv_us=;hold_us=;phase_us=;dt_us= (dt_us -1.000 on the first
  // cycle -> null). Older firmware has none: stim "fixed" and nulls.
  function cycleFields(f) {
    const has = f.stim === "fixed" || f.stim === "rand";
    return {
      stim: has ? f.stim : "fixed",
      blk: has ? num(f.blk) : null,
      ivUs: has ? num(f.iv_us) : null,
      holdUs: has ? num(f.hold_us) : null,
      phaseUs: has ? num(f.phase_us) : null,
      dtUs: has ? measured(f.dt_us) : null,
    };
  }
  // RUN / DONE / STIM stimulus fields -> { stim, seed, seedSrc, block, ivMinMs, ivMaxMs, holdMinMs, holdMaxMs, phaseMaxUs, clamped }
  function stimFields(f, key = "stim") {
    return {
      stim: f[key] || "",
      seed: f.seed || "",
      seedSrc: f.seed_src || "",
      block: num(f.block),
      ivMinMs: num(f.iv_min_ms),
      ivMaxMs: num(f.iv_max_ms),
      holdMinMs: num(f.hold_min_ms),
      holdMaxMs: num(f.hold_max_ms),
      phaseMaxUs: num(f.phase_max_us),
      clamped: f.clamped === "1",
    };
  }

  // 0.11.8 sensor slide-start fields -> { slide, slideUs, e2eUs, wakeUs } (older firmware: slide "" and nulls).
  // slide_us = slide start - drive start, e2e_us = report - slide start (flag 0 only), wake_us = MOTION - slide start
  // (what the MOTION-based latency leaves out: motion sync wait, sensor wake / frame; e2e = latency + wake). wake is
  // signed: MOTION before the slide start (negative) means the contact or the sensor misbehaves (the page flags it).
  // Paired values only: e2e and wake are kept on flag-0 rows with the contact (both latencies valid), so a timeout,
  // a failed report or the -1 placeholder (no onset, or NO_DUT over NO_ONSET) never enters the difference.
  // slide=ambiguous (0.11.8: no measured home, a transient before the departure, a missed edge or overcapture):
  // no e2e for the row, the MOTION-based latency stays.
  function slideFields(f, flag) {
    const contact = f.slide === "contact";
    const paired = contact && flag === 0;
    return {
      slide: f.slide || "",
      slideUs: contact ? measured(f.slide_us) : null,
      e2eUs: paired ? measured(f.e2e_us) : null,
      wakeUs: paired && measured(f.e2e_us) !== null ? num(f.wake_us) : null,
    };
  }

  // One RES line -> sample, or null. Two shapes (src/ctl.c sensor_result / click_result):
  //   RES;<i>,<lat>,<flag>;motion_us=<f>;total_us=<f>;drive=<sense|cmd>;drive_us=<f>
  //   RES;<i>,<lat>,<flag>;edge=<press|release>;onset=<sense|act>;onset_us=<f>;total_us=<f>;target=<b1|k4..>
  // latency_us is a placeholder 0 when flag != 0; the sample then carries latencyUs = null.
  function parseRes(line) {
    const { tag, f, parts } = splitLine(line);
    if (tag !== "RES" || !parts.length) return null;
    const csv = parts[0].split(",");
    if (csv.length !== 3) return null;
    const [index, latency, flag] = csv.map((v) => (/^-?\d+$/.test(v) ? Number(v) : NaN));
    if (![index, latency, flag].every(Number.isInteger)) return null;
    const base = { index, flag, latencyUs: flag === 0 ? latency : null, rawLatencyUs: latency, totalUs: measured(f.total_us) };
    if (f.edge === "press" || f.edge === "release") {
      if (f.onset !== "sense" && f.onset !== "act") return null;
      return { mode: "click", ...base, edge: f.edge, onset: f.onset, onsetUs: measured(f.onset_us), target: f.target || "", ...cycleFields(f), gapUs: measured(f.gap_us) };
    }
    if ("motion_us" in f) {
      return { mode: "sensor", ...base, edge: "", motionUs: measured(f.motion_us), drive: f.drive || "", driveUs: measured(f.drive_us), ...cycleFields(f), ...slideFields(f, flag), gapUs: measured(f.gap_us) };
    }
    return null;
  }

  // Any board line -> { type, ... }. Unknown lines -> { type: "other" }.
  // DUT information lines (DUTDESC / DUTRAW / DUTINFO) are checked as received, before any value is read or masked:
  // longer than DUT_LINE_MAX characters -> reject "limit"; a key that appears twice or is not a plain lower-case
  // name -> reject "format". A rejected line keeps no fields at all (lib/devinfo.js drops it and marks the set
  // incomplete). Rule for duplicate keys: the whole line is refused, never the first or the last value.
  const DUT_LINE_MAX = 1024;
  function dutLine(raw) {
    const type = raw.slice(0, raw.indexOf(";") < 0 ? raw.length : raw.indexOf(";")).toLowerCase();
    if (raw.length > DUT_LINE_MAX) return { type, f: {}, reject: "limit" };
    const parts = raw.split(";");
    parts.shift();
    const f = {};
    for (const p of parts) {
      const i = p.indexOf("=");
      const k = i < 0 ? p : p.slice(0, i);
      if (!/^[a-z][a-z0-9_]{0,15}$/.test(k) || Object.prototype.hasOwnProperty.call(f, k)) return { type, f: {}, reject: "format" };
      f[k] = i < 0 ? "" : p.slice(i + 1);
    }
    // the serial number's text stops here (scrubDutDesc): only whether there is one goes on
    return { type, f: type === "dutdesc" ? scrubDutDesc(f) : f };
  }

  function parseLine(line) {
    // DUT information: the length as received (only the line end taken off), before anything else
    const raw = String(line).replace(/[\r\n]+$/, "");
    if (/^DUT(DESC|RAW|INFO)(;|$)/.test(raw)) return dutLine(raw);
    const text = String(line).trim();
    if (!text) return null;
    if (text === "STOPPED") return { type: "stopped" };
    const { tag, f } = splitLine(text);
    switch (tag) {
      case "STATE":
        return {
          type: "state",
          fw: f.fw || "",
          tbHz: num(f.tb_hz),
          run: f.run === "1",
          drops: num(f.drops) || 0,
          guardLatched: num(f.guard_latched) || 0,
          guardCritCyc: num(f.guard_crit_cyc),
          dut: f.dut || "",
          dutVid: f.dut_vid || "",
          dutPid: f.dut_pid || "",
          dutSpeed: f.dut_speed || "",
          dutBinterval: num(f.dut_binterval),
          dutPeriodUs: num(f.dut_period_us),
          dutLost: num(f.dut_lost) || 0,
          dutResync: num(f.dut_resync) || 0,
          // 0.11.2+: transactions per service interval (1, 2, 3 or "unsupported") and the report period
          // (dut_period_us / hb, may have decimals: 62.5); dut_period_us stays the integer service interval
          dutHb: f.dut_hb || "",
          dutReportPeriodUs: num(f.dut_report_period_us),
          diag: {
            pidOdd: num(f.dut_pid_odd),
            qMax: num(f.dut_q_max),
            isrMaxCyc: num(f.usbh_isr_max_cyc),
            isrMeanCyc: num(f.usbh_isr_mean_cyc),
            rptMaxCyc: num(f.rpt_max_cyc),
            rptlogSkipped: num(f.rptlog_skipped),
            txRefused: num(f.tx_refused),
          },
          // 0.11.5+: closer limits, heartbeat, fail-safe stops and reset cause (older firmware: "" / null)
          closerLim: f.closer_lim || "",
          closerMaxMs: num(f.closer_max_ms),
          closerDutyPct: num(f.closer_duty_pct),
          closerWaits: num(f.closer_waits),
          hbMs: num(f.hb_ms),
          failsafes: num(f.failsafes),
          failsafe: f.failsafe || "",
          reset: f.reset || "",
          // 0.11.6+: solenoid limits (older firmware: "" / null)
          solLim: f.sol_lim || "",
          solMaxMs: num(f.sol_max_ms),
          solDutyPct: num(f.sol_duty_pct),
          solWaits: num(f.sol_waits),
        };
      case "RES": {
        const sample = parseRes(text);
        return sample ? { type: "res", sample } : { type: "other" };
      }
      case "RUN":
        return { type: "run", mode: f.mode || "", actuator: f.actuator || "", intervalMs: num(f.interval_ms), durationMs: num(f.duration_ms), count: num(f.count), target: f.target || "", wiring: f.wiring || "", onset: f.onset || "", capture: f.capture || "", ...stimFields(f) };
      case "DONE":
        return { type: "done", count: num(f.count), stim: f.stim || "", seed: f.seed || "" };
      case "STIM": {
        // STIM;mode=fixed | STIM;mode=<rand|ab|abx>;block=;iv_min_ms=;...;seed=<0x..|hw>;clamped=<0|1>
        const s = stimFields(f, "mode");
        return { type: "stim", mode: s.stim, block: s.block, ivMinMs: s.ivMinMs, ivMaxMs: s.ivMaxMs, holdMinMs: s.holdMinMs, holdMaxMs: s.holdMaxMs, phaseMaxUs: s.phaseMaxUs, seed: s.seed, clamped: s.clamped };
      }
      case "CLOSERLIM":
        // CLOSERLIM;profile=<switch|hall|custom>;max_ms=;duty_pct= (0.11.5+)
        return { type: "closerlim", profile: f.profile || "", maxMs: num(f.max_ms), dutyPct: num(f.duty_pct) };
      case "SOLLIM":
        // SOLLIM;profile=<default|custom>;max_ms=;duty_pct= (0.11.6+)
        return { type: "sollim", profile: f.profile || "", maxMs: num(f.max_ms), dutyPct: num(f.duty_pct) };
      case "HEARTBEAT":
        return { type: "heartbeat", ms: num(f.ms) };
      case "CLICKCH":
        return { type: "clickch", target: f.target || "", wiring: f.wiring || "", onset: f.onset || "" };
      case "ERR":
        return { type: "err", cmd: f.cmd || "", reason: f.reason || "", trips: num(f.trips), dropped: num(f.dropped), fields: f };
      case "DUT":
        return { type: "dut", state: f.state || "", vid: f.vid || "", pid: f.pid || "", speed: f.speed || "", ifaces: num(f.ifaces), poll: f.poll || "", step: f.step || "", reason: f.reason || "" };
      case "DUTIF":
        // period_us = report period polled for (svc_us / hb, may have decimals), svc_us = service interval,
        // hb = 1 | 2 | 3 | unsupported (0.11.2+; older firmware: period_us only)
        return { type: "dutif", fields: f, ifc: f.if || "", periodUs: num(f.period_us), svcUs: num(f.svc_us), hb: f.hb || "", mult: num(f.mult), mps: num(f.mps), binterval: num(f.binterval), polled: f.polled === "1" };
      case "DUTRATE":
        return { type: "dutrate", ifc: f.if || "", n: num(f.n), meanUs: num(f.mean_us), minUs: num(f.min_us), maxUs: num(f.max_us), periodUs: num(f.period_us), hb: f.hb || "", reportPeriodUs: num(f.report_period_us) };
      case "DUTPOLL":
        return { type: "dutpoll", mode: f.mode || "" };
      case "POLLRATE":
        return { type: "pollrate", state: f.state || "", n: num(f.n), want: num(f.want), skipped: num(f.skipped) || 0, ifc: f.if || "", tbHz: num(f.tb_hz) };
      case "MCAP":
        // MCAP;state=armed;ms=;max=;tb_hz= | state=capture;if=;tb_hz=;period_ns=;hb= | state=ending|idle |
        // state=done;n=;lines=;drop=;lost=;clip=;if=;tb_hz=;period_ns=;hb=;dur_us=;why=<time|max|off|dut>   (0.11.7+, src/mcap.c)
        return { type: "mcap", state: f.state || "", ms: num(f.ms), max: num(f.max), tbHz: num(f.tb_hz), ifc: f.if || "", periodNs: num(f.period_ns), hb: num(f.hb), n: num(f.n), lines: num(f.lines), drop: num(f.drop) || 0, lost: num(f.lost) || 0, clip: num(f.clip) || 0, durUs: num(f.dur_us), why: f.why || "" };
      case "MCD": {
        // MCD;s=<line seq>;i=<first sample>;n=<samples>;t=<ticks of the first sample since sample 0>;b=<base64>   (decoded by lib/motion.js)
        const sq = num(f.s), i = num(f.i), n = num(f.n), t = num(f.t);
        return Number.isInteger(sq) && sq >= 0 && Number.isInteger(i) && i >= 0 && Number.isInteger(n) && n > 0 && Number.isInteger(t) && t >= 0 && (f.b || "").length % 4 === 0 && /^[A-Za-z0-9+/]+={0,2}$/.test(f.b || "") ? { type: "mcd", s: sq, i, n, t, b: f.b } : { type: "other" };
      }
      case "PRD": {
        // PRD;i=<first index>;d=<ticks>,<ticks>,...
        const d = String(f.d || "").split(",").filter((v) => /^\d+$/.test(v)).map(Number);
        const i = num(f.i);
        return Number.isInteger(i) && d.length ? { type: "prd", i, d } : { type: "other" };
      }
      case "RPTLOG":
        return { type: "rptlog", on: f.on === "1" };
      case "EV":
        return { type: "ev", src: f.src || "", node: f.node || "", tUs: num(f.t_us) };
      case "ACT":
        return { type: "act", on: f.on === "1", tUs: num(f.t_us) };
      case "SOL":
        return { type: "sol", n: num(f.n), on: f.on === "1", tUs: num(f.t_us) };
      case "RPT":
        return { type: "rpt", fields: f };
      case "EMOUT":
        return { type: "emout", state: f.state || "" };
      default:
        return { type: "other" };
    }
  }

  const isInt = (v) => Number.isInteger(v);

  // click/key target: "b<1..32>" or "k<4..255>" (ctl.c click_cfg_parse)
  function checkTarget(target) {
    const m = /^([bk])(\d+)$/.exec(String(target || ""));
    if (!m) return false;
    const v = Number(m[2]);
    return m[1] === "b" ? v >= 1 && v <= 32 : v >= 4 && v <= 255;
  }

  // Run plan from the form. -> { error } or { lines, settings }. lines[] are sent in order; CLICKCH waits for
  // the board's CLICKCH; echo before CLICKRUN is sent (the page never queues more than the 4-line cmdq).
  // p.closer: the closer limits the board enforces for this run (closerLimits(), default SWITCH: older 0.11.x
  // firmware has no limiter, the page keeps the SWITCH limits for it). p.closerCmd: a CLOSERLIM line to send before
  // CLICKCH, or "" (the page's start sequence sends it itself, after a fresh STATUS: closerPlan). p.stimSpread: the form's random spread (%), only for the suggested valid setting.
  function planClick(p) {
    const { target, wiring, onset, intervalMs, holdMs, count, dutPoll } = p;
    const closer = closerOf(p.closer);
    const L = LIMITS.click;
    if (!checkTarget(target)) return { error: "대상은 버튼 1–32 또는 키 usage 4–255입니다." };
    if (!WIRINGS.includes(wiring)) return { error: "배선은 gnd, vcc, matrix 중 하나입니다." };
    if (!ONSETS.includes(onset)) return { error: "온셋은 sense 또는 act입니다." };
    if (![intervalMs, holdMs, count].every(isInt)) return { error: "간격, 누름 유지, 횟수는 정수로 입력하세요." };
    if (intervalMs < L.minIntervalMs || intervalMs > L.maxIntervalMs) return { error: `간격은 1–${L.maxIntervalMs} ms입니다.` };
    if (holdMs < 1 || holdMs >= intervalMs) return { error: "누름 유지 시간은 1 ms 이상, 간격보다 짧아야 합니다." };
    if (holdMs > L.maxHoldMs) return { error: `누름 유지 시간은 최대 ${L.maxHoldMs} ms입니다 (MARKER 출력의 500 ms 가드).` };
    if (count < 1 || count > L.maxCount) return { error: `횟수는 1–${L.maxCount}입니다.` };
    const lines = [];
    if (dutPoll) lines.push(`DUTPOLL ${dutPoll === "frame" ? "FRAME" : "BINTERVAL"}`);
    const st = planStim(p.stim, intervalMs, holdMs);
    if (st.error) return { error: st.error };
    const cont = p.measure === "continuous" ? continuousCheck("click", intervalMs, holdMs, st.stim) : null;
    if (cont && cont.error) return { error: cont.error };
    const cc = closerCheck(intervalMs, holdMs, st.stim, closer);
    if (cc.error) {
      const sg = closerSuggest({ intervalMs, holdMs, stim: st.stim, spreadPct: p.stimSpread, closer, code: cc.code });
      return { error: cc.error, suggest: sg, closerError: cc.code };
    }
    if (p.closerCmd) {
      if (checkCommand(p.closerCmd)) return { error: `보내지 않음: ${p.closerCmd}` };
      lines.push(p.closerCmd);
    }
    lines.push(`CLICKCH ${target} ${wiring} ${onset}`);
    if (st.line) lines.push(st.line);
    lines.push(`CLICKRUN ${intervalMs} ${holdMs} ${count}`);
    return {
      lines,
      notes: [...cc.notes, ...timingNotes("click", intervalMs, holdMs, st.stim), ...(cont ? cont.notes : [])],
      settings: { mode: "click", target, wiring, onset, intervalMs, holdMs, count, dutPoll: dutPoll || "", stim: st.stim, cycleMs: cycleMs(st.stim, intervalMs), closer, measure: cont ? "continuous" : "rest" },
    };
  }

  // Stimulus timing worth a note (docs/firmware-behavior-notes.md), not errors: -> string[]
  //  - the longest rest between two drives reaches IDLE_NOTE_MS: analyzed wireless-mouse firmware has inactivity timers
  //    around 1-2 s (or less) that move the device to lower-activity / lower-power states, so every sample would then
  //    include a wake-up;
  //  - click runs: the shortest press is under SHORT_HOLD_MS, i.e. possibly inside the device's debounce / input
  //    qualification window (missed presses, release latency tied to the debounce).
  // mode "click" | "sensor"; stim: planStim's stim (null / fixed: the fixed interval and hold).
  const IDLE_NOTE_MS = 1000;
  const SHORT_HOLD_MS = 20;
  function timingNotes(mode, intervalMs, holdMs, stim) {
    const phaseMs = LIMITS.stim.phaseMaxUs / 1000;
    const m = stim ? stim.mode : "fixed";
    const fixedRest = intervalMs - holdMs + (m === "ab" ? phaseMs : 0);
    const randRest = m === "fixed" ? 0 : stim.ivMax - stim.holdMin + phaseMs;
    const rest = m === "rand" ? randRest : Math.max(fixedRest, randRest);
    const minHold = m === "rand" ? stim.holdMin : m === "fixed" ? holdMs : Math.min(holdMs, stim.holdMin);
    const out = [];
    if (rest >= IDLE_NOTE_MS)
      out.push(`자극 사이 쉬는 시간이 최대 약 ${Math.round(rest)} ms입니다. 분석된 무선 마우스 펌웨어에는 입력이 없으면 1–2초 안팎(또는 더 짧게)에서 저활동·저전력 단계로 내려가는 타이머가 있어, 쉬는 시간이 1초를 넘으면 매 회 깨어나는 시간이 지연에 들어갈 수 있습니다(결과는 '오래 쉰 뒤' 지연). 평소 사용 지연을 재려면 간격을 1초 미만으로 두세요.`);
    if (mode === "click" && minHold < SHORT_HOLD_MS)
      out.push(`가장 짧은 누름 ${minHold} ms: 기기의 디바운스(누름을 확정할 때까지 기다리는 시간, 기기·설정에 따라 수 ms–수십 ms)보다 짧으면 리포트가 안 나오거나(플래그 2) 뗌 지연이 디바운스에 묶입니다. ${SHORT_HOLD_MS} ms 이상을 권장합니다.`);
    return out;
  }

  // Longest idle gap (ms) between two inputs of a run: release -> next press (click) or slide return -> next push
  // (sensor) = longest interval - shortest hold (+ the 0-999 µs phase of random / A-B cycles), and for click runs also
  // the press itself (press -> release = the longest hold). stim: planStim's stim (null / fixed: interval and hold).
  function idleGapMs(mode, intervalMs, holdMs, stim) {
    const m = stim ? stim.mode : "fixed";
    const phase = m === "fixed" ? 0 : LIMITS.stim.phaseMaxUs / 1000;
    const pick = (fixed, rand, both) => (m === "fixed" ? fixed : m === "rand" ? rand : both);
    const ivMax = pick(intervalMs, stim && stim.ivMax, Math.max(intervalMs, stim && stim.ivMax));
    const holdMin = pick(holdMs, stim && stim.holdMin, Math.min(holdMs, stim && stim.holdMin));
    const holdMax = pick(holdMs, stim && stim.holdMax, Math.max(holdMs, stim && stim.holdMax));
    const off = ivMax - holdMin + phase;
    return mode === "click" ? Math.max(off, holdMax) : off;
  }
  // continuous-use runs: every idle gap under CONTINUOUS.maxGapMs -> { error } or { notes }
  function continuousCheck(mode, intervalMs, holdMs, stim) {
    const gap = idleGapMs(mode, intervalMs, holdMs, stim);
    const max = CONTINUOUS.maxGapMs;
    const pre = CONTINUOUS[mode === "click" ? "click" : "sensor"];
    if (gap >= max)
      return {
        error: `연속 사용 측정은 입력 사이 쉬는 시간이 모두 ${max} ms 미만이어야 합니다 (지금 최대 ${Math.round(gap * 10) / 10} ms). 분석된 무선 마우스 펌웨어의 가장 짧은 무활동 문턱이 약 50 ms이기 때문입니다. 간격 ${pre.intervalMs} ms · ${mode === "click" ? "유지" : "구동"} ${mode === "click" ? pre.holdMs : pre.durationMs} ms, 무작위 폭 ${CONTINUOUS.spreadPct} %(‘연속 사용’을 고르면 자동으로 채워짐)처럼 줄이세요.`,
      };
    return { notes: [`연속 사용: 입력 사이 쉬는 시간 최대 ${Math.round(gap * 10) / 10} ms (< ${max} ms). 처음 ${CONTINUOUS.warmup}회는 예열로 통계에서 빼고, 이 결과는 ‘휴지 후 입력’(대표값)과 따로 보고합니다.`] };
  }

  // pollN: also arm a POLLRATE capture of pollN intervals before SOLRUN (the solenoid moves the sensor, the
  // reports stream). Only for 0.11.1+ (hasPollrate) with a DUT; the page leaves it out otherwise.
  // p.sol: the solenoid limits the run must meet (solLimits(): the board's, or the 0.11.6 default when unknown);
  // p.stimSpread: the form's random spread (%), only for the suggested valid setting.
  function planSensor(p) {
    const { intervalMs, durationMs, count, dutPoll, pollN } = p;
    const sol = solOf(p.sol);
    const L = LIMITS.sensor;
    if (![intervalMs, durationMs, count].every(isInt)) return { error: "간격, 구동 시간, 횟수는 정수로 입력하세요." };
    if (intervalMs < L.minIntervalMs || intervalMs > L.maxIntervalMs) return { error: `간격은 1–${L.maxIntervalMs} ms입니다.` };
    if (durationMs < 1 || durationMs >= intervalMs) return { error: "솔레노이드 구동 시간은 1 ms 이상, 간격보다 짧아야 합니다." };
    if (durationMs > L.maxDurationMs) return { error: `솔레노이드 구동 시간은 최대 ${L.maxDurationMs} ms입니다 (펌웨어 가드 500 ms − 여유 2 ms).` };
    if (count < 1 || count > L.maxCount) return { error: `횟수는 1–${L.maxCount}입니다.` };
    if (pollN && (!isInt(pollN) || pollN < LIMITS.pollrate.min || pollN > LIMITS.pollrate.max))
      return { error: `폴링레이트 간격 수는 ${LIMITS.pollrate.min}–${LIMITS.pollrate.max}입니다.` };
    const st = planStim(p.stim, intervalMs, durationMs);
    if (st.error) return { error: st.error };
    const cont = p.measure === "continuous" ? continuousCheck("sensor", intervalMs, durationMs, st.stim) : null;
    if (cont && cont.error) return { error: cont.error };
    const sc = solCheck(intervalMs, durationMs, st.stim, sol);
    if (sc.error) {
      const sg = closerSuggest({ intervalMs, holdMs: durationMs, stim: st.stim, spreadPct: p.stimSpread, closer: sol, code: sc.code, check: solCheck, obj: "솔레노이드 구동을" });
      return { error: sc.error, suggest: sg, solError: sc.code };
    }
    const lines = [];
    if (dutPoll) lines.push(`DUTPOLL ${dutPoll === "frame" ? "FRAME" : "BINTERVAL"}`);
    if (pollN) lines.push(`POLLRATE ${pollN}`);
    // DUTPOLL + POLLRATE + STIM + SOLRUN = 4 lines: within the 4-line cmdq even if they were queued at once
    if (st.line) lines.push(st.line);
    lines.push(`SOLRUN ${intervalMs} ${durationMs} ${count}`);
    const notes = [...sc.notes];
    if (p.stim && p.stim.narrowed && st.stim && st.stim.mode !== "fixed")
      notes.push(`솔레노이드 크레딧 대기가 없도록 무작위 범위를 좁혔습니다: 간격 ${st.stim.ivMin}–${st.stim.ivMax} ms, 구동 ${st.stim.holdMin === st.stim.holdMax ? `${st.stim.holdMin} ms 고정` : `${st.stim.holdMin}–${st.stim.holdMax} ms`} (평균 간격·구동은 그대로, 듀티 한계 ${sol.dutyPct} %에서 가장 짧은 간격이 가장 긴 구동 + ${SOL_WAIT_MARGIN_MS} ms를 채움).`);
    // concat, not push(...list): no spread arguments in served files (test/sync-rules.test.mjs)
    const allNotes = notes.concat(timingNotes("sensor", intervalMs, durationMs, st.stim), cont ? cont.notes : []);
    return { lines, notes: allNotes, settings: { mode: "sensor", intervalMs, durationMs, count, dutPoll: dutPoll || "", pollN: pollN || 0, stim: st.stim, cycleMs: cycleMs(st.stim, intervalMs), sol, measure: cont ? "continuous" : "rest" } };
  }

  // Random ranges from the run's own interval / hold and a spread (%): interval and hold each
  // U[(1 - s) x, (1 + s) x], kept inside the firmware's clamps (hold 1..498, iv_min > hold_max, iv <= 60000), so the
  // board never has to clamp them. -> { ivMin, ivMax, holdMin, holdMax }
  // sol (sensor runs, solenoid limits { dutyPct }): the ranges are then narrowed so no random cycle can wait for
  // solenoid credit (solWaitFree on the shortest interval and the longest hold), keeping the mean interval and the
  // mean hold: first the hold range shrinks around the hold (down to a fixed hold), then the interval range shrinks
  // around the interval. A credit wait would stretch a random off gap and distort the very timing the randomization
  // (and the A/B pattern check) relies on. When even the fixed interval / hold cannot be wait-free the plain ranges
  // are returned and solCheck refuses them. -> { ivMin, ivMax, holdMin, holdMax, narrowed }
  function stimRanges(intervalMs, holdMs, spreadPct, sol) {
    const L = LIMITS.stim;
    const s = Math.min(90, Math.max(0, Number(spreadPct) || 0)) / 100;
    const holdMax = Math.min(L.maxHoldMs, Math.max(1, Math.round(holdMs * (1 + s))));
    const holdMin = Math.min(holdMax, Math.max(1, Math.round(holdMs * (1 - s))));
    const ivMax = Math.min(L.maxIntervalMs, Math.max(holdMax + 1, Math.round(intervalMs * (1 + s))));
    const ivMin = Math.min(ivMax, Math.max(holdMax + 1, Math.round(intervalMs * (1 - s))));
    if (!sol) return { ivMin, ivMax, holdMin, holdMax };
    const r = { ivMin, ivMax, holdMin, holdMax, narrowed: false };
    const duty = solOf(sol).dutyPct;
    if (solWaitFree(ivMin, holdMax, duty)) return r;
    if (!solWaitFree(intervalMs, holdMs, duty) || holdMin > holdMs || holdMax < holdMs) return r;
    const out = { ...r, narrowed: true };
    // longest hold the shortest interval refills, kept symmetric around the hold
    const hFit = Math.floor((ivMin * duty) / 100 - SOL_WAIT_MARGIN_MS);
    if (hFit >= holdMs) {
      const w = Math.min(holdMax - holdMs, hFit - holdMs);
      return { ...out, holdMax: holdMs + w, holdMin: Math.max(1, holdMs - w) };
    }
    out.holdMin = out.holdMax = holdMs;
    out.ivMin = Math.max(ivMin, solWaitFreeIv(holdMs, duty));
    out.ivMax = Math.max(out.ivMin, Math.min(ivMax, 2 * intervalMs - out.ivMin));
    return out;
  }

  // The firmware's clamp (src/stim.c stim_clamp) applied to a range: what the board would arm.
  // -> { ivMin, ivMax, holdMin, holdMax, block, clamped }
  function stimClamp(r) {
    const L = LIMITS.stim;
    let hmin = Math.min(Math.max(r.holdMin, 1), L.maxHoldMs), hmax = Math.min(r.holdMax, L.maxHoldMs);
    let imin = Math.min(r.ivMin, L.maxIntervalMs), imax = Math.min(r.ivMax, L.maxIntervalMs);
    let blk = r.block;
    if (hmin > hmax) hmin = hmax;
    if (imin <= hmax) imin = hmax + 1;
    if (imin > imax) imax = imin;
    if (blk !== undefined && blk !== null && blk > L.maxBlock) blk = L.maxBlock;
    const clamped = hmin !== r.holdMin || hmax !== r.holdMax || imin !== r.ivMin || imax !== r.ivMax || (blk ?? null) !== (r.block ?? null);
    return { ivMin: imin, ivMax: imax, holdMin: hmin, holdMax: hmax, block: blk ?? null, clamped };
  }

  // seed: "" (board draws one), decimal or 0x hex up to 0xffffffff -> number, or NaN when malformed
  function parseSeed(v) {
    const t = String(v ?? "").trim();
    if (!t) return null;
    const n = /^0x[0-9a-f]{1,8}$/i.test(t) ? parseInt(t, 16) : /^\d{1,10}$/.test(t) ? Number(t) : NaN;
    return n <= LIMITS.stim.maxSeed ? n : NaN;
  }
  const seedHex = (n) => `0x${(n >>> 0).toString(16).padStart(8, "0")}`;

  // stim: undefined/null (firmware without STIM: nothing sent) or { mode: fixed|rand|ab|abx, ivMin, ivMax, holdMin,
  // holdMax, block, seed } -> { line, stim } | { error }. fixed sends "STIM FIXED" so nothing armed earlier leaks in.
  function planStim(stim, intervalMs, holdMs) {
    if (!stim) return { line: "", stim: null };
    const mode = stim.mode;
    if (!STIM_MODES.includes(mode)) return { error: "자극 타이밍은 고정, 무작위, A/B 중 하나입니다." };
    if (mode === "fixed") return { line: "STIM FIXED", stim: { mode } };
    const L = LIMITS.stim;
    const { ivMin, ivMax, holdMin, holdMax } = stim;
    if (![ivMin, ivMax, holdMin, holdMax].every(isInt) || ivMin < 1 || holdMin < 1) return { error: "무작위 간격·유지 범위는 1 이상의 정수(ms)입니다." };
    if (ivMin > ivMax || holdMin > holdMax) return { error: "무작위 범위의 최소가 최대보다 큽니다." };
    if (holdMax > L.maxHoldMs) return { error: `무작위 유지 최대는 ${L.maxHoldMs} ms입니다 (500 ms 가드 − 여유 2 ms).` };
    if (ivMax > L.maxIntervalMs) return { error: `무작위 간격 최대는 ${L.maxIntervalMs} ms입니다.` };
    if (ivMin <= holdMax) return { error: "무작위 간격 최소는 유지 최대보다 커야 합니다 (매 주기 1 ms 이상 꺼짐)." };
    const seed = stim.seed === undefined || stim.seed === null || stim.seed === "" ? null : stim.seed;
    if (seed !== null && (!isInt(seed) || seed < 0 || seed > L.maxSeed)) return { error: "seed는 0–0xffffffff (10진수 또는 0x16진수)입니다." };
    const tail = `${ivMin} ${ivMax} ${holdMin} ${holdMax}${seed === null ? "" : ` ${seedHex(seed)}`}`;
    const out = { mode, ivMin, ivMax, holdMin, holdMax, block: null, seed: seed === null ? "" : seedHex(seed) };
    if (mode === "rand") return { line: `STIM RAND ${tail}`, stim: out };
    const block = stim.block;
    if (!isInt(block) || block < 1 || block > L.maxBlock) return { error: `A/B 블록은 1–${L.maxBlock} 주기입니다.` };
    if (holdMs > L.maxHoldMs) return { error: `A/B의 A 블록 유지 시간은 최대 ${L.maxHoldMs} ms입니다.` };
    return { line: `STIM ${mode.toUpperCase()} ${block} ${tail}`, stim: { ...out, block } };
  }

  // mean cycle time (ms) of a run: fixed = interval; rand = mean interval + mean phase; ab = half each
  function cycleMs(stim, intervalMs) {
    if (!stim || stim.mode === "fixed") return intervalMs;
    const phase = LIMITS.stim.phaseMaxUs / 2000;
    const rnd = (stim.ivMin + stim.ivMax) / 2 + phase;
    if (stim.mode === "rand") return rnd;
    return (intervalMs + (stim.mode === "ab" ? phase : 0) + rnd) / 2;
  }

  // Does a STIM; echo answer the requested arming? (mode, and for rand/ab the block; the ranges may be clamped)
  function stimMatches(msg, stim) {
    if (!msg || msg.type !== "stim" || !stim) return false;
    if (msg.mode !== stim.mode) return false;
    if (stim.mode === "ab" || stim.mode === "abx") return msg.block !== null;
    return true;
  }

  // ------------------------------------------------------------ closer limits (firmware 0.11.5+, src/ctl.c)
  const CLOSER_NAME = { switch: "일반 스위치", hall: "홀 센서", custom: "사용자 한계" };
  const closerName = (c) => CLOSER_NAME[c && c.profile] || (c && c.profile) || "?";
  // { profile, maxMs, dutyPct } with sane values (anything missing: SWITCH)
  function closerOf(c) {
    if (!c || !(c.maxMs >= 1) || !(c.dutyPct >= 1)) return { ...CLOSER.switch };
    return { profile: c.profile || "custom", maxMs: Math.min(c.maxMs, CLOSER.switch.maxMs), dutyPct: Math.min(c.dutyPct, CLOSER.switch.dutyPct) };
  }
  // The limits a run will meet: the profile chosen on the page (switch | hall) and the board's active limits
  // (STATE closer_lim / CLOSERLIM reply, null when unknown), whichever is tighter in each value. The board never
  // gets looser limits from the page on its own: a board set to HALL or a custom profile keeps it.
  function closerLimits(selected, board) {
    const want = CLOSER[selected] || CLOSER.switch;
    if (!board || !(board.maxMs >= 1) || !(board.dutyPct >= 1)) return { ...want };
    const maxMs = Math.min(want.maxMs, board.maxMs);
    const dutyPct = Math.min(want.dutyPct, board.dutyPct);
    const profile = maxMs === want.maxMs && dutyPct === want.dutyPct ? want.profile : board.profile || "custom";
    return { profile, maxMs, dutyPct };
  }
  // What the board must be set to before a click run (or when the closer mode control changes): the component-wise
  // minimum of the chosen profile and the board's active limits. The board's own limits are kept when they are already
  // at least as tight in both values (cmd ""); otherwise the named profile that is exactly that minimum, or the custom
  // values (CLOSERLIM <max_ms> <duty_pct>, which the firmware accepts up to 498 / 50). board null (unknown): the named
  // profile. -> { cmd, target: { profile, maxMs, dutyPct } }
  function closerPlan(selected, board) {
    const want = CLOSER[selected] || CLOSER.switch;
    if (!board || !(board.maxMs >= 1) || !(board.dutyPct >= 1)) return { cmd: `CLOSERLIM ${want.profile.toUpperCase()}`, target: { ...want } };
    const b = closerOf(board);
    if (b.maxMs <= want.maxMs && b.dutyPct <= want.dutyPct) return { cmd: "", target: b };
    const maxMs = Math.min(want.maxMs, b.maxMs);
    const dutyPct = Math.min(want.dutyPct, b.dutyPct);
    const named = Object.values(CLOSER).find((c) => c.maxMs === maxMs && c.dutyPct === dutyPct);
    if (named) return { cmd: `CLOSERLIM ${named.profile.toUpperCase()}`, target: { ...named } };
    return { cmd: `CLOSERLIM ${maxMs} ${dutyPct}`, target: { profile: "custom", maxMs, dutyPct } };
  }
  // the board's limits (STATE / CLOSERLIM reply) are at least as tight as target in both values
  function closerSatisfies(board, target) {
    return !!board && board.maxMs >= 1 && board.dutyPct >= 1 && board.maxMs <= target.maxMs && board.dutyPct <= target.dutyPct;
  }
  const pct1 = (x) => (Math.round(x * 10) / 10).toLocaleString("ko-KR");

  // The firmware's CLICKRUN check (src/ctl.c click_limits) for a click run: interval / hold of the run and the STIM
  // the page arms (planStim().stim: null or fixed = the fixed pattern; rand = the range; ab / abx = both).
  //   per closure: fixed / A hold <= max_ms, random hold_max <= max_ms                  -> ERR reason=hold
  //   duty:        fixed / A hold * 100 <= duty * interval, random (hold_min + hold_max) * 100 <= duty * (iv_min + iv_max)
  //                                                                                     -> ERR reason=duty
  // -> { ok, notes } | { error, code: "hold" | "duty", notes }. notes: what still passes but is worth knowing (a random
  // cycle above the duty that the board delays: STATE closer_waits).
  function closerCheck(intervalMs, holdMs, stim, lim) {
    const c = closerOf(lim);
    const name = closerName(c);
    const mode = !stim ? "fixed" : stim.mode;
    const fixedPart = mode === "fixed" || mode === "ab" || mode === "abx";
    const randPart = mode === "rand" || mode === "ab" || mode === "abx";
    const notes = [];
    if (fixedPart && holdMs > c.maxMs)
      return { error: `누름 유지 ${holdMs} ms가 클로저 한계(${name}: 1회 최대 ${c.maxMs} ms)를 넘습니다${mode === "fixed" ? "" : " (A/B의 고정 블록)"}.`, code: "hold", notes };
    if (randPart && stim.holdMax > c.maxMs)
      return { error: `무작위 유지 최대 ${stim.holdMax} ms가 클로저 한계(${name}: 1회 최대 ${c.maxMs} ms)를 넘습니다.`, code: "hold", notes };
    if (fixedPart && holdMs * 100 > c.dutyPct * intervalMs)
      return { error: `누름 유지/간격(듀티) ${pct1((100 * holdMs) / intervalMs)} %가 최대 ${c.dutyPct} %를 넘습니다 (펌웨어 클로저 한계, ${name}).`, code: "duty", notes };
    if (randPart && (stim.holdMin + stim.holdMax) * 100 > c.dutyPct * (stim.ivMin + stim.ivMax))
      return {
        error: `무작위 범위의 평균 듀티 ${pct1((100 * (stim.holdMin + stim.holdMax)) / (stim.ivMin + stim.ivMax))} % (유지 ${stim.holdMin}–${stim.holdMax} ms / 간격 ${stim.ivMin}–${stim.ivMax} ms)가 최대 ${c.dutyPct} %를 넘습니다 (펌웨어 클로저 한계, ${name}).`,
        code: "duty",
        notes,
      };
    // worst random cycle: the board accepts the run (the mean fits) and delays only the cycles the credit cannot cover
    if (randPart && stim.holdMax * 100 > c.dutyPct * stim.ivMin)
      notes.push(`가장 긴 유지와 가장 짧은 간격이 겹친 회차(${stim.holdMax}/${stim.ivMin} ms = ${pct1((100 * stim.holdMax) / stim.ivMin)} %)는 듀티 한계 ${c.dutyPct} %를 넘어, 크레딧이 모자라면 보드가 그 회차를 조금 늦춥니다 (STATE closer_waits). 평균은 한계 안이라 측정은 됩니다.`);
    return { ok: true, notes };
  }

  // A valid setting close to the requested one when closerCheck refuses it: the longest hold below it (same interval)
  // and the shortest interval above it (same hold), each with the random ranges the page would derive (stimRanges with
  // spreadPct). A longer interval only helps the duty (code "duty"); a hold over the maximum needs a shorter hold.
  // -> { holdMs, intervalMs, text } (either value null if there is none)
  // check / obj: the same search for the solenoid (solCheck, "솔레노이드 구동을").
  function closerSuggest({ intervalMs, holdMs, stim, spreadPct, closer, code = "duty", check = closerCheck, obj = "누름 유지를" }) {
    const c = check === solCheck ? solOf(closer) : closerOf(closer);
    const mode = !stim ? null : stim.mode;
    const rangesOf = (iv, h) => {
      if (!mode || mode === "fixed") return stim;
      if (!(spreadPct >= 0)) return null;
      return { ...stim, ...stimRanges(iv, h, spreadPct, check === solCheck ? c : undefined) };
    };
    const ok = (iv, h) => {
      const st = rangesOf(iv, h);
      if (mode && mode !== "fixed" && !st) return false;
      return h >= 1 && h < iv && !check(iv, h, st, c).error && (!st || mode === "fixed" || !planStim(st, iv, h).error);
    };
    let hold = null;
    for (let h = Math.min(holdMs - 1, c.maxMs); h >= 1; h--)
      if (ok(intervalMs, h)) {
        hold = h;
        break;
      }
    let iv = null;
    if ((code === "duty" || code === "wait") && holdMs <= c.maxMs)
      for (let i = intervalMs + 1; i <= LIMITS.click.maxIntervalMs; i++)
        if (ok(i, holdMs)) {
          iv = i;
          break;
        }
    const parts = [];
    if (hold !== null) parts.push(`${obj} ${hold} ms 이하로 줄이기`);
    if (iv !== null) parts.push(`간격을 ${iv} ms 이상으로 늘리기`);
    const text = parts.length ? `→ 가능한 설정: ${parts.join(" 또는 ")}${mode && mode !== "fixed" ? " (무작위 범위 ±% 그대로)" : ""}.` : `→ ${obj} 줄이거나 간격을 늘리세요.`;
    return { holdMs: hold, intervalMs: iv, text };
  }

  // ------------------------------------------------------------ solenoid limits (firmware 0.11.6+, src/ctl.c)
  // { profile, maxMs, dutyPct } never looser than the default (the firmware accepts only tighter SOLLIM values)
  function solOf(c) {
    if (!c || !(c.maxMs >= 1) || !(c.dutyPct >= 1)) return { ...SOLENOID };
    const maxMs = Math.min(c.maxMs, SOLENOID.maxMs), dutyPct = Math.min(c.dutyPct, SOLENOID.dutyPct);
    return { profile: maxMs === SOLENOID.maxMs && dutyPct === SOLENOID.dutyPct ? "default" : "custom", maxMs, dutyPct };
  }
  // The limits a sensor run will meet: the board's active ones (STATE sol_*, null when unknown or older firmware)
  // or the default, whichever is tighter.
  const solLimits = (board) => solOf(board);
  const SOL_WHY = "TSN0101B 코일 발열과 폴리퓨즈 F3 보호";
  // a duty above lim, shown with as many decimals (1..3, rounded down) as it takes to look above it (20.04 %, not 20 %)
  function pctAbove(x, lim) {
    for (const d of [1, 2, 3]) {
      const v = Math.floor(x * 10 ** d) / 10 ** d;
      if (v > lim) return v.toLocaleString("ko-KR", { maximumFractionDigits: d });
    }
    return `${lim} 초과`;
  }
  // The firmware's SOLRUN check (src/ctl.c run_limits with the solenoid limits), same rules as closerCheck:
  //   per pulse: fixed / A duration <= max_ms, random hold_max <= max_ms                     -> reason=hold
  //   duty:      fixed / A duration * 100 <= duty * interval, random range mean               -> reason=duty
  // -> { ok, notes } | { error, code, notes }. notes: a random cycle above the duty that the board delays (STATE sol_waits).
  function solCheck(intervalMs, durationMs, stim, lim) {
    const c = solOf(lim);
    const mode = !stim ? "fixed" : stim.mode;
    const fixedPart = mode === "fixed" || mode === "ab" || mode === "abx";
    const randPart = mode === "rand" || mode === "ab" || mode === "abx";
    const notes = [];
    const lname = `솔레노이드 한계${c.profile === "custom" ? "(보드 사용자 값)" : ""}`;
    if (fixedPart && durationMs > c.maxMs)
      return { error: `솔레노이드 구동 ${durationMs} ms가 ${lname}(1회 최대 ${c.maxMs} ms)를 넘습니다${mode === "fixed" ? "" : " (A/B의 고정 블록)"}. ${SOL_WHY}를 위한 펌웨어 한계입니다.`, code: "hold", notes };
    if (randPart && stim.holdMax > c.maxMs)
      return { error: `무작위 구동 최대 ${stim.holdMax} ms가 ${lname}(1회 최대 ${c.maxMs} ms)를 넘습니다. ${SOL_WHY}를 위한 펌웨어 한계입니다.`, code: "hold", notes };
    if (fixedPart && durationMs * 100 > c.dutyPct * intervalMs)
      return { error: `구동 시간/간격(듀티) ${pctAbove((100 * durationMs) / intervalMs, c.dutyPct)} %가 ${lname} ${c.dutyPct} %를 넘습니다. ${SOL_WHY}를 위한 펌웨어 한계입니다.`, code: "duty", notes };
    if (randPart && (stim.holdMin + stim.holdMax) * 100 > c.dutyPct * (stim.ivMin + stim.ivMax))
      return {
        error: `무작위 범위의 평균 듀티 ${pctAbove((100 * (stim.holdMin + stim.holdMax)) / (stim.ivMin + stim.ivMax), c.dutyPct)} % (구동 ${stim.holdMin}–${stim.holdMax} ms / 간격 ${stim.ivMin}–${stim.ivMax} ms)가 ${lname} ${c.dutyPct} %를 넘습니다. ${SOL_WHY}를 위한 펌웨어 한계입니다.`,
        code: "duty",
        notes,
      };
    // wait-free (SOL_WAIT_MARGIN_MS): a credit wait stretches an off gap, which breaks a random / A-B schedule (the
    // pattern check compares exactly those timings), so random runs must not be able to wait at all
    if (mode !== "fixed" && fixedPart && !solWaitFree(intervalMs, durationMs, c.dutyPct))
      return {
        error: `A/B의 고정 블록 ${durationMs}/${intervalMs} ms는 솔레노이드 듀티 한계 ${c.dutyPct} %에 너무 가까워(펄스마다 여유 ${SOL_WAIT_MARGIN_MS} ms 포함), 보드가 펄스를 늦춰 A/B 타이밍이 바뀔 수 있습니다 (STATE sol_waits). 간격을 ${solWaitFreeIv(durationMs, c.dutyPct)} ms 이상으로 늘리거나 구동 시간을 줄이세요.`,
        code: "wait",
        notes,
      };
    if (randPart && !solWaitFree(stim.ivMin, stim.holdMax, c.dutyPct))
      return {
        error: `가장 짧은 무작위 간격 ${stim.ivMin} ms에 가장 긴 구동 ${stim.holdMax} ms가 오면 솔레노이드 듀티 한계 ${c.dutyPct} %의 크레딧이 모자라, 보드가 펄스를 늦춰 무작위 타이밍이 바뀔 수 있습니다 (STATE sol_waits). 무작위 간격 최소를 ${solWaitFreeIv(stim.holdMax, c.dutyPct)} ms 이상으로 하거나(구동 ${stim.holdMax} ms 기준, 펄스마다 여유 ${SOL_WAIT_MARGIN_MS} ms 포함) 무작위 범위(±%)를 줄이세요.`,
        code: "wait",
        notes,
      };
    if (mode === "fixed" && !solWaitFree(intervalMs, durationMs, c.dutyPct))
      notes.push(`구동 ${durationMs}/${intervalMs} ms는 듀티 한계 ${c.dutyPct} %에 가까워, 펄스가 조금이라도 늦게 꺼지면 보드가 다음 펄스를 늦출 수 있습니다 (STATE sol_waits). 고정 간격이 그대로 지켜져야 하면 간격을 ${solWaitFreeIv(durationMs, c.dutyPct)} ms 이상으로 하세요.`);
    return { ok: true, notes };
  }

  // Last gate before a line goes to the board: only the commands this page uses, within firmware limits.
  // Returns "" when the line may be sent, else the reason. EMOUT, CLOSE, OPEN, PULSE, RPTLOG are never sent.
  // ctx (optional): { closer, stim } of the run being started: CLICKRUN is then also checked against those closer
  // limits (closerCheck); without it, against the SWITCH per-closure maximum only. { sol, stim }: SOLRUN against those
  // solenoid limits (solCheck); without it, against the default limits as a fixed pattern.
  function checkCommand(line, ctx = {}) {
    const s = String(line);
    if (s.length > LIMITS.lineMax) return "명령이 너무 깁니다";
    if (/[\r\n]/.test(s)) return "명령에 줄바꿈이 있습니다";
    const [cmd, ...args] = s.split(" ");
    const ints = args.map((a) => (/^\d+$/.test(a) ? Number(a) : NaN));
    switch (cmd) {
      case "STATUS":
      case "STOP":
      case "DUTINFO": // 0.11.9: resend the DUT information lines (no request to the DUT)
        return args.length ? "인자 없는 명령입니다" : "";
      case "DUTPOLL":
        return args.length === 1 && (args[0] === "FRAME" || args[0] === "BINTERVAL") ? "" : "DUTPOLL 인자 오류";
      case "POLLRATE":
        if (args.length === 1 && args[0] === "OFF") return "";
        return args.length === 1 && isInt(ints[0]) && ints[0] >= LIMITS.pollrate.min && ints[0] <= LIMITS.pollrate.max ? "" : "POLLRATE 인자 오류";
      case "MCAP":
        if (args.length === 1 && args[0] === "OFF") return "";
        return args.length === 1 && isInt(ints[0]) && ints[0] >= LIMITS.mcap.minMs && ints[0] <= LIMITS.mcap.maxMs ? "" : "MCAP 인자 오류";
      case "CLICKCH":
        if (args.length === 1 && args[0] === "off") return "";
        return args.length === 3 && checkTarget(args[0]) && WIRINGS.includes(args[1]) && ONSETS.includes(args[2]) ? "" : "CLICKCH 인자 오류";
      case "CLICKRUN": {
        const [iv, du, n] = ints;
        if (ints.length !== 3 || !ints.every(isInt)) return "CLICKRUN 인자 오류";
        if (du < 1 || du >= iv || iv > LIMITS.click.maxIntervalMs || n < 1 || n > LIMITS.click.maxCount) return "CLICKRUN 범위 오류";
        if (du > LIMITS.click.maxHoldMs) return `누름 유지 ${du} ms > ${LIMITS.click.maxHoldMs} ms`;
        if (ctx.closer) {
          const c = closerOf(ctx.closer);
          if (du > c.maxMs && (!ctx.stim || ctx.stim.mode !== "rand")) return `누름 유지 ${du} ms > 클로저 한계 ${c.maxMs} ms`;
          if (ctx.stim !== undefined) {
            const cc = closerCheck(iv, du, ctx.stim, c);
            if (cc.error) return cc.error;
          }
        }
        return "";
      }
      case "CLOSERLIM":
        // the named profiles, or custom limits no looser than SWITCH (the page sends those only to keep a board's
        // tighter value when the chosen profile is tighter in the other one: closerPlan)
        if (args.length === 1 && (args[0] === "SWITCH" || args[0] === "HALL")) return "";
        return args.length === 2 && ints.every(isInt) && ints[0] >= 1 && ints[0] <= CLOSER.switch.maxMs && ints[1] >= 1 && ints[1] <= CLOSER.switch.dutyPct
          ? ""
          : `CLOSERLIM 인자 오류 (SWITCH, HALL 또는 1–${CLOSER.switch.maxMs} ms · 1–${CLOSER.switch.dutyPct} %)`;
      case "STIM":
        return checkStim(args);
      case "SOLRUN": {
        const [iv, du, n] = ints;
        if (ints.length !== 3 || !ints.every(isInt)) return "SOLRUN 인자 오류";
        if (du < 1 || du >= iv || iv > LIMITS.sensor.maxIntervalMs || n < 1 || n > LIMITS.sensor.maxCount) return "SOLRUN 범위 오류";
        if (du > LIMITS.sensor.maxDurationMs) return `솔레노이드 ${du} ms > ${LIMITS.sensor.maxDurationMs} ms`;
        const sc = solCheck(iv, du, ctx.stim === undefined ? null : ctx.stim, solOf(ctx.sol));
        return sc.error || "";
      }
      default:
        return `이 페이지는 ${cmd} 명령을 보내지 않습니다`;
    }
  }

  // STIM OFF|FIXED | RAND a b c d [seed] | AB|ABX block a b c d [seed], within the firmware's ranges (no clamping needed)
  function checkStim(args) {
    const L = LIMITS.stim;
    if (args.length === 1 && (args[0] === "OFF" || args[0] === "FIXED")) return "";
    const ab = args[0] === "AB" || args[0] === "ABX";
    if (args[0] !== "RAND" && !ab) return "STIM 인자 오류";
    const rest = args.slice(ab ? 2 : 1);
    if (rest.length !== 4 && rest.length !== 5) return "STIM 인자 오류";
    const v = rest.slice(0, 4).map((a) => (/^\d{1,6}$/.test(a) ? Number(a) : NaN));
    if (!v.every(isInt)) return "STIM 인자 오류";
    const [imin, imax, hmin, hmax] = v;
    if (imin < 1 || hmin < 1 || imin > imax || hmin > hmax || hmax > L.maxHoldMs || imax > L.maxIntervalMs || imin <= hmax) return "STIM 범위 오류";
    if (ab) {
      const b = /^\d{1,6}$/.test(args[1]) ? Number(args[1]) : NaN;
      if (!(b >= 1 && b <= L.maxBlock)) return "STIM 블록 오류";
    }
    if (rest.length === 5 && Number.isNaN(parseSeed(rest[4]))) return "STIM seed 오류";
    return "";
  }

  // Does a CLICKCH; echo confirm the requested config?
  function clickchMatches(msg, settings) {
    return !!msg && msg.type === "clickch" && msg.target === settings.target && msg.wiring === settings.wiring && msg.onset === settings.onset;
  }

  // What a click sample's latency is measured from (README 작동 방식):
  //   sense + gnd/vcc     -> switch node edge (SENSE)
  //   sense + matrix      -> press: first scan of the row after the close; release: command (always act)
  //   act                 -> closer command
  function basisOf(sample, wiring) {
    if (sample.mode === "sensor") return "motion";
    if (sample.onset === "act") return "cmd";
    return wiring === "matrix" ? "scan" : "node";
  }
  const BASIS_LABEL = {
    node: "스위치 노드 엣지 (SENSE)",
    scan: "매트릭스 첫 스캔 (SENSE)",
    cmd: "클로저 명령 시각 (act)",
    motion: "MOTION 엣지 (J13)",
    slide: "슬라이드 시작 접점 (J21)",
  };

  return { IDLE_NOTE_MS, SHORT_HOLD_MS, timingNotes, FW_PREFIX, FW_SUPPORTED, POLLRATE_SINCE_PATCH, MCAP_SINCE_PATCH, hasMcap, SLIDE_SINCE_PATCH, hasSlide, DEVINFO_SINCE_PATCH, hasDevInfo, SERIAL_PRESENCE_SINCE_PATCH, scrubDutDesc, logText, DUT_LINE_MAX, continuousFwError, CONTINUOUS, MEASURE_NAME, gapStatus, idleGapMs, continuousCheck, slideFields, STIM_SINCE_PATCH, CLOSER_SINCE_PATCH, SOL_SINCE_PATCH, STIM_MODES, CLOSER, CLOSER_NAME, CLOSER_WORST_EXTRA_MS, SOLENOID, SOL_WAIT_MARGIN_MS, solWaitFree, solWaitFreeIv, RESET_CAUSES, FAILSAFE, failsafeMessage, hasCloserLimits, hasSolLimits, solLimits, solCheck, closerLimits, closerPlan, closerSatisfies, closerCheck, closerSuggest, closerName, hasPollrate, hasStim, stimRanges, stimClamp, parseSeed, seedHex, planStim, cycleMs, stimMatches, checkStim, LIMITS, FLAGS, USB_IDS, BUTTONS, WIRINGS, ONSETS, BASIS_LABEL, splitLine, parseFw, checkFirmware, parseRes, parseLine, checkTarget, planClick, planSensor, checkCommand, clickchMatches, basisOf };
});
