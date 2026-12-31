// 기기 정보 (firmware 0.11.9 DUTINFO): parsing the board's DUTDESC / DUTRAW / DUTINFO lines (the exact strings of
// firmware/h743/test/test_devinfo.c), the report descriptor summary, the virtual board's lines and command, and the
// export fields (no serial number in any export).
import { test } from "node:test";
import assert from "node:assert/strict";
import { createRequire } from "node:module";

const require = createRequire(import.meta.url);
const P = require("../lib/protocol.js");
const D = require("../lib/devinfo.js");
const X = require("../lib/export.js");
const PR = require("../lib/pollrate.js");
const { MockBoard, manualScheduler } = require("../lib/mock-board.js");

// test_devinfo.c case 1 (the firmware formats these exact lines)
const FW_LINES = [
  "DUTDESC;vid=046d;pid=c59a;bcd_usb=0200;bcd_dev=0123;class=0;subclass=0;protocol=0;mps0=64;ncfg=1;i_mfr=1;i_product=2;i_serial=3;speed=high;cfg_attr=160;max_power=49;cfg_total=34;langid=0409;product=4d006f00750073006500;serial=none",
  "DUTRAW;kind=dev;len=18;off=0;hex=12010002000000406d049ac5230101020301",
  "DUTRAW;kind=rdesc;if=2;len=21;adv=21;off=0;hex=f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff0001020304",
];

function feedAll(lines, col = D.collector()) {
  let done = false;
  for (const l of lines) done = D.feed(col, P.parseLine(l)) || done;
  return { col, done };
}

test("protocol: DUTDESC / DUTRAW / DUTINFO parse to their own types with the fields as sent; 0.11.9 has DUTINFO", () => {
  const m = P.parseLine(FW_LINES[0]);
  assert.equal(m.type, "dutdesc");
  assert.equal(m.f.vid, "046d");
  assert.equal(m.f.bcd_dev, "0123");
  assert.equal(P.parseLine(FW_LINES[1]).type, "dutraw");
  assert.equal(P.parseLine("DUTINFO;state=done;lines=7").type, "dutinfo");
  assert.ok(P.hasDevInfo("itlubs-bench-0.11.9") && !P.hasDevInfo("itlubs-bench-0.11.8"));
  // the page's send gate lets DUTINFO through (no arguments)
  assert.equal(P.checkCommand("DUTINFO"), "");
  assert.notEqual(P.checkCommand("DUTINFO 1"), "");
});

test("collector: a complete set from the firmware's lines -> fields; a missing line marks it incomplete", () => {
  const { col, done } = feedAll(FW_LINES.concat(["DUTINFO;state=done;lines=3"]));
  assert.ok(done);
  const s = D.summary(col, { speed: "high", binterval: 1, hb: "1" }, PR.declaredHzOf);
  assert.equal(s.complete, true);
  assert.equal(s.product, "Mouse");
  assert.equal(s.vidPid, "046d:c59a");
  assert.equal(s.bcdDevice, "0123");
  assert.equal(s.bcdDeviceText, "1.23");
  assert.equal(s.speed, "high");
  assert.equal(s.declaredPollHz, 8000);
  assert.equal(s.maxPowerMa, 98);
  assert.equal(s.manufacturer, "", "the board never reads the manufacturer string");
  assert.equal(s.manufacturerIndex, 1);
  assert.equal(col.raw.dev, "12010002000000406d049ac5230101020301");
  assert.deepEqual(Object.keys(col.raw.rdesc), ["2"]);
  const v = D.fieldValues(s);
  assert.deepEqual(v, { manufacturer: "", product: "Mouse", vidPid: "046d:c59a", bcdDevice: "0123 (1.23)", declaredPoll: "8000 Hz", speed: "high" });
  // one line lost on the way (lines= says 7 came before DUTINFO)
  const lost = feedAll(FW_LINES.concat(["DUTINFO;state=done;lines=7"]));
  assert.equal(D.summary(lost.col).complete, false);
  // chunks out of order: incomplete
  const gap = feedAll([FW_LINES[0], "DUTRAW;kind=rdesc;if=0;len=300;adv=300;off=128;hex=00", "DUTINFO;state=done;lines=2"]);
  assert.equal(D.summary(gap.col).complete, false);
  // chunks without their DUTDESC (connected mid-stream) are ignored
  const mid = feedAll(FW_LINES.slice(1));
  assert.equal(mid.col.desc, null);
  assert.equal(D.summary(mid.col), null);
});

