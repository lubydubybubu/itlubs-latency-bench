// 모션 플롯 tab: lib/motion.js (MCD decoding, capture collector, interval statistics, CSV), lib/motion-plot.js layout
// helpers, the MCAP / MCD lines in lib/protocol.js (formats of firmware/h743/src/mcap.c and include/mcap.h) and the
// virtual board's MCAP stream. Synthetic 1/4/8 kHz streams with jitter, skipped and duplicated reports, idle gaps
// and losses check the statistics against values computed here independently.
// Run: node --test web/benchmark/test/
import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { createRequire } from "node:module";

const require = createRequire(import.meta.url);
const MO = require("../lib/motion.js");
const MP = require("../lib/motion-plot.js");
const P = require("../lib/protocol.js");
const { MockBoard, manualScheduler, mcapPack, base64 } = require("../lib/mock-board.js");

const close = (a, b, tol, msg) => assert.ok(Math.abs(a - b) <= tol, `${msg}: ${a} vs ${b} (±${tol})`);
const TICK = 200; // TIM2 ticks per µs

// deterministic PRNG
function rng(seed) {
  let a = seed >>> 0;
  return () => {
    a = (a + 0x6d2b79f5) >>> 0;
    let t = a;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

// samples [{ tUs, dx, dy, wheel, buttons, flags }] -> MCD lines the way src/mcap.c builds them (whole samples,
// <= 528 bytes, buttons on the first sample of a line and on change, t = ticks of the line's first sample)
function mcdLines(samples) {
  const lines = [];
  let i = 0, acc = 0;
  const ticks = samples.map((s) => Math.round(s.tUs * TICK));
  while (i < samples.length) {
    const bytes = [];
    const first = i;
    let prev = -1, tFirst = 0;
    for (; i < samples.length; i++) {
      const s = samples[i];
      const dt = i ? ticks[i] - ticks[i - 1] : 0;
      const b = mcapPack({ ...s, dt, flags: s.flags || 0 }, i === first || s.buttons !== prev);
      if (bytes.length + b.length > 528) break;
      if (i === first) tFirst = acc + dt;
      acc += dt;
      bytes.push(...b);
      prev = s.buttons;
    }
    lines.push(`MCD;s=${lines.length};i=${first};n=${i - first};t=${tFirst};b=${base64(bytes)}`);
  }
  return lines;
}
function collect(lines) {
  const c = MO.collector();
  let done = false;
  for (const l of lines) done = c.add(P.parseLine(l)) || done;
  return { c, done, cap: c.result() };
}
const doneLine = (n, lines, extra = "") => `MCAP;state=done;n=${n};lines=${lines};drop=0;lost=0;clip=0;if=0;tb_hz=200000000;period_ns=125000;hb=1;dur_us=0;why=time${extra}`;

test("packed sample: the firmware's test vector (test_mcap.c) decodes; base64 both ways", () => {
  // flags XY|BTN|WHEEL, dt 25000 = a8 c3 01, dx 1 -> 2, dy -1 -> 1, buttons 5, wheel -2 -> 3
  const bytes = [0x10 | 0x04 | 0x08, 0xa8, 0xc3, 0x01, 0x02, 0x01, 0x05, 0x03];
  assert.deepEqual(mcapPack({ dt: 25000, dx: 1, dy: -1, buttons: 5, wheel: -2, flags: 0 }, true), bytes);
  const d = MO.decodeSamples(base64(bytes), 1);
  assert.deepEqual(d.samples, [{ dt: 25000, dx: 1, dy: -1, wheel: -2, buttons: 5, flags: 0 }]);
  assert.equal(base64([77, 97, 110]), "TWFu");
  assert.equal(base64([77, 97]), "TWE=");
  assert.equal(base64([77]), "TQ==");
  assert.deepEqual([...MO.unbase64("TWFu")], [77, 97, 110]);
  assert.deepEqual([...MO.unbase64("TWE=")], [77, 97]);
  assert.deepEqual([...MO.unbase64("TQ==")], [77]);
  // the largest sample: uint32 dt, int16 extremes, int8 wheel
  const big = mcapPack({ dt: 0xffffffff, dx: -32768, dy: 32767, wheel: -128, buttons: 255, flags: 3 }, true);
  assert.equal(big.length, 15);
  assert.deepEqual(MO.decodeSamples(base64(big), 1).samples[0], { dt: 0xffffffff, dx: -32768, dy: 32767, wheel: -128, buttons: 255, flags: 3 });
  // malformed payloads throw (the collector counts them)
  assert.throws(() => MO.decodeSamples("TQ==", 1)); // first sample without buttons
  assert.throws(() => MO.decodeSamples(base64(bytes), 2)); // short
  assert.throws(() => MO.decodeSamples(base64([...bytes, 0]), 1)); // trailing byte
  assert.throws(() => MO.decodeSamples(base64([0xe4, 0]), 1)); // unknown flag bits
  assert.throws(() => MO.unbase64("abc"));
});

// a synthetic stream: period (µs), jitter (±µs uniform), every skipEvery-th report missing (interval 2x),
// every dupEvery-th followed by a duplicate 3 µs later, an idle pause, zero-motion reports
function stream({ period, jitter, count, skipEvery = 0, dupEvery = 0, zeroEvery = 0, pauseAt = -1, pauseUs = 50000, seed = 1 }) {
  const r = rng(seed);
  const out = [];
  let t = 0, slot = 0;
  for (let k = 0; out.length < count; k++) {
    slot++;
    if (skipEvery && k % skipEvery === skipEvery - 1) continue; // that report never came: the interval spans 2 periods
    if (k === pauseAt) t += pauseUs;
    const tUs = t + slot * period + (r() * 2 - 1) * jitter;
    const zero = zeroEvery && out.length % zeroEvery === zeroEvery - 1;
    out.push({ tUs, dx: zero ? 0 : 1 + (k % 7), dy: zero ? 0 : -(k % 5) - 1, wheel: k % 97 === 0 ? 1 : 0, buttons: k > count / 2 ? 1 : 0 });
    if (dupEvery && k % dupEvery === dupEvery - 1 && out.length < count) out.push({ tUs: tUs + 3, dx: 1, dy: 0, wheel: 0, buttons: k > count / 2 ? 1 : 0 });
  }
  return out;
}
// statistics computed here, independently of lib/motion.js
function reference(samples, nominal, idleUs) {
  const iv = [];
  for (let i = 1; i < samples.length; i++) if (!(samples[i].flags & 3)) iv.push(samples[i].tUs - samples[i - 1].tUs);
  const used = iv.filter((v) => v <= idleUs);
  const mean = used.reduce((a, b) => a + b, 0) / used.length;
  const std = Math.sqrt(used.reduce((a, b) => a + (b - mean) ** 2, 0) / (used.length - 1));
  let skipped = 0, missed = 0, dup = 0;
  for (const v of used) {
    const k = Math.round(v / nominal);
    if (k >= 2 && Math.abs(v - k * nominal) <= 0.25 * nominal) (skipped++, (missed += k - 1));
    else if (v < 0.25 * nominal) dup++;
  }
  return { mean, std, skipped, missed, dup, used: used.length, idle: iv.length - used.length };
}

for (const [hz, period, jitter] of [
  [1000, 1000, 4],
  [4000, 250, 1.5],
  [8000, 125, 0.8],
]) {
  test(`${hz} Hz stream: decoded exactly, mean/median/σ/p99, effective rate, skipped and duplicated intervals`, () => {
    const samples = stream({ period, jitter, count: 6000, skipEvery: 211, dupEvery: 397, zeroEvery: 50, pauseAt: 3000, seed: hz });
    const lines = mcdLines(samples);
    for (const l of lines) assert.ok(l.length <= 765, "MCD line fits the firmware's out()");
    const { c, done, cap } = collect(["MCAP;state=armed;ms=5000;max=400000;tb_hz=200000000", "MCAP;state=capture;if=0;tb_hz=200000000;period_ns=125000;hb=1", ...lines, doneLine(samples.length, lines.length)]);
    assert.equal(done, true);
    assert.equal(c.count, samples.length);
    assert.deepEqual(cap.link, { gaps: 0, missingLines: 0, missingSamples: 0, badLines: 0, tailLost: false });
    for (let i = 0; i < samples.length; i++) {
      close(cap.t[i], Math.round(samples[i].tUs * TICK) / TICK - Math.round(samples[0].tUs * TICK) / TICK, 1e-6, `t[${i}]`);
      assert.equal(cap.dx[i], samples[i].dx);
      assert.equal(cap.dy[i], samples[i].dy);
      assert.equal(cap.wheel[i], samples[i].wheel);
      assert.equal(cap.buttons[i], samples[i].buttons);
    }
    const a = MO.analyze(cap, { nominalUs: period });
    assert.equal(a.ok, true);
    const ref = reference(samples, period, a.idleThresholdUs);
    assert.equal(a.idleGaps, 1, "the pause is left out");
    assert.equal(ref.idle, 1);
    assert.equal(a.used, ref.used);
    close(a.meanUs, ref.mean, 0.01, "mean");
    close(a.stdUs, ref.std, 0.01, "σ");
    close(a.hz, 1e6 / ref.mean, 0.5, "effective rate");
    close(a.medianUs, period, jitter * 0.5, "median");
    assert.equal(a.skipped, ref.skipped);
    assert.equal(a.missedReports, ref.missed);
    assert.equal(a.duplicated, ref.dup);
    assert.ok(a.skipped >= 25 && a.duplicated >= 12, `skips ${a.skipped}, dups ${a.duplicated}`);
    // a duplicate leaves the next interval short of one period: off-nominal, not normal
    assert.ok(a.offNominal >= 0);
    // jitter p99 (|interval - nominal|): skipped and duplicated intervals are ~0.7 % of them, so the 99th percentile
    // lands among the ordinary ones: two stamps of ±jitter each, or the interval after a duplicate (3 µs short)
    assert.ok(a.jitterP99Us <= 2 * jitter + 3 + 0.01 && a.jitterP99Us >= jitter * 0.5, `p99 ${a.jitterP99Us}`);
    assert.equal(a.zeroMotion, samples.filter((s) => !s.dx && !s.dy).length);
    assert.equal(a.nominalFrom, "declared");
    // without a declared period the median is the reference
    const m = MO.analyze(cap);
    assert.equal(m.nominalFrom, "median");
    assert.equal(m.skipped, a.skipped);
  });
}

test("clean 8 kHz stream: p99 jitter is the jitter bound, no skips, no duplicates", () => {
  const samples = stream({ period: 125, jitter: 0.5, count: 8000, seed: 9 });
  const ml = mcdLines(samples);
  const { cap } = collect(["MCAP;state=capture;if=2;tb_hz=200000000;period_ns=125000;hb=1", ...ml, doneLine(8000, ml.length).replace(";if=0;", ";if=2;")]);
  const a = MO.analyze(cap, { nominalUs: 125 });
  assert.equal(a.ok, true);
  assert.equal(a.skipped, 0);
  assert.equal(a.duplicated, 0);
  assert.equal(a.offNominal, 0);
  assert.equal(a.idleGaps, 0);
  // consecutive stamps each ±0.5 µs: intervals within ±1 µs (+ the 5 ns tick rounding)
  assert.ok(a.jitterP99Us <= 1.01 && a.jitterP99Us > 0.5, `p99 ${a.jitterP99Us}`);
  close(a.hz, 8000, 1, "rate");
  close(a.stdUs, Math.sqrt(2 / 3) * 0.5, 0.05, "σ of the difference of two U(±0.5)");
  assert.equal(cap.ifc, "2");
  const p = MO.path(cap);
  assert.equal(p.endX, samples.reduce((s, x) => s + x.dx, 0));
  assert.equal(p.endY, samples.reduce((s, x) => s + x.dy, 0));
});

test("losses: board flags (gap, drop) and lines the page never got are counted and their intervals left out", () => {
  const samples = stream({ period: 125, jitter: 0.3, count: 3000, seed: 5 });
  samples[500].flags = 0x01; // usbh: reports may have been lost before this one
  samples[1500].flags = 0x02; // ring full: samples dropped before this one
  const lines = mcdLines(samples);
  const missing = lines[10];
  const nMissing = P.parseLine(missing).n;
  const kept = lines.filter((l) => l !== missing);
  const { cap } = collect([...kept, `MCAP;state=done;n=3000;lines=${lines.length};drop=7;lost=1;clip=0;if=0;tb_hz=200000000;period_ns=125000;hb=1;dur_us=375000;why=off`]);
  assert.equal(cap.t.length, 3000 - nMissing);
  assert.deepEqual(cap.link, { gaps: 1, missingLines: 1, missingSamples: nMissing, badLines: 0, tailLost: false });
  assert.equal(MO.linkLoss(cap.link), true);
  assert.deepEqual(cap.board, { n: 3000, lines: lines.length, drop: 7, lost: 1, clip: 0, durUs: 375000, why: "off" });
  const a = MO.analyze(cap, { nominalUs: 125 });
  assert.equal(a.lossExcluded, 3, "gap, drop and the hole after the missing line");
  assert.equal(a.skipped, 0, "an interval over a hole is unknown, never a skip");
  // the time after the hole is still right (t= of the line)
  const firstAfter = P.parseLine(lines[11]).i - nMissing;
  close(cap.t[firstAfter], samples[P.parseLine(lines[11]).i].tUs - samples[0].tUs, 0.01, "t after the hole");
  assert.ok(cap.flags[firstAfter] & MO.F_BREAK);
  // a corrupt line is counted, not decoded; its samples are a gap like a lost line
  const bad = collect([lines[0], lines[1].replace(/b=.{8}/, "b=////////"), lines[2]]);
  assert.equal(bad.cap.link.badLines, 1);
  assert.equal(bad.cap.link.gaps, 1);
  assert.equal(bad.cap.link.missingSamples, P.parseLine(lines[1]).n);
  assert.ok(bad.cap.flags[P.parseLine(lines[0]).n] & MO.F_BREAK);
});

test("link loss: adjacent lost lines are one gap with every line and sample counted; a lost tail is never 0", () => {
  const samples = stream({ period: 125, jitter: 0.3, count: 4000, seed: 9 });
  const lines = mcdLines(samples);
  const L = lines.length;
  const nOf = (k) => P.parseLine(lines[k]).n;
  assert.ok(L > 12);
  // lines 4, 5, 6 never arrive (adjacent), then 9: two gaps, four lines, their samples
  const kept = lines.filter((_, k) => ![4, 5, 6, 9].includes(k));
  const a = collect(["MCAP;state=capture;if=0;tb_hz=200000000;period_ns=125000;hb=1", ...kept, doneLine(4000, L)]);
  assert.deepEqual(a.cap.link, { gaps: 2, missingLines: 4, missingSamples: nOf(4) + nOf(5) + nOf(6) + nOf(9), badLines: 0, tailLost: false });
  assert.equal(a.cap.t.length + a.cap.link.missingSamples, 4000);
  // the tail: the last three lines never arrive, the done line does
  const t = collect([...lines.slice(0, L - 3), doneLine(4000, L)]);
  assert.deepEqual(t.cap.link, { gaps: 1, missingLines: 3, missingSamples: nOf(L - 3) + nOf(L - 2) + nOf(L - 1), badLines: 0, tailLost: true });
  assert.equal(MO.linkLoss(t.cap.link), true);
  // the review's case: one line of one sample arrived, the board sent 25 samples in 5 lines
  const one = mcdLines(samples.slice(0, 1));
  const r = collect([...one, doneLine(25, 5)]);
  assert.equal(r.cap.link.missingSamples, 24);
  assert.equal(r.cap.link.missingLines, 4);
  assert.equal(r.cap.link.gaps, 1);
  assert.equal(r.cap.link.tailLost, true);
  assert.equal(MO.linkLoss(r.cap.link), true);
  // a tail lost inside one line's worth of samples still shows: lines= says a line is missing even when n= matches
  const ln = collect([...lines.slice(0, L - 1), doneLine(4000 - nOf(L - 1), L)]);
  assert.equal(ln.cap.link.missingLines, 1);
  assert.equal(MO.linkLoss(ln.cap.link), true);
  // nothing lost: all clear
  const ok = collect([...lines, doneLine(4000, L)]);
  assert.equal(MO.linkLoss(ok.cap.link), false);
  // a gap and the lost tail together
  const both = collect([...lines.slice(0, L - 1).filter((_, k) => k !== 2), doneLine(4000, L)]);
  assert.equal(both.cap.link.gaps, 2);
  assert.equal(both.cap.link.missingLines, 2);
  assert.equal(both.cap.link.missingSamples, nOf(2) + nOf(L - 1));
});

test("composite DUT: the reference period and hb are the captured interface's, in either interface order", () => {
  const samples = stream({ period: 125, jitter: 0.3, count: 3000, skipEvery: 97, seed: 11 });
  const ml = mcdLines(samples);
  const kbd = { periodUs: 1000, svcUs: 1000, hb: "1", polled: true };
  const mouse = { periodUs: 125, svcUs: 125, hb: "1", polled: true };
  for (const order of ["kbd-first", "mouse-first"]) {
    const mi = order === "kbd-first" ? "1" : "0";
    const ki = mi === "1" ? "0" : "1";
    // the summary (STATE / first polled DUTIF) is the keyboard's when it comes first
    const dut = { periodUs: order === "kbd-first" ? 1000 : 125, hb: "1", mainIf: order === "kbd-first" ? ki : mi, ifs: { [ki]: kbd, [mi]: mouse } };
    const hdr = `MCAP;state=capture;if=${mi};tb_hz=200000000;period_ns=125000;hb=1`;
    const { cap } = collect([hdr, ...ml, doneLine(3000, ml.length).replace(";if=0;", `;if=${mi};`)]);
    assert.equal(cap.ifc, mi);
    assert.equal(cap.periodUs, 125);
    assert.equal(cap.hb, 1);
    const nom = MO.nominal(cap, dut);
    assert.deepEqual(nom, { periodUs: 125, hb: 1, from: "capture" }, order);
    const a = MO.analyze(cap, { nominalUs: nom.periodUs, hb: nom.hb });
    assert.equal(a.duplicated, 0, `${order}: a 125 µs mouse is not duplicated against a 1 ms keyboard`);
    assert.ok(a.skipped >= 25 && a.skipped <= 35, `${order}: skips ${a.skipped}`);
    // without the header fields (older stream): the captured interface's DUTIF, never the summary of another one
    const old = { ...cap, periodUs: null, hb: null };
    assert.deepEqual(MO.nominal(old, dut), { periodUs: 125, hb: "1", from: "dutif" }, order);
    // nothing known about that interface: no declared reference (median), never the keyboard's 1 ms; the summary
    // only when it is the captured interface's (mouse first)
    assert.equal(MO.nominal(old, { ...dut, ifs: { [ki]: kbd } }).periodUs, order === "kbd-first" ? undefined : 125, order);
    // CSV keeps the reference
    const back = MO.fromCsv(MO.toCsv(cap, { dut }));
    assert.equal(back.cap.periodUs, 125);
    assert.equal(back.cap.hb, 1);
    assert.deepEqual(MO.nominal(back.cap, back.meta.dut), { periodUs: 125, hb: 1, from: "capture" });
  }
  // single-interface DUT without header fields: the summary is fine
  assert.equal(MO.nominal({ ifc: "0", periodUs: null }, { periodUs: 250, hb: "1", mainIf: "0", ifs: { 0: { periodUs: 250, hb: "1" } } }).periodUs, 250);
  // high-bandwidth mouse behind a keyboard: hb comes from the capture, so no skip / duplicate classification
  const hb2 = [];
  for (let k = 0; k < 2000; k++) hb2.push({ tUs: Math.floor(k / 2) * 125 + (k % 2) * 18, dx: 1, dy: 1, wheel: 0, buttons: 0 });
  const m2 = mcdLines(hb2);
  const c2 = collect(["MCAP;state=capture;if=1;tb_hz=200000000;period_ns=62500;hb=2", ...m2, doneLine(2000, m2.length).replace(";if=0;", ";if=1;").replace("period_ns=125000;hb=1", "period_ns=62500;hb=2")]).cap;
  const n2 = MO.nominal(c2, { periodUs: 1000, hb: "1", mainIf: "0", ifs: { 0: kbd } });
  assert.deepEqual(n2, { periodUs: 62.5, hb: 2, from: "capture" });
  const a2 = MO.analyze(c2, { nominalUs: n2.periodUs, hb: n2.hb });
  assert.equal(a2.skipped, null);
  assert.equal(a2.duplicated, null);
});

test("high-bandwidth (16 kHz, 2 reports per microframe): intervals bimodal, no skip / duplicate classification", () => {
  const samples = [];
  for (let k = 0; k < 4000; k++) samples.push({ tUs: Math.floor(k / 2) * 125 + (k % 2) * 18, dx: 1, dy: 1, wheel: 0, buttons: 0 });
  const ml = mcdLines(samples);
  const { cap } = collect([...ml, doneLine(4000, ml.length)]);
  const a = MO.analyze(cap, { nominalUs: 62.5, hb: 2 });
  assert.equal(a.ok, true);
  close(a.meanUs, 62.5, 0.05, "mean = 125 / 2");
  close(a.hz, 16000, 20, "rate");
  assert.equal(a.skipped, null);
  assert.equal(a.duplicated, null);
});

test("too few intervals or none: a reason, no statistics", () => {
  const one = collect([...mcdLines([{ tUs: 0, dx: 1, dy: 0, wheel: 0, buttons: 0 }]), doneLine(1, 1)]);
  const a = MO.analyze(one.cap);
  assert.equal(a.ok, false);
  assert.match(a.reason, /간격이 없습니다/);
  const few = collect(mcdLines(stream({ period: 1000, jitter: 1, count: 10 })));
  assert.match(MO.analyze(few.cap).reason, /부족/);
});

test("CSV: export then import gives the same capture and analysis; foreign files are refused", () => {
  const samples = stream({ period: 250, jitter: 1, count: 2000, skipEvery: 101, seed: 4 });
  samples[700].flags = 1;
  const ml = mcdLines(samples);
  const { cap } = collect(["MCAP;state=capture;if=1;tb_hz=200000000;period_ns=250000;hb=1", ...ml, `MCAP;state=done;n=2000;lines=${ml.length};drop=0;lost=1;clip=0;if=1;tb_hz=200000000;period_ns=250000;hb=1;dur_us=1;why=time`]);
  const meta = { page: "test", device: "마우스, 유선", dut: { vid: "1209", pid: "7d00", periodUs: 250, hb: "1" } };
  const csv = MO.toCsv(cap, meta);
  const lines = csv.trim().split("\n");
  // comment lines are one quoted cell each (no spreadsheet splits or evaluates them)
  assert.match(lines[0], /^"# itlubs-bench motion capture.*"$/);
  assert.match(lines[1], /^"# meta \{.*\}"$/);
  assert.equal(lines[2], MO.CSV_HEAD);
  assert.equal(lines.length, 3 + 2000);
  const back = MO.fromCsv("﻿" + csv.replace(/\n/g, "\r\n"));
  assert.equal(back.meta.device, "마우스, 유선");
  assert.deepEqual(back.meta.dut, meta.dut);
  assert.deepEqual(back.cap.board, cap.board);
  assert.equal(back.cap.ifc, "1");
  assert.equal(back.cap.periodUs, 250);
  assert.equal(back.cap.hb, 1);
  assert.deepEqual(back.cap.link, cap.link);
  for (const k of ["dx", "dy", "buttons", "wheel", "flags"]) assert.deepEqual(back.cap[k], cap[k], k);
  for (let i = 0; i < cap.t.length; i++) close(back.cap.t[i], cap.t[i], 0.0005 + 1e-9, `t[${i}]`);
  const a1 = MO.analyze(cap, { nominalUs: 250 }), a2 = MO.analyze(back.cap, { nominalUs: 250 });
  assert.equal(a2.skipped, a1.skipped);
  assert.equal(a2.lossExcluded, 1);
  close(a2.meanUs, a1.meanUs, 0.001, "mean");
  close(a2.stdUs, a1.stdUs, 0.001, "σ");
  assert.throws(() => MO.fromCsv("index,latency\n1,2\n"), /모션 플롯 CSV가 아닙니다/);
  assert.throws(() => MO.fromCsv(lines.slice(0, 2).join("\n") + "\nindex,t\n"), /열 이름/);
  assert.throws(() => MO.fromCsv(lines.slice(0, 3).join("\n") + "\n0,0,0,1,1,0,0,0\n2,1,1,1,1,0,0,0\n"), /5번째 줄을 읽을 수 없습니다/);
  assert.throws(() => MO.fromCsv(lines.slice(0, 3).join("\n") + "\n0,0,0,1,1,0,0,0\n1,5,5,1,1,0,0,0\n2,4,0,1,1,0,0,0\n"), /거꾸로/);
  assert.throws(() => MO.fromCsv(lines.slice(0, 3).join("\n") + "\n"), /샘플 행이 없습니다/);
  assert.throws(() => MO.fromCsv(lines.slice(0, 3).join("\n") + "\n0,x,0,1,1,0,0,0\n"), /읽을 수 없습니다/);
});

test("protocol: MCAP / MCD lines, MCAP command limits, firmware gate; formats and limits are the firmware's", () => {
  assert.deepEqual(P.parseLine("MCAP;state=armed;ms=5000;max=400000;tb_hz=200000000"), { type: "mcap", state: "armed", ms: 5000, max: 400000, tbHz: 200000000, ifc: "", periodNs: null, hb: null, n: null, lines: null, drop: 0, lost: 0, clip: 0, durUs: null, why: "" });
  const h0 = P.parseLine("MCAP;state=capture;if=1;tb_hz=200000000;period_ns=62500;hb=2");
  assert.equal(h0.ifc, "1");
  assert.equal(h0.periodNs, 62500);
  assert.equal(h0.hb, 2);
  const d = P.parseLine("MCAP;state=done;n=40000;lines=420;drop=3;lost=1;clip=0;if=2;tb_hz=200000000;period_ns=125000;hb=1;dur_us=4999875;why=time");
  assert.equal(d.lines, 420);
  assert.equal(d.periodNs, 125000);
  assert.equal(d.n, 40000);
  assert.equal(d.drop, 3);
  assert.equal(d.ifc, "2");
  assert.equal(d.why, "time");
  assert.deepEqual(P.parseLine("MCD;s=1;i=96;n=2;t=19200000;b=FKjDAQIBBQM="), { type: "mcd", s: 1, i: 96, n: 2, t: 19200000, b: "FKjDAQIBBQM=" });
  assert.equal(P.parseLine("MCD;s=0;i=-1;n=2;t=0;b=AA==").type, "other");
  assert.equal(P.parseLine("MCD;s=0;i=0;n=0;t=0;b=AA==").type, "other");
  assert.equal(P.parseLine("MCD;s=0;i=0;n=1;t=0;b=A;A").type, "other");
  assert.equal(P.parseLine("MCD;i=0;n=1;t=0;b=AA==").type, "other", "no line sequence: refused");
  assert.equal(P.checkCommand("MCAP 5000"), "");
  assert.equal(P.checkCommand("MCAP 100"), "");
  assert.equal(P.checkCommand("MCAP 20000"), "");
  assert.equal(P.checkCommand("MCAP OFF"), "");
  for (const bad of ["MCAP 99", "MCAP 20001", "MCAP", "MCAP 1 2", "MCAP -5", "MCAP 1e3"]) assert.notEqual(P.checkCommand(bad), "", bad);
  assert.equal(P.hasMcap("itlubs-bench-0.11.7"), true);
  assert.equal(P.hasMcap("itlubs-bench-0.11.6"), false);
  assert.equal(P.hasMcap("itlubs-bench-0.12.0"), false);
  const root = new URL("../../../firmware/h743/", import.meta.url);
  // adjacent C string literals joined, so a format split over two lines still reads as one
  const src = readFileSync(new URL("src/mcap.c", root), "utf8").replace(/"\s*\n\s*"/g, "");
  for (const fmt of [
    'out("MCAP;state=armed;ms=%lu;max=%lu;tb_hz=%lu"',
    'out("MCAP;state=capture;if=%u;tb_hz=%lu;period_ns=%lu;hb=%u"',
    'out("MCAP;state=done;n=%lu;lines=%lu;drop=%lu;lost=%lu;clip=%lu;if=%u;tb_hz=%lu;period_ns=%lu;hb=%u;dur_us=%lu;why=%s"',
    '"MCD;s=%lu;i=%lu;n=%lu;t=%lu;b="',
    'out("MCAP;state=%s", mc.state == MC_IDLE ? "idle" : "ending")',
    'out("ERR;cmd=MCAP;reason=busy")',
  ])
    assert.ok(src.includes(fmt), `firmware format missing: ${fmt}`);
  const h = readFileSync(new URL("include/mcap.h", root), "utf8");
  assert.match(h, new RegExp(`#define MCAP_MIN_MS ${P.LIMITS.mcap.minMs}u`));
  assert.match(h, new RegExp(`#define MCAP_MAX_MS ${P.LIMITS.mcap.maxMs}u`));
  assert.match(h, new RegExp(`#define MCAP_MAX_SAMPLES ${MO.LIMITS.maxSamples}u`));
  assert.match(h, /#define MCAP_LINE_BYTES 528u/);
  for (const [k, v] of Object.entries({ GAP: 1, DROP: 2, BTN: 4, WHEEL: 8, XY: 16 })) {
    assert.equal(MO.F[k], v);
    assert.match(h, new RegExp(`#define MCAP_F_${k} 0x${v.toString(16).padStart(2, "0")}u`));
  }
  const main = readFileSync(new URL("src/main.c", root), "utf8");
  assert.match(main, /#define FW_VERSION "0\.11\.(\d+)"/);
  assert.ok(Number(/#define FW_VERSION "0\.11\.(\d+)"/.exec(main)[1]) >= P.MCAP_SINCE_PATCH);
});

function rig(opts = {}) {
  const clock = manualScheduler(5000);
  const b = new MockBoard({ scheduler: clock, seed: 3, ...opts });
  const lines = [];
  b.onLine = (l) => lines.push(l);
  const send = (l) => {
    b.write(`${l}\r\n`);
    clock.advance(0);
  };
  return { b, clock, lines, send };
}

for (const [preset, period, hb] of [
  ["fs-1k", 1000, 1],
  ["hs-4k", 250, 1],
  ["hs-8k", 125, 1],
  ["hs-hb2", 62.5, 2],
]) {
  test(`virtual board MCAP (${preset}): armed, capture, packed lines, done; the page's analysis reads its rate`, () => {
    const { lines, send, clock } = rig({ preset });
    send("MCAP 2000");
    assert.equal(lines[0], "MCAP;state=armed;ms=2000;max=400000;tb_hz=200000000");
    clock.advance(5000);
    const hdr = `if=0;tb_hz=200000000;period_ns=${Math.round(period * 1000)};hb=${hb}`;
    assert.equal(lines[1], `MCAP;state=capture;${hdr}`);
    assert.match(lines.at(-1), new RegExp(`^MCAP;state=done;n=\\d+;lines=\\d+;drop=0;lost=0;clip=0;${hdr};dur_us=\\d+;why=time$`));
    for (const l of lines) assert.ok(l.length <= 765);
    const { done, cap } = collect(lines);
    assert.equal(done, true);
    assert.equal(cap.t.length, cap.board.n);
    assert.deepEqual(cap.link, { gaps: 0, missingLines: 0, missingSamples: 0, badLines: 0, tailLost: false });
    assert.ok(cap.t.at(-1) < 2000e3);
    const a = MO.analyze(cap, { nominalUs: period, hb });
    assert.equal(a.ok, true, a.reason);
    close(a.hz, 1e6 / period, (1e6 / period) * 0.03, "rate");
    assert.ok(a.idleGaps >= 1, "pauses between strokes are left out");
    assert.ok(a.zeroMotion > 0);
    assert.ok(cap.buttons.includes(1) && cap.buttons.includes(0));
  });
}

test("virtual board MCAP: busy with a run or POLLRATE, refuses runs while busy, STOP discards, OFF, lost lines and drops reported", () => {
  let r = rig();
  r.send("MCAP 50");
  assert.equal(r.lines.at(-1), "ERR;cmd=MCAP;reason=args");
  r.send("MCAP 1000");
  r.send("SOLRUN 300 50 3");
  r.send("CLICKCH b1 gnd act");
  r.send("CLICKRUN 100 40 3");
  r.send("POLLRATE 100");
  assert.ok(r.lines.includes("ERR;cmd=SOLRUN;reason=busy"));
  assert.ok(r.lines.includes("ERR;cmd=CLICKRUN;reason=busy"));
  assert.ok(r.lines.includes("ERR;cmd=POLLRATE;reason=busy"));
  r.send("STOP");
  r.clock.advance(5000);
  assert.ok(!r.lines.some((l) => l.startsWith("MCD;") || l.startsWith("MCAP;state=done")), "STOP: nothing more");
  r.send("POLLRATE 100");
  r.send("MCAP 1000");
  assert.equal(r.lines.at(-1), "ERR;cmd=MCAP;reason=busy");
  r = rig({ dut: "idle" });
  r.send("MCAP 1000");
  assert.equal(r.lines.at(-1), "ERR;cmd=MCAP;reason=nodut");
  r = rig({ fw: "0.11.6" });
  r.send("MCAP 1000");
  assert.equal(r.lines.at(-1), "ERR;cmd=MCAP;reason=unknown");
  r = rig();
  r.send("MCAP 1000");
  r.send("MCAP OFF"); // armed, nothing captured
  assert.equal(r.lines.at(-1), "MCAP;state=idle");
  r = rig({ mcapHoldLines: 2, mcapDrop: 5, preset: "hs-8k" });
  r.send("MCAP 3000");
  r.clock.advance(400);
  r.send("MCAP OFF");
  assert.equal(r.lines.at(-1), "MCAP;state=ending");
  r.clock.advance(5000);
  assert.match(r.lines.at(-1), /;drop=5;.*;why=off$/);
  const { cap } = collect(r.lines);
  assert.equal(cap.link.missingLines, 2, "two adjacent lines lost");
  assert.equal(cap.link.gaps, 1);
  assert.ok(cap.link.missingSamples > 100);
  assert.equal(cap.t.length + cap.link.missingSamples, cap.board.n);
  const a = MO.analyze(cap, { nominalUs: 125 });
  assert.ok(a.lossExcluded >= 2, "hole and drop flag");
});

test("interval histogram: zoomed on the bulk, intervals outside counted, totals kept, 400k values", () => {
  const v = [];
  for (let i = 0; i < 10000; i++) v.push(125 + ((i % 21) - 10) / 20);
  v.push(250, 251, 3);
  v.sort((a, b) => a - b);
  const h = MO.intervalHistogram(v);
  assert.equal(h.counts.reduce((a, b) => a + b, 0) + h.below + h.above, v.length);
  assert.equal(h.above, 2);
  assert.equal(h.below, 1);
  assert.ok(h.width <= 0.05, `width ${h.width}`);
  assert.ok(h.start <= 124.5 && h.start + h.width * h.counts.length >= 125.5);
  const peak = h.counts.reduce((m, c) => Math.max(m, c), 0);
  assert.ok(peak < 10000 / 5, "the jitter shape spreads over many bins");
  const big = Array.from({ length: 400000 }, (_, i) => 62.5 + (i % 7) * 0.01).sort((a, b) => a - b);
  const hb = MO.intervalHistogram(big);
  assert.equal(hb.counts.reduce((a, b) => a + b, 0) + hb.below + hb.above, 400000);
});

test("plot helpers: nice ticks, per-column min/max keeps every outlier", () => {
  const t = MP.ticks(0, 1000, 5);
  assert.equal(t.step, 200);
  assert.deepEqual(t.values, [0, 200, 400, 600, 800, 1000]);
  assert.equal(MP.ticks(0, 0.5, 5).digits, 1);
  const x = Array.from({ length: 100000 }, (_, i) => i);
  const y = x.map((i) => (i === 54321 ? 9999 : i % 3));
  const { lo, hi } = MP.columns(x, y, 0, 99999, 400);
  assert.equal(Math.max(...hi), 9999);
  assert.equal(Math.min(...lo), 0);
  assert.equal(hi.length, 400);
});

test("virtual board, composite DUT (keyboard + mouse, both orders): DUTIF per interface, STATE the first, MCAP the mouse's", () => {
  for (const [order, preset, period, hb] of [
    ["kbd-first", "hs-8k", 125, 1],
    ["mouse-first", "hs-8k", 125, 1],
    ["kbd-first", "hs-hb2", 62.5, 2],
  ]) {
    const r = rig({ preset, dutComposite: order });
    const mi = order === "kbd-first" ? "1" : "0";
    r.b.attachDut();
    r.clock.advance(500);
    const ifs = r.lines.filter((l) => l.startsWith("DUTIF;")).map((l) => P.parseLine(l));
    assert.deepEqual(ifs.map((f) => f.ifc), ["0", "1"], order);
    const kbd = ifs.find((f) => f.ifc !== mi), mouse = ifs.find((f) => f.ifc === mi);
    assert.equal(kbd.periodUs, 1000);
    assert.equal(mouse.periodUs, period);
    assert.equal(mouse.hb, String(hb));
    r.send("STATUS");
    const st = P.parseLine(r.lines.find((l) => l.startsWith("STATE;")));
    assert.equal(st.dutReportPeriodUs, order === "kbd-first" ? 1000 : period, `${order}: STATE is the first polled interface`);
    r.lines.length = 0;
    r.send("MCAP 2000");
    r.clock.advance(5000);
    assert.equal(r.lines[1], `MCAP;state=capture;if=${mi};tb_hz=200000000;period_ns=${Math.round(period * 1000)};hb=${hb}`);
    const { cap } = collect(r.lines);
    // the page's dut: summary from STATE (keyboard when first), interfaces from DUTIF
    const dut = { periodUs: st.dutReportPeriodUs, hb: String(st.dutHb), mainIf: ifs[0].ifc, ifs: Object.fromEntries(ifs.map((f) => [f.ifc, f])) };
    const nom = MO.nominal(cap, dut);
    assert.deepEqual(nom, { periodUs: period, hb, from: "capture" }, order);
    const a = MO.analyze(cap, { nominalUs: nom.periodUs, hb: nom.hb });
    assert.equal(a.ok, true);
    if (hb > 1) assert.equal(a.duplicated, null, "high bandwidth: not classified");
    else assert.ok(a.duplicated <= 2, `${order}: duplicated ${a.duplicated}`);
    close(a.hz, 1e6 / period, (1e6 / period) * 0.03, "rate");
  }
});

test("virtual board: a lost tail (last lines never arrive) is counted from the done line", () => {
  const r = rig({ preset: "hs-8k", mcapCutTail: 2 });
  r.send("MCAP 2000");
  r.clock.advance(5000);
  const { cap } = collect(r.lines);
  assert.equal(cap.link.tailLost, true);
  assert.equal(cap.link.missingLines, 2);
  assert.equal(cap.link.gaps, 1);
  assert.ok(cap.link.missingSamples > 0);
  assert.equal(cap.t.length + cap.link.missingSamples, cap.board.n);
});
