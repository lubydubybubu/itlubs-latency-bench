// Host test for the pure H743 logic of web/benchmark/index.html (the block between the h743-logic markers):
// strict press/release pairing, onset basis separation in stats and CSV, CLICKCH commit-on-confirm.
// Board v0.9 has one closer (J7): CLICKCH <target> <wiring> <onset>, CLICKRUN <interval> <hold> <count>, no ch= fields.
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

const gnd = { target: "b1", wiring: "gnd", onset: "sense" };
const matrix = { target: "k4", wiring: "matrix", onset: "sense" };
const res = (i, lat, flag, edge, onset = "sense", click = gnd) => L.parseH743Line(`RES;${i},${lat},${flag};edge=${edge};onset=${onset};onset_us=1.000;total_us=2.000;target=${click.target}`, click);

test("a release never pairs with the press of another cycle after lost rows", () => {
  // cycle 1 release and cycle 2 press lost
  const rows = L.h743PairRows([res(1, 400, 0, "press"), res(2, 300, 0, "release"), res(3, 410, 0, "press"), res(3, 310, 0, "release")]);
  for (const r of rows) if (r.press && r.release) assert.equal(r.press.index, r.release.index);
  const n1 = rows.find((r) => r.index === 1);
  assert.equal(n1.release, null);
  assert.equal(n1.orphan, true);
  const n2 = rows.find((r) => r.index === 2);
  assert.ok(n2, "orphan release kept as a row");
  assert.equal(n2.press, null);
  assert.equal(n2.release.latencyUs, 300);
  assert.equal(n2.orphan, true);
  const n3 = rows.find((r) => r.index === 3);
  assert.equal(n3.press.latencyUs, 410);
  assert.equal(n3.release.latencyUs, 310);
  assert.equal(n3.orphan, false);
});

test("orphan releases are kept, also back to back", () => {
  const rows = L.h743PairRows([res(1, 400, 0, "press"), res(1, 300, 0, "release"), res(2, 301, 0, "release"), res(3, 302, 0, "release")]);
  assert.equal(rows.length, 3);
  assert.deepEqual(host(rows.map((r) => r.release?.latencyUs)), [300, 301, 302]);
  assert.deepEqual(host(rows.map((r) => r.orphan)), [false, true, true]);
});

test("a press waiting for its release is not flagged; a press whose run moved on is", () => {
  let rows = L.h743PairRows([res(1, 400, 0, "press")]);
  assert.equal(rows[0].orphan, false);
  rows = L.h743PairRows([res(1, 400, 0, "press"), res(2, 401, 0, "press")]);
  assert.deepEqual(host(rows.map((r) => r.orphan)), [true, false]);
});

test("rows without edge= (sensor, XLAT) keep arrival-order pairing", () => {
  const x = (edge, lat) => ({ edge, latencyUs: lat });
  const rows = L.h743PairRows([x("press", 1), x("release", 2), x("press", 3), x("release", 4), x("release", 5)]);
  assert.deepEqual(host(rows.map((r) => [r.press?.latencyUs ?? null, r.release?.latencyUs ?? null])), [[1, 2], [3, 4], [null, 5]]);
});

test("onset basis per result: switch node, matrix first scan, command time, motion", () => {
  assert.equal(res(1, 400, 0, "press").basis, "node");
  assert.equal(res(1, 400, 0, "press", "sense", matrix).basis, "scan");
  assert.equal(res(1, 400, 0, "release", "act", matrix).basis, "cmd"); // matrix release: the firmware reports onset=act
  assert.equal(res(1, 400, 0, "press", "act").basis, "cmd");
  assert.equal(L.parseH743Line("RES;1,500,0;motion_us=10.0;total_us=600.0;drive=sense;drive_us=3.0", null).basis, "motion");
  assert.equal(L.parseH743Line("RES;1,500,0;edge=press;onset=sense;target=b2", null).basis, "unknown"); // no committed wiring
  assert.equal(L.h743Bases.node, "SWITCH NODE");
  assert.equal(res(1, 400, 0, "press").target, "b1");
  assert.equal(res(1, 400, 0, "press").keyed, true);
});

test("different bases never share one statistic", () => {
  const samples = [res(1, 400, 0, "press"), res(1, 1200, 0, "press", "sense", matrix), res(1, 900, 0, "release", "act", matrix), res(1, 300, 0, "release")];
  assert.deepEqual(host([...L.h743BasesIn(samples)]), ["node", "scan", "cmd"]);
  for (const b of L.h743BasesIn(samples)) {
    const group = L.h743OfBasis(samples, b);
    assert.ok(group.length > 0);
    assert.ok(group.every((s) => s.basis === b));
  }
  const xlat = [{ edge: "press", latencyUs: 1 }];
  assert.equal(L.h743OfBasis(xlat, null).length, 1);
});

