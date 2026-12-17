/* CSV / JSON export of one measurement session. Pure functions; window.BenchExport in the browser,
 * module.exports under node.
 *
 * session = {
 *   page, deviceName, mock, startedAt, finishedAt, end ("done" | "stopped" | "incomplete"),
 *   board: { fw, tbHz }, dut: { state, vid, pid, speed, binterval, periodUs, poll },
 *   settings: planClick / planSensor settings, samples: [parseRes samples + basis]
 * }
 *
 * CSV: "# key,value" metadata lines, then one header row and one row per RES line, in arrival order.
 * A flagged row (flag != 0) has an empty latency_us: the firmware's 0 there is a placeholder, not a value. */
(function (root, factory) {
  const deps = typeof module === "object" && module.exports ? { stats: require("./stats.js"), protocol: require("./protocol.js") } : { stats: root.BenchStats, protocol: root.BenchProtocol };
  const api = factory(deps.stats, deps.protocol);
  if (typeof module === "object" && module.exports) module.exports = api;
  else root.BenchExport = api;
})(typeof self !== "undefined" ? self : this, function (Stats, Protocol) {
  "use strict";

  const COLUMNS = ["index", "edge", "latency_us", "flag", "flag_text", "basis", "onset", "onset_us", "motion_us", "total_us", "drive", "drive_us", "target"];

  // RFC 4180 quoting; cells that a spreadsheet would run as a formula get a leading apostrophe
  function cell(v) {
    if (v === null || v === undefined) return "";
    let s = typeof v === "number" ? (Number.isFinite(v) ? String(v) : "") : String(v);
    if (typeof v !== "number" && /^[=+\-@\t\r]/.test(s)) s = `'${s}`;
    return /[",\r\n]/.test(s) ? `"${s.replace(/"/g, '""')}"` : s;
  }
  const row = (cells) => cells.map(cell).join(",");

  function metadata(session) {
    const s = session.settings || {};
    const d = session.dut || {};
    const b = session.board || {};
    const out = [
      ["format", "itlubs-bench-h743-samples/1"],
      ["device_name", session.deviceName || ""],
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
    if (s.mode !== "sensor")
      out.push(["closer_offset_note", "SENSE edge detection delay ~0.67 us (simulation, range 0.22-5.48 us) NOT subtracted; needs calibration on hardware"]);
    return out;
  }

  function toCsv(session) {
    const lines = metadata(session).map(([k, v]) => `# ${row([k, v])}`);
    lines.push(row(COLUMNS));
    for (const x of session.samples || []) {
      lines.push(
        row([x.index, x.edge || "", x.flag === 0 ? x.latencyUs : null, x.flag, Protocol.FLAGS[x.flag] || "?", x.basis || "", x.onset || "", x.onsetUs, x.motionUs, x.totalUs, x.drive || "", x.driveUs, x.target || ""]),
      );
    }
    return lines.join("\r\n") + "\r\n";
  }

  // statistics per series of the session (same split as the page): click -> press / release, sensor ->
  // latency (MOTION -> report, flag 0) and motion (drive -> MOTION, wherever the board measured it)
  function seriesOf(session) {
    const samples = session.samples || [];
    const ok = (x) => x.flag === 0;
    if ((session.settings || {}).mode === "sensor")
      return {
        latency: samples.filter(ok).map((x) => x.latencyUs),
        motion: samples.map((x) => x.motionUs).filter((v) => v !== null && v !== undefined),
      };
    return {
      press: samples.filter((x) => x.edge === "press" && ok(x)).map((x) => x.latencyUs),
      release: samples.filter((x) => x.edge === "release" && ok(x)).map((x) => x.latencyUs),
    };
  }

  function toJson(session) {
    const stats = {};
    for (const [k, v] of Object.entries(seriesOf(session))) stats[k] = Stats.summarize(v);
    const flags = {};
    for (const x of session.samples || []) flags[x.flag] = (flags[x.flag] || 0) + 1;
    return JSON.stringify(
      {
        format: "itlubs-bench-h743-session/1",
        meta: Object.fromEntries(metadata(session)),
        settings: session.settings || {},
        board: session.board || {},
        dut: session.dut || {},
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
    return `itlubs-h743_${mode}_${slug}_${stamp}${session.mock ? "_virtual" : ""}.${ext}`;
  }

  return { COLUMNS, toCsv, toJson, seriesOf, filename, metadata };
});
