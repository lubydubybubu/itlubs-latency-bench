/* CSV / JSON export of one measurement session. Pure functions; window.BenchExport in the browser,
 * module.exports under node.
 *
 * session = {
 *   page, deviceName, deviceSettings (free text: polling, DPI, modes, debounce...), mock, startedAt, finishedAt, end ("done" | "stopped" | "incomplete"),
 *   board: { fw, tbHz }, dut: { state, vid, pid, speed, binterval, periodUs, poll },
 *   settings: planClick / planSensor settings, samples: [parseRes samples + basis],
 *   polling: BenchPollrate.summary() or null (measured polling rate: from this sensor run's POLLRATE capture or
 *            the last stand-alone measurement of the same DUT)
 * }
 *
 * CSV: "# key,value" metadata lines, then one header row and one row per RES line, in arrival order.
 * A flagged row (flag != 0) has an empty latency_us: the firmware's 0 there is a placeholder, not a value.
 * Per latency series (press / release, sensor latency) the metadata and JSON stats also carry the latency-derived
 * 실 폴링레이트 (BenchStats.effectivePolling): <series>_mean_us, _std_us, _t_eff_us, _eff_poll_hz, _eff_poll_range_hz;
 * eff_poll_bound_hz = the host polling rate (BenchPollrate.hostPollHz), and <series>_eff_poll_warn when the value is
 * above max(1.3, 1 + 4 / sqrt(n)) x that bound (onset phase-locked to the reports: docs/firmware-behavior-notes.md).
 *
 * Firmware 0.11.8 (board v1.1 J21): sensor rows add slide, slide_us, e2e_us, wake_us (columns appended): the end-to-end
 * latency from the slide start and the part the MOTION-based latency leaves out (e2e = latency + wake); stats series
 * e2e and wake, metadata e2e_* / wake_* / e2e_minus_latency_*.
 * Measurement mode (session.settings.measure): "rest" (rest-then-press, the headline) or "continuous" (short intervals
 * that keep the device awake, Protocol.CONTINUOUS): measure_mode, and continuous runs leave their first
 * CONTINUOUS.warmup cycles out of every statistic, and every row whose measured idle gap
 * (gap_us, columns gap_us / gap_check) was >= CONTINUOUS.maxGapMs or not measured (continuous_* metadata); the A/B
 * groups and verdict use the same rows; the file name carries _continuous. measure_warmup_rows keeps its name but
 * counts cycles (row index <= N, rows of index N+1 on count): a click cycle is two raw rows (press + release), so the
 * click warm-up of 10 clicks is 20 raw rows, a sensor cycle one row; measure_warmup_unit says so and
 * measure_warmup_raw_rows is the number of raw rows of this session it left out.
 * Sensor headline (owner decision 2026-12-31, sensorHeadline): the review value of a sensor run is the end-to-end
 * latency (series e2e: J21 slide start -> first motion report) whenever the run has valid end-to-end rows; the
 * MOTION-based latency (series latency: MOTION -> report) is then a breakdown value (MCU / USB side, next to the
 * sensor side slide start -> MOTION = wake). Without J21 rows (board v1.0, J21 not wired, firmware < 0.11.8) the
 * MOTION-based latency is shown instead, labelled "after sensor detection" (not end-to-end). Metadata headline_kind
 * (end_to_end | motion_after_detect), headline_series, headline_label, headline_note, breakdown_*. The owner decision
 * is about the latency headline only: the 실 폴링레이트 estimates the report period, so it always comes from the
 * MOTION-based latency (latency_eff_poll_*, eff_poll_primary_series = latency, with the phase-lock warning), with or
 * without J21. The end-to-end std mixes in the sensor frame / wake jitter and reads low, so it is never shown as a
 * polling rate: only as the reference spread e2e_std_us (e2e_spread_note). The A/B test stays on the MOTION-based latency.
 * Wireless DUT (session.wireless, marked by the user): the 실 폴링레이트 is shown without any comparison to the advertised /
 * declared (host) polling rate: no eff_poll_bound_hz, no <s>_eff_poll_warn; wireless = yes.
 *
 * Firmware 0.11.9 (DUTINFO): session.dutInfo = BenchDevInfo.forSession(...) (기기 정보: fields, source auto/user, auto
 * summary, raw descriptors): metadata dut_manufacturer ... dut_interfaces after every older key, JSON dutInfo. The
 * serial number is never exported.
 *
 * Firmware 0.11.5: click runs add closer_profile / closer_max_ms / closer_duty_pct (the limits checked before the run),
 * every session failsafe (ERR;cmd=FAILSAFE reason that ended it, "" otherwise), both after the older keys.
 *
 * Stimulus timing (firmware 0.11.3+, STIM): session.stim = the RUN line's { stim, seed, seedSrc, block, ivMinMs, ..., clamped }
 * (null: older firmware, fixed). CSV rows carry the cycle plan (stim, blk, iv_us, hold_us, phase_us, dt_us); metadata
 * stim_*; for AB / ABX runs the block-pair test (lib/abtest.js) per series: <s>_ab_n_a ... <s>_ab_verdict, and the
 * run verdict ab_verdict. AB runs take the 실 폴링레이트 from the B (randomized) rows only, while <s>_count / _mean_us /
 * _std_us (and JSON stats.<s>) stay the pooled A + B stats; the B rows' own count / mean / std are <s>_eff_poll_count /
 * _mean_us / _std_us, and each block type has <s>_a_* and <s>_b_* (JSON stats.<s>.blockA / blockB). */