test("strings: UTF-16LE hex (Korean, controls dropped, trailing NULs), none / empty / bad hex", () => {
  assert.equal(D.utf16("4d006f00750073006500"), "Mouse");
  assert.equal(D.utf16("44c574c7"), "아이");
  assert.equal(D.utf16("41000a0042000000"), "AB");
  assert.equal(D.utf16("none"), null);
  assert.equal(D.utf16(""), "");
  assert.equal(D.utf16("4d0"), null);
  assert.equal(D.utf16("zz00"), null);
  assert.equal(D.bcdText("1a00"), "");
  assert.equal(D.bcdText("1001"), "10.01");
});

test("report descriptor summary: mouse (buttons, X/Y bits, wheel, vendor collection), keyboard, truncated, long item", () => {
  const mouse = [0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x09, 0x01, 0xa1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x05, 0x15, 0x00, 0x25, 0x01, 0x95, 0x05, 0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x03, 0x81, 0x01, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x16, 0x00, 0x80, 0x26, 0xff, 0x7f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x06, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7f, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06, 0xc0, 0xc0, 0x06, 0x00, 0xff, 0x09, 0x01, 0xa1, 0x01, 0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x08, 0x09, 0x01, 0xb1, 0x02, 0xc0];
  const s = D.parseReport(mouse);
  assert.equal(s.ok, true);
  assert.deepEqual(s.application, ["mouse"]);
  assert.equal(s.buttons, 5);
  assert.equal(s.xBits, 16);
  assert.equal(s.yBits, 16);
  assert.equal(s.wheel, true);
  assert.deepEqual(s.vendor, ["ff00:0001"]);
  assert.equal(s.features, 1);
  assert.equal(D.rdescText(s), "mouse · 버튼 5 · X/Y 16/16비트 · 휠 · 벤더 정의 ff00:0001");
  // HID 1.11 E.6 boot keyboard with report ID 1, a 4-byte usage page item
  const kbd = [0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x85, 0x01, 0x07, 0x07, 0x00, 0x00, 0x00, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0xc0];
  const k = D.parseReport(kbd);
  assert.deepEqual(k.application, ["keyboard"]);
  assert.equal(k.keys, true);
  assert.deepEqual(k.reportIds, [1]);
  assert.equal(k.buttons, 0);
  // truncated last item / unclosed collection: not ok, what came before kept
  const t = D.parseReport(mouse.slice(0, 41).concat([0x95]));
  assert.equal(t.ok, false);
  assert.match(t.error, /truncated/);
  assert.equal(t.buttons, 5);
  assert.equal(D.parseReport([0x05, 0x01, 0x09, 0x02, 0xa1, 0x01]).error, "unclosed collection");
  // a long item is skipped whole
  assert.equal(D.parseReport([0xfe, 0x02, 0x10, 0xaa, 0xbb, 0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0xc0]).application[0], "mouse");
});

test("the serial number never becomes the product name (same string, PR #43 review)", () => {
  const sn = Buffer.from("SN-SECRET", "utf16le").toString("hex");
  const col = feedAll([FW_LINES[0].replace("product=4d006f00750073006500;serial=none", `product=${sn};serial=${sn}`), "DUTINFO;state=done;lines=1"]).col;
  const s = D.summary(col);
  assert.equal(s.product, "");
  assert.equal(s.serial, "SN-SECRET");
  const info = D.forSession(s, D.fieldValues(s), {}, col);
  assert.equal(info.fields.product, "");
  assert.equal(info.auto.product, "");
  assert.ok(!JSON.stringify(info).includes("SN-SECRET"));
});

test("wireless guess from the product string only", () => {
  const col = feedAll([FW_LINES[0].replace("product=4d006f00750073006500", "product=" + Buffer.from("USB Receiver", "utf16le").toString("hex")), "DUTINFO;state=done;lines=1"]).col;
  const s = D.summary(col);
  assert.equal(s.product, "USB Receiver");
  assert.equal(s.wireless.guess, true);
  assert.equal(D.summary(feedAll(FW_LINES).col).wireless.guess, false);
});

function rig(opts = {}) {
  const clock = manualScheduler(5000);
  const b = new MockBoard({ scheduler: clock, seed: 7, ...opts });
  const lines = [];
  b.onLine = (l) => lines.push(l);
  const send = (l) => {
    b.write(`${l}\r\n`);
    clock.advance(0);
  };
  return { b, clock, lines, send };
}

