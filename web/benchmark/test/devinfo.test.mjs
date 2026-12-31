// 기기 정보 (firmware 0.11.9 DUTINFO): parsing the board's DUTDESC / DUTRAW / DUTINFO lines (the exact strings of
// firmware/h743/test/test_devinfo.c), the report descriptor summary, the virtual board's lines and command, and the
// export fields (no serial number in any export).
import { test } from "node:test";
import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { readFileSync, existsSync } from "node:fs";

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

// the same set with a well-formed report descriptor (test_devinfo's bytes f0..04 end inside a long item: incomplete)
const RD_MOUSE = "05010902a1010901a1000509190129051500250195057501810295017503810105010930093116008026ff7f751095028106c0c0";
const OK_LINES = [FW_LINES[0], FW_LINES[1], `DUTRAW;kind=rdesc;if=2;len=${RD_MOUSE.length / 2};adv=${RD_MOUSE.length / 2};off=0;hex=${RD_MOUSE}`];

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
  const { col, done } = feedAll(OK_LINES.concat(["DUTINFO;state=done;lines=3"]));
  assert.ok(done);
  const s = D.summary(col, { speed: "high", binterval: 1, hb: "1" }, PR.declaredHzOf);
  assert.equal(s.complete, true);
  assert.deepEqual(s.problems, []);
  // the firmware test's raw bytes end inside a long item (0xfe, bDataSize 255): incomplete ("length")
  const fw = D.summary(feedAll(FW_LINES.concat(["DUTINFO;state=done;lines=3"])).col);
  assert.equal(fw.complete, false);
  assert.deepEqual(fw.problems, ["length"]);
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
  const lost = feedAll(OK_LINES.concat(["DUTINFO;state=done;lines=7"]));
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

test("the serial number never becomes the product name and its text is never kept (0.11.9 hex, PR #43 / site review)", () => {
  const sn = Buffer.from("SN-SECRET", "utf16le").toString("hex");
  const line = FW_LINES[0].replace("product=4d006f00750073006500;serial=none", `product=${sn};serial=${sn}`);
  // the parser already drops it: only present / none goes on
  const m = P.parseLine(line);
  assert.equal(m.f.serial, "present");
  assert.equal(m.f.product, "none");
  // the same text with a trailing NUL / other hex case is still the serial
  assert.equal(P.parseLine(line.replace(`product=${sn}`, `product=${sn.toUpperCase()}0000`)).f.product, "none");
  // fields fed straight (not through the parser) get the same treatment
  const col = D.collector();
  const raw = { type: "dutdesc", f: P.splitLine(line).f };
  D.feed(col, raw);
  assert.equal(raw.f.serial, "present", "the fields object keeps no serial text");
  D.feed(col, P.parseLine("DUTINFO;state=done;lines=1"));
  const s = D.summary(col);
  assert.equal(s.product, "");
  assert.equal(s.serialPresent, true);
  assert.equal(s.serial, undefined);
  const info = D.forSession(s, D.fieldValues(s), {}, col);
  assert.equal(info.fields.product, "");
  assert.equal(info.auto.product, "");
  for (const o of [col, s, info]) {
    const t = JSON.stringify(o);
    assert.ok(!t.includes("SN-SECRET") && !t.toLowerCase().includes(sn), "serial text kept");
  }
  // 0.11.10: serial=present / none as sent
  assert.equal(P.parseLine(FW_LINES[0].replace("serial=none", "serial=present")).f.serial, "present");
  assert.equal(P.parseLine(FW_LINES[0]).f.serial, "none");
  // the log never shows a DUT information line as sent, and masks serial= on any other line
  assert.equal(P.logText(line), "");
  assert.equal(P.logText("DUTRAW;kind=dev;len=18;off=0;hex=00"), "");
  assert.equal(P.logText("DUTINFO;state=done;lines=3"), "");
  assert.equal(P.logText(`ERR;cmd=X;serial=${sn};reason=args`), "ERR;cmd=X;serial=(가림);reason=args");
  assert.equal(P.logText("DUT;state=configured;vid=1209"), "DUT;state=configured;vid=1209");
});

