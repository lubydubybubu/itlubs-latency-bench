/* Motion plot data (모션 플롯 tab, firmware 0.11.7+ MCAP, firmware/h743/include/mcap.h).
 *
 * The board's USB host stamps every HID report of the moving DUT interface with its own clock (TIM2, 200 MHz)
 * and streams it with the decoded dx, dy, wheel and buttons in packed MCD lines. Nothing here uses browser
 * events or the PC clock: report intervals are pure device timing.
 *
 *   decodeSamples(b64, n, btn)  one MCD payload -> samples (format: mcap.h "Packed sample")
 *   collector()                 MCAP / MCD lines -> one capture (columns), with the board's drop/loss counts and
 *                               any line the page did not receive (index gap) reported, never hidden
 *   analyze(cap, opts)          intervals -> mean / median, effective rate, jitter (σ, p99 |Δ nominal|),
 *                               skipped (≈ k × nominal, k ≥ 2) and duplicated (≈ 0) intervals, zero-motion
 *                               reports, histogram, path
 *   toCsv(cap, meta) / fromCsv(text)   export/import, same columns, metadata as one JSON comment line
 *
 * Supplementary only: the headline polling figure of the page stays 실 폴링레이트 (1/(√12·σ) of the latency).
 * Pure functions; window.BenchMotion in the browser, module.exports under node. */
