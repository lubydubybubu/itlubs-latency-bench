// lib/stats.js and lib/export.js: statistics, histogram bins, CSV / JSON export, the disabled DB adapter.
// Run: node --test web/benchmark/test/
import { test } from "node:test";
import assert from "node:assert/strict";
import { createRequire } from "node:module";

const require = createRequire(import.meta.url);
const S = require("../lib/stats.js");
const X = require("../lib/export.js");
const U = require("../lib/upload.js");
const P = require("../lib/protocol.js");

const close = (a, b, eps = 1e-9) => assert.ok(Math.abs(a - b) < eps, `${a} != ${b}`);

test("summarize: count, min, mean, median, p95, p99, max, sample std dev", () => {
  const s = S.summarize([5, 1, 4, 2, 3]);
  assert.equal(s.count, 5);
  assert.equal(s.min, 1);
  assert.equal(s.max, 5);
  assert.equal(s.mean, 3);
  assert.equal(s.median, 3);
  close(s.p95, 4.8); // (5-1)*0.95 = 3.8 -> 4 + 0.8
  close(s.p99, 4.96);
  close(s.std, Math.sqrt(2.5)); // n-1
  const e = S.summarize([2, 1]);
  assert.equal(e.median, 1.5);
  assert.equal(S.summarize([7]).std, 0);
  assert.equal(S.summarize([7]).p99, 7);
  const none = S.summarize([]);
  assert.equal(none.count, 0);
  assert.equal(none.mean, null);
  assert.equal(S.summarize([1, null, NaN, 3]).count, 2, "non-numbers are ignored");
});

test("percentile matches numpy linear interpolation", () => {
  const v = Array.from({ length: 101 }, (_, i) => i * 10);
  close(S.percentile(v, 0.95), 950);
  close(S.percentile(v, 0.99), 990);
  close(S.percentile([10, 20, 30, 40], 0.95), 38.5);
});

test("histogram: nice bins covering every value exactly once", () => {
  const vals = Array.from({ length: 200 }, (_, i) => 300 + ((i * 37) % 1000));
  const h = S.histogram(vals);
  assert.equal(h.counts.reduce((a, b) => a + b, 0), vals.length);
  assert.ok(h.start <= Math.min(...vals));
  assert.ok(h.start + h.width * h.counts.length > Math.max(...vals));
  assert.ok([1, 2, 2.5, 5].some((m) => Math.abs(h.width / 10 ** Math.floor(Math.log10(h.width)) - m) < 1e-9), `nice width ${h.width}`);
  assert.ok(h.counts.length >= 5 && h.counts.length <= 41);
  const one = S.histogram([700, 700, 700]);
  assert.equal(one.counts.reduce((a, b) => a + b, 0), 3);
  assert.deepEqual(S.histogram([]).counts, []);
});

const clickSession = () => ({
  page: "test",
  deviceName: 'Mouse "X", wired',
  mock: false,
  startedAt: "2026-12-18T01:02:03.000Z",
  finishedAt: "2026-12-18T01:03:00.000Z",
  end: "done",
  board: { fw: "0.11.0", tbHz: 200000000 },
  dut: { state: "configured", vid: "046d", pid: "c547", speed: "full", binterval: 1, periodUs: 1000, poll: "binterval" },
  settings: { mode: "click", target: "b1", wiring: "gnd", onset: "sense", intervalMs: 100, holdMs: 40, count: 2, dutPoll: "binterval" },
  samples: [
    "RES;1,700,0;edge=press;onset=sense;onset_us=0.700;total_us=700.700;target=b1",
    "RES;1,250,0;edge=release;onset=sense;onset_us=0.600;total_us=250.600;target=b1",
    "RES;2,0,2;edge=press;onset=sense;onset_us=0.650;total_us=-1.000;target=b1",
    "RES;2,260,0;edge=release;onset=sense;onset_us=0.610;total_us=260.610;target=b1",
  ].map((l) => ({ ...P.parseRes(l), basis: "node" })),
});

const parseCsv = (text) => {
  const lines = text.trim().split("\r\n");
  const meta = lines.filter((l) => l.startsWith("# "));
  const body = lines.filter((l) => !l.startsWith("# "));
  return { meta, header: body[0].split(","), rows: body.slice(1).map((l) => l.split(",")) };
};