test("limits (site review): attack sets stay bounded, are marked incomplete, and keep what fit", () => {
  // 300 interfaces (if=0..299) with 1025-byte report descriptors each, 9 chunks apiece
  const big = "05".repeat(128);
  const lines = [FW_LINES[0]];
  for (let i = 0; i < 300; i++) for (let off = 0; off < 1025; off += 128) lines.push(`DUTRAW;kind=rdesc;if=${i};len=1025;adv=1025;off=${off};hex=${off + 128 > 1025 ? "05" : big}`);
  lines.push(`DUTINFO;state=done;lines=${lines.length}`);
  const { col } = feedAll(lines);
  const keys = Object.keys(col.raw.rdesc);
  assert.ok(keys.length <= D.LIMITS.ifaces, `${keys.length} interfaces kept`);
  assert.ok(keys.every((k) => Number(k) <= D.LIMITS.ifNumMax));
  for (const k of keys) assert.ok(col.raw.rdesc[k].length / 2 <= D.LIMITS.descBytes);
  const total = keys.reduce((n, k) => n + col.raw.rdesc[k].length / 2, col.raw.dev.length / 2 + col.raw.cfg.length / 2);
  assert.ok(total <= D.LIMITS.setBytes, `${total} bytes kept`);
  const s = D.summary(col);
  assert.equal(s.complete, false);
  assert.ok(s.problems.includes("limit"));
  assert.ok(s.interfaces.length <= D.LIMITS.ifaces);
  // one descriptor past 1024 bytes: a len over 1024 is refused, and chunks past 1024 bytes are never stored
  const one = [FW_LINES[0]];
  for (let off = 0; off < 1152; off += 128) one.push(`DUTRAW;kind=rdesc;if=0;len=1152;adv=1152;off=${off};hex=${big}`);
  const c1 = feedAll(one.concat([`DUTINFO;state=done;lines=${one.length}`])).col;
  assert.equal(c1.raw.rdesc["0"], undefined);
  assert.ok(D.summary(c1).problems.includes("length"));
  const one2 = [FW_LINES[0]];
  for (let off = 0; off < 1152; off += 128) one2.push(`DUTRAW;kind=rdesc;if=0;len=1024;adv=1024;off=${off};hex=${big}`);
  const c1b = feedAll(one2.concat([`DUTINFO;state=done;lines=${one2.length}`])).col;
  assert.equal(c1b.raw.rdesc["0"].length / 2, 1024);
  assert.equal(D.summary(c1b).complete, false);
  // interface numbers: plain decimal 0..31 only; 32 and up ("limit"), "07" / "1e1" / " 7" ("format") are dropped
  const c2 = feedAll([FW_LINES[0], "DUTRAW;kind=rdesc;if=7;len=1;adv=1;off=0;hex=c0", "DUTRAW;kind=rdesc;if=07;len=1;adv=1;off=0;hex=c0", "DUTRAW;kind=rdesc;if=32;len=1;adv=1;off=0;hex=c0", "DUTRAW;kind=rdesc;if=1e1;len=1;adv=1;off=0;hex=c0", "DUTRAW;kind=rdesc;if= 7;len=1;adv=1;off=0;hex=c0", "DUTINFO;state=done;lines=6"]).col;
  assert.deepEqual(Object.keys(c2.raw.rdesc), ["7"]);
  assert.equal(c2.raw.rdesc["7"], "c0");
  assert.ok(D.summary(c2).problems.includes("limit"));
  assert.ok(D.summary(c2).problems.includes("format"));
  // a line past the line limit, a product string past 126 bytes, more lines than a set can have
  const c3 = feedAll([FW_LINES[0], `DUTRAW;kind=cfg;len=600;total=600;off=0;hex=${"00".repeat(600)}`, "DUTINFO;state=done;lines=2"]).col;
  assert.equal(c3.raw.cfg, "");
  assert.ok(D.summary(c3).problems.includes("limit"));
  const longProd = "4100".repeat(127);
  const c4 = feedAll([FW_LINES[0].replace("product=4d006f00750073006500", `product=${longProd}`), "DUTINFO;state=done;lines=1"]).col;
  assert.equal(D.summary(c4).product, "");
  assert.ok(D.summary(c4).problems.includes("limit"));
  const many = [FW_LINES[0]];
  for (let i = 0; i < 200; i++) many.push("DUTRAW;kind=dev;len=18;off=999;hex=00");
  const c5 = feedAll(many.concat(["DUTINFO;state=done;lines=201"])).col;
  assert.ok(D.summary(c5).problems.includes("limit"));
  assert.equal(c5.raw.dev, "");
  // a DUTDESC field value past its limit is dropped
  const c6 = feedAll([FW_LINES[0].replace("vid=046d", `vid=${"4".repeat(5000)}`), "DUTINFO;state=done;lines=1"]).col;
  assert.equal(c6.desc.vid, undefined);
  assert.ok(D.summary(c6).problems.includes("limit"));
});

