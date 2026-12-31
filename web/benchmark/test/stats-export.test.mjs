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

// ------------------------------------------------------------ 0.11.8 slide start, continuous use, wireless DUTs
// gap(i): the measured idle gap (gap_us) of row i, -1 = not measured; row(i): override the RES line's flag / fields
function sensorSession(extra = {}, n = 60, gap = (i) => (i === 1 ? -1 : 35000), row = null) {
  const cyc = "stim=rand;blk=0;iv_us=300000;hold_us=50000;phase_us=10;dt_us=-1.000";
  const samples = [];
  for (let i = 1; i <= n; i++) {
    const lat = 500 + ((i * 37) % 1000); // spread over the 1000 us report period
    const wake = 100 + (i % 5) * 20;
    const line = (row && row(i, lat, wake)) || `RES;${i},${lat},0;motion_us=${5000 + wake}.000;total_us=${5000 + wake + lat}.000;drive=sense;drive_us=1.000;${cyc};slide=contact;slide_us=5000.000;e2e_us=${lat + wake}.000;wake_us=${wake}.000`;
    samples.push(P.parseRes(`${line};gap_us=${gap(i)}.000`));
  }
  return { deviceName: "t", board: { fw: "0.11.8" }, dut: { state: "configured", speed: "full", binterval: 1, periodUs: 1000 }, settings: { mode: "sensor", intervalMs: 300, durationMs: 50, count: n, measure: "rest" }, samples, ...extra };
}

test("sensor export: e2e (slide start) next to the MOTION-based latency, and their difference", () => {
  const s = sensorSession();
  const sr = X.seriesOf(s);
  assert.equal(sr.e2e.length, 60);
  sr.e2e.forEach((v, i) => assert.equal(v, sr.latency[i] + sr.wake[i]));
  const meta = Object.fromEntries(X.metadata(s));
  close(Number(meta.e2e_minus_latency_mean_us), S.summarize(sr.wake).mean, 1e-3);
  close(Number(meta.e2e_mean_us) - S.summarize(sr.latency).mean, Number(meta.e2e_minus_latency_mean_us), 1e-3);
  assert.equal(meta.slide_rows, "60 of 60 with the contact");
  const csv = X.toCsv(s).split("\r\n");
  const head = csv.find((l) => l.startsWith("index,"));
  assert.ok(head.endsWith(",slide,slide_us,e2e_us,wake_us,gap_us,gap_check"));
  const row = csv[csv.indexOf(head) + 1].split(",");
  assert.deepEqual(row.slice(-6), ["contact", "5000", String(s.samples[0].e2eUs), String(s.samples[0].wakeUs), "", ""]);
  const j = JSON.parse(X.toJson(s));
  assert.equal(j.stats.e2e.count, 60);
  // the 실 폴링레이트 estimates the report period: MOTION-based only, also when the latency headline is end-to-end
  assert.ok(j.stats.latency.effPolling && !j.stats.e2e.effPolling, "실 폴링레이트 stays on the MOTION-based latency");
  // older firmware: no slide rows, the series are empty
  const old = sensorSession();
  old.samples = old.samples.map((x) => ({ ...x, slide: "", slideUs: null, e2eUs: null, wakeUs: null }));
  assert.match(Object.fromEntries(X.metadata(old)).slide_rows, /^none/);
});

