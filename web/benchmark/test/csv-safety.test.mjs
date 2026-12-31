// CSV safety (잇럽 site review of 20d0ec9): an imported motion CSV can never hang the tab or use unbounded memory, and
// no exported CSV cell runs as a spreadsheet formula.
//   1. extreme values (t_us = 1e22 ...) are refused on import, and every plot loop over a data-derived range is bounded
//   2. device metadata with "," "=" ";" quotes is one quoted cell, round-trips exactly, nothing starts a formula
//   3. size, line-count and line-length caps, with a Korean message
// Run: node --test web/benchmark/test/
import { test } from "node:test";
import assert from "node:assert/strict";
import { createRequire } from "node:module";

const require = createRequire(import.meta.url);
const MO = require("../lib/motion.js");
const MP = require("../lib/motion-plot.js");
const S = require("../lib/stats.js");
const AB = require("../lib/abtest.js");
const X = require("../lib/export.js");

// a small valid capture: 300 reports at 125 µs
function capture(n = 300) {
  const cap = MO.fromCsv([`# itlubs-bench motion capture`, MO.CSV_HEAD, ...Array.from({ length: n }, (_, i) => `${i},${i * 125},${i ? 125 : 0},1,-1,0,0,0`)].join("\n")).cap;
  return cap;
}
const HEAD = `# itlubs-bench motion capture\n# meta {"format":1}\n${MO.CSV_HEAD}\n`;
const timed = (fn, ms = 2000) => {
  const t0 = Date.now();
  const r = fn();
  assert.ok(Date.now() - t0 < ms, `took ${Date.now() - t0} ms`);
  return r;
};

// RFC 4180 reader (both "," and ";" as separators, as spreadsheets in different locales do)
function cells(text, sep) {
  const rows = [];
  let row = [], cur = "", q = false;
  for (let i = 0; i < text.length; i++) {
    const ch = text[i];
    if (q) {
      if (ch === '"' && text[i + 1] === '"') (cur += '"'), i++;
      else if (ch === '"') q = false;
      else cur += ch;
    } else if (ch === '"' && cur === "") q = true;
    else if (ch === sep) row.push(cur), (cur = "");
    else if (ch === "\n" || ch === "\r") {
      if (ch === "\r" && text[i + 1] === "\n") i++;
      row.push(cur), rows.push(row), (row = []), (cur = "");
    } else cur += ch;
  }
  if (cur || row.length) row.push(cur), rows.push(row);
  return rows;
}
const formulaCells = (text) => {
  const bad = [];
  for (const sep of [",", ";"]) for (const r of cells(text, sep)) for (const c of r) if (/^[=+\-@\t\r]/.test(c) && !/^-?\d+(\.\d+)?$/.test(c)) bad.push(`${sep} ${c.slice(0, 40)}`);
  return bad;
};

test("1. import refuses extreme or impossible values instead of hanging (t_us 1e22, out of range, not monotonic)", () => {
  const bad = [
    ["0,1e22,0,0,0,0,0,0", /읽을 수 없습니다/],
    ["0,0,0,0,0,0,0,0\n1,1e22,0,0,0,0,0,0", /읽을 수 없습니다/],
    ["0,0,0,0,0,0,0,0\n1,10000000000000000000000,0,0,0,0,0,0", /읽을 수 없습니다/],
    [`0,0,0,0,0,0,0,0\n1,${MO.CSV.maxTUs + 1},0,0,0,0,0,0`, /읽을 수 없습니다/],
    ["0,0,0,0,0,0,0,0\n1,Infinity,0,0,0,0,0,0", /읽을 수 없습니다/],
    ["0,NaN,0,0,0,0,0,0", /읽을 수 없습니다/],
    ["0,-5,0,0,0,0,0,0", /읽을 수 없습니다/],
    ["0,0,0,0,0,0,0,0\n1,5,1e22,0,0,0,0,0", /읽을 수 없습니다/],
    ["0,0,0,40000,0,0,0,0", /읽을 수 없습니다/],
    ["0,0,0,0,-40000,0,0,0", /읽을 수 없습니다/],
    ["0,0,0,0,0,256,0,0", /읽을 수 없습니다/],
    ["0,0,0,0,0,0,128,0", /읽을 수 없습니다/],
    ["0,0,0,0,0,0,0,256", /읽을 수 없습니다/],
    ["0,0,0,1.5,0,0,0,0", /읽을 수 없습니다/],
    ["0,0,0,0,0,0,0,0,9", /읽을 수 없습니다/],
    ["0,0,0,0,0,0,0,0\n1,10,0,0,0,0,0,0\n2,5,0,0,0,0,0,0", /거꾸로/],
    ["0,7,0,0,0,0,0,0", /첫 리포트의 시각이 0이 아닙니다/],
  ];
  for (const [rows, re] of bad) timed(() => assert.throws(() => MO.fromCsv(HEAD + rows + "\n"), re, rows));
  // a capture whose first line was lost (the meta says so) may start later than 0
  const lossy = `# itlubs-bench motion capture\n# meta {"format":1,"link":{"gaps":1,"missingLines":1,"missingSamples":96}}\n${MO.CSV_HEAD}\n0,12000,0,0,0,0,0,0\n1,12125,125,0,0,0,0,0\n`;
  assert.equal(MO.fromCsv(lossy).cap.t[0], 12000);
  // the limits accept what a capture can hold
  const edge = MO.fromCsv(HEAD + `0,0,0,-32768,32767,255,-128,255\n1,${MO.CSV.maxTUs},${MO.CSV.maxTUs},32767,-32768,0,127,0\n`).cap;
  assert.deepEqual([edge.dx, edge.wheel, edge.t[1]], [[-32768, 32767], [-128, 127], MO.CSV.maxTUs]);
});