test("declared length (site review): len=20 with 3 bytes, a report descriptor ending inside a long item -> incomplete", () => {
  const c = feedAll([FW_LINES[0], "DUTRAW;kind=rdesc;if=0;len=20;adv=20;off=0;hex=feff00", "DUTINFO;state=done;lines=2"]).col;
  const s = D.summary(c);
  assert.equal(s.complete, false);
  assert.ok(s.problems.includes("length"));
  assert.equal(s.interfaces[0].summary.ok, false);
  assert.equal(s.interfaces[0].summary.error, "truncated long item");
  // len matches but the long item still runs past the end
  const c2 = feedAll([FW_LINES[0], "DUTRAW;kind=rdesc;if=0;len=3;adv=3;off=0;hex=feff00", "DUTINFO;state=done;lines=2"]).col;
  assert.deepEqual(D.summary(c2).problems, ["length"]);
  // a len that changes between chunks of one descriptor
  const c3 = feedAll([FW_LINES[0], `DUTRAW;kind=cfg;len=200;total=200;off=0;hex=${"00".repeat(128)}`, `DUTRAW;kind=cfg;len=201;total=200;off=128;hex=${"00".repeat(72)}`, "DUTINFO;state=done;lines=3"]).col;
  assert.ok(D.summary(c3).problems.includes("length"));
  // the device descriptor short of its 18 bytes
  const c4 = feedAll([FW_LINES[0], "DUTRAW;kind=dev;len=18;off=0;hex=1201", "DUTINFO;state=done;lines=2"]).col;
  assert.ok(D.summary(c4).problems.includes("length"));
  // a long item whose data is all there is fine
  assert.equal(D.parseReport([0xfe, 0x01, 0x10, 0xaa]).ok, true);
  assert.equal(D.parseReport([0xfe, 0x02, 0x10, 0xaa]).error, "truncated long item");
});

test("PR #44 review 1: the line length is checked as received (before the serial is masked or keys merged); a key twice drops the line", () => {
  // DUTDESC with a 6000-character serial: longer than 1024 as received -> dropped whole, limit, no serial text kept
  const longSerial = `DUTDESC;vid=1234;serial=${"41".repeat(3000)}`;
  const m = P.parseLine(longSerial);
  assert.equal(m.reject, "limit");
  assert.deepEqual(m.f, {});
  const r1 = feedAll([longSerial, "DUTINFO;state=done;lines=1"]);
  assert.ok(r1.done);
  const s1 = D.summary(r1.col);
  assert.equal(s1.complete, false);
  assert.ok(s1.problems.includes("limit"));
  assert.ok(!JSON.stringify(r1.col).includes("4141"));
  // a normal DUTDESC, then a DUTRAW padded with ";x=1" 400 times (2033 characters, merged to one key x)
  const padded = `DUTRAW;kind=cfg;len=1;off=0;hex=00${";x=1".repeat(400)}`;
  assert.ok(padded.length > P.DUT_LINE_MAX);
  assert.equal(P.parseLine(padded).reject, "limit");
  const r2 = feedAll([FW_LINES[0], padded, "DUTINFO;state=done;lines=2"]);
  const s2 = D.summary(r2.col);
  assert.equal(r2.col.raw.cfg, "", "nothing of the dropped line is stored");
  assert.equal(s2.complete, false);
  assert.ok(s2.problems.includes("limit"));
  // the same keys repeated inside the length limit: the whole line is refused (rule: never first or last value)
  const dup = "DUTRAW;kind=cfg;len=1;off=0;hex=00;x=1;x=2";
  assert.equal(P.parseLine(dup).reject, "format");
  const r3 = feedAll([FW_LINES[0], dup, "DUTINFO;state=done;lines=2"]);
  assert.equal(r3.col.raw.cfg, "");
  assert.ok(D.summary(r3.col).problems.includes("format"));
  // a duplicated serial / product in DUTDESC: refused before any value is read
  const dupSer = FW_LINES[0] + ";serial=53004e003100";
  assert.equal(P.parseLine(dupSer).reject, "format");
  const r4 = feedAll([dupSer, "DUTINFO;state=done;lines=1"]);
  assert.ok(D.summary(r4.col).problems.includes("format"));
  assert.ok(!JSON.stringify(r4.col).includes("53004e003100"));
  // a key that is not a plain name, a rejected DUTINFO still ends the set (incomplete)
  assert.equal(P.parseLine("DUTRAW;kind=cfg;__proto__=1;len=1;off=0;hex=00").reject, "format");
  const r5 = feedAll([FW_LINES[0], "DUTINFO;state=done;lines=1;lines=1"]);
  assert.ok(r5.done);
  assert.ok(D.summary(r5.col).problems.includes("format"));
  // exactly 1024 characters is still fine
  const fill = "DUTRAW;kind=cfg;len=1;off=0;hex=00;pad=";
  const ok = fill + "z".repeat(P.DUT_LINE_MAX - fill.length);
  assert.equal(ok.length, P.DUT_LINE_MAX);
  assert.equal(P.parseLine(ok).reject, undefined);
  assert.equal(P.parseLine(ok + "z").reject, "limit");
});

