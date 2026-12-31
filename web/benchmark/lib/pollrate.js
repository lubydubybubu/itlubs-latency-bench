/* Polling rate of the DUT, from the board's POLLRATE capture (firmware 0.11.1+, src/pollrate.c).
 *
 * The board timestamps consecutive HID reports of the moving interface with TIM2 and prints the intervals in
 * timer ticks (PRD lines). Here:
 *   - idle gaps (the mouse stopped: the device NAKs and sends nothing) are left out: an interval longer than
 *     max(IDLE_FACTOR x median of all intervals, IDLE_MIN_US) is a gap, not a polling interval;
 *   - the polling rate is 1e6 / mean interval (µs) over the rest: the headline number. Its spread comes from
 *     the interval standard deviation: ±hz·std/mean (first order) and the range 1e6/(mean ± std);
 *   - median, min/max and the share of off-nominal intervals (> OFF_FACTOR x median) are secondary details;
 *   - the endpoint descriptor's rate (bInterval + bus speed) is only a reference note.
 * Pure functions; window.BenchPollrate in the browser, module.exports under node. */
(function (root, factory) {
  const deps = typeof module === "object" && module.exports ? { stats: require("./stats.js") } : { stats: root.BenchStats };
  const api = factory(deps.stats);
  if (typeof module === "object" && module.exports) module.exports = api;
  else root.BenchPollrate = api;
})(typeof self !== "undefined" ? self : this, function (Stats) {
  "use strict";

  const IDLE_FACTOR = 8;
  const IDLE_MIN_US = 2000;
  const OFF_FACTOR = 1.5;
  const MIN_INTERVALS = 20; // fewer intervals than this after the idle cut: no measured rate

  // Rate the endpoint descriptor asks for: full/low speed bInterval is in ms (1000 / bInterval), high speed
  // in microframes as 2^(bInterval-1) (8000 / 2^(bInterval-1)), times the transactions per microframe of a
  // high-bandwidth endpoint (hb = mult + 1: 2 or 3; "unsupported" polls once). null if unknown.
  function declaredHz(speed, binterval, hb = 1) {
    const b = Number(binterval);
    if (!Number.isInteger(b) || b < 1) return null;
    const h = Number(hb);
    const k = speed === "high" && Number.isInteger(h) && h > 1 && h <= 3 ? h : 1;
    if (speed === "high") return b > 16 ? null : (8000 * k) / Math.pow(2, b - 1);
    if (speed === "full" || speed === "low") return 1000 / b;
    return null;
  }
  // declared rate of a DUT record { speed, binterval, hb, periodUs }: from the descriptor with the transactions per
  // microframe (hb, firmware 0.11.2+); else 1e6 / the board's report period (DUTIF period_us, may have decimals)
  function declaredHzOf(dut = {}) {
    const d = declaredHz(dut.speed, dut.binterval, dut.hb);
    if (d !== null) return d;
    return dut.periodUs > 0 ? 1e6 / dut.periodUs : null;
  }

  // Upper bound on how often the board (as host) polls the DUT, in Hz: the declared rate, or every (micro)frame when
  // the run uses DUTPOLL FRAME (full/low speed 1000, high speed 8000 x hb). No report can come more often, so it
  // bounds the latency-derived 실 폴링레이트 (BenchStats.effectivePolling opts.maxHz). null if unknown.
  function hostPollHz(dut = {}, dutPoll = "") {
    const d = declaredHzOf(dut);
    if (dutPoll !== "frame") return d;
    const h = Number(dut.hb);
    const f = dut.speed === "high" ? 8000 * (Number.isInteger(h) && h > 1 && h <= 3 ? h : 1) : dut.speed === "full" || dut.speed === "low" ? 1000 : null;
    return f === null ? d : Math.max(f, d || 0);
  }

  // PRD values (ticks) -> µs
  const ticksToUs = (ticks, tbHz) => ticks.map((t) => (t * 1e6) / tbHz);

  // intervals (µs) -> analysis, or { ok: false, reason } when there is not enough continuous activity
  function analyze(intervalsUs, opts = {}) {
    const idleFactor = opts.idleFactor || IDLE_FACTOR;
    const idleMinUs = opts.idleMinUs ?? IDLE_MIN_US;
    const offFactor = opts.offFactor || OFF_FACTOR;
    // high-bandwidth (hb > 1): intervals are bimodal (~18 µs inside a microframe, the rest of the 125 µs), so the
    // median is no reference: off-nominal is then "> offFactor x the service interval" (opts.svcUs)
    const hb = Number(opts.hb) > 1 && opts.svcUs > 0 ? Number(opts.hb) : 1;
    const all = intervalsUs.filter((x) => typeof x === "number" && Number.isFinite(x) && x > 0);
    const base = { total: all.length };
    if (!all.length) return { ok: false, reason: "리포트 간격이 없습니다 (마우스가 움직이지 않았습니다).", ...base, used: 0, idleGaps: 0 };
    const medianAll = Stats.percentile([...all].sort((a, b) => a - b), 0.5);
    const idleThresholdUs = Math.max(idleFactor * medianAll, idleMinUs);
    const kept = all.filter((x) => x <= idleThresholdUs);
    const idleGaps = all.length - kept.length;
    const st = Stats.summarize(kept);
    const res = { ...base, used: kept.length, idleGaps, idleThresholdUs };
    if (kept.length < MIN_INTERVALS)
      return { ok: false, reason: `연속으로 움직인 구간의 간격이 ${kept.length}개뿐입니다 (최소 ${MIN_INTERVALS}개). 마우스를 계속 움직이세요.`, ...res };
    const mean = st.mean;
    const std = st.std;
    const hz = 1e6 / mean;
    const offRefUs = hb > 1 ? opts.svcUs : st.median;
    const offNominal = kept.filter((x) => x > offFactor * offRefUs).length;
    return {
      ok: true,
      ...res,
      hz,
      hzSpread: (hz * std) / mean,
      hzLow: 1e6 / (mean + std),
      hzHigh: mean > std ? 1e6 / (mean - std) : null,
      meanUs: mean,
      stdUs: std,
      medianUs: st.median,
      medianHz: 1e6 / st.median,
      minUs: st.min,
      maxUs: st.max,
      offNominal,
      offNominalShare: offNominal / kept.length,
      offFactor,
      offRef: hb > 1 ? "svc" : "median",
      offRefUs,
      hb,
    };
  }

  // Collects one POLLRATE dump: PRD chunks, then POLLRATE;state=done. -> { add(msg), done, result() }
  function collector() {
    const chunks = new Map();
    let done = null;
    return {
      add(m) {
        if (m.type === "prd" && Number.isInteger(m.i)) chunks.set(m.i, m.d);
        else if (m.type === "pollrate" && m.state === "done") done = m;
        return !!done;
      },
      get done() {
        return !!done;
      },
      // { ticks[], n, want, skipped, ifc, tbHz, complete }: complete = every index 0..n-1 arrived once
      result() {
        const ticks = [];
        for (const i of [...chunks.keys()].sort((a, b) => a - b)) {
          if (i !== ticks.length) break;
          // a loop, not ticks.push(...chunk): no spread arguments over data (argument-count limit)
          const chunk = chunks.get(i);
          for (let k = 0; k < chunk.length; k++) ticks.push(chunk[k]);
        }
        const n = done ? done.n : ticks.length;
        return { ticks: ticks.slice(0, n), n, want: done ? done.want : null, skipped: done ? done.skipped : 0, ifc: done ? done.ifc : "", tbHz: done ? done.tbHz : null, complete: !!done && ticks.length === n };
      },
    };
  }

  // Polling block of a session or a stand-alone measurement, as the page shows and exports it.
  //   dut: { speed, binterval }, capture: collector().result() or null, note: why there is no capture
  function summary({ dut = {}, capture = null, tbHz = 200000000, source = "", measuredAt = "", note = "" }) {
    const declared = declaredHzOf(dut);
    const hb = Number(dut.hb) > 1 ? Number(dut.hb) : 1;
    const out = { declaredHz: declared, speed: dut.speed || "", binterval: dut.binterval ?? null, hb, svcUs: dut.svcUs ?? null, source, measuredAt, note, analysis: null, intervalsUs: [], skipped: 0, complete: null };
    if (!capture) return out;
    const us = ticksToUs(capture.ticks, capture.tbHz || tbHz);
    out.intervalsUs = us;
    out.skipped = capture.skipped || 0;
    out.complete = capture.complete;
    out.analysis = analyze(us, hb > 1 ? { hb, svcUs: dut.svcUs || 125 } : {});
    if (!capture.complete) out.note = "덤프가 일부만 도착했습니다 (받은 간격만 썼습니다).";
    return out;
  }

  return { IDLE_FACTOR, IDLE_MIN_US, OFF_FACTOR, MIN_INTERVALS, declaredHz, declaredHzOf, hostPollHz, ticksToUs, analyze, collector, summary };
});
