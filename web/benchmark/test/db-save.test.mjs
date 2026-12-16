// Host test for the DB Save guard of web/benchmark/index.html (the block between the db-save markers):
// H743 results are never posted to the site API; XLAT results still are, with the same payload as before.
// Run: node --test web/benchmark/test/
import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import vm from "node:vm";

const html = readFileSync(new URL("../index.html", import.meta.url), "utf8");
const logic = /\/\* h743-logic:begin[\s\S]*?\/\* h743-logic:end \*\//.exec(html);
const block = /\/\* db-save:begin[\s\S]*?\/\* db-save:end \*\//.exec(html);
assert.ok(logic && block, "h743-logic or db-save block not found in index.html");

function setup(protocol, samples) {
  const els = {};
  const el = (id) => (els[id] ??= { id, value: "", textContent: "", title: "", disabled: false, hidden: false, opened: false, showModal() { this.opened = true; }, close() { this.opened = false; } });
  const posts = []; const toasts = [];
  const ctx = vm.createContext({
    $: el,
    state: { protocol, samples, device: { manufacturer: "M", product: "P", vidpid: "1234:5678" }, polling: { configuredHz: 8000 }, measurement: null, quality: null },
    fetch: async (url, init) => { posts.push({ url, body: JSON.parse(init.body) }); return { ok: true, status: 200, json: async () => ({ ok: true }) }; },
    showToast: (msg) => toasts.push(msg),
    setTimeout: () => {},
  });
  vm.runInContext(`${logic[0]}\n${block[0]}\nthis.api = { parseH743Line, dbSaveBlockedReason, syncDbSaveButton, openSaveDialog, saveBenchmark };`, ctx);
  el("debounceSelect").value = "0";
  return { api: ctx.api, el, posts, toasts, ctx };
}
const submit = () => ({ preventDefault() {} });
const xlatSamples = [
  { edge: "press", report: 1, round: 1, index: 1, latencyUs: 900, rawLatencyUs: 950, correctionUs: 50 },
  { edge: "release", report: 2, round: 1, index: 1, latencyUs: 800, rawLatencyUs: 850, correctionUs: 50 },
];

test("H743 results: button disabled with the Korean notice, dialog and save both refuse, nothing is posted", async () => {
  const { api } = setup("h743", []);
  const chans = [{ ch: 1, target: "b1", wiring: "gnd", onset: "sense" }];
  const samples = ["press", "release"].map((edge) => api.parseH743Line(`RES;1,400,0;edge=${edge};onset=sense;onset_us=1.000;total_us=2.000;target=b1;ch=1`, chans));
  samples.forEach((s) => assert.equal(s.source, "h743"));
  const t = setup("h743", samples);
  t.api.syncDbSaveButton();
  assert.equal(t.el("saveDbBtn").disabled, true);
  assert.match(t.el("saveDbBtn").title, /H743 결과는 아직 사이트 DB 저장을 지원하지 않음, CSV로 저장/);
  assert.equal(t.el("saveDbNote").hidden, false);
  t.api.openSaveDialog();
  assert.equal(t.el("saveDialog").opened, false);
  await t.api.saveBenchmark(submit());
  assert.equal(t.posts.length, 0);
  assert.match(t.el("saveStatus").textContent, /H743/);
  assert.ok(t.toasts.length >= 2);
});

test("H743 samples are refused even after the protocol changed (reconnect to an XLAT with H743 rows still loaded)", async () => {
  const chans = [{ ch: 1, target: "b1", wiring: "gnd", onset: "sense" }];
  const probe = setup("xlat", []);
  const samples = ["press", "release"].map((edge) => probe.api.parseH743Line(`RES;1,400,4;edge=${edge};onset=sense;onset_us=1.000;total_us=2.000;target=b1;ch=1`, chans));
  const t = setup("xlat", samples);
  t.api.syncDbSaveButton();
  assert.equal(t.el("saveDbBtn").disabled, true);
  await t.api.saveBenchmark(submit());
  assert.equal(t.posts.length, 0);
});

test("XLAT results: button enabled, dialog opens, and the payload posted is the XLAT one as before", async () => {
  const t = setup("xlat", xlatSamples);
  t.api.syncDbSaveButton();
  assert.equal(t.el("saveDbBtn").disabled, false);
  assert.equal(t.el("saveDbBtn").title, "");
  assert.equal(t.el("saveDbNote").hidden, true);
  t.api.openSaveDialog();
  assert.equal(t.el("saveDialog").opened, true);
  await t.api.saveBenchmark(submit());
  assert.equal(t.posts.length, 1);
  assert.equal(t.posts[0].url, "/api/admin/benchmarks");
  const body = t.posts[0].body;
  assert.equal(body.measurementDevice, "XLAT");
  assert.equal(body.xlatFirmware, "itlubs 1.1.3");
  assert.deepEqual(body.samples, xlatSamples);
  assert.deepEqual(Object.keys(body), ["manufacturer", "product", "vidpid", "connection", "mouseFirmware", "pollingSetting", "debounceSetting", "motionSync", "profileName", "notes", "measurementDevice", "xlatFirmware", "measurement", "quality", "polling", "samples"]);
  assert.equal(t.el("saveStatus").textContent, "저장 완료");
});