// a canvas that records nothing: enough to run the plot code under node
function fakeCanvas() {
  let calls = 0;
  const g = new Proxy(
    {},
    {
      get: (o, k) => (k in o ? o[k] : k === "measureText" ? () => ({ width: 10 }) : () => void calls++),
      set: (o, k, v) => ((o[k] = v), true),
    },
  );
  return { cv: { clientWidth: 600, clientHeight: 220, getContext: () => g }, calls: () => calls };
}
const theme = { text: "#000", muted: "#666", line: "#ccc", card: "#fff" };

test("1. every plot loop over a data-derived range is bounded (ticks, histograms, A/B block pairs)", () => {
  for (const [lo, hi] of [[0, 1e16], [1e16, 1e16 + 1], [-1e300, 1e300], [0, 1e308 * 10], [NaN, 1], [5, 5], [-Infinity, Infinity], [1e22, 1e22 + 1e6]]) {
    const t = timed(() => MP.ticks(lo, hi, 8));
    assert.ok(t.values.length <= MP.MAX_TICKS, `${lo}..${hi}: ${t.values.length}`);
    for (let i = 1; i < t.values.length; i++) assert.ok(t.values[i] > t.values[i - 1]);
  }
  assert.ok(MP.ticks(0, 1000, 1e9).values.length <= MP.MAX_TICKS, "want is capped too");
  // the whole drawing with the review's value: returns, bounded work
  const f = fakeCanvas();
  timed(() => MP.timeSeries(f.cv, theme, [{ x: [0, 1e16], y: [0, 1e22], color: "#00f", label: "x" }], { xLabel: "s", yLabel: "µs" }));
  timed(() => MP.trail(f.cv, theme, [0, 1e22, -1e22], [0, 1e22, 5], { color: "#00f" }));
  assert.ok(f.calls() < 20000, `canvas calls ${f.calls()}`);
  // histograms: bounded bins whatever the values
  for (const v of [[0, 1e308, -1e308], [1e22, 0], [5, 5, 5], [Number.MAX_VALUE, -Number.MAX_VALUE]]) {
    const h = timed(() => S.histogram(v));
    assert.ok(h.counts.length >= 1 && h.counts.length <= 42, `${v}: ${h.counts.length} bins`);
    assert.equal(h.counts.reduce((a, b) => a + b, 0), v.length);
    const ih = timed(() => MO.intervalHistogram(v.slice().sort((a, b) => a - b)));
    assert.ok(ih.counts.length <= 62, `interval histogram ${ih.counts.length}`);
    timed(() => MP.bars(f.cv, theme, h, { color: "#00f" }));
  }
  assert.equal(S.histogram(Array.from({ length: 300000 }, (_, i) => i)).counts.reduce((a, b) => a + b, 0), 300000, "no Math.min(...v) argument limit");
  // A/B pairs walk the block numbers present, not 0..max: a stray huge blk returns at once
  const rows = [];
  for (let i = 1; i <= 60; i++) rows.push({ index: i, blk: i <= 30 ? 0 : 4e9, stim: i <= 30 ? "fixed" : "rand", latency: 100 + i, flag: 0 });
  const r = timed(() => AB.blockPairs(rows, 30));
  assert.equal(r.pairs.length, 0);
  assert.equal(r.dropped, 2e9, "every pair up to the last block still counts as dropped");
  // same result as before for ordinary block numbers (pairs 0 and 2 complete, pair 1 missing)
  const ok = [];
  for (const b of [0, 1, 4, 5]) for (let k = 0; k < 40; k++) ok.push({ index: b * 40 + k + 1, blk: b, stim: b % 2 ? "rand" : "fixed", latency: 100 + k, flag: 0 });
  const p = AB.blockPairs(ok, 40);
  assert.deepEqual(p.pairs.map((x) => x.pair), [0, 2]);
  assert.equal(p.dropped, 1);
});