test("CSV: metadata, header, one row per RES, flagged latency empty", () => {
  const csv = X.toCsv(clickSession());
  const { meta, header, rows } = parseCsv(csv);
  assert.deepEqual(header, X.COLUMNS);
  assert.equal(rows.length, 4);
  const col = (name) => header.indexOf(name);
  assert.deepEqual(rows.map((r) => r[col("latency_us")]), ["700", "250", "", "260"]);
  assert.deepEqual(rows.map((r) => r[col("flag")]), ["0", "0", "2", "0"]);
  assert.equal(rows[2][col("total_us")], "", "-1.000 (not measured) is empty, never -1");
  assert.equal(rows[0][col("onset_us")], "0.7");
  assert.equal(rows[0][col("edge")], "press");
  assert.equal(rows[0][col("basis")], "node");
  const metaText = meta.join("\n");
  assert.match(metaText, /# device_name,"Mouse ""X"", wired"/);
  assert.match(metaText, /# firmware,0\.11\.0/);
  assert.match(metaText, /# mode,click/);
  assert.match(metaText, /# hold_ms,40/);
  assert.match(metaText, /# wiring,gnd/);
  assert.match(metaText, /# started_at,2026-12-18T01:02:03\.000Z/);
  assert.match(metaText, /# virtual_board,no/);
  assert.match(metaText, /closer_offset_note,.*0\.67 us.*NOT subtracted/);
  assert.ok(csv.endsWith("\r\n"));
});

test("CSV: spreadsheet formula injection in the device name is neutralised", () => {
  const s = clickSession();
  s.deviceName = "=HYPERLINK(1)";
  assert.match(X.toCsv(s), /# device_name,'=HYPERLINK\(1\)/);
});

test("sensor CSV and JSON", () => {
  const s = clickSession();
  s.settings = { mode: "sensor", intervalMs: 300, durationMs: 150, count: 2 };
  s.mock = true;
  s.samples = ["RES;1,1500,0;motion_us=10000.000;total_us=11500.000;drive=sense;drive_us=1.000", "RES;2,0,3;motion_us=9000.000;total_us=-1.000;drive=cmd;drive_us=-1.000"].map((l) => ({ ...P.parseRes(l), basis: "motion" }));
  const { meta, header, rows } = parseCsv(X.toCsv(s));
  assert.match(meta.join("\n"), /# duration_ms,150/);
  assert.match(meta.join("\n"), /# virtual_board,yes/);
  assert.doesNotMatch(meta.join("\n"), /closer_offset_note/);
  assert.deepEqual(rows.map((r) => r[header.indexOf("motion_us")]), ["10000", "9000"]);
  assert.deepEqual(rows.map((r) => r[header.indexOf("drive_us")]), ["1", ""]);
  const j = JSON.parse(X.toJson(s));
  assert.equal(j.format, "itlubs-bench-h743-session/1");
  assert.equal(j.stats.latency.count, 1);
  assert.equal(j.stats.motion.count, 2, "MOTION time counts wherever it was measured");
  assert.equal(j.stats.motion.mean, 9500);
  assert.deepEqual(j.flags, { 0: 1, 3: 1 });
  assert.equal(j.samples.length, 2);
  assert.equal(j.meta.firmware, "0.11.0");
  assert.equal(j.settings.durationMs, 150);
});

test("JSON stats per edge exclude flagged rows", () => {
  const j = JSON.parse(X.toJson(clickSession()));
  assert.equal(j.stats.press.count, 1);
  assert.equal(j.stats.release.count, 2);
  assert.equal(j.stats.release.mean, 255);
  assert.equal(j.samples[2].latencyUs, null);
});

test("file names", () => {
  const s = clickSession();
  assert.match(X.filename(s, "csv"), /^itlubs-h743_click_Mouse_X_wired_\d{8}-\d{6}\.csv$/);
  s.mock = true;
  s.settings.mode = "sensor";
  s.deviceName = "../../etc/passwd";
  const n = X.filename(s, "json");
  assert.match(n, /^itlubs-h743_sensor_[^/\\]+_virtual\.json$/);
  assert.ok(!n.includes("/"));
});

test("site DB adapter is disabled and never touches the network", async () => {
  assert.equal(U.enabled, false);
  const calls = [];
  const saved = globalThis.fetch;
  globalThis.fetch = (...a) => {
    calls.push(a);
    throw new Error("fetch must not be called");
  };
  try {
    await assert.rejects(U.upload(clickSession()), /아직 연결되지 않았습니다/);
  } finally {
    globalThis.fetch = saved;
  }
  assert.equal(calls.length, 0);
  const src = (await import("node:fs")).readFileSync(new URL("../lib/upload.js", import.meta.url), "utf8").replace(/\/\*[\s\S]*?\*\//g, "");
  assert.doesNotMatch(src, /fetch\s*\(|XMLHttpRequest|sendBeacon|WebSocket/);
  const p = U.buildPayload(clickSession());
  assert.equal(p.measurementDevice, "itlubs-bench H743");
  assert.equal(p.samples[2].latencyUs, null, "a flagged sample is never a 0 µs value");
  assert.equal(p.click.wiring, "gnd");
});