test("virtual board 0.11.9: DUTINFO resends the lines, attachDut sends them after DUTIF; older firmware: unknown", () => {
  let r = rig({ dutComposite: "kbd-first", dutSpeed: "high", dutBinterval: 1, dutPeriodUs: 125 });
  r.send("DUTINFO");
  const { col, done } = feedAll(r.lines);
  assert.ok(done);
  const s = D.summary(col, { speed: "high", binterval: 1, hb: "1" }, PR.declaredHzOf);
  assert.equal(s.complete, true);
  assert.equal(s.product, "Virtual Mouse");
  assert.equal(s.vidPid, "1209:7d00");
  assert.equal(s.bcdDevice, "0105");
  assert.deepEqual(s.interfaces.map((x) => x.if), [0, 1]);
  assert.deepEqual(s.interfaces[0].summary.application, ["keyboard"]);
  assert.equal(s.interfaces[1].summary.buttons, 5);
  assert.equal(col.raw.dev.slice(16, 28), "0912007d0501", "VID/PID/bcdDevice little-endian in the device descriptor");
  r.lines.length = 0;
  r.send("DUTINFO x");
  assert.deepEqual(r.lines, ["ERR;cmd=DUTINFO;reason=args"]);
  r.b.detachDut();
  r.clock.advance(0);
  r.lines.length = 0;
  r.send("DUTINFO");
  assert.deepEqual(r.lines, ["ERR;cmd=DUTINFO;reason=nodut"]);
  r.lines.length = 0;
  r.b.attachDut();
  r.clock.advance(500);
  const tags = r.lines.map((l) => l.split(";")[0]);
  assert.deepEqual(tags.slice(0, 4), ["DUT", "DUT", "DUTIF", "DUTIF"]);
  assert.equal(tags[4], "DUTDESC");
  assert.equal(tags[tags.length - 1], "DUTINFO");
  // busy during a run
  r.send("CLICKCH b1 gnd sense");
  r.send("CLICKRUN 100 20 50");
  r.lines.length = 0;
  r.send("DUTINFO");
  assert.ok(r.lines.includes("ERR;cmd=DUTINFO;reason=busy"));
  r = rig({ fw: "0.11.8" });
  r.send("DUTINFO");
  assert.deepEqual(r.lines, ["ERR;cmd=DUTINFO;reason=unknown"]);
});

test("export: 기기 정보 fields and sources in CSV metadata and JSON, raw descriptors in JSON only, never the serial", () => {
  const col = feedAll(FW_LINES.map((l) => l.replace("serial=none", "serial=" + Buffer.from("SN-SECRET-1", "utf16le").toString("hex"))).concat(["DUTINFO;state=done;lines=3"])).col;
  const s = D.summary(col, { speed: "high", binterval: 1, hb: "1" }, PR.declaredHzOf);
  assert.equal(s.serial, "SN-SECRET-1", "shown on the page");
  const fields = { ...D.fieldValues(s), manufacturer: "=Logi" };
  const src = { manufacturer: "user", product: "auto", vidPid: "auto", bcdDevice: "auto", declaredPoll: "auto", speed: "auto" };
  const session = {
    deviceName: "t",
    board: { fw: "0.11.9" },
    dut: { state: "configured", speed: "high", binterval: 1, periodUs: 125 },
    settings: { mode: "click", intervalMs: 100, holdMs: 20, count: 1, measure: "rest" },
    samples: [],
    dutInfo: D.forSession(s, fields, src, col),
  };
  const csv = X.toCsv(session);
  assert.match(csv, /# dut_manufacturer,'=Logi/, "formula-safe user text");
  assert.match(csv, /# dut_product,Mouse/);
  assert.match(csv, /# dut_vid_pid,046d:c59a/);
  assert.match(csv, /# dut_bcd_device,0123 \(1\.23\)/);
  assert.match(csv, /# dut_declared_poll,8000 Hz/);
  assert.match(csv, /# dut_usb_speed,high/);
  assert.match(csv, /# dut_info_source,manufacturer=user product=auto vidPid=auto bcdDevice=auto declaredPoll=auto speed=auto/);
  assert.match(csv, /# dut_info_complete,yes/);
  assert.match(csv, /# dut_interfaces,if2: /);
  const json = JSON.parse(X.toJson(session));
  assert.equal(json.dutInfo.raw.dev, "12010002000000406d049ac5230101020301");
  assert.equal(json.dutInfo.auto.serialPresent, true);
  for (const text of [csv, X.toJson(session)]) {
    assert.ok(!text.includes("SN-SECRET-1"), "serial text exported");
    assert.ok(!text.includes(Buffer.from("SN-SECRET-1", "utf16le").toString("hex")), "serial hex exported");
  }
  // the old keys keep their place: the new ones come after failsafe
  const keys = X.metadata(session).map((x) => x[0]);
  assert.ok(keys.indexOf("dut_manufacturer") > keys.indexOf("failsafe"));
  // no DUT information (older firmware): keys present and empty, source says why
  const old = X.metadata({ ...session, dutInfo: null });
  assert.equal(old.find((x) => x[0] === "dut_info_source")[1], "none (firmware < 0.11.9 or no DUT information)");
});
