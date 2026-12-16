// Host test for the pure H743 logic of web/benchmark/index.html (the block between the h743-logic markers):
// strict press/release pairing, onset basis separation in stats and CSV, CLICKCH commit-on-confirm.
// Run: node --test web/benchmark/test/
import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import vm from "node:vm";

const html = readFileSync(new URL("../index.html", import.meta.url), "utf8");
const m = /\/\* h743-logic:begin[\s\S]*?\/\* h743-logic:end \*\//.exec(html);
assert.ok(m, "h743-logic block not found in index.html");
const ctx = vm.createContext({});
vm.runInContext(`${m[0]}\nthis.api = { h743Bases, h743BasisOf, parseH743Line, h743PairRows, h743BasesIn, h743OfBasis, h743Filename, h743ExportFiles, h743Plan, h743Configure };`, ctx);
const L = ctx.api;
// values from the vm realm compared as plain host values
const host = (v) => JSON.parse(JSON.stringify(v));

const chans = [
  { ch: 1, target: "b1", wiring: "gnd", onset: "sense" },
  { ch: 2, target: "b2", wiring: "gnd", onset: "sense" },
  { ch: 3, target: "k4", wiring: "matrix", onset: "sense" },
  { ch: 4, target: "k44", wiring: "gnd", onset: "act" },
];
const res = (i, lat, flag, edge, ch, onset = "sense") => L.parseH743Line(`RES;${i},${lat},${flag};edge=${edge};onset=${onset};onset_us=1.000;total_us=2.000;target=b${ch};ch=${ch}`, chans);

test("a CH2 release never pairs with a CH1 press after lost rows", () => {
  // CH1 #1 release and CH2 #1 press lost (alt order 1,2,1,2)
  const rows = L.h743PairRows([res(1, 400, 0, "press", 1), res(1, 300, 0, "release", 2), res(2, 410, 0, "press", 1), res(2, 310, 0, "release", 1)]);
  for (const r of rows) {
    if (r.press && r.release) { assert.equal(r.press.ch, r.release.ch); assert.equal(r.press.index, r.release.index); }
  }
  const ch1n1 = rows.find((r) => r.ch === 1 && r.index === 1);
  assert.equal(ch1n1.release, null);
  assert.equal(ch1n1.orphan, true);
  const ch2n1 = rows.find((r) => r.ch === 2 && r.index === 1);
  assert.ok(ch2n1, "orphan CH2 release kept as a row");
  assert.equal(ch2n1.press, null);
  assert.equal(ch2n1.release.latencyUs, 300);
  assert.equal(ch2n1.orphan, true);
  const ch1n2 = rows.find((r) => r.ch === 1 && r.index === 2);
  assert.equal(ch1n2.press.latencyUs, 410);
  assert.equal(ch1n2.release.latencyUs, 310);
  assert.equal(ch1n2.orphan, false);
});

test("orphan releases are kept, also back to back on one channel", () => {
  const rows = L.h743PairRows([res(1, 400, 0, "press", 1), res(1, 300, 0, "release", 1), res(2, 301, 0, "release", 1), res(3, 302, 0, "release", 1)]);
  assert.equal(rows.length, 3);
  assert.deepEqual(host(rows.map((r) => r.release?.latencyUs)), [300, 301, 302]);
  assert.deepEqual(host(rows.map((r) => r.orphan)), [false, true, true]);
});

test("a press waiting for its release is not flagged; a press whose channel moved on is", () => {
  let rows = L.h743PairRows([res(1, 400, 0, "press", 1)]);
  assert.equal(rows[0].orphan, false);
  rows = L.h743PairRows([res(1, 400, 0, "press", 1), res(2, 401, 0, "press", 1)]);
  assert.deepEqual(host(rows.map((r) => r.orphan)), [true, false]);
});

test("rows without a channel (sensor, XLAT) keep arrival-order pairing", () => {
  const x = (edge, lat) => ({ edge, latencyUs: lat, ch: 0 });
  const rows = L.h743PairRows([x("press", 1), x("release", 2), x("press", 3), x("release", 4), x("release", 5)]);
  assert.deepEqual(host(rows.map((r) => [r.press?.latencyUs ?? null, r.release?.latencyUs ?? null])), [[1, 2], [3, 4], [null, 5]]);
});

test("onset basis per result: switch node, matrix first scan, command time, motion", () => {
  assert.equal(res(1, 400, 0, "press", 1).basis, "node");
  assert.equal(res(1, 400, 0, "press", 3).basis, "scan");
  assert.equal(res(1, 400, 0, "release", 3, "act").basis, "cmd"); // matrix release: the firmware reports onset=act
  assert.equal(res(1, 400, 0, "press", 4, "act").basis, "cmd");
  assert.equal(L.parseH743Line("RES;1,500,0;motion_us=10.0;total_us=600.0;drive=sense;drive_us=3.0", chans).basis, "motion");
  assert.equal(L.parseH743Line("RES;1,500,0;edge=press;onset=sense;ch=2", []).basis, "unknown"); // no committed wiring
  assert.equal(L.h743Bases.node, "SWITCH NODE");
});

test("different bases never share one statistic", () => {
  const samples = [res(1, 400, 0, "press", 1), res(1, 1200, 0, "press", 3), res(1, 900, 0, "release", 3, "act"), res(1, 300, 0, "release", 1)];
  assert.deepEqual(host([...L.h743BasesIn(samples)]), ["node", "scan", "cmd"]);
  for (const b of L.h743BasesIn(samples)) {
    const group = L.h743OfBasis(samples, b);
    assert.ok(group.length > 0);
    assert.ok(group.every((s) => s.basis === b));
  }
  const xlat = [{ edge: "press", latencyUs: 1 }];
  assert.equal(L.h743OfBasis(xlat, null).length, 1);
});