test("PR #44 review 2: len / off / total / adv / if / lines and the DUTDESC values are parsed strictly before use", () => {
  // the reproduction: a 6-digit len with 1 byte -> incomplete ("length"), nothing stored
  const r = feedAll(["DUTDESC;vid=1234;serial=none", "DUTRAW;kind=cfg;len=100000;off=0;hex=00", "DUTINFO;state=done;lines=2"]);
  const s = D.summary(r.col);
  assert.equal(s.complete, false);
  assert.ok(s.problems.includes("length"));
  assert.equal(r.col.raw.cfg, "");
  // len: digits only, <= 1024, no leading zero / sign / space / exponent / hex; the device descriptor exactly 18
  for (const len of ["1025", "01", "+1", "-1", " 1", "1 ", "1e0", "0x1", "1.0", "", "abc"]) {
    const c = feedAll([FW_LINES[0], `DUTRAW;kind=cfg;len=${len};off=0;hex=00`, "DUTINFO;state=done;lines=2"]).col;
    assert.equal(c.raw.cfg, "", `len=${JSON.stringify(len)} stored`);
    assert.ok(D.summary(c).problems.includes("length"), `len=${JSON.stringify(len)}`);
  }
  const noLen = feedAll([FW_LINES[0], "DUTRAW;kind=cfg;off=0;hex=00", "DUTINFO;state=done;lines=2"]).col;
  assert.ok(D.summary(noLen).problems.includes("length"));
  const dev17 = feedAll([FW_LINES[0], "DUTRAW;kind=dev;len=17;off=0;hex=1201", "DUTINFO;state=done;lines=2"]).col;
  assert.ok(D.summary(dev17).problems.includes("length"));
  assert.equal(dev17.raw.dev, "");
  // off: plain decimal below 1024
  for (const off of ["00", "+0", " 0", "1024", "0x0"]) {
    const c = feedAll([FW_LINES[0], `DUTRAW;kind=cfg;len=1;off=${off};hex=00`, "DUTINFO;state=done;lines=2"]).col;
    assert.equal(c.raw.cfg, "", `off=${off}`);
    assert.equal(D.summary(c).complete, false);
  }
  // total / adv: plain decimal up to 65535, otherwise the line is dropped ("format")
  const tot = feedAll([FW_LINES[0], "DUTRAW;kind=cfg;len=1;total=0x22;off=0;hex=00", "DUTINFO;state=done;lines=2"]).col;
  assert.equal(tot.cfgTotal, null);
  assert.ok(D.summary(tot).problems.includes("format"));
  const adv = feedAll([FW_LINES[0], "DUTRAW;kind=rdesc;if=0;len=1;adv=065;off=0;hex=c0", "DUTINFO;state=done;lines=2"]).col;
  assert.deepEqual(adv.rdescAdv, {});
  assert.ok(D.summary(adv).problems.includes("format"));
  // lines= on DUTINFO: "02" is not 2
  assert.ok(D.summary(feedAll(OK_LINES.concat(["DUTINFO;state=done;lines=03"])).col).problems.includes("order"));
  // an unknown kind
  assert.ok(D.summary(feedAll([FW_LINES[0], "DUTRAW;kind=bos;len=1;off=0;hex=00", "DUTINFO;state=done;lines=2"]).col).problems.includes("format"));
  // DUTDESC values: each has a rule (4 hex digits, decimal <= 255 / 65535, a speed name); a bad one is dropped
  const bad = feedAll([FW_LINES[0].replace("vid=046d", "vid=46d").replace("max_power=49", "max_power=1e2").replace("speed=high", "speed=warp").replace("cfg_total=34", "cfg_total=-1"), "DUTINFO;state=done;lines=1"]).col;
  assert.equal(bad.desc.vid, undefined);
  assert.equal(bad.desc.max_power, undefined);
  assert.equal(bad.desc.speed, undefined);
  assert.equal(bad.desc.cfg_total, undefined);
  const sb = D.summary(bad);
  assert.ok(sb.problems.includes("format"));
  assert.equal(sb.maxPowerMa, null);
  assert.equal(sb.vidPid, "");
  // a product that is not UTF-16LE hex
  const bp = feedAll([FW_LINES[0].replace("product=4d006f00750073006500", "product=4d006f007"), "DUTINFO;state=done;lines=1"]).col;
  assert.equal(D.summary(bp).product, "");
  assert.ok(D.summary(bp).problems.includes("format"));
  // the well-formed sets still come out complete
  assert.equal(D.summary(feedAll(OK_LINES.concat(["DUTINFO;state=done;lines=3"])).col).complete, true);
});