(function (root, factory) {
  const deps = typeof module === "object" && module.exports ? { stats: require("./stats.js") } : { stats: root.BenchStats };
  const api = factory(deps.stats);
  if (typeof module === "object" && module.exports) module.exports = api;
  else root.BenchMotion = api;
})(typeof self !== "undefined" ? self : this, function (Stats) {
  "use strict";

  // mcap.h
  const F = { GAP: 0x01, DROP: 0x02, BTN: 0x04, WHEEL: 0x08, XY: 0x10 };
  const F_BREAK = 0x80; // page only: a line before this sample never arrived (its interval is unknown)
  const LIMITS = { minMs: 100, maxMs: 20000, maxSamples: 400000 };
  const TB_HZ = 200000000;
  const IDLE_FACTOR = 8; // as lib/pollrate.js: a pause (device NAKs, no report) is not an interval
  const IDLE_MIN_US = 2000;
  const NEAR = 0.25; // an interval within ±25 % of k × nominal counts as k periods
  const MIN_INTERVALS = 20;
  // CSV import bounds (a file is untrusted input: every loop and allocation it drives is capped). The largest capture
  // is LIMITS.maxSamples rows of at most ~62 characters ("399999,25000000.000,25000000.000,-32768,-32768,255,-128,255").
  const CSV = {
    maxRows: LIMITS.maxSamples, // sample rows
    maxLines: LIMITS.maxSamples + 64, // every line, empty ones included
    maxBytes: 32 * 1024 * 1024, // file size (and text length) before anything is read
    maxRowChars: 128, // one sample row
    maxMetaChars: 64 * 1024, // a comment / meta line
    maxTUs: (LIMITS.maxMs + 5000) * 1000, // t_us and dt_us: the longest capture plus margin (µs)
  };

  const B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  const B64V = new Int16Array(128).fill(-1);
  for (let i = 0; i < 64; i++) B64V[B64.charCodeAt(i)] = i;

  function unbase64(s) {
    if (typeof s !== "string" || s.length % 4) throw new Error("base64 length");
    let pad = 0;
    if (s.endsWith("==")) pad = 2;
    else if (s.endsWith("=")) pad = 1;
    const out = new Uint8Array((s.length / 4) * 3 - pad);
    let o = 0;
    for (let i = 0; i < s.length; i += 4) {
      const v = [0, 1, 2, 3].map((k) => {
        const c = s.charCodeAt(i + k);
        if (c === 61 && i + 4 === s.length && k >= 4 - pad) return 0; // '='
        const x = c < 128 ? B64V[c] : -1;
        if (x < 0) throw new Error("base64 character");
        return x;
      });
      const w = (v[0] << 18) | (v[1] << 12) | (v[2] << 6) | v[3];
      out[o++] = (w >> 16) & 255;
      if (o < out.length) out[o++] = (w >> 8) & 255;
      if (o < out.length) out[o++] = w & 255;
    }
    return out;
  }

  // one MCD payload -> { samples: [{ dt (ticks), dx, dy, wheel, buttons, flags }], btn } ; throws on a malformed one
  function decodeSamples(b64, n, btn = 0) {
    const b = unbase64(b64);
    let p = 0;
    const uv = () => {
      let v = 0;
      for (let sh = 0; ; sh += 7) {
        if (p >= b.length || sh > 28) throw new Error("varint");
        const c = b[p++];
        v += (c & 0x7f) * 2 ** sh;
        if (!(c & 0x80)) return v;
      }
    };
    const zz = (v) => (v % 2 ? -(v + 1) / 2 : v / 2);
    const samples = [];
    for (let k = 0; k < n; k++) {
      if (p >= b.length) throw new Error("short payload");
      const f = b[p++];
      if (f & ~0x1f) throw new Error("flags");
      if (k === 0 && !(f & F.BTN)) throw new Error("first sample without buttons");
      const s = { dt: uv(), dx: 0, dy: 0, wheel: 0, buttons: btn, flags: f & (F.GAP | F.DROP) };
      if (f & F.XY) {
        s.dx = zz(uv());
        s.dy = zz(uv());
      }
      if (f & F.BTN) {
        if (p >= b.length) throw new Error("short payload");
        s.buttons = btn = b[p++];
      }
      if (f & F.WHEEL) s.wheel = zz(uv());
      samples.push(s);
    }
    if (p !== b.length) throw new Error("trailing bytes");
    return { samples, btn };
  }

  // empty capture in columns: t / dt in µs since sample 0 (dt[0] = 0)
  function emptyCapture() {
    // periodUs / hb: report period and transactions per service interval of the captured interface (MCAP header,
    // firmware 0.11.7): the reference for skipped / duplicated intervals. link: what the page did not get —
    // gaps (holes in the stream, the tail included), lines lost (by the s= sequence and done lines=), samples in
    // them, corrupt lines (counted in the gaps too)
    return { tbHz: TB_HZ, ifc: "", periodUs: null, hb: null, t: [], dt: [], dx: [], dy: [], buttons: [], wheel: [], flags: [], board: null, link: emptyLink() };
  }
  function emptyLink() {
    return { gaps: 0, missingLines: 0, missingSamples: 0, badLines: 0, tailLost: false };
  }
  // The reference period (µs) and high-bandwidth count of the captured interface: the MCAP header's (period_ns, hb
  // of the interface it recorded, firmware 0.11.7), else that interface's DUTIF line (dut.ifs, keyed by if=), else —
  // only for a DUT with a single interface — the summary (STATE / first polled DUTIF); otherwise none (median). A
  // composite DUT's other interface (a 1 ms keyboard next to an 8 kHz mouse) must never be the reference.
  function nominal(cap, dut) {
    const d = dut || {};
    if (cap.periodUs > 0) return { periodUs: cap.periodUs, hb: cap.hb, from: "capture" };
    const ifs = d.ifs || {};
    const f = ifs[cap.ifc];
    if (f && Number(f.periodUs) > 0) return { periodUs: Number(f.periodUs), hb: f.hb, from: "dutif" };
    const mainOk = d.mainIf === null || d.mainIf === undefined || d.mainIf === cap.ifc;
    if (Object.keys(ifs).length <= 1 && mainOk && Number(d.periodUs) > 0) return { periodUs: Number(d.periodUs), hb: d.hb, from: "dut" };
    return { periodUs: undefined, hb: undefined, from: "" };
  }
  // anything lost between the board and the page?
  function linkLoss(link) {
    return !!link && (link.gaps > 0 || link.missingLines > 0 || link.missingSamples > 0 || link.badLines > 0 || link.tailLost);
  }

  // MCAP / MCD lines (lib/protocol.js parseLine: type "mcap" / "mcd") -> one capture. add() returns true once the
  // board printed MCAP;state=done (the whole capture is in, or what of it arrived).
  function collector() {
    const cap = emptyCapture();
    let next = 0; // index of the next sample expected
    let nextSeq = 0; // s= of the next MCD line expected
    let breakNext = false; // samples before the next decoded one never arrived
    let btn = 0;
    let started = false;
    const st = { done: false, started: false };
    const push = (s, tTicks, extra) => {
      cap.t.push((tTicks * 1e6) / cap.tbHz);
      const n = cap.t.length;
      cap.dt.push(n > 1 ? cap.t[n - 1] - cap.t[n - 2] : 0);
      cap.dx.push(s.dx);
      cap.dy.push(s.dy);
      cap.buttons.push(s.buttons);
      cap.wheel.push(s.wheel);
      cap.flags.push(s.flags | extra);
    };
    return {
      get done() {
        return st.done;
      },
      get started() {
        return started;
      },
      get count() {
        return cap.t.length;
      },
      add(m) {
        if (!m || st.done) return st.done;
        if (m.type === "mcap") {
          if (m.state === "armed" && m.tbHz) cap.tbHz = m.tbHz;
          const iface = () => {
            if (m.tbHz) cap.tbHz = m.tbHz;
            if (m.ifc !== "") cap.ifc = m.ifc;
            if (m.periodNs > 0) cap.periodUs = m.periodNs / 1000;
            if (m.hb > 0) cap.hb = m.hb;
          };
          if (m.state === "capture") {
            started = true;
            iface();
          }
          if (m.state === "done") {
            st.done = true;
            iface();
            cap.board = { n: m.n, lines: m.lines, drop: m.drop, lost: m.lost, clip: m.clip, durUs: m.durUs, why: m.why };
            // lines lost at the end: the done line says how many lines and samples the board sent
            const tailSamples = m.n > next ? m.n - next : 0;
            const tailLines = m.lines > nextSeq ? m.lines - nextSeq : 0;
            if (tailSamples || tailLines) {
              cap.link.gaps++;
              cap.link.tailLost = true;
              cap.link.missingSamples += tailSamples;
              cap.link.missingLines += tailLines;
            }
          }
          return st.done;
        }
        if (m.type !== "mcd") return false;
        started = true;
        // lines that never arrived: the board sends every line until the CDC takes it, so this is the host side (a
        // dropped serial read). Every hole counts once as a gap, with its lines (s=) and samples (i=); the first
        // interval after it is unknown.
        if (m.s !== nextSeq || m.i !== next) {
          if (!breakNext) cap.link.gaps++;
          if (m.s > nextSeq) cap.link.missingLines += m.s - nextSeq;
          if (m.i > next) cap.link.missingSamples += m.i - next;
          breakNext = true;
        }
        nextSeq = Math.max(nextSeq, m.s + 1);
        let dec;
        try {
          dec = decodeSamples(m.b, m.n, btn);
        } catch (_) {
          // corrupt: its samples are a gap like a lost line
          cap.link.badLines++;
          if (!breakNext) cap.link.gaps++;
          cap.link.missingSamples += m.n;
          breakNext = true;
          next = Math.max(next, m.i + m.n);
          return false;
        }
        const extra = breakNext && cap.t.length ? F_BREAK : 0;
        breakNext = false;
        btn = dec.btn;
        let t = m.t; // ticks since sample 0 of this line's first sample
        dec.samples.forEach((s, k) => {
          if (k) t += s.dt;
          push(s, t, k ? 0 : extra);
        });
        next = Math.max(next, m.i + m.n);
        return false;
      },
      result() {
        return cap;
      },
    };
  }

  // interval histogram zoomed on the bulk (p1..p99, widened by a quarter on each side): the jitter shape stays
  // readable; intervals outside (skipped ones at 2x, duplicates near 0, rare outliers) are counted in below / above
  // and shown in the tiles and the time plot. sorted ascending. -> { start, width, counts, below, above }
  function intervalHistogram(sorted, bins = 60) {
    const n = sorted.length;
    if (!n) return { start: 0, width: 1, counts: [], below: 0, above: 0 };
    const p1 = percentileOf(sorted, 0.01), p99 = percentileOf(sorted, 0.99);
    const pad = (p99 - p1) * 0.25;
    const lo = Math.max(sorted[0], p1 - pad), hi = Math.min(sorted[n - 1], p99 + pad);
    const width = Stats.niceStep(hi > lo ? (hi - lo) / bins : Math.max(0.01, Math.abs(lo) * 0.001));
    const start = Math.floor(lo / width) * width;
    const raw = Math.floor((hi - start) / width) + 1;
    const nb = Number.isFinite(raw) ? Math.min(bins + 2, Math.max(1, raw)) : 1; // bounded allocation
    const counts = new Array(nb).fill(0);
    let below = 0, above = 0;
    for (const x of sorted) {
      const k = Math.floor((x - start) / width);
      if (k < 0) below++;
      else if (k >= nb) above++;
      else counts[k]++;
    }
    return { start, width, counts, below, above };
  }

  function percentileOf(sorted, p) {
    return sorted.length ? Stats.percentile(sorted, p) : null;
  }

  // capture -> analysis. opts: nominalUs (the report period the DUT declares; default: the median interval),
  // hb (> 1: high-bandwidth, intervals are bimodal inside a microframe: duplicated / skipped not classified)
  function analyze(cap, opts = {}) {
    const n = cap.t.length;
    const out = { ok: false, samples: n, intervals: Math.max(0, n - 1) };
    let zero = 0, wheelN = 0;
    for (let i = 0; i < n; i++) {
      if (!cap.dx[i] && !cap.dy[i]) zero++;
      if (cap.wheel[i]) wheelN++;
    }
    out.zeroMotion = zero;
    out.zeroShare = n ? zero / n : null;
    out.wheelReports = wheelN;
    // intervals: the ones behind a possible loss (board: GAP / DROP, page: BREAK) are unknown, not intervals
    const raw = [];
    let lossExcluded = 0;
    for (let i = 1; i < n; i++) {
      if (cap.flags[i] & (F.GAP | F.DROP | F_BREAK)) lossExcluded++;
      else raw.push({ i, v: cap.t[i] - cap.t[i - 1] });
    }
    out.lossExcluded = lossExcluded;
    const pos = raw.filter((r) => r.v > 0);
    if (!pos.length) return { ...out, reason: "간격이 없습니다 (리포트가 2개 미만이거나 모두 손실 구간)." };
    const medianAll = percentileOf(pos.map((r) => r.v).sort((a, b) => a - b), 0.5);
    const idleUs = Math.max((opts.idleFactor || IDLE_FACTOR) * medianAll, opts.idleMinUs ?? IDLE_MIN_US);
    const used = raw.filter((r) => r.v <= idleUs);
    out.idleGaps = raw.length - used.length;
    out.idleThresholdUs = idleUs;
    out.used = used.length;
    if (used.length < MIN_INTERVALS) return { ...out, reason: `연속 리포트 간격이 부족합니다 (${used.length} < ${MIN_INTERVALS}). 마우스를 계속 움직이며 다시 기록하세요.` };
    const values = used.map((r) => r.v);
    const st = Stats.summarize(values);
    const sorted = [...values].sort((a, b) => a - b);
    const hb = Number(opts.hb) > 1 ? Number(opts.hb) : 1;
    const nominal = opts.nominalUs > 0 ? opts.nominalUs : st.median;
    const dev = values.map((v) => Math.abs(v - nominal)).sort((a, b) => a - b);
    let skipped = 0, missed = 0, dup = 0, off = 0;
    const skippedAt = [], dupAt = [];
    if (hb === 1) {
      for (const r of used) {
        const k = Math.round(r.v / nominal);
        const near = Math.abs(r.v - k * nominal) <= NEAR * nominal;
        if (k >= 2 && near) {
          skipped++;
          missed += k - 1;
          skippedAt.push(r.i);
        } else if (r.v < NEAR * nominal) {
          dup++;
          dupAt.push(r.i);
        } else if (!(k === 1 && near)) off++;
      }
    }
    Object.assign(out, {
      ok: true,
      nominalUs: nominal,
      nominalFrom: opts.nominalUs > 0 ? "declared" : "median",
      hb,
      meanUs: st.mean,
      medianUs: st.median,
      minUs: st.min,
      maxUs: st.max,
      stdUs: st.std,
      p1Us: percentileOf(sorted, 0.01),
      p99Us: percentileOf(sorted, 0.99),
      jitterP99Us: percentileOf(dev, 0.99), // 99 % of intervals are within this of the nominal period
      hz: 1e6 / st.mean, // effective rate over the moving stretches (idle gaps and loss intervals left out)
      medianHz: 1e6 / st.median,
      skipped: hb === 1 ? skipped : null,
      missedReports: hb === 1 ? missed : null,
      duplicated: hb === 1 ? dup : null,
      offNominal: hb === 1 ? off : null,
      skippedAt,
      dupAt,
      hist: intervalHistogram(sorted),
    });
    return out;
  }

  // cumulative path (counts): x right, y down as the sensor reports it
  function path(cap) {
    const n = cap.t.length;
    const x = new Float64Array(n), y = new Float64Array(n);
    let cx = 0, cy = 0, dist = 0;
    for (let i = 0; i < n; i++) {
      cx += cap.dx[i];
      cy += cap.dy[i];
      x[i] = cx;
      y[i] = cy;
      dist += Math.hypot(cap.dx[i], cap.dy[i]);
    }
    return { x, y, distance: dist, net: Math.hypot(cx, cy), endX: cx, endY: cy };
  }

  // interval series for the plot: x = time (s) of the later report, y = interval (µs); known intervals only
  function intervalSeries(cap) {
    const xs = [], ys = [];
    for (let i = 1; i < cap.t.length; i++) {
      if (cap.flags[i] & (F.GAP | F.DROP | F_BREAK)) continue;
      xs.push(cap.t[i] / 1e6);
      ys.push(cap.t[i] - cap.t[i - 1]);
    }
    return { x: xs, y: ys };
  }

  // ---- CSV ----
  const CSV_HEAD = "index,t_us,dt_us,dx,dy,buttons,wheel,flags";
  const CSV_TAG = "# itlubs-bench motion capture";
  // One CSV cell, RFC 4180: text that a spreadsheet would run as a formula (= + - @ tab CR first) gets a leading
  // apostrophe, and text with a quote, comma, semicolon or line break is quoted. Numbers we format ourselves
  // (/^-?\d+(\.\d+)?$/) are plain values, never a formula, and stay numbers.
  function csvCell(v) {
    if (typeof v === "number") return Number.isFinite(v) ? String(v) : "";
    let t = String(v ?? "");
    if (/^[=+\-@\t\r]/.test(t)) t = `'${t}`;
    return /[",;\r\n]/.test(t) ? `"${t.replace(/"/g, '""')}"` : t;
  }
  // a comment line written as ONE quoted cell, whatever it holds (device names with commas, "=", quotes): no
  // spreadsheet splits it into cells or evaluates a part of it
  const commentCell = (text) => `"${String(text).replace(/[\r\n]+/g, " ").replace(/"/g, '""')}"`;
  // that cell back to its text (also the unquoted lines of files from before this format)
  function uncomment(line) {
    if (!line.startsWith('"')) return line;
    if (line.length < 2 || !line.endsWith('"') || line.slice(1, -1).replace(/""/g, "").includes('"')) throw new Error("메타데이터 줄의 따옴표가 맞지 않습니다.");
    return line.slice(1, -1).replace(/""/g, '"');
  }
  function toCsv(cap, meta = {}) {
    const m = { format: 1, tb_hz: cap.tbHz, if: cap.ifc, period_us: cap.periodUs, hb: cap.hb, board: cap.board, link: cap.link, ...meta };
    const lines = [commentCell(`${CSV_TAG} (모션 플롯, 보조 측정: 보드 타이머의 DUT 리포트 시각; 기본 폴링 지표는 실 폴링레이트)`), commentCell(`# meta ${JSON.stringify(m)}`), CSV_HEAD];
    for (let i = 0; i < cap.t.length; i++) lines.push([i, Number(cap.t[i].toFixed(3)), Number(cap.dt[i].toFixed(3)), cap.dx[i], cap.dy[i], cap.buttons[i], cap.wheel[i], cap.flags[i]].map(csvCell).join(","));
    return lines.join("\n") + "\n";
  }
  // -> { cap, meta } ; throws Error with a Korean message on anything that is not this page's CSV, or that is out
  // of what a capture can hold (size, lines, line length, values): an imported file never drives an unbounded loop
  function fromCsv(text) {
    const src = String(text);
    if (src.length > CSV.maxBytes) throw new Error(`파일이 너무 큽니다 (최대 ${CSV.maxBytes / 1024 / 1024} MB).`);
    // lines one at a time (no array of every line)
    let pos = src.charCodeAt(0) === 0xfeff ? 1 : 0;
    let lineNo = 0;
    const next = () => {
      if (pos > src.length) return null;
      if (++lineNo > CSV.maxLines) throw new Error(`줄이 너무 많습니다 (빈 줄 포함 최대 ${CSV.maxLines}줄).`);
      let e = src.indexOf("\n", pos);
      if (e < 0) e = src.length;
      const limit = lineNo <= 2 || src[pos] === "#" || src[pos] === '"' ? CSV.maxMetaChars : CSV.maxRowChars;
      if (e - pos > limit + 1) throw new Error(`${lineNo}번째 줄이 너무 깁니다 (최대 ${limit}자).`);
      let line = src.slice(pos, e);
      if (line.endsWith("\r")) line = line.slice(0, -1);
      pos = e + 1;
      return line;
    };
    let line = next();
    if (line === null || !uncomment(line).startsWith(CSV_TAG)) throw new Error("모션 플롯 CSV가 아닙니다 (첫 줄 표식 없음).");
    let meta = {};
    while ((line = next()) !== null && (line.startsWith("#") || line.startsWith('"'))) {
      const m = /^# meta (\{.*\})$/.exec(uncomment(line));
      if (!m) continue;
      try {
        meta = JSON.parse(m[1]);
      } catch (_) {
        throw new Error("메타데이터 줄을 읽을 수 없습니다.");
      }
      if (!meta || typeof meta !== "object" || Array.isArray(meta)) throw new Error("메타데이터 줄을 읽을 수 없습니다.");
    }
    if (line !== CSV_HEAD) throw new Error(`열 이름이 다릅니다 (기대: ${CSV_HEAD}).`);
    const cap = emptyCapture();
    cap.tbHz = Number(meta.tb_hz) > 0 ? Number(meta.tb_hz) : TB_HZ;
    cap.ifc = typeof meta.if === "string" || typeof meta.if === "number" ? String(meta.if) : "";
    cap.periodUs = Number(meta.period_us) > 0 ? Number(meta.period_us) : null;
    cap.hb = Number(meta.hb) > 0 ? Number(meta.hb) : null;
    cap.board = meta.board && typeof meta.board === "object" ? meta.board : null;
    if (meta.link && typeof meta.link === "object") for (const k of Object.keys(cap.link)) if (k in meta.link) cap.link[k] = meta.link[k];
    // a capture whose first line was lost starts later than 0; otherwise its first report is t = 0
    const lossy = linkLoss(cap.link);
    const int = (s, lo, hi) => (/^-?\d{1,10}$/.test(s) && Number(s) >= lo && Number(s) <= hi ? Number(s) : NaN);
    const us = (s) => (/^\d{1,9}(\.\d{1,6})?$/.test(s) && Number(s) <= CSV.maxTUs ? Number(s) : NaN);
    while ((line = next()) !== null) {
      if (!line) continue;
      const r = lineNo;
      if (cap.t.length >= CSV.maxRows) throw new Error(`샘플 행이 너무 많습니다 (최대 ${CSV.maxRows}개).`);
      const c = line.split(",");
      // decoded ranges: index in order, t / dt in µs within one capture, dx / dy int16, buttons / flags one byte, wheel int8
      const v = c.length === 8 ? [int(c[0], 0, CSV.maxRows - 1), us(c[1]), us(c[2]), int(c[3], -32768, 32767), int(c[4], -32768, 32767), int(c[5], 0, 255), int(c[6], -128, 127), int(c[7], 0, 255)] : [NaN];
      if (v.some((x) => !Number.isFinite(x)) || v[0] !== cap.t.length) throw new Error(`${r}번째 줄을 읽을 수 없습니다 (값이 비었거나 범위 밖: t_us ≤ ${CSV.maxTUs}, dx·dy int16, 버튼·플래그 0–255, 휠 int8).`);
      const prev = cap.t.length ? cap.t[cap.t.length - 1] : null;
      if (prev === null && v[1] !== 0 && !lossy) throw new Error(`${r}번째 줄: 첫 리포트의 시각이 0이 아닙니다.`);
      if (prev !== null && v[1] < prev) throw new Error(`${r}번째 줄: 시각이 거꾸로 갑니다.`);
      cap.t.push(v[1]);
      cap.dt.push(prev === null ? 0 : v[1] - prev);
      cap.dx.push(v[3]);
      cap.dy.push(v[4]);
      cap.buttons.push(v[5]);
      cap.wheel.push(v[6]);
      cap.flags.push(v[7]);
    }
    if (!cap.t.length) throw new Error("샘플 행이 없습니다.");
    return { cap, meta };
  }

  return { F, F_BREAK, LIMITS, NEAR, MIN_INTERVALS, CSV_HEAD, CSV, csvCell, unbase64, decodeSamples, collector, nominal, linkLoss, analyze, intervalHistogram, path, intervalSeries, toCsv, fromCsv };
});