test("CSV export: one file per edge and basis, basis in the file name, columns unchanged", () => {
  const run = { mode: "mouse-click-latch", intervalMs: 100, durationMs: 40, count: 1, capture: "board-host", fw: "0.11.0", pcStatus: "NA", env: "NA", startedAt: new Date(2026, 11, 16, 9, 8, 7), click: gnd };
  const samples = [res(1, 400, 0, "press"), res(1, 300, 0, "release")];
  const files = L.h743ExportFiles(run, samples);
  assert.deepEqual(host(files.map((f) => f.name)), [
    "20261216_090807_timing_interval100ms_duration40ms_count1_pcStatusNA_v0.11.0bboard-hostmmouse-click-latch-press-onset-nodeenvNA.csv",
    "20261216_090807_timing_interval100ms_duration40ms_count1_pcStatusNA_v0.11.0bboard-hostmmouse-click-latch-release-onset-nodeenvNA.csv",
  ]);
  for (const f of files) assert.match(f.body, /^\d+,\d+,\d+(\n\d+,\d+,\d+)*$/);
  assert.ok(files.every((f) => !/-ch\d/.test(f.name)));
  // key run on a matrix: press = first scan, release = command
  const key = { ...run, mode: "key-latch", click: matrix };
  const kf = L.h743ExportFiles(key, [res(1, 1200, 0, "press", "sense", matrix), res(1, 900, 2, "release", "act", matrix)]);
  assert.ok(kf.some((f) => /mkey-latch-press-onset-scanenvNA\.csv$/.test(f.name)));
  assert.equal(kf.find((f) => /mkey-latch-release-onset-cmdenvNA\.csv$/.test(f.name)).body, "1,900,2");
  // two bases on the same edge (should not happen, but never pooled into one file)
  const mixed = L.h743ExportFiles(run, [res(1, 400, 0, "press"), { ...res(2, 500, 0, "press"), basis: "cmd" }]);
  assert.equal(mixed.length, 2);
  assert.ok(mixed.every((f) => f.body.split("\n").length === 1));
});

test("sensor CSV name is unchanged", () => {
  const run = { mode: "mouse-move-latch", intervalMs: 300, durationMs: 150, count: 110, capture: "board-host", fw: "", pcStatus: "NA", env: "NA", startedAt: new Date(2026, 0, 2, 3, 4, 5), click: null };
  const files = L.h743ExportFiles(run, [L.parseH743Line("RES;1,500,0;motion_us=10.0;total_us=600.0;drive=sense;drive_us=3.0")]);
  assert.equal(files.length, 1);
  assert.equal(files[0].name, "20260102_030405_timing_interval300ms_duration150ms_count110_pcStatusNA_v0.9bboard-hostmmouse-move-latchenvNA.csv");
  assert.equal(files[0].body, "1,500,0");
});

const before = () => ({ mode: "mouse-click-latch", intervalMs: 100, durationMs: 40, count: 5, click: { target: "b1", wiring: "gnd", onset: "sense" }, startedAt: null });
const form = { kind: "click", interval: 50, duration: 20, count: 3, click: { target: "k4", wiring: "matrix", onset: "act" } };

test("CLICKCH failure keeps the previous closer config and run metadata", async () => {
  const plan = L.h743Plan(form);
  assert.deepEqual(host([...plan.lines]), ["CLICKCH k4 matrix act", "CLICKRUN 50 20 3"]);
  for (const reply of ["ERR;cmd=CLICKCH;reason=busy", "ERR;cmd=CLICKCH;reason=args", "CLICKCH;target=k4;wiring=gnd;onset=act"]) {
    const run = before(); const snapshot = JSON.stringify(run);
    const sent = [];
    await assert.rejects(L.h743Configure(run, plan, async (line) => { sent.push(line); return reply; }));
    assert.equal(JSON.stringify(run), snapshot, `run changed after ${reply}`);
    assert.ok(!sent.some((l) => l.startsWith("CLICKRUN")), "run command must not be sent by h743Configure");
  }
  const run = before(); const snapshot = JSON.stringify(run);
  await assert.rejects(L.h743Configure(run, plan, async () => { throw new Error("보드 응답이 없습니다 (CLICKCH)."); }));
  assert.equal(JSON.stringify(run), snapshot);
});

test("config is committed only after the CLICKCH is confirmed", async () => {
  const plan = L.h743Plan(form);
  const run = before();
  const cmd = await L.h743Configure(run, plan, async (line) => { const [, target, wiring, onset] = line.split(" "); return `CLICKCH;target=${target};wiring=${wiring};onset=${onset}\r\n`; });
  assert.equal(cmd, "CLICKRUN 50 20 3");
  assert.equal(run.mode, "key-latch");
  assert.equal(run.intervalMs, 50);
  assert.equal(run.count, 3);
  assert.deepEqual(host(run.click), form.click);
});

test("plan validation", () => {
  assert.ok(L.h743Plan({ ...form, duration: 50 }).error);
  assert.ok(L.h743Plan({ kind: "sensor", interval: 1000, duration: 499, count: 1 }).error);
  const s = L.h743Plan({ kind: "sensor", interval: 300, duration: 150, count: 110 });
  assert.deepEqual(host([...s.lines]), ["SOLRUN 300 150 110"]);
  assert.equal(s.run.mode, "mouse-move-latch");
  assert.equal(L.h743Plan({ ...form, click: { target: "b2", wiring: "vcc", onset: "sense" } }).run.mode, "mouse-click-latch");
});