// Source of a top-level function (brace matched) or one-line const of index.html, for the reconnect test below.
function pageSource(name) {
  const start = html.search(new RegExp(`\\n {4}(async )?function ${name}\\(|\\n {4}const ${name} =`));
  assert.ok(start >= 0, `${name} not found in index.html`);
  const from = start + 1;
  if (html.startsWith("const", from + 4)) return html.slice(from, html.indexOf("\n", from));
  let depth = 0; let i = html.indexOf("{", html.indexOf(")", from));
  for (; i < html.length; i++) { if (html[i] === "{") depth++; else if (html[i] === "}" && --depth === 0) break; }
  return html.slice(from, i + 1);
}

test("XLAT rows kept, H743 connected (no run), XLAT reconnected and STATE processed: nothing the H743 measured is saved", async () => {
  const t = setup("xlat", xlatSamples.map((s) => ({ ...s })));
  Object.assign(t.ctx.state, { buffer: "", lines: 0, bytes: 0, polling: { measuredHz: 0, intervalUs: 0, configuredHz: 0, samples: 0 }, device: { manufacturer: "", product: "", vidpid: "" } });
  let portIds = null;
  Object.assign(t.ctx, {
    navigator: { serial: { requestPort: async () => ({ getInfo: () => portIds, open: async () => {} }) } },
    AbortSignal,
    fetch: async (url, init) => { if (!init) throw new Error("no bridge"); t.posts.push({ url, body: JSON.parse(init.body) }); return { ok: true, status: 200, json: async () => ({ ok: true }) }; },
    setStatus() {}, setTriggerButton() {}, setRemoteControlsEnabled() {}, setNeonEnabled() {}, renderPolling() {}, readLoop() {}, setInterval() {},
    h743Run: { channels: [] }, sendCommand: async () => {}, h743ResolveWaiter() {}, h743StopAcked() {}, parseXlatLine: () => null, addSample() {},
  });
  const names = ["xlatSerialOptions", "rabbitSerialOptions", "h743Ids", "h743Dut", "h743Fields", "h743RenderDut", "h743StatusLine", "applyStateLine", "consumeText", "connectRabbitBridge", "connect"];
  vm.runInContext(`${names.map(pageSource).join("\n")}\nthis.page = { connect, consumeText };`, t.ctx);
  const { connect, consumeText } = t.ctx.page;
  const { state } = t.ctx;

  portIds = { usbVendorId: 0x1209, usbProductId: 0x0001 };
  await connect();
  assert.equal(state.protocol, "h743");
  consumeText([
    "STATE;fw=itlubs-bench-0.4.0;dut=configured;dut_vid=046d;dut_pid=c547;dut_speed=full;dut_binterval=1;dut_period_us=126",
    "DUT;state=configured;vid=046d;pid=c547;speed=full;poll=binterval",
    "DUTIF;if=0;ep=81;mps=8;binterval=1;period_us=126;proto=mouse;polled=1;xy=1;buttons=1;keys=0",
    "DUTRATE;if=0;mean_us=126;min_us=120;max_us=132;n=100", "",
  ].join("\n"));
  assert.deepEqual({ ...state.polling }, { measuredHz: 7937, intervalUs: 126, configuredHz: 7937, samples: 100 });
  assert.equal(state.device.vidpid, "046d:c547");

  portIds = { usbVendorId: 0x1366, usbProductId: 0x0105 };
  await connect();
  assert.equal(state.protocol, "xlat");
  consumeText("STATE;trigger=stopped;edge=both;debounce_ms=0;level=low;mode=click\n");
  t.api.syncDbSaveButton();
  assert.equal(t.el("saveDbBtn").disabled, false);
  t.api.openSaveDialog();
  assert.equal(t.el("saveDialog").opened, true);
  assert.equal(t.el("savePollingSetting").value, "");
  await t.api.saveBenchmark(submit());
  assert.equal(t.posts.length, 1);
  const body = t.posts[0].body;
  assert.deepEqual(body.polling, { measuredHz: 0, intervalUs: 0, configuredHz: 0, samples: 0 });
  assert.equal(body.vidpid, "");
  assert.doesNotMatch(JSON.stringify(body), /7937|046d|c547/);
  assert.deepEqual(Object.keys(body), ["manufacturer", "product", "vidpid", "connection", "mouseFirmware", "pollingSetting", "debounceSetting", "motionSync", "profileName", "notes", "measurementDevice", "xlatFirmware", "measurement", "quality", "polling", "samples"]);
});

test("Save path alone drops H743-sourced polling and VID/PID even if they were not cleared on connect", async () => {
  const t = setup("xlat", xlatSamples);
  Object.assign(t.ctx.state, { polling: { measuredHz: 7937, intervalUs: 126, configuredHz: 7937, samples: 100 }, pollingSource: "h743", deviceSource: "h743" });
  t.api.openSaveDialog();
  assert.equal(t.el("savePollingSetting").value, "");
  await t.api.saveBenchmark(submit());
  assert.deepEqual(t.posts[0].body.polling, { measuredHz: 0, intervalUs: 0, configuredHz: 0, samples: 0 });
  assert.equal(t.posts[0].body.vidpid, "");
});