test("sensor headline (owner decision 2026-12-31): end-to-end with J21 rows, MOTION-based 'after sensor detection' without", () => {
  const s = sensorSession();
  const h = X.sensorHeadline(s);
  assert.equal(h.kind, "end_to_end");
  assert.equal(h.series, "e2e");
  const meta = X.metadata(s);
  const m = Object.fromEntries(meta);
  assert.equal(m.headline_kind, "end_to_end");
  assert.equal(m.headline_series, "e2e");
  assert.equal(m.eff_poll_primary_series, "latency", "polling rate from MOTION -> report, not from the headline");
  assert.match(m.eff_poll_primary_source, /^std of the MOTION-based latency/);
  assert.match(m.e2e_spread_note, /not a polling rate/);
  assert.match(m.headline_label, /^end-to-end latency: J21 slide start/);
  // breakdown on the same rows: sensor side (wake) + MCU / USB side (latency) = end-to-end
  close(Number(m.breakdown_sensor_side_mean_us) + Number(m.breakdown_mcu_usb_side_mean_us), Number(m.e2e_mean_us), 1e-3);
  assert.equal(m.breakdown_rows, 60);
  // no e2e polling-rate keys (the end-to-end std is only the reference spread e2e_std_us), no key appears twice
  assert.equal(m.e2e_eff_poll_hz, undefined);
  assert.equal(m.e2e_t_eff_us, undefined);
  assert.ok(Number(m.e2e_std_us) > 0);
  assert.ok(Number(m.latency_eff_poll_hz) > 0);
  assert.deepEqual(Object.keys(X.effPolling(s)), ["latency"]);
  const keys = meta.map(([k]) => k);
  assert.deepEqual(keys.filter((k, i) => keys.indexOf(k) !== i), [], "duplicate metadata keys");
  assert.equal(JSON.parse(X.toJson(s)).headline.kind, "end_to_end");

  // no J21 rows (old firmware, J21 not wired, every row ambiguous): the MOTION-based value, labelled as such
  for (const mut of [
    (x) => ({ ...x, slide: "", slideUs: null, e2eUs: null, wakeUs: null }),
    (x) => ({ ...x, slide: "none", slideUs: null, e2eUs: null, wakeUs: null }),
    (x) => ({ ...x, slide: "ambiguous", slideUs: null, e2eUs: null, wakeUs: null }),
  ]) {
    const o = sensorSession();
    o.samples = o.samples.map(mut);
    const mo = Object.fromEntries(X.metadata(o));
    assert.equal(X.sensorHeadline(o).kind, "motion_after_detect");
    assert.equal(mo.headline_kind, "motion_after_detect");
    assert.equal(mo.headline_series, "latency");
    assert.equal(mo.eff_poll_primary_series, "latency");
    assert.match(mo.headline_label, /after sensor detection/);
    assert.match(mo.headline_note, /^NOT end-to-end/);
    assert.equal(mo.breakdown_rows, undefined);
    assert.equal(mo.e2e_spread_note, undefined);
    assert.equal(mo.e2e_eff_poll_hz, undefined);
    assert.deepEqual(Object.keys(X.effPolling(o)), ["latency"]);
    assert.equal(JSON.parse(X.toJson(o)).headline.kind, "motion_after_detect");
  }
  // click sessions have no sensor headline
  assert.equal(X.sensorHeadline(clickSession()), null);
  assert.equal(Object.fromEntries(X.metadata(clickSession())).headline_kind, undefined);
});

test("continuous-use sessions: measure_mode, warm-up rows out of the statistics, own file name", () => {
  const rest = sensorSession();
  const cont = sensorSession({ settings: { ...rest.settings, measure: "continuous" } });
  const w = P.CONTINUOUS.warmup;
  assert.equal(X.seriesOf(rest).latency.length, 60);
  assert.equal(X.seriesOf(cont).latency.length, 60 - w);
  assert.equal(X.seriesOf(cont).e2e.length, 60 - w);
  const m = Object.fromEntries(X.metadata(cont));
  assert.match(m.measure_mode, /^continuous/);
  assert.equal(m.measure_warmup_rows, w);
  assert.match(Object.fromEntries(X.metadata(rest)).measure_mode, /^rest .*headline/);
  assert.match(X.filename(cont, "csv"), /^itlubs-h743_sensor_continuous_t_/);
  assert.match(X.filename(rest, "csv"), /^itlubs-h743_sensor_t_/);
  // every row is still in the CSV (the warm-up rows are only left out of the statistics)
  assert.equal(X.toCsv(cont).split("\r\n").filter((l) => /^\d+,/.test(l)).length, 60);
});

test("paired wake difference: only rows where both latencies are valid (timeout, failure, -1 placeholder out)", () => {
  const cyc = "stim=rand;blk=0;iv_us=300000;hold_us=50000;phase_us=10;dt_us=-1.000";
  const s = sensorSession({}, 60, undefined, (i) =>
    i === 5 ? `RES;5,0,2;motion_us=5100.000;total_us=-1.000;drive=sense;drive_us=1.000;${cyc};slide=contact;slide_us=5000.000;e2e_us=-1.000;wake_us=99999.000` // timeout
    : i === 6 ? `RES;6,0,3;motion_us=-1.000;total_us=-1.000;drive=sense;drive_us=1.000;${cyc};slide=contact;slide_us=5000.000;e2e_us=-1.000;wake_us=-1.000` // NO_DUT over NO_ONSET
    : i === 7 ? `RES;7,800,0;motion_us=5100.000;total_us=5900.000;drive=sense;drive_us=1.000;${cyc};slide=ambiguous;slide_us=-1.000;e2e_us=-1.000;wake_us=-1.000`
    : null);
  const sr = X.seriesOf(s);
  assert.equal(sr.wake.length, 57);
  assert.equal(sr.e2e.length, 57);
  assert.equal(sr.latency.length, 58, "the ambiguous row keeps its MOTION-based latency");
  assert.ok(!sr.wake.includes(-1) && !sr.wake.includes(99999));
  assert.equal(Object.fromEntries(X.metadata(s)).slide_ambiguous_rows, 1);
});

