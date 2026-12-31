// Max-size regression: the longest continuous click run the page allows (LIMITS.click.maxCount = 100,000 clicks =
// 200,000 rows) through gapCheck, the CSV / JSON exports and the statistics the result screen draws. The site review
// of 26eda68 (itlubs-web PR #68) found Math.max(...gaps) throwing RangeError here, a repeat of PR #36
// (Math.min(...v)); test/sync-rules.test.mjs now forbids spread arguments in served files, and this test keeps the
// whole path running at full size. The browser render of the same session is in e2e/bench.spec.mjs.
// Run: node --test web/benchmark/test/
import { test } from "node:test";
import assert from "node:assert/strict";
import { createRequire } from "node:module";

const require = createRequire(import.meta.url);
const X = require("../lib/export.js");
const S = require("../lib/stats.js");
const P = require("../lib/protocol.js");

const CLICKS = P.LIMITS.click.maxCount;
const W = P.CONTINUOUS.warmup;

// one press + one release row per click, parsed from firmware lines (0.11.8: gap_us on every row)
function bigSession({ gap = (i, edge) => (edge === "press" ? 25000 + (i % 7) * 1000 : 20000) } = {}) {
  const samples = new Array(2 * CLICKS);
  const press = P.parseRes("RES;1,700,0;edge=press;onset=sense;onset_us=0.700;total_us=700.700;target=b1;gap_us=25000.000");
  const release = P.parseRes("RES;1,250,0;edge=release;onset=sense;onset_us=0.600;total_us=250.600;target=b1;gap_us=20000.000");
  for (let i = 1; i <= CLICKS; i++) {
    const lat = 300 + ((i * 37) % 1000);
    samples[2 * i - 2] = { ...press, index: i, latencyUs: lat, totalUs: lat + 0.7, gapUs: gap(i, "press"), basis: "node" };
    samples[2 * i - 1] = { ...release, index: i, latencyUs: lat - 100, totalUs: lat - 99.4, gapUs: gap(i, "release"), basis: "node" };
  }
  return {
    page: "test",
    deviceName: "max size",
    mock: false,
    startedAt: "2027-01-01T00:00:00.000Z",
    finishedAt: "2027-01-01T01:15:00.000Z",
    end: "done",
    board: { fw: "0.11.8", tbHz: 200000000 },
    dut: { state: "configured", vid: "046d", pid: "c547", speed: "full", binterval: 1, periodUs: 1000, poll: "binterval" },
    settings: { mode: "click", target: "b1", wiring: "gnd", onset: "sense", intervalMs: 45, holdMs: 20, count: CLICKS, dutPoll: "binterval", measure: "continuous" },
    samples,
  };
}

test("max size: 100,000 continuous clicks (200,000 rows) through gapCheck, toCsv, toJson and the result statistics", () => {
  // one late press, one unmeasured release, the largest measured gap on a late click (not the last row)
  const s = bigSession({ gap: (i, edge) => (i === 500 && edge === "press" ? 61000 : i === 900 && edge === "release" ? null : i === 70000 && edge === "press" ? 49999 : edge === "press" ? 25000 + (i % 7) * 1000 : 20000) });
  assert.equal(s.samples.length, 200000);

  const g = X.gapCheck(s);
  const rows = 200000 - 2 * W;
  assert.deepEqual(g, { rows, used: rows - 2, over: 1, unverified: 1, maxGapUs: 61000, qualified: false });

  const csv = X.toCsv(s);
  const lines = csv.split("\r\n").filter((l) => l && !l.startsWith("# "));
  assert.equal(lines.length, 1 + 200000, "header + every raw row");
  assert.match(csv, /# continuous_gap_max_us,61000\r\n/);
  assert.match(csv, /# continuous_gap_over_rows,1\r\n/);
  assert.match(csv, /# continuous_gap_unverified_rows,1\r\n/);
  assert.match(csv, /# measure_warmup_raw_rows,20\r\n/);

  const json = JSON.parse(X.toJson(s));
  assert.equal(json.samples.length, 200000);
  assert.equal(json.meta.continuous_gap_max_us, 61000);
  assert.equal(json.meta.measure_warmup_rows, W);
  assert.equal(json.meta.measure_warmup_raw_rows, 2 * W);
  assert.match(json.meta.measure_warmup_unit, /10 clicks = 20 raw rows/);
  assert.equal(json.stats.press.count, CLICKS - W - 1);
  assert.equal(json.stats.release.count, CLICKS - W - 1);

  // what the result screen draws from the session (renderStats / drawHistogram / 실 폴링레이트)
  const sr = X.seriesOf(s);
  const ev = X.seriesOf(s, { effective: true });
  for (const k of ["press", "release"]) {
    const sum = S.summarize(sr[k]);
    assert.equal(sum.count, CLICKS - W - 1);
    assert.ok(Number.isFinite(sum.max) && Number.isFinite(sum.min));
    assert.ok(S.histogram(sr[k]).counts.length > 0);
    assert.ok(ev[k].length > 0);
  }
  assert.ok(X.effPolling(s));
});

test("max size: no measured gap anywhere (every row unverified) keeps maxGapUs null, counted by the loop", () => {
  const s = bigSession({ gap: () => null });
  const g = X.gapCheck(s);
  assert.equal(g.maxGapUs, null);
  assert.equal(g.unverified, 200000 - 2 * W);
  assert.equal(g.used, 0);
  assert.equal(g.qualified, false);
  const json = JSON.parse(X.toJson(s));
  assert.equal(json.meta.continuous_gap_max_us, "", "no value, empty like every missing meta value");
  assert.match(X.toCsv(s), /# continuous_gap_max_us,\r\n/);
});

test("gapCheck: warm-up rows never count, even with the largest gap; empty and rest sessions", () => {
  const s = bigSession({ gap: (i) => (i <= W ? 900000 : 30000) });
  const g = X.gapCheck(s);
  assert.equal(g.maxGapUs, 30000);
  assert.equal(g.qualified, true);
  assert.equal(X.gapCheck({ ...s, samples: [] }).maxGapUs, null);
  assert.equal(X.gapCheck({ ...s, samples: [] }).qualified, false);
  assert.equal(X.gapCheck({ ...s, settings: { ...s.settings, measure: "rest" } }), null);
});

test("measure_warmup_unit: click warm-up is 10 clicks = 20 raw rows, sensor 10 cycles = 10 rows, rest has none", () => {
  const meta = (settings, samples = []) => Object.fromEntries(X.metadata({ board: {}, dut: {}, settings, samples }));
  const click = meta({ mode: "click", measure: "continuous" });
  assert.equal(click.measure_warmup_rows, W);
  assert.match(click.measure_warmup_unit, /^clicks .*press \+ release.*10 clicks = 20 raw rows/);
  const sensor = meta({ mode: "sensor", measure: "continuous" });
  assert.match(sensor.measure_warmup_unit, /^cycles .*10 cycles = 10 raw rows/);
  const rest = meta({ mode: "click", measure: "rest" });
  assert.equal(rest.measure_warmup_rows, 0);
  assert.match(rest.measure_warmup_unit, /^none/);
  assert.equal(rest.measure_warmup_raw_rows, 0);
});
