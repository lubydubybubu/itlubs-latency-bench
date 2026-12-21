/* itlubs-bench v0.9 serial protocol (firmware/h743, FW 0.11.x), page side.
 *
 * Source of truth: the comment block at the top of firmware/h743/src/main.c, the out() format
 * strings in src/ctl.c, src/main.c, src/usbh.c, src/pollrate.c and src/guard.c, and the expected lines in
 * test/test_ctl.c and test/test_pollrate.c. Nothing here invents a command: the page sends only
 *   STATUS, CLICKCH, CLICKRUN, SOLRUN, DUTPOLL, POLLRATE (0.11.1+), STIM (0.11.3+), STOP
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

  // Firmware limits (src/ctl.h, src/ctl.c command()).
  //   CTL_MAX_ON_MS 500: hardware guard (guard.c) cuts every actuator output after 500 ms on.
  //   CTL_GUARD_MARGIN_MS 2: SOLRUN duration <= 500 - 2 = 498 ms, else ERR;cmd=SOLRUN;reason=args.
  //   CLICKRUN: interval <= 60000 ms, hold < interval, count <= 100000. The closer itself is not a guarded
  //   output, but MARKER mirrors it and MARKER is under the 500 ms max-on guard: a hold of 500 ms or more
  //   trips ERR;cmd=GUARD;reason=max_on and latches the guard. The page therefore caps hold at 498 ms too.
  const LIMITS = {
    maxOnMs: 500,
    guardMarginMs: 2,
    sensor: { maxDurationMs: 498, maxCount: 100000, minIntervalMs: 1, maxIntervalMs: 60000 },
    click: { maxHoldMs: 498, maxCount: 100000, minIntervalMs: 1, maxIntervalMs: 60000 },
    lineMax: 63, // CMDQ_LINE_MAX 64 incl. the terminator
    pollrate: { min: 10, max: 4000 }, // PR_MIN, PR_MAX (src/pollrate.h)
    // STIM ranges (include/stim.h): hold 1..498 ms (STIM_HOLD_MAX_MS), interval <= 60000 ms (STIM_IV_MAX_MS) and
    // iv_min > hold_max (every cycle >= 1 ms off), block 1..100000 (STIM_BLOCK_MAX), phase U(0..999) µs, seed 32 bit
    stim: { maxHoldMs: 498, maxIntervalMs: 60000, maxBlock: 100000, phaseMaxUs: 999, maxSeed: 0xffffffff },
  };
  const STIM_MODES = ["fixed", "rand", "ab", "abx"];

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
      return { mode: "click", ...base, edge: f.edge, onset: f.onset, onsetUs: measured(f.onset_us), target: f.target || "", ...cycleFields(f) };
    }
    if ("motion_us" in f) {
      return { mode: "sensor", ...base, edge: "", motionUs: measured(f.motion_us), drive: f.drive || "", driveUs: measured(f.drive_us), ...cycleFields(f) };
    }
    return null;
  }

  // Any board line -> { type, ... }. Unknown lines -> { type: "other" }.
  function parseLine(line) {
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
      case "CLICKCH":
        return { type: "clickch", target: f.target || "", wiring: f.wiring || "", onset: f.onset || "" };
      case "ERR":
        return { type: "err", cmd: f.cmd || "", reason: f.reason || "", trips: num(f.trips), dropped: num(f.dropped), fields: f };
      case "DUT":
        return { type: "dut", state: f.state || "", vid: f.vid || "", pid: f.pid || "", speed: f.speed || "", ifaces: num(f.ifaces), poll: f.poll || "", step: f.step || "", reason: f.reason || "" };
      case "DUTIF":
        // period_us = report period polled for (svc_us / hb, may have decimals), svc_us = service interval,
        // hb = 1 | 2 | 3 | unsupported (0.11.2+; older firmware: period_us only)
        return { type: "dutif", fields: f, periodUs: num(f.period_us), svcUs: num(f.svc_us), hb: f.hb || "", mult: num(f.mult), mps: num(f.mps), binterval: num(f.binterval), polled: f.polled === "1" };
      case "DUTRATE":
        return { type: "dutrate", ifc: f.if || "", n: num(f.n), meanUs: num(f.mean_us), minUs: num(f.min_us), maxUs: num(f.max_us), periodUs: num(f.period_us), hb: f.hb || "", reportPeriodUs: num(f.report_period_us) };
      case "DUTPOLL":
        return { type: "dutpoll", mode: f.mode || "" };
      case "POLLRATE":
        return { type: "pollrate", state: f.state || "", n: num(f.n), want: num(f.want), skipped: num(f.skipped) || 0, ifc: f.if || "", tbHz: num(f.tb_hz) };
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
  function planClick(p) {
    const { target, wiring, onset, intervalMs, holdMs, count, dutPoll } = p;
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
    lines.push(`CLICKCH ${target} ${wiring} ${onset}`);
    if (st.line) lines.push(st.line);
    lines.push(`CLICKRUN ${intervalMs} ${holdMs} ${count}`);
    return { lines, settings: { mode: "click", target, wiring, onset, intervalMs, holdMs, count, dutPoll: dutPoll || "", stim: st.stim, cycleMs: cycleMs(st.stim, intervalMs) } };
  }

  // pollN: also arm a POLLRATE capture of pollN intervals before SOLRUN (the solenoid moves the sensor, the
  // reports stream). Only for 0.11.1+ (hasPollrate) with a DUT; the page leaves it out otherwise.
  function planSensor(p) {
    const { intervalMs, durationMs, count, dutPoll, pollN } = p;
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
    const lines = [];
    if (dutPoll) lines.push(`DUTPOLL ${dutPoll === "frame" ? "FRAME" : "BINTERVAL"}`);
    if (pollN) lines.push(`POLLRATE ${pollN}`);
    // DUTPOLL + POLLRATE + STIM + SOLRUN = 4 lines: within the 4-line cmdq even if they were queued at once
    if (st.line) lines.push(st.line);
    lines.push(`SOLRUN ${intervalMs} ${durationMs} ${count}`);
    return { lines, settings: { mode: "sensor", intervalMs, durationMs, count, dutPoll: dutPoll || "", pollN: pollN || 0, stim: st.stim, cycleMs: cycleMs(st.stim, intervalMs) } };
  }

  // Random ranges from the run's own interval / hold and a spread (%): interval and hold each
  // U[(1 - s) x, (1 + s) x], kept inside the firmware's clamps (hold 1..498, iv_min > hold_max, iv <= 60000), so the
  // board never has to clamp them. -> { ivMin, ivMax, holdMin, holdMax }
  function stimRanges(intervalMs, holdMs, spreadPct) {
    const L = LIMITS.stim;
    const s = Math.min(90, Math.max(0, Number(spreadPct) || 0)) / 100;
    const holdMax = Math.min(L.maxHoldMs, Math.max(1, Math.round(holdMs * (1 + s))));
    const holdMin = Math.min(holdMax, Math.max(1, Math.round(holdMs * (1 - s))));
    const ivMax = Math.min(L.maxIntervalMs, Math.max(holdMax + 1, Math.round(intervalMs * (1 + s))));
    const ivMin = Math.min(ivMax, Math.max(holdMax + 1, Math.round(intervalMs * (1 - s))));
    return { ivMin, ivMax, holdMin, holdMax };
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

  // Last gate before a line goes to the board: only the commands this page uses, within firmware limits.
  // Returns "" when the line may be sent, else the reason. EMOUT, CLOSE, OPEN, PULSE, RPTLOG are never sent.
  function checkCommand(line) {
    const s = String(line);
    if (s.length > LIMITS.lineMax) return "명령이 너무 깁니다";
    if (/[\r\n]/.test(s)) return "명령에 줄바꿈이 있습니다";
    const [cmd, ...args] = s.split(" ");
    const ints = args.map((a) => (/^\d+$/.test(a) ? Number(a) : NaN));
    switch (cmd) {
      case "STATUS":
      case "STOP":
        return args.length ? "인자 없는 명령입니다" : "";
      case "DUTPOLL":
        return args.length === 1 && (args[0] === "FRAME" || args[0] === "BINTERVAL") ? "" : "DUTPOLL 인자 오류";
      case "POLLRATE":
        if (args.length === 1 && args[0] === "OFF") return "";
        return args.length === 1 && isInt(ints[0]) && ints[0] >= LIMITS.pollrate.min && ints[0] <= LIMITS.pollrate.max ? "" : "POLLRATE 인자 오류";
      case "CLICKCH":
        if (args.length === 1 && args[0] === "off") return "";
        return args.length === 3 && checkTarget(args[0]) && WIRINGS.includes(args[1]) && ONSETS.includes(args[2]) ? "" : "CLICKCH 인자 오류";
      case "CLICKRUN": {
        const [iv, du, n] = ints;
        if (ints.length !== 3 || !ints.every(isInt)) return "CLICKRUN 인자 오류";
        if (du < 1 || du >= iv || iv > LIMITS.click.maxIntervalMs || n < 1 || n > LIMITS.click.maxCount) return "CLICKRUN 범위 오류";
        if (du > LIMITS.click.maxHoldMs) return `누름 유지 ${du} ms > ${LIMITS.click.maxHoldMs} ms`;
        return "";
      }
      case "STIM":
        return checkStim(args);
      case "SOLRUN": {
        const [iv, du, n] = ints;
        if (ints.length !== 3 || !ints.every(isInt)) return "SOLRUN 인자 오류";
        if (du < 1 || du >= iv || iv > LIMITS.sensor.maxIntervalMs || n < 1 || n > LIMITS.sensor.maxCount) return "SOLRUN 범위 오류";
        if (du > LIMITS.sensor.maxDurationMs) return `솔레노이드 ${du} ms > ${LIMITS.sensor.maxDurationMs} ms`;
        return "";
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
  };

  return { FW_PREFIX, FW_SUPPORTED, POLLRATE_SINCE_PATCH, STIM_SINCE_PATCH, STIM_MODES, hasPollrate, hasStim, stimRanges, stimClamp, parseSeed, seedHex, planStim, cycleMs, stimMatches, checkStim, LIMITS, FLAGS, USB_IDS, BUTTONS, WIRINGS, ONSETS, BASIS_LABEL, splitLine, parseFw, checkFirmware, parseRes, parseLine, checkTarget, planClick, planSensor, checkCommand, clickchMatches, basisOf };
});