// the table the firmware checks too (firmware/h743/test/test_strnorm.c): DUT string rule (0.11.11). test/vectors holds
// a byte-for-byte copy of firmware/h743/test/vectors/dut-strings.tsv so this folder runs on its own (site sync); the
// test below fails if the two differ.
const VECTORS_TEXT = readFileSync(new URL("./vectors/dut-strings.tsv", import.meta.url), "utf8");
const FW_VECTORS = new URL("../../../firmware/h743/test/vectors/dut-strings.tsv", import.meta.url);
const VECTORS = VECTORS_TEXT
  .split("\n")
  .filter((l) => l && !l.startsWith("#"))
  .map((l) => {
    const [name, product, serial, withheld, shown] = l.split("\t");
    return { name, product, serial, withheld: withheld === "1", shown: shown === "-" ? null : shown === "empty" ? "" : shown };
  });
const hexText = (h) => Buffer.from(h, "hex").toString("utf16le");

test("DUT string rule (shared vectors with the firmware): as 0.11.9 DUTDESC fields, the serial never shows as the product", () => {
  if (existsSync(FW_VECTORS)) assert.equal(VECTORS_TEXT, readFileSync(FW_VECTORS, "utf8"), "test/vectors/dut-strings.tsv must equal the firmware's table");
  assert.ok(VECTORS.length >= 15, `${VECTORS.length} vectors`);
  assert.ok(VECTORS.some((v) => v.name === "astra_76_trailing_space"));
  for (const v of VECTORS) {
    // the rule itself
    assert.equal(D.productIsSerial(v.product, v.serial), v.withheld, `${v.name}: productIsSerial`);
    if (v.shown !== null) assert.equal(D.normText(v.product), hexText(v.shown), `${v.name}: normalized text`);
    // a 0.11.9 line through the parser and the collector: product shown only as the normalized text, or nothing
    const line = FW_LINES[0].replace("product=4d006f00750073006500;serial=none", `product=${v.product};serial=${v.serial}`);
    const col = feedAll([line, "DUTINFO;state=done;lines=1"]).col;
    const s = D.summary(col);
    assert.equal(s.product, v.withheld ? "" : hexText(v.shown), `${v.name}: shown product`);
    assert.equal(s.serialPresent, v.serial !== "none", `${v.name}: serialPresent`);
    const info = D.forSession(s, D.fieldValues(s), {}, col);
    const session = { deviceName: "t", board: { fw: "0.11.9" }, dut: { state: "configured" }, settings: { mode: "click", intervalMs: 100, holdMs: 20, count: 1, measure: "rest" }, samples: [], dutInfo: info };
    const csv = X.toCsv(session), json = X.toJson(session);
    // the serial's normalized text is nowhere (when it is long enough to mean something)
    const st = D.normText(v.serial);
    if (st && st.length >= D.MIN_SERIAL && v.withheld) {
      for (const [where, t] of [["summary", JSON.stringify(s)], ["collector", JSON.stringify(col)], ["csv", csv], ["json", json]]) {
        assert.ok(!D.foldText(t).includes(D.foldText(st)), `${v.name}: serial text in ${where}`);
        assert.ok(!t.toLowerCase().includes(v.serial.toLowerCase()), `${v.name}: serial hex in ${where}`);
      }
    }
    if (!v.withheld) {
      assert.equal(JSON.parse(json).dutInfo.fields.product, hexText(v.shown));
      assert.equal(JSON.parse(json).dutInfo.auto.product, hexText(v.shown));
    }
  }
});