(function (root, factory) {
  const deps =
    typeof module === "object" && module.exports
      ? { stats: require("./stats.js"), protocol: require("./protocol.js"), ab: require("./abtest.js"), pollrate: require("./pollrate.js") }
      : { stats: root.BenchStats, protocol: root.BenchProtocol, ab: root.BenchAB, pollrate: root.BenchPollrate };
  const api = factory(deps.stats, deps.protocol, deps.ab, deps.pollrate);
  if (typeof module === "object" && module.exports) module.exports = api;
  else root.BenchExport = api;
})(typeof self !== "undefined" ? self : this, function (Stats, Protocol, AB, PR) {
  "use strict";

  const COLUMNS = ["index", "edge", "latency_us", "flag", "flag_text", "basis", "onset", "onset_us", "motion_us", "total_us", "drive", "drive_us", "target", "stim", "blk", "iv_us", "hold_us", "phase_us", "dt_us", "slide", "slide_us", "e2e_us", "wake_us", "gap_us", "gap_check"];

  // RFC 4180 quoting; cells that a spreadsheet would run as a formula get a leading apostrophe. Spreadsheets in
  // locales that split on ";" ignore the comma quoting, so text after a ";" that would start a formula there gets
  // the apostrophe too (free text only: the device name and settings), and ";" is quoted.
  function cell(v) {
    if (v === null || v === undefined) return "";
    let s = typeof v === "number" ? (Number.isFinite(v) ? String(v) : "") : String(v);
    if (typeof v !== "number" && /^[=+\-@\t\r]/.test(s)) s = `'${s}`;
    if (typeof v !== "number") s = s.replace(/;(?=[=+\-@\t\r])/g, ";'");
    return /[",;\r\n]/.test(s) ? `"${s.replace(/"/g, '""')}"` : s;
  }
  const row = (cells) => cells.map(cell).join(",");

  // out.push(...list) without the spread: a spread passes every element as a call argument, and a long list throws
  // RangeError (the argument-count limit); test/sync-rules.test.mjs forbids spread arguments in served files
  function append(out, list) {
    for (let i = 0; i < list.length; i++) out.push(list[i]);
    return out;
  }

  function metadata(session) {
    const s = session.settings || {};
    const d = session.dut || {};
    const b = session.board || {};
    const out = [
      ["format", "itlubs-bench-h743-samples/1"],
      ["device_name", session.deviceName || ""],
      ["device_settings", session.deviceSettings || ""],
      ["board", "itlubs-bench v0.9 (STM32H743)"],
      ["firmware", b.fw || ""],
      ["tb_hz", b.tbHz ?? ""],
      ["page", session.page || ""],
      ["virtual_board", session.mock ? "yes (가상 보드: 실측값 아님)" : "no"],
      ["mode", s.mode === "sensor" ? "sensor (SOLRUN)" : "click (CLICKCH/CLICKRUN)"],
      ["interval_ms", s.intervalMs ?? ""],
    ];
    if (s.mode === "sensor") out.push(["duration_ms", s.durationMs ?? ""]);
    else out.push(["hold_ms", s.holdMs ?? ""], ["target", s.target || ""], ["wiring", s.wiring || ""], ["onset", s.onset || ""]);
    out.push(
      ["count", s.count ?? ""],
      ["dut_poll", s.dutPoll || d.poll || ""],
      ["dut", d.vid ? `${d.vid}:${d.pid} ${d.speed || ""}`.trim() : d.state || ""],
      ["dut_binterval", d.binterval ?? ""],
      ["dut_period_us", d.periodUs ?? ""],
      ["capture", "board-host"],
      ["started_at", session.startedAt || ""],
      ["finished_at", session.finishedAt || ""],
      ["end", session.end || ""],
      ["latency", s.mode === "sensor" ? "first HID motion report - MOTION edge (us)" : "first HID report with the target changed - onset (us)"],
    );
    if (s.mode === "sensor") append(out, headlineMeta(session));
    append(out, stimMeta(session));
    append(out, effPollingMeta(session));
    append(out, pollingMeta(session.polling));
    append(out, measureMeta(session));
    if (s.mode === "sensor") append(out, slideMeta(session));
    if (s.mode !== "sensor")
      out.push(["closer_offset_note", "SENSE edge detection delay ~0.67 us (simulation, range 0.22-5.48 us) NOT subtracted; needs calibration on hardware"]);
    // firmware 0.11.5: the closer limits the run was checked against, and a fail-safe stop that ended it (appended:
    // the keys above keep their order)
    if (s.mode !== "sensor" && s.closer) out.push(["closer_profile", s.closer.profile || ""], ["closer_max_ms", s.closer.maxMs ?? ""], ["closer_duty_pct", s.closer.dutyPct ?? ""]);
    out.push(["failsafe", session.failsafe || ""]);
    append(out, dutInfoMeta(session.dutInfo));
    return out;
  }

  // 기기 정보 (firmware 0.11.9 DUTINFO, lib/devinfo.js): the fields as shown when the run started, auto-filled from the
  // DUT's descriptors or typed by the user (dut_info_source says which), appended after every older key. The raw
  // descriptors are in the JSON only (dutInfo.raw); the serial number is never exported.
  function dutInfoMeta(info) {
    const f = (info && info.fields) || {};
    const src = (info && info.source) || {};
    const a = info && info.auto;
    const srcText = Object.keys(f)
      .map((k) => `${k}=${src[k] || "none"}`)
      .join(" ");
    return [
      ["dut_manufacturer", f.manufacturer || ""],
      ["dut_product", f.product || ""],
      ["dut_vid_pid", f.vidPid || ""],
      ["dut_bcd_device", f.bcdDevice || ""],
      ["dut_declared_poll", f.declaredPoll || ""],
      ["dut_usb_speed", f.speed || ""],
      ["dut_info_source", info ? srcText : "none (firmware < 0.11.9 or no DUT information)"],
      ["dut_info_complete", a ? (a.complete ? "yes" : "no (lines missing)") : ""],
      ["dut_interfaces", a ? a.interfaces.map((x) => `if${x.if}: ${x.text || "-"}`).join(" | ") : ""],
    ];
  }

  // ------------------------------------------------------------ measurement mode, wireless, slide start
  const isContinuous = (session) => ((session.settings || {}).measure || "rest") === "continuous";
  const warmupRows = (session) => (isContinuous(session) ? Protocol.CONTINUOUS.warmup : 0);
  // a row counts in the statistics (cards, A/B groups and verdict, exports' stats): past the run's warm-up and, in a
  // continuous-use session, with a measured idle gap below the threshold (Protocol.gapStatus: measured, not planned).
  // Raw rows (CSV / JSON samples) and block indices are never changed.
  const rowCounts = (session, x) => !(x.index <= warmupRows(session)) && (!isContinuous(session) || Protocol.gapStatus(x) === "ok");
  // continuous session: rows past the warm-up whose measured gap was over the threshold or not measured. One loop,
  // no intermediate arrays and no Math.max(...gaps): a maximum continuous run (100,000 clicks = 200,000 rows) must not
  // hit the argument-count limit. maxGapUs is the largest measured (finite) gap, null when no row has one.
  function gapCheck(session) {
    if (!isContinuous(session)) return null;
    const samples = session.samples || [];
    const warm = warmupRows(session);
    let rows = 0, over = 0, unverified = 0, maxGapUs = null;
    for (let i = 0; i < samples.length; i++) {
      const x = samples[i];
      if (x.index <= warm) continue;
      rows++;
      const st = Protocol.gapStatus(x);
      if (st === "over") over++;
      else if (st === "unverified") unverified++;
      if (Number.isFinite(x.gapUs) && (maxGapUs === null || x.gapUs > maxGapUs)) maxGapUs = x.gapUs;
    }
    return { rows, used: rows - over - unverified, over, unverified, maxGapUs, qualified: rows > 0 && !over && !unverified };
  }
  // measure_warmup_rows counts cycles (the row index), not raw rows: say which, and how many raw rows that was
  function warmupUnit(session) {
    const n = Protocol.CONTINUOUS.warmup;
    if (!isContinuous(session)) return "none (rest-then-press: no warm-up)";
    return (session.settings || {}).mode === "sensor"
      ? `cycles (row index <= ${n}); one raw row per solenoid cycle, so ${n} cycles = ${n} raw rows`
      : `clicks (row index <= ${n}); each click is two raw rows (press + release), so ${n} clicks = ${2 * n} raw rows`;
  }
  function warmupRawRows(session) {
    const samples = session.samples || [];
    const warm = warmupRows(session);
    let n = 0;
    for (let i = 0; i < samples.length; i++) if (samples[i].index <= warm) n++;
    return n;
  }
  function measureMeta(session) {
    const out = [
      ["measure_mode", isContinuous(session) ? "continuous (연속 사용: separate from the rest-then-press headline)" : "rest (휴지 후 입력: headline)"],
      ["measure_warmup_rows", warmupRows(session)],
      ["measure_warmup_unit", warmupUnit(session)],
      ["measure_warmup_raw_rows", warmupRawRows(session)],
      ["wireless", session.wireless ? "yes" : "no"],
    ];
    if (isContinuous(session)) {
      const g = gapCheck(session);
      out.push(
        ["measure_rule", `every idle gap between two inputs < ${Protocol.CONTINUOUS.maxGapMs} ms (shortest inactivity threshold in the analyzed firmware, docs/firmware-behavior-notes.md F5), checked per row on the measured gap_us (firmware command timestamps); rows with index <= ${Protocol.CONTINUOUS.warmup} (warm-up) and rows whose gap was >= ${Protocol.CONTINUOUS.maxGapMs} ms or not measured are excluded from every statistic incl. the A/B test`],
        ["continuous_qualified", g.qualified ? "yes" : "no (see continuous_gap_over_rows / continuous_gap_unverified_rows)"],
        ["continuous_rows_used", g.used],
        ["continuous_gap_over_rows", g.over],
        ["continuous_gap_unverified_rows", g.unverified],
        ["continuous_gap_max_us", r3(g.maxGapUs)],
      );
    }
    if (session.wireless) out.push(["wireless_note", "wireless DUT: the 실 폴링레이트 is not compared with the advertised / declared polling rate (no bound, no warning)"]);
    return out;
  }
  // sensor runs: the end-to-end latency from the slide start (0.11.8, J21) next to the MOTION-based one, and their
  // difference per row (wake = MOTION - slide start = e2e - latency)
  function slideMeta(session) {
    const sr = seriesOf(session);
    const rows = (session.samples || []).filter((x) => x.slide);
    const contact = rows.filter((x) => x.slide === "contact").length;
    const ambiguous = rows.filter((x) => x.slide === "ambiguous").length;
    const e2e = Stats.summarize(sr.e2e || []);
    const wake = Stats.summarize(sr.wake || []);
    const slide = Stats.summarize(sr.slide || []);
    const out = [
      ["e2e_definition", "first HID motion report - slide start (us): slide-start contact J21 opens at the first micrometres of travel (hardware/README.md 3.8); includes the sensor wake and the motion sync wait"],
      ["slide_rows", rows.length ? `${contact} of ${rows.length} with the contact` : "none (firmware < 0.11.8 or board without J21)"],
      ["slide_ambiguous_rows", ambiguous],
      ["e2e_count", e2e.count],
      ["e2e_mean_us", r3(e2e.mean)],
      ["e2e_std_us", r3(e2e.std)],
      ["e2e_median_us", r3(e2e.median)],
      ["e2e_minus_latency_mean_us", r3(wake.mean)],
      ["e2e_minus_latency_std_us", r3(wake.std)],
      ["slide_delay_mean_us", r3(slide.mean)],
      ["slide_delay_std_us", r3(slide.std)],
    ];
    const neg = (sr.wake || []).filter((v) => v < 0).length;
    if (neg) out.push(["wake_negative_rows", `${neg} row(s) with MOTION before the slide start: check the contact and the sensor`]);
    return out;
  }

  // ------------------------------------------------------------ sensor headline (owner decision 2026-12-31)
  // end_to_end: J21 slide start -> first motion report (series e2e), the review value. motion_after_detect: MOTION ->
  // first motion report (series latency), only when the run has no valid end-to-end row; it leaves out the sensor side
  // (slide start -> MOTION: sensor wake, frame, motion sync wait), so it is never called end-to-end.
  const HEADLINE = {
    end_to_end: {
      series: "e2e",
      label: "end-to-end latency: J21 slide start -> first HID motion report (us), the review headline",
      note: "latency_us (MOTION -> report) is a breakdown value: MCU / USB side; the sensor side is slide start -> MOTION (breakdown_sensor_side_*)",
    },
    motion_after_detect: {
      series: "latency",
      label: "latency after sensor detection: MOTION edge -> first HID motion report (us)",
      note: "NOT end-to-end: no valid J21 slide-start rows (board v1.0, J21 not wired, or firmware < 0.11.8), so the sensor side (slide start -> MOTION: sensor wake, motion sync wait) is not included",
    },
  };
  // click sessions: null. Counts the same rows as the statistics (warm-up and continuous-use gaps out).
  function sensorHeadline(session) {
    if ((session.settings || {}).mode !== "sensor") return null;
    const kind = (seriesOf(session).e2e || []).length > 0 ? "end_to_end" : "motion_after_detect";
    return { kind, series: HEADLINE[kind].series, label: HEADLINE[kind].label, note: HEADLINE[kind].note };
  }
  // which slide-start rows the run has (0.11.8, J21), for the end-to-end card: "contact" (at least one row with the
  // contact signal), "ambiguous" (rows, none with the contact, some with an uncertain signal: no end-to-end value)
  // or "none" (no row with a contact or an uncertain signal: firmware < 0.11.8, or slide=none on every row)
  function slideStatus(session) {
    const rows = ((session && session.samples) || []).filter((x) => x.slide);
    const contact = rows.filter((x) => x.slide === "contact").length;
    const ambiguous = rows.filter((x) => x.slide === "ambiguous").length;
    const kind = contact ? "contact" : ambiguous ? "ambiguous" : "none";
    return { kind, rows: rows.length, contact, ambiguous };
  }
  // the split of the end-to-end latency on the same rows: sensor side (slide start -> MOTION = wake) + MCU / USB side
  // (MOTION -> report = latency); rows with both valid (flag 0, latency, e2e and wake measured), as the wake series
  function sensorBreakdown(session) {
    const has = (v) => v !== null && v !== undefined;
    const rows = (session.samples || []).filter((x) => rowCounts(session, x) && x.flag === 0 && has(x.latencyUs) && has(x.e2eUs) && has(x.wakeUs));
    return {
      sensor: Stats.summarize(rows.map((x) => x.wakeUs)),
      mcuUsb: Stats.summarize(rows.map((x) => x.latencyUs)),
      e2e: Stats.summarize(rows.map((x) => x.e2eUs)),
    };
  }
  function headlineMeta(session) {
    const h = sensorHeadline(session);
    const out = [
      ["headline_kind", h.kind],
      ["headline_series", h.series],
      ["headline_label", h.label],
      ["headline_note", h.note],
      // the 실 폴링레이트 estimates the report period: always MOTION -> report, whatever the headline is
      ["eff_poll_primary_series", "latency"],
      ["eff_poll_primary_source", "std of the MOTION-based latency (latency_us, MOTION -> report); the end-to-end std mixes in the sensor frame / wake jitter and reads low, so it is not used as a polling rate"],
    ];
    if (h.kind === "end_to_end") out.push(["e2e_spread_note", "e2e_std_us is the end-to-end spread (reference only): it includes the sensor side jitter and is not a polling rate"]);
    if (h.kind === "end_to_end") {
      const b = sensorBreakdown(session);
      out.push(
        ["breakdown_rows", b.e2e.count],
        ["breakdown_sensor_side", "slide start -> MOTION (us): sensor wake, frame, motion sync wait (= wake_us)"],
        ["breakdown_sensor_side_mean_us", r3(b.sensor.mean)],
        ["breakdown_sensor_side_median_us", r3(b.sensor.median)],
        ["breakdown_mcu_usb_side", "MOTION -> first HID motion report (us): DUT MCU, USB polling (= latency_us)"],
        ["breakdown_mcu_usb_side_mean_us", r3(b.mcuUsb.mean)],
        ["breakdown_mcu_usb_side_median_us", r3(b.mcuUsb.median)],
      );
    }
    return out;
  }

  // ------------------------------------------------------------ stimulus timing and the A/B test
  const stimMode = (session) => (session.stim && session.stim.stim) || "fixed";
  const isAb = (session) => stimMode(session) === "ab" || stimMode(session) === "abx";
  const AB_SERIES = { click: ["press", "release"], sensor: ["latency"] };
  const AB_VERDICT_TEXT = {
    suspect: "패턴 감지 의심",
    differs: "A/B 차이 있음 (패턴 감지 아님)",
    none: "차이 없음",
    insufficient: "표본 부족",
    reference: "참고 (ABX: 위상 고정과 구분 불가)",
  };
  const AB_REASON_TEXT = { pairs: "완전한 쌍 부족", nonfinite: "비유한 통계량", slowpoll: "폴링 1 kHz 미만", block: "블록 정보 없음" };

  // rows of the A/B test per series (flag-0 rows of the AB/ABX run): click press/release, sensor latency
  function abRows(session) {
    const samples = session.samples || [];
    // warm-up rows and rows whose continuous-use gap failed keep their place (index, blk) but no latency
    const row = (x) => ({ index: x.index, blk: x.blk, stim: x.stim, latency: rowCounts(session, x) ? x.latencyUs : null, flag: x.flag });
    if ((session.settings || {}).mode === "sensor") return { latency: samples.map(row) };
    return { press: samples.filter((x) => x.edge === "press").map(row), release: samples.filter((x) => x.edge === "release").map(row) };
  }

  // per series of an AB / ABX session: count / mean / std / 실 폴링레이트 of all valid A (fixed) rows and all valid
  // B (rand) rows (Stats.effectivePolling objects); {} otherwise
  function abGroups(session) {
    if (!isAb(session)) return {};
    const out = {};
    for (const [k, list] of Object.entries(abRows(session))) {
      const ok = list.filter((x) => x.flag === 0 && Number.isFinite(x.latency));
      const grp = (st) => Stats.effectivePolling(ok.filter((x) => x.stim === st).map((x) => x.latency), undefined, { maxHz: effBoundHz(session) });
      out[k] = { a: grp("fixed"), b: grp("rand") };
    }
    return out;
  }

  // A/B verdict of an AB / ABX session (null otherwise): lib/abtest.js abVerdict + the rule of STIMULUS.md
  // (no verdict when the DUT polls slower than 1 kHz; ABX is reference only). -> { verdict, text, reason, reasonText,
  // mode, m, alphaPerTest, series: { <s>: seriesTest + effA/effB }, minPairs, pairsWanted }
  function abResult(session) {
    if (!isAb(session) || !AB) return null;
    const block = session.stim.block;
    const rows = abRows(session);
    const mode = stimMode(session);
    let r;
    if (!(block >= 1)) r = { verdict: "insufficient", reason: "block", m: 2 * Object.keys(rows).length, alphaPerTest: null, series: {} };
    else r = AB.abVerdict(rows, block);
    const period = (session.dut || {}).periodUs;
    if (r.verdict !== "insufficient" && period > 1000) r = { ...r, verdict: "insufficient", reason: "slowpoll" };
    // 실 폴링레이트 of each group (A = fixed rows, B = rand rows, all valid rows of the run), same formula as the cards
    for (const [k, g] of Object.entries(abGroups(session))) if (r.series[k]) r.series[k] = { ...r.series[k], effA: g.a, effB: g.b };
    const verdict = mode === "abx" && r.verdict !== "insufficient" ? "reference" : r.verdict;
    return {
      ...r,
      mode,
      verdict,
      rawVerdict: r.verdict,
      text: AB_VERDICT_TEXT[verdict],
      reasonText: r.reason ? AB_REASON_TEXT[r.reason] || r.reason : "",
      minPairs: AB.MIN_PAIRS,
      pairsWanted: 16,
    };
  }

  function stimMeta(session) {
    const st = session.stim;
    const set = (session.settings || {}).stim;
    const out = [["stim_mode", stimMode(session) + (st ? "" : set === null || set === undefined ? " (firmware without STIM)" : "")]];
    if (st && st.stim && st.stim !== "fixed")
      out.push(
        ["stim_seed", st.seed || ""],
        ["stim_seed_src", st.seedSrc || ""],
        ["stim_block", st.block ?? ""],
        ["stim_iv_min_ms", st.ivMinMs ?? ""],
        ["stim_iv_max_ms", st.ivMaxMs ?? ""],
        ["stim_hold_min_ms", st.holdMinMs ?? ""],
        ["stim_hold_max_ms", st.holdMaxMs ?? ""],
        ["stim_phase_max_us", st.phaseMaxUs ?? ""],
        ["stim_clamped", st.clamped ? 1 : 0],
      );
    const ab = abResult(session);
    if (ab) {
      out.push(
        ["ab_verdict", ab.verdict],
        ["ab_verdict_text", ab.text + (ab.reasonText ? ` (${ab.reasonText})` : "")],
        ["ab_tests_m", ab.m],
        ["ab_alpha_per_test", ab.alphaPerTest ?? ""],
        ["ab_rows", "<s>_ab_n/mean/sd_*: rows of the complete pairs after the warm-up (the tested rows); <s>_a_* / <s>_b_*: all valid rows of A / B blocks"],
        ["ab_rule", "paired sign-flip test per block pair (warm-up min(20, block/10) dropped, >= 20 rows per block), one-sided both ways on mean and ln sd; suspect if A faster or narrower at p <= 0.001/m; >= 12 pairs; no verdict if the DUT polls slower than 1 kHz; ABX reference only (firmware/h743/STIMULUS.md)"],
      );
      for (const [k, t] of Object.entries(ab.series))
        out.push(
          [`${k}_ab_n_a`, t.nA],
          [`${k}_ab_n_b`, t.nB],
          [`${k}_ab_mean_a_us`, r3(t.meanA)],
          [`${k}_ab_mean_b_us`, r3(t.meanB)],
          [`${k}_ab_dmean_us`, r3(t.dMean)],
          [`${k}_ab_dmean_sd_us`, r3(t.dMeanSd)],
          [`${k}_ab_sd_a_us`, r3(t.sdA)],
          [`${k}_ab_sd_b_us`, r3(t.sdB)],
          [`${k}_ab_sd_ratio`, r3(t.sdRatio)],
          [`${k}_ab_eff_poll_a_hz`, r3(t.effA && t.effA.ok ? t.effA.hz : null)],
          [`${k}_ab_eff_poll_b_hz`, r3(t.effB && t.effB.ok ? t.effB.hz : null)],
          [`${k}_ab_pairs`, t.pairs],
          [`${k}_ab_pairs_dropped`, t.dropped],
          [`${k}_ab_p_method`, t.method === "mc" ? `monte carlo (${AB.MC_DRAWS} draws)` : t.method],
          [`${k}_ab_p_faster`, t.pFaster],
          [`${k}_ab_p_slower`, t.pSlower],
          [`${k}_ab_p_narrower`, t.pNarrower],
          [`${k}_ab_p_wider`, t.pWider],
          [`${k}_ab_verdict`, abSeriesVerdict(ab, t)],
        );
    }
    return out;
  }
  // per series: which way it crossed the per-test threshold (the run verdict combines all series)
  function abSeriesVerdict(ab, t) {
    if (ab.rawVerdict === "insufficient" || t.pairs < ab.minPairs) return "insufficient";
    const a = ab.alphaPerTest;
    return t.pFaster <= a || t.pNarrower <= a ? "suspect" : t.pSlower <= a || t.pWider <= a ? "differs" : "none";
  }

  // series that carry a 실 폴링레이트 (latency-derived): click -> press, release; sensor -> the MOTION-based latency
  // only, also when the latency headline is end-to-end (e2e std carries sensor jitter, reads low); never motion
  const EFF_SERIES = { click: ["press", "release"], sensor: ["latency"] };
  const effKeys = (session) => EFF_SERIES[(session.settings || {}).mode === "sensor" ? "sensor" : "click"];
  // the host polling rate of the run: the latency-derived 실 폴링레이트 cannot honestly exceed it (Stats.effectivePolling `over`)
  function effBoundHz(session) {
    if (session.wireless) return null; // wireless: no comparison with the advertised / declared rate
    return PR.hostPollHz(session.dut || {}, (session.settings || {}).dutPoll || (session.dut || {}).poll || "");
  }
  function effPolling(session) {
    const series = seriesOf(session, { effective: true });
    const keys = effKeys(session);
    const maxHz = effBoundHz(session);
    return Object.fromEntries(keys.map((k) => [k, Stats.effectivePolling(series[k] || [], undefined, { maxHz })]));
  }

  // per series: count / mean / std of all valid rows (the same numbers as JSON stats.<s>: AB runs pool A + B), then
  // T_eff = sqrt(12) * std, eff_poll_hz = 1e6 / T_eff, range cross-check 1e6 * 0.98 / (p99 - p1) of the 실 폴링레이트
  // rows (AB: B only, with their own count / mean / std in <s>_eff_poll_*); AB runs add <s>_a_* and <s>_b_* per block type
  function effPollingMeta(session) {
    const out = [["eff_poll_method", "latency-derived: T_eff = sqrt(12) * std(latency), hz = 1e6 / T_eff; range = 1e6 * 0.98 / (p99 - p1); valid (flag 0) samples only, min 30; reads low if other jitter mixes in, high if the onset is phase-locked to the reports (motion sync etc.: <s>_eff_poll_warn above max(1.3, 1 + 4 / sqrt(n)) x eff_poll_bound_hz)"]];
    const mode = stimMode(session);
    out.push(["eff_poll_rows", mode === "ab" || mode === "abx" ? "B (randomized) blocks only" : mode === "rand" ? "all (randomized stimulus)" : "all (fixed interval: onsets may phase-lock to USB polling, can read high)"]);
    if (Number((session.dut || {}).hb) > 1) out.push(["eff_poll_hb_note", "high-bandwidth DUT: all reports of a microframe go out together, so the latency-derived rate caps at the 125 us service (~8 kHz)"]);
    const ab = isAb(session);
    out.push(["stats_rows", ab ? "all valid rows, A + B pooled (A / B split: <s>_a_*, <s>_b_*)" : "all valid rows"]);
    const all = seriesOf(session);
    const groups = abGroups(session);
    const bound = effBoundHz(session);
    out.push(["eff_poll_bound_hz", session.wireless ? "" : r3(bound)]);
    const OVER = (e) => `above ${Math.round(e.overFactor * 100) / 100} x the host polling rate (max(1.3, 1 + 4 / sqrt(n))): the latency is not spread over the report period (onset phase-locked to the reports, e.g. motion sync / frame sync); the value reads high, do not use it as the polling rate`;
    const effNote = (e) => (e.count < Stats.EFF_MIN_COUNT ? `insufficient samples (${e.count} < ${Stats.EFF_MIN_COUNT})` : "zero latency spread");
    for (const [k, e] of Object.entries(effPolling(session))) {
      const st = Stats.summarize(all[k] || []);
      out.push([`${k}_count`, st.count], [`${k}_mean_us`, r3(st.mean)], [`${k}_std_us`, r3(st.std)]);
      if (ab) out.push([`${k}_eff_poll_count`, e.count], [`${k}_eff_poll_mean_us`, r3(e.meanUs)], [`${k}_eff_poll_std_us`, r3(e.stdUs)]);
      out.push([`${k}_t_eff_us`, r3(e.tEffUs)], [`${k}_eff_poll_hz`, r3(e.hz)], [`${k}_eff_poll_range_hz`, r3(e.rangeHz)]);
      if (!e.ok) out.push([`${k}_eff_poll_note`, effNote(e)]);
      if (e.over) out.push([`${k}_eff_poll_warn`, OVER(e)]);
      const g = groups[k];
      if (g)
        for (const [p, x] of [["a", g.a], ["b", g.b]]) {
          out.push(
            [`${k}_${p}_count`, x.count],
            [`${k}_${p}_mean_us`, r3(x.meanUs)],
            [`${k}_${p}_std_us`, r3(x.stdUs)],
            [`${k}_${p}_t_eff_us`, r3(x.tEffUs)],
            [`${k}_${p}_eff_poll_hz`, r3(x.hz)],
            [`${k}_${p}_eff_poll_range_hz`, r3(x.rangeHz)],
          );
          if (!x.ok) out.push([`${k}_${p}_eff_poll_note`, effNote(x)]);
          if (x.over) out.push([`${k}_${p}_eff_poll_warn`, OVER(x)]);
        }
    }
    return out;
  }

  const r3 = (v) => (typeof v === "number" && Number.isFinite(v) ? Math.round(v * 1000) / 1000 : "");
  // polling-rate lines: measured rate = 1e6 / mean interval (idle gaps excluded), with the interval std and the
  // rate spread from it; the descriptor's rate is only a reference
  function pollingMeta(p) {
    if (!p) return [["poll_measured_hz", ""], ["poll_note", "not measured"]];
    const a = p.analysis && p.analysis.ok ? p.analysis : null;
    const out = [
      ["poll_measured_hz", a ? r3(a.hz) : ""],
      ["poll_interval_mean_us", a ? r3(a.meanUs) : ""],
      ["poll_interval_std_us", a ? r3(a.stdUs) : ""],
      ["poll_hz_spread", a ? r3(a.hzSpread) : ""],
      ["poll_hz_range", a ? `${r3(a.hzLow)}-${a.hzHigh === null ? "" : r3(a.hzHigh)}` : ""],
      ["poll_interval_median_us", a ? r3(a.medianUs) : ""],
      ["poll_interval_min_us", a ? r3(a.minUs) : ""],
      ["poll_interval_max_us", a ? r3(a.maxUs) : ""],
      ["poll_off_nominal_pct", a ? r3(100 * a.offNominalShare) : ""],
      ["poll_off_nominal_rule", a ? (a.offRef === "svc" ? `interval > ${a.offFactor} x service interval (${r3(a.offRefUs)} us, high-bandwidth hb=${a.hb})` : `interval > ${a.offFactor} x median`) : ""],
      ["poll_intervals_used", p.analysis ? p.analysis.used ?? "" : ""],
      ["poll_idle_gaps_excluded", p.analysis ? p.analysis.idleGaps ?? "" : ""],
      ["poll_idle_threshold_us", p.analysis ? r3(p.analysis.idleThresholdUs) : ""],
      ["poll_skipped_lost", p.analysis ? p.skipped || 0 : ""],
      ["poll_source", p.source || ""],
      ["poll_measured_at", p.measuredAt || ""],
      ["poll_declared_hz", p.declaredHz ?? ""],
    ];
    const note = p.note || (p.analysis && !p.analysis.ok ? p.analysis.reason : "");
    if (note) out.push(["poll_note", note]);
    return out;
  }

  function toCsv(session) {
    const lines = metadata(session).map(([k, v]) => `# ${row([k, v])}`);
    lines.push(row(COLUMNS));
    for (const x of session.samples || []) {
      lines.push(
        row([x.index, x.edge || "", x.flag === 0 ? x.latencyUs : null, x.flag, Protocol.FLAGS[x.flag] || "?", x.basis || "", x.onset || "", x.onsetUs, x.motionUs, x.totalUs, x.drive || "", x.driveUs, x.target || "", x.stim || "", x.blk, x.ivUs, x.holdUs, x.phaseUs, x.dtUs, x.slide || "", x.slideUs, x.e2eUs, x.wakeUs, x.gapUs, isContinuous(session) ? Protocol.gapStatus(x) : ""]),
      );
    }
    return lines.join("\r\n") + "\r\n";
  }

  // statistics per series of the session (same split as the page): click -> press / release, sensor ->
  // latency (MOTION -> report, flag 0) and motion (drive -> MOTION, wherever the board measured it).
  // opts.effective: the rows the 실 폴링레이트 uses (AB / ABX: the randomized B rows only)
  function seriesOf(session, opts = {}) {
    const all = (session.samples || []).filter((x) => rowCounts(session, x));
    const samples = opts.effective && isAb(session) ? all.filter((x) => x.stim === "rand") : all;
    const ok = (x) => x.flag === 0;
    const has = (v) => v !== null && v !== undefined;
    if ((session.settings || {}).mode === "sensor")
      return {
        latency: samples.filter(ok).map((x) => x.latencyUs),
        motion: samples.map((x) => x.motionUs).filter(has),
        // 0.11.8: end-to-end from the slide start (flag 0 with the contact), the difference e2e - latency (= wake,
        // rows with the contact and an onset) and the solenoid's mechanical delay (drive -> slide start)
        e2e: samples.filter((x) => ok(x) && has(x.e2eUs)).map((x) => x.e2eUs),
        // paired: only rows where both latencies are valid (flag 0, MOTION-based and end-to-end both measured)
        wake: samples.filter((x) => ok(x) && has(x.latencyUs) && has(x.e2eUs) && has(x.wakeUs)).map((x) => x.wakeUs),
        slide: samples.map((x) => x.slideUs).filter(has),
      };
    return {
      press: samples.filter((x) => x.edge === "press" && ok(x)).map((x) => x.latencyUs),
      release: samples.filter((x) => x.edge === "release" && ok(x)).map((x) => x.latencyUs),
    };
  }

  function toJson(session) {
    const stats = {};
    for (const [k, v] of Object.entries(seriesOf(session))) stats[k] = Stats.summarize(v);
    for (const [k, e] of Object.entries(effPolling(session))) stats[k].effPolling = e;
    // AB / ABX: stats.<s> (count, mean, std, ...) pool A + B; the 실 폴링레이트 (effPolling) is B only; per block type:
    for (const [k, g] of Object.entries(abGroups(session))) if (stats[k]) Object.assign(stats[k], { rows: "A+B", blockA: g.a, blockB: g.b });
    const ab = abResult(session);
    if (ab) for (const [k, t] of Object.entries(ab.series)) if (stats[k]) stats[k].ab = { ...t, verdict: abSeriesVerdict(ab, t) };
    const flags = {};
    for (const x of session.samples || []) flags[x.flag] = (flags[x.flag] || 0) + 1;
    return JSON.stringify(
      {
        format: "itlubs-bench-h743-session/1",
        meta: Object.fromEntries(metadata(session)),
        settings: session.settings || {},
        board: session.board || {},
        dut: session.dut || {},
        dutInfo: session.dutInfo || null,
        stim: session.stim || null,
        headline: sensorHeadline(session),
        ab: ab ? { verdict: ab.verdict, text: ab.text, reason: ab.reason || "", m: ab.m, alphaPerTest: ab.alphaPerTest, minPairs: ab.minPairs, methods: Object.fromEntries(Object.entries(ab.series).map(([k, t]) => [k, { method: t.method, pairs: t.pairs }])) } : null,
        polling: session.polling || null,
        stats,
        flags,
        samples: session.samples || [],
      },
      null,
      2,
    );
  }

  function filename(session, ext) {
    const d = session.startedAt ? new Date(session.startedAt) : new Date();
    const pad = (n) => String(n).padStart(2, "0");
    const stamp = `${d.getFullYear()}${pad(d.getMonth() + 1)}${pad(d.getDate())}-${pad(d.getHours())}${pad(d.getMinutes())}${pad(d.getSeconds())}`;
    const slug = String(session.deviceName || "device").normalize("NFKC").replace(/[^\p{L}\p{N}._-]+/gu, "_").replace(/^_+|_+$/g, "").slice(0, 40) || "device";
    const mode = (session.settings || {}).mode === "sensor" ? "sensor" : "click";
    return `itlubs-h743_${mode}${isContinuous(session) ? "_continuous" : ""}_${slug}_${stamp}${session.mock ? "_virtual" : ""}.${ext}`;
  }

  return { COLUMNS, HEADLINE, sensorHeadline, sensorBreakdown, slideStatus, isContinuous, warmupRows, rowCounts, gapCheck, toCsv, toJson, seriesOf, effPolling, filename, metadata, abResult, abRows, abGroups, isAb, AB_VERDICT_TEXT, AB_REASON_TEXT };
});