test("2. device metadata with , = ; quotes is one quoted cell, round-trips exactly, and no cell starts a formula", () => {
  const cap = capture(50);
  for (const device of ["abc,=1+1,xyz", "=HYPERLINK(\"http://x\",\"y\")", "+1", "-1+2", "@SUM(A1)", "a;=1+1;b", "\t=cmd", "\r=x", 'quo"te,=2', "줄\n바꿈,=3"]) {
    const csv = MO.toCsv(cap, { device, dut: { vid: "=1", pid: "-2+3" } });
    assert.deepEqual(formulaCells(csv), [], device);
    const meta = cells(csv, ",")[1];
    assert.equal(meta.length, 1, `${JSON.stringify(device)}: the meta line is one cell`);
    assert.equal(cells(csv, ";")[1].length, 1, "also where ; separates cells");
    const back = MO.fromCsv(csv);
    assert.equal(back.meta.device, device, "round-trip keeps the value");
    assert.deepEqual(back.meta.dut, { vid: "=1", pid: "-2+3" });
    assert.equal(back.cap.t.length, 50);
  }
  // numbers stay numbers (negative dx is a value, not a formula)
  const row = MO.toCsv(cap).split("\n")[4];
  assert.equal(row, "1,125,125,1,-1,0,0,0");
  assert.equal(MO.csvCell(-5), "-5");
  assert.equal(MO.csvCell("=1+1"), "'=1+1");
  assert.equal(MO.csvCell("a,b"), '"a,b"');
  // files from before this format (unquoted comment lines) still import
  const old = `# itlubs-bench motion capture (모션 플롯, 보조 측정)\n# meta {"format":1,"device":"구형"}\n${MO.CSV_HEAD}\n0,0.000,0.000,1,1,0,0,0\n`;
  assert.equal(MO.fromCsv(old).meta.device, "구형");
  assert.throws(() => MO.fromCsv(`"# itlubs-bench motion capture"\n"# meta {"x":1}"\n${MO.CSV_HEAD}\n0,0,0,0,0,0,0,0\n`), /따옴표/);
  // the latency CSV export: same rules
  const s = {
    deviceName: "abc,=1+1,xyz",
    deviceSettings: "a;=SUM(1);b",
    settings: { mode: "click", intervalMs: 300, holdMs: 40, count: 1 },
    board: { fw: "itlubs-bench-0.11.7" },
    dut: { vid: "=1", pid: "@2" },
    samples: [{ index: 1, edge: "press", latencyUs: 700, flag: 0 }],
  };
  const lat = X.toCsv(s);
  assert.deepEqual(formulaCells(lat), []);
  const name = cells(lat, ",").find((r) => r[0] === "# device_name");
  assert.deepEqual(name, ["# device_name", "abc,=1+1,xyz"], "one quoted cell, the value kept");
});

test("3. import caps: file size, total lines (empty ones too), line length, sample rows; Korean messages", () => {
  assert.throws(() => MO.fromCsv(HEAD + "0,0,0,0,0,0,0,0\n" + " ".repeat(MO.CSV.maxBytes)), /파일이 너무 큽니다 \(최대 32 MB\)/);
  timed(() => assert.throws(() => MO.fromCsv(HEAD + "0,0,0,0,0,0,0,0\n" + "\n".repeat(MO.CSV.maxLines)), /줄이 너무 많습니다 \(빈 줄 포함 최대 \d+줄\)/));
  assert.throws(() => MO.fromCsv(HEAD + "0,0,0,0,0,0,0,0" + "0".repeat(MO.CSV.maxRowChars)), /4번째 줄이 너무 깁니다 \(최대 128자\)/);
  assert.throws(() => MO.fromCsv(`# itlubs-bench motion capture\n# meta {"device":"${"x".repeat(MO.CSV.maxMetaChars)}"}\n${MO.CSV_HEAD}\n0,0,0,0,0,0,0,0\n`), /2번째 줄이 너무 깁니다/);
  assert.throws(() => MO.fromCsv("x".repeat(MO.CSV.maxMetaChars + 10)), /1번째 줄이 너무 깁니다/);
  // one row over the largest capture
  const n = MO.CSV.maxRows + 1;
  const big = HEAD + Array.from({ length: n }, (_, i) => `${i},${i},${i ? 1 : 0},0,0,0,0,0`).join("\n") + "\n";
  timed(() => assert.throws(() => MO.fromCsv(big), /샘플 행이 너무 많습니다 \(최대 400000개\)/), 10000);
  // the largest capture itself imports
  const max = HEAD + Array.from({ length: MO.CSV.maxRows }, (_, i) => `${i},${i * 50},${i ? 50 : 0},0,0,0,0,0`).join("\n") + "\n";
  assert.ok(max.length < MO.CSV.maxBytes);
  assert.equal(timed(() => MO.fromCsv(max), 10000).cap.t.length, MO.CSV.maxRows);
  // a few empty lines between rows are fine
  assert.equal(MO.fromCsv(HEAD + "\n\n0,0,0,0,0,0,0,0\n\n1,5,5,0,0,0,0,0\n\n").cap.t.length, 2);
});