test("after DUTINFO done, DUTRAW lines are ignored until the next DUTDESC (raw and complete unchanged)", () => {
  const { col } = feedAll(OK_LINES.concat(["DUTINFO;state=done;lines=3"]));
  const before = JSON.stringify({ raw: col.raw, problems: col.problems, gaps: col.gaps });
  assert.equal(D.summary(col).complete, true);
  for (const l of ["DUTRAW;kind=cfg;len=1;off=0;hex=00", "DUTRAW;kind=rdesc;if=5;len=1;adv=1;off=0;hex=c0", "DUTRAW;kind=dev;len=18;off=0;hex=zz", "DUTINFO;state=done;lines=9"]) assert.equal(D.feed(col, P.parseLine(l)), false);
  assert.equal(JSON.stringify({ raw: col.raw, problems: col.problems, gaps: col.gaps }), before);
  assert.equal(D.summary(col).complete, true);
  assert.deepEqual(D.forSession(D.summary(col), {}, {}, col).raw.rdesc, { 2: OK_LINES[2].split("hex=")[1] });
  // the next DUTDESC starts a new set
  feedAll(["DUTRAW;kind=cfg;len=1;off=0;hex=00"].concat(OK_LINES.slice(0, 1)), col);
  assert.equal(col.done, false);
  assert.equal(col.raw.cfg, "");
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

test("virtual board 0.11.9+: DUTINFO resends the lines, attachDut sends them after DUTIF; older firmware: unknown", () => {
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

test("virtual board serial number: 0.11.10 sends serial=present only, 0.11.9 sent the hex (the page drops it)", () => {
  const snHex = "53004e003100"; // "SN1"
  for (const [fw, productIsSerial] of [["0.11.10", false], ["0.11.10", true], ["0.11.9", false], ["0.11.9", true]]) {
    const r = rig({ fw, dutSerial: "SN1", dutProductIsSerial: productIsSerial });
    r.send("DUTINFO");
    const desc = r.lines.find((l) => l.startsWith("DUTDESC;"));
    if (fw === "0.11.10") assert.ok(!desc.includes(snHex) && desc.endsWith(";serial=present"), desc);
    else assert.ok(desc.includes(`serial=${snHex}`) && desc.includes(`product=${productIsSerial ? snHex : ""}`), desc);
    const { col } = feedAll(r.lines);
    const s = D.summary(col);
    assert.equal(s.serialPresent, true);
    assert.equal(s.product, productIsSerial ? "" : "Virtual Mouse");
    const info = D.forSession(s, D.fieldValues(s), {}, col);
    for (const o of [col, s, info]) {
      const t = JSON.stringify(o);
      assert.ok(!t.includes(snHex) && !t.includes("SN1"), `${fw}: serial kept: ${t.slice(0, 200)}`);
    }
    for (const l of r.lines) assert.ok(!P.logText(l).includes(snHex));
  }
});

test("export: 기기 정보 fields and sources in CSV metadata and JSON, raw descriptors in JSON only, never the serial", () => {
  const col = feedAll(OK_LINES.map((l) => l.replace("serial=none", "serial=" + Buffer.from("SN-SECRET-1", "utf16le").toString("hex"))).concat(["DUTINFO;state=done;lines=3"])).col;
  const s = D.summary(col, { speed: "high", binterval: 1, hb: "1" }, PR.declaredHzOf);
  assert.equal(s.serialPresent, true, "only whether there is one");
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