test("CSV export: one file per channel, edge and basis, basis in the file name, columns unchanged", () => {
  const run = { mode: "mixed", intervalMs: 100, durationMs: 40, count: 1, capture: "board-host", fw: "0.8.1", pcStatus: "NA", env: "NA", startedAt: new Date(2026, 11, 16, 9, 8, 7), channels: chans.slice(0, 3) };
  run.mode = "mouse-click-latch";
  const samples = [res(1, 400, 0, "press", 1), res(1, 300, 0, "release", 1), res(1, 1200, 0, "press", 3), res(1, 900, 2, "release", 3, "act")];
  const files = L.h743ExportFiles(run, samples);
  assert.equal(files.length, 4);
  const names = files.map((f) => f.name);
  assert.ok(names.includes("20261216_090807_timing_interval100ms_duration40ms_count1_pcStatusNA_v0.8.1bboard-hostmmouse-click-latch-press-ch1-onset-nodeenvNA.csv"), names.join("\n"));
  assert.ok(names.some((n) => /mkey-latch-press-ch3-onset-scanenvNA\.csv$/.test(n)));
  assert.ok(names.some((n) => /mkey-latch-release-ch3-onset-cmdenvNA\.csv$/.test(n)));
  for (const f of files) assert.match(f.body, /^\d+,\d+,\d+(\n\d+,\d+,\d+)*$/);
  assert.equal(files.find((f) => f.name.includes("release-ch3")).body, "1,900,2");
  // one channel, two bases on the same edge (should not happen, but never pooled into one file)
  const mixed = L.h743ExportFiles({ ...run, channels: [chans[0]] }, [res(1, 400, 0, "press", 1), { ...res(2, 500, 0, "press", 1), basis: "cmd" }]);
  assert.equal(mixed.length, 2);
  assert.ok(mixed.every((f) => f.body.split("\n").length === 1));
});

test("sensor CSV name is unchanged", () => {
  const run = { mode: "mouse-move-latch", intervalMs: 300, durationMs: 150, count: 110, capture: "board-host", fw: "", pcStatus: "NA", env: "NA", startedAt: new Date(2026, 0, 2, 3, 4, 5), channels: [] };
  const files = L.h743ExportFiles(run, [L.parseH743Line("RES;1,500,0;motion_us=10.0;total_us=600.0;drive=sense;drive_us=3.0")]);
  assert.equal(files.length, 1);
  assert.equal(files[0].name, "20260102_030405_timing_interval300ms_duration150ms_count110_pcStatusNA_v0.8bboard-hostmmouse-move-latchenvNA.csv");
  assert.equal(files[0].body, "1,500,0");
});

const before = () => ({ mode: "mouse-click-latch", intervalMs: 100, durationMs: 40, count: 5, channels: [{ ch: 1, target: "b1", wiring: "gnd", onset: "sense" }], startedAt: null });
const form = { kind: "click", interval: 50, duration: 20, count: 3, order: "alt", channels: [{ ch: 2, target: "b2", wiring: "vcc", onset: "sense" }, { ch: 3, target: "k4", wiring: "matrix", onset: "act" }] };

test("CLICKCH failure keeps the previous channel config and run metadata", async () => {
  const plan = L.h743Plan(form);
  assert.deepEqual(host([...plan.lines]), ["CLICKCH 2 b2 vcc sense", "CLICKCH 3 k4 matrix act", "CLICKRUN 2,3 50 20 3 alt"]);
  for (const reply of ["ERR;cmd=CLICKCH;reason=busy", "ERR;cmd=CLICKCH;reason=args", "CLICKCH;ch=3;target=k4;wiring=gnd;onset=act"]) {
    const run = before(); const snapshot = JSON.stringify(run);
    const sent = [];
    await assert.rejects(L.h743Configure(run, plan, async (line) => { sent.push(line); return line.startsWith("CLICKCH 2") ? "CLICKCH;ch=2;target=b2;wiring=vcc;onset=sense" : reply; }));
    assert.equal(JSON.stringify(run), snapshot, `run changed after ${reply}`);
    assert.ok(!sent.some((l) => l.startsWith("CLICKRUN")), "run command must not be sent by h743Configure");
  }
  const run = before(); const snapshot = JSON.stringify(run);
  await assert.rejects(L.h743Configure(run, plan, async () => { throw new Error("보드 응답이 없습니다 (CLICKCH)."); }));
  assert.equal(JSON.stringify(run), snapshot);
});

test("config is committed only after every CLICKCH is confirmed", async () => {
  const plan = L.h743Plan(form);
  const run = before();
  const cmd = await L.h743Configure(run, plan, async (line) => { const [, ch, target, wiring, onset] = line.split(" "); return `CLICKCH;ch=${ch};target=${target};wiring=${wiring};onset=${onset}\r\n`; });
  assert.equal(cmd, "CLICKRUN 2,3 50 20 3 alt");
  assert.equal(run.mode, "mouse-click-latch");
  assert.equal(run.intervalMs, 50);
  assert.equal(run.count, 3);
  assert.deepEqual(host(run.channels.map((c) => ({ ...c }))), form.channels);
});

test("plan validation", () => {
  assert.ok(L.h743Plan({ ...form, duration: 50 }).error);
  assert.ok(L.h743Plan({ kind: "sensor", interval: 1000, duration: 499, count: 1 }).error);
  const s = L.h743Plan({ kind: "sensor", interval: 300, duration: 150, count: 110 });
  assert.deepEqual(host([...s.lines]), ["SOLRUN 300 150 110"]);
  assert.equal(s.run.mode, "mouse-move-latch");
});