test("continuous-use: rows whose measured gap was >= 50 ms or not measured leave the statistics; flagged in the exports", () => {
  const base = { settings: { mode: "sensor", intervalMs: 40, durationMs: 5, count: 60, measure: "continuous" } };
  const ok = sensorSession(base);
  const late = sensorSession(base, 60, (i) => (i === 1 ? -1 : i === 30 ? 56000 : i === 31 ? -1 : 35000));
  const w = P.CONTINUOUS.warmup;
  assert.equal(X.seriesOf(ok).latency.length, 60 - w);
  assert.equal(X.seriesOf(late).latency.length, 60 - w - 2);
  const m = Object.fromEntries(X.metadata(late));
  assert.equal(m.continuous_gap_over_rows, 1);
  assert.equal(m.continuous_gap_unverified_rows, 1);
  assert.equal(m.continuous_rows_used, 60 - w - 2);
  assert.match(m.continuous_qualified, /^no/);
  assert.equal(m.continuous_gap_max_us, 56000);
  assert.equal(Object.fromEntries(X.metadata(ok)).continuous_qualified, "yes");
  const csv = X.toCsv(late).split("\r\n").filter((l) => /^\d+,/.test(l));
  assert.equal(csv.length, 60, "raw rows all exported");
  assert.ok(csv[29].endsWith(",56000,over") && csv[30].endsWith(",,unverified") && csv[31].endsWith(",35000,ok"));
  // rest-then-press sessions are not checked
  assert.equal(X.gapCheck(sensorSession()), null);
  assert.equal(X.seriesOf(sensorSession({}, 60, () => 99000)).latency.length, 60);
});

test("wireless DUT: 실 폴링레이트 without any comparison to the advertised / declared rate", () => {
  // latencies phase-locked to the reports: tiny spread -> hz far above the 1 kHz bound
  const locked = (extra) => {
    const s = sensorSession(extra);
    s.samples = s.samples.map((x, i) => ({ ...x, latencyUs: 200 + (i % 3) }));
    return s;
  };
  const wired = Object.fromEntries(X.metadata(locked()));
  assert.ok(wired.latency_eff_poll_warn, "wired: warned against the host polling rate");
  assert.equal(wired.eff_poll_bound_hz, 1000);
  assert.equal(wired.wireless, "no");
  const wl = Object.fromEntries(X.metadata(locked({ wireless: true })));
  assert.equal(wl.latency_eff_poll_warn, undefined, "wireless: no warning");
  assert.equal(wl.eff_poll_bound_hz, "");
  assert.equal(wl.wireless, "yes");
  assert.ok(Number(wl.latency_eff_poll_hz) > 0, "the value itself is still shown");
  const j = JSON.parse(X.toJson(locked({ wireless: true })));
  assert.equal(j.stats.latency.effPolling.over, false);
  assert.equal(j.stats.latency.effPolling.maxHz, null);
});

test("slideStatus: the end-to-end card only with contact or uncertain rows (slide=none everywhere: no card)", () => {
  const s = sensorSession();
  assert.deepEqual(X.slideStatus(s), { kind: "contact", rows: 60, contact: 60, ambiguous: 0 });
  const with_ = (mut) => {
    const o = sensorSession();
    o.samples = o.samples.map(mut);
    return X.slideStatus(o);
  };
  // firmware < 0.11.8 (no fields) and 0.11.8 without J21 (slide=none on every row): no card
  assert.equal(with_((x) => ({ ...x, slide: "" })).kind, "none");
  assert.deepEqual(with_((x) => ({ ...x, slide: "none" })), { kind: "none", rows: 60, contact: 0, ambiguous: 0 });
  // rows, every one uncertain: the card with the "all uncertain" message
  assert.deepEqual(with_((x) => ({ ...x, slide: "ambiguous" })), { kind: "ambiguous", rows: 60, contact: 0, ambiguous: 60 });
  // a mix of none and ambiguous is still "ambiguous"; one contact row makes it "contact"
  assert.equal(with_((x, i) => ({ ...x, slide: i % 2 ? "none" : "ambiguous" })).kind, "ambiguous");
  assert.equal(with_((x, i) => ({ ...x, slide: i ? "ambiguous" : "contact" })).kind, "contact");
  assert.equal(X.slideStatus(clickSession()).kind, "none");
  assert.equal(X.slideStatus(null).kind, "none");
});
