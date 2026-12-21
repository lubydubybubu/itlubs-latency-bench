// lib/ui.js: step flow, progress / ETA, friendly serial and firmware messages, remembered settings.
// Run: node --test web/benchmark/test/
import { test } from "node:test";
import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { readFileSync } from "node:fs";

const require = createRequire(import.meta.url);
const UI = require("../lib/ui.js");
const P = require("../lib/protocol.js");

const base = { link: "connected", busy: false, fwOk: true, dutReady: true, nameSet: true, hasResults: false };
const states = (r) => Object.fromEntries(r.steps.map((s) => [s.key, s.state]));

test("stepState: the current step follows connection, DUT, name, run and results", () => {
  assert.equal(UI.stepState({ ...base, link: "off" }).current, "connect");
  assert.equal(UI.stepState({ ...base, link: "connecting" }).current, "connect");
  assert.equal(UI.stepState({ ...base, fwOk: false }).current, "dut");
  assert.equal(UI.stepState({ ...base, dutReady: false }).current, "dut");
  assert.equal(UI.stepState({ ...base, nameSet: false }).current, "setup");
  assert.equal(UI.stepState(base).current, "run");
  assert.equal(UI.stepState({ ...base, busy: true, hasResults: true }).current, "run");
  assert.equal(UI.stepState({ ...base, hasResults: true }).current, "result");
  const r = UI.stepState({ ...base, hasResults: true });
  assert.deepEqual(states(r), { connect: "done", dut: "done", setup: "done", run: "done", result: "current" });
  assert.deepEqual(r.steps.map((s) => s.key), ["connect", "dut", "setup", "run", "result"]);
});

test("stepState: a missing DUT is flagged as a warning once past it, never as done", () => {
  const r = UI.stepState({ ...base, dutReady: false, busy: true });
  assert.equal(states(r).dut, "warn");
  assert.equal(r.steps.find((s) => s.key === "dut").hint, "DUT 없음 (J6)");
  assert.equal(states(UI.stepState({ ...base, link: "off" })).dut, "todo");
});

test("formatDuration: m:ss and h:mm:ss, dash for nothing", () => {
  assert.equal(UI.formatDuration(0), "0:00");
  assert.equal(UI.formatDuration(61_000), "1:01");
  assert.equal(UI.formatDuration(101_000), "1:41");
  assert.equal(UI.formatDuration(3_723_000), "1:02:03");
  assert.equal(UI.formatDuration(null), "—");
  assert.equal(UI.formatDuration(-5), "—");
  assert.equal(UI.formatDuration(NaN), "—");
});

test("progress: ETA from the configured cycle first, then from the measured pace", () => {
  const p0 = UI.progress({ count: 1010, done: 0, startedMs: 0, nowMs: 0, cycleMs: 100 });
  assert.equal(p0.pct, 0);
  assert.equal(p0.etaMs, 101_000);
  const p1 = UI.progress({ count: 1010, done: 2, startedMs: 0, nowMs: 300, cycleMs: 100 });
  assert.equal(p1.etaMs, 100_800); // fewer than 3 done: still the plan
  const p2 = UI.progress({ count: 100, done: 50, startedMs: 1000, nowMs: 11_000, cycleMs: 100 });
  assert.equal(p2.pct, 50);
  assert.equal(p2.elapsedMs, 10_000);
  assert.equal(p2.etaMs, 10_000); // measured: 200 ms per cycle
  const p3 = UI.progress({ count: 100, done: 120, startedMs: 0, nowMs: 5000 });
  assert.equal(p3.pct, 100);
  assert.equal(p3.etaMs, 0);
  assert.equal(UI.progress({ count: 0, done: 0 }).pct, 0);
});

test("serialError: each Web Serial failure says what happened and what to do", () => {
  const named = (name, message = "") => Object.assign(new Error(message), { name });
  assert.equal(UI.serialError(named("NotFoundError")).kind, "info");
  assert.match(UI.serialError(named("NotFoundError")).text, /포트를 고르지 않았습니다/);
  assert.match(UI.serialError(named("NetworkError", "Failed to open serial port.")).text, /다른 프로그램/);
  assert.match(UI.serialError(named("InvalidStateError", "The port is already open.")).text, /USB 케이블을 뽑았다/);
  assert.match(UI.serialError(named("SecurityError")).text, /권한/);
  assert.match(UI.serialError(new Error("이 브라우저는 Web Serial을 지원하지 않습니다.")).text, /Web Serial을 지원하지/);
  const other = UI.serialError(new Error("boom"));
  assert.equal(other.kind, "error");
  assert.match(other.text, /^연결 실패: boom\. /);
  assert.match(UI.linkLost(new Error("포트가 닫혔습니다.")), /다시 누르세요/);
});

test("firmwareAdvice: nothing when supported; the protocol's message plus a next step otherwise", () => {
  assert.equal(UI.firmwareAdvice(P.checkFirmware("itlubs-bench-0.11.1")), "");
  const none = UI.firmwareAdvice(P.checkFirmware(null));
  assert.ok(none.startsWith(P.checkFirmware(null).message));
  assert.match(none, /다시 연결하세요/);
  const old = UI.firmwareAdvice(P.checkFirmware("itlubs-bench-0.10.3"));
  assert.ok(old.includes("0.10.3"));
  assert.match(old, /0\.11\.x 펌웨어를 보드에 올린 뒤/);
});

test("settings: round trip, and anything malformed or unknown is dropped", () => {
  const fields = { clickTarget: "b2", clickCount: "500", clickHold: "40", solPollrate: "false", solPoll: "frame" };
  const back = UI.parseSettings(UI.serializeSettings("sensor", fields));
  assert.equal(back.mode, "sensor");
  assert.deepEqual(back.fields, fields);
  assert.deepEqual(UI.parseSettings("not json"), { mode: "click", fields: {} });
  assert.deepEqual(UI.parseSettings(null), { mode: "click", fields: {} });
  const bad = UI.parseSettings(JSON.stringify({ mode: "evil", fields: { clickTarget: "b9", clickCount: "1e9", deviceName: "x", clickWiring: "gnd", clickHold: 40 } }));
  assert.deepEqual(bad, { mode: "click", fields: { clickWiring: "gnd" } });
  // the page's input ids are the remembered ones
  const html = readFileSync(new URL("../index.html", import.meta.url), "utf8");
  for (const id of Object.keys(UI.FIELDS)) assert.match(html, new RegExp(`id="${id}"`), id);
  // count default stays 1010 in the page itself
  assert.match(html, /id="clickCount"[^>]*value="1010"/);
  assert.match(html, /id="solCount"[^>]*value="1010"/);
});

test("page stays CSP-clean: no inline scripts or handlers, no inline styles, every script a relative lib/*.js", () => {
  const html = readFileSync(new URL("../index.html", import.meta.url), "utf8");
  assert.doesNotMatch(html, /<script(?![^>]*\bsrc=)[^>]*>/i);
  assert.doesNotMatch(html, /\son[a-z]+\s*=/i);
  assert.doesNotMatch(html, /\sstyle\s*=/i);
  assert.doesNotMatch(html, /(src|href)="(https?:)?\/\//i);
  const srcs = [...html.matchAll(/<script src="([^"]+)"/g)].map((m) => m[1]);
  assert.ok(srcs.includes("lib/ui.js"));
  for (const s of srcs) assert.match(s, /^(lib\/)?[a-z-]+\.js$/);
  const js = readFileSync(new URL("../lib/ui.js", import.meta.url), "utf8");
  assert.doesNotMatch(js, /\beval\b|new Function|https?:\/\/|import\s*\(/);
});
