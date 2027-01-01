// The xlat-itlubs-auto firmware (firmware/xlat-auto) keeps the XLAT line format this page already
// reads: its golden output (written by firmware/xlat-auto/test, compared byte for byte there) goes
// through the page's own parseXlatLine, unchanged.
// Run: node --test web/benchmark-legacy/test/
import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import vm from "node:vm";

const html = readFileSync(new URL("../index.html", import.meta.url), "utf8");
const fn = /function parseXlatLine\(line\) \{[\s\S]*?\n    \}\n/.exec(html);
assert.ok(fn, "parseXlatLine not found in index.html");
const ctx = vm.createContext({});
vm.runInContext(`${fn[0]}\nthis.parseXlatLine = parseXlatLine;`, ctx);
const parse = (line) => ctx.parseXlatLine(line);

const golden = readFileSync(new URL("../../../firmware/xlat-auto/test/golden-lines.txt", import.meta.url), "utf8")
  .split(/\r?\n/).filter(Boolean);

test("per-edge lines: edge, count, rounded latency, average, SD and the polling fields", () => {
  const [press, release, press2] = golden.map(parse);
  assert.deepEqual({ ...press }, { edge: "press", report: 1, latencyUs: 1235, deviceAverageUs: 1235, deviceStdDevUs: 0, pollingHz: 998, pollingIntervalUs: 1002, pollingConfiguredHz: 1000, pollingSamples: 128 });
  assert.equal(release.edge, "release");
  assert.equal(release.latencyUs, 988);
  assert.equal(press2.report, 2);
  assert.equal(press2.latencyUs, 800);
  assert.equal(press2.deviceStdDevUs, 217);
});

test("miss, SUMMARY, SELFTEST lines are not taken as samples", () => {
  const others = golden.filter((l) => !/^(press|release);/.test(l));
  assert.deepEqual(others.map((l) => l.split(";")[0]), ["miss", "SUMMARY", "SELFTEST"]);
  for (const line of others) assert.equal(parse(line), null, line);
  for (const line of ["AUTO;state=running;trials=1010", "DONE;auto;reason=complete", "SELF;i=1;edge=rise;delay_us=0.03", "ERR;auto;no_mouse", "CAL;press_us=12.34;release_us=20.00"]) {
    assert.equal(parse(line), null, line);
  }
});
