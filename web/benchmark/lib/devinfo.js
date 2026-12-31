/* DUT information from the board (firmware 0.11.9+, DUTINFO, firmware/h743/include/devinfo.h).
 *
 * After enumeration the board sends what it already read from the DUT (it asks the device for nothing extra, so
 * the DUT still sees a Windows-like host, firmware/h743/ENUMERATION.md):
 *   DUTDESC;vid=;pid=;bcd_usb=;bcd_dev=;...;speed=;...;product=<UTF-16LE hex|none>;serial=<hex|none>
 *   DUTRAW;kind=<dev|cfg|rdesc>;[if=;]len=;...;off=;hex=      raw descriptors in chunks
 *   DUTINFO;state=done;lines=<n>
 * Here: collect those lines, decode the strings, summarize each HID report descriptor (buttons, X/Y bits, wheel,
 * vendor-defined collections) and build the device fields the page shows and exports.
 *
 * Names come from the device's own descriptor strings only. There is no VID:PID -> product table: no list with a
 * clear open license was found (docs/device-auto-info.md), so nothing is looked up. The manufacturer string is not
 * read by the board (Windows' hub driver does not read it either): the page leaves that field to the user.
 * The serial number is shown on the page but never exported (it identifies one unit).
 * Pure functions; window.BenchDevInfo in the browser, module.exports under node. */
(function (root, factory) {
  const api = factory();
  if (typeof module === "object" && module.exports) module.exports = api;
  else root.BenchDevInfo = api;
})(typeof self !== "undefined" ? self : this, function () {
  "use strict";

  const MAX_RAW_HEX = 2 * 4096; // per descriptor: more than the firmware keeps (1024 bytes), bounds a broken stream

  function collector() {
    return { desc: null, raw: { dev: "", cfg: "", rdesc: {} }, rdescAdv: {}, cfgTotal: null, gaps: 0, done: false, lines: 0 };
  }

  const isHex = (s) => typeof s === "string" && s.length % 2 === 0 && /^[0-9a-f]*$/i.test(s);

  // one parsed board line ({ type: "dutdesc" | "dutraw" | "dutinfo", f: fields }) -> true when the set is complete
  function feed(col, m) {
    if (!col || !m) return false;
    if (m.type === "dutdesc") {
      // a new DUTDESC starts a new set (DUTINFO sent again, or another device)
      const fresh = collector();
      Object.assign(col, fresh);
      col.desc = m.f;
      col.lines = 1;
      return false;
    }
    if (!col.desc) return false; // chunks without their DUTDESC (page connected mid-stream): ignored
    if (m.type === "dutraw") {
      const f = m.f;
      col.lines++;
      if (!isHex(f.hex)) {
        col.gaps++;
        return false;
      }
      const off = Number(f.off);
      const add = (have) => {
        // chunks arrive in order; one that does not continue the bytes so far marks the descriptor incomplete
        if (!Number.isInteger(off) || off * 2 !== have.length || have.length + f.hex.length > MAX_RAW_HEX) {
          col.gaps++;
          return have;
        }
        return have + f.hex.toLowerCase();
      };
      if (f.kind === "dev") col.raw.dev = add(col.raw.dev);
      else if (f.kind === "cfg") {
        col.raw.cfg = add(col.raw.cfg);
        if (f.total !== undefined) col.cfgTotal = Number(f.total);
      } else if (f.kind === "rdesc" && /^\d+$/.test(f.if || "")) {
        col.raw.rdesc[f.if] = add(col.raw.rdesc[f.if] || "");
        if (f.adv !== undefined) col.rdescAdv[f.if] = Number(f.adv);
      }
      return false;
    }
    if (m.type === "dutinfo" && m.f.state === "done") {
      // lines= counts the lines before DUTINFO: a missing line means an incomplete set
      if (Number(m.f.lines) !== col.lines) col.gaps++;
      col.done = true;
      return true;
    }
    return false;
  }

  function hexBytes(hex) {
    const out = [];
    if (!isHex(hex)) return out;
    for (let i = 0; i < hex.length; i += 2) out.push(parseInt(hex.slice(i, i + 2), 16));
    return out;
  }

  // UTF-16LE hex -> text; control characters dropped, trailing NULs and spaces trimmed. "none" / not hex -> null
  function utf16(hex) {
    if (hex === undefined || hex === null || hex === "none" || !isHex(hex) || hex.length % 4) return null;
    let s = "";
    for (let i = 0; i < hex.length; i += 4) {
      const u = parseInt(hex.slice(i + 2, i + 4) + hex.slice(i, i + 2), 16);
      if (u < 0x20 || (u >= 0x7f && u < 0xa0)) continue;
      s += String.fromCharCode(u);
    }
    return s.trim();
  }

  // BCD release number 0x0123 -> "1.23" (many devices do not use BCD: then the raw 4 hex digits are what counts)
  function bcdText(hex4) {
    if (!/^[0-9a-f]{4}$/i.test(hex4 || "")) return "";
    if (!/^[0-9]{4}$/.test(hex4)) return "";
    return `${Number(hex4.slice(0, 2))}.${hex4.slice(2)}`;
  }

  // ------------------------------------------------------------ HID report descriptor summary (HID 1.11 6.2.2)
  // { ok, error, bytes, application: ["mouse", "keyboard", ...], buttons, xBits, yBits, wheel, pan, keys,
  //   reportIds: [..], vendor: ["ff00:0001", ...] (vendor-defined application collections), inputs, outputs, features }
  const APP_NAMES = { "1:2": "mouse", "1:6": "keyboard", "1:4": "joystick", "1:5": "gamepad", "1:128": "system control", "12:1": "consumer control", "1:1": "pointer" };
  function parseReport(bytes) {
    const r = { ok: true, error: "", bytes: bytes.length, application: [], buttons: 0, xBits: null, yBits: null, wheel: false, pan: false, keys: false, reportIds: [], vendor: [], inputs: 0, outputs: 0, features: 0 };
    let page = 0, size = 0, count = 0, depth = 0;
    const stack = [];
    let usages = [], umin = null, umax = null;
    const full = (u) => (u > 0xffff ? u : page * 0x10000 + u); // a 4-byte usage carries its own page
    const clearLocal = () => {
      usages = [];
      umin = umax = null;
    };
    let i = 0;
    while (i < bytes.length) {
      const p = bytes[i];
      if (p === 0xfe) {
        // long item: bDataSize, bLongItemTag, data
        if (i + 2 >= bytes.length) return Object.assign(r, { ok: false, error: "truncated long item" });
        i += 3 + bytes[i + 1];
        continue;
      }
      const n = [0, 1, 2, 4][p & 3];
      if (i + 1 + n > bytes.length) return Object.assign(r, { ok: false, error: `truncated item at byte ${i}` });
      let v = 0;
      for (let k = 0; k < n; k++) v += bytes[i + 1 + k] * Math.pow(256, k);
      const type = (p >> 2) & 3, tag = p >> 4;
      i += 1 + n;
      if (type === 1) {
        // global
        if (tag === 0) page = v;
        else if (tag === 7) size = v;
        else if (tag === 9) count = v;
        else if (tag === 8 && r.reportIds.indexOf(v) < 0) r.reportIds.push(v);
        else if (tag === 10) stack.push([page, size, count]);
        else if (tag === 11 && stack.length) [page, size, count] = stack.pop();
      } else if (type === 2) {
        // local
        if (tag === 0) usages.push(full(v));
        else if (tag === 1) umin = full(v);
        else if (tag === 2) umax = full(v);
      } else if (type === 0) {
        // main
        if (tag === 10) {
          const u = usages.length ? usages[0] : umin;
          if (v === 1 && u !== null && u !== undefined) {
            const up = Math.floor(u / 0x10000), uu = u % 0x10000;
            const name = APP_NAMES[`${up}:${uu}`];
            if (name && r.application.indexOf(name) < 0) r.application.push(name);
            if (up >= 0xff00) r.vendor.push(`${up.toString(16).padStart(4, "0")}:${uu.toString(16).padStart(4, "0")}`);
          }
          depth++;
        } else if (tag === 12) {
          depth = Math.max(0, depth - 1);
        } else if (tag === 8) {
          r.inputs++;
          const constant = v & 1, variable = v & 2;
          if (!constant) {
            const list = usages.slice();
            if (!list.length && umin !== null && umax !== null) for (let u = umin; u <= umax && list.length < 1024; u++) list.push(u);
            const pg = (u) => Math.floor(u / 0x10000);
            for (let k = 0; k < list.length; k++) {
              const u = list[k], up = pg(u), uu = u % 0x10000;
              if (up === 9 && variable) r.buttons = Math.max(r.buttons, uu);
              else if (up === 1 && uu === 0x30) r.xBits = size;
              else if (up === 1 && uu === 0x31) r.yBits = size;
              else if (up === 1 && uu === 0x38) r.wheel = true;
              else if (up === 12 && uu === 0x238) r.pan = true;
              else if (up === 7) r.keys = true;
            }
            // usage min/max on the Button page with fewer usages than count still means that many buttons
            if (page === 9 && variable && !list.length) r.buttons = Math.max(r.buttons, count);
          }
        } else if (tag === 9) r.outputs++;
        else if (tag === 11) r.features++;
        clearLocal();
      }
    }
    if (depth) Object.assign(r, { ok: false, error: "unclosed collection" });
    return r;
  }

  function rdescText(s) {
    if (!s) return "";
    const parts = [];
    if (s.application.length) parts.push(s.application.join("+"));
    if (s.buttons) parts.push(`버튼 ${s.buttons}`);
    if (s.xBits !== null || s.yBits !== null) parts.push(`X/Y ${s.xBits ?? "?"}/${s.yBits ?? "?"}비트`);
    if (s.wheel) parts.push("휠");
    if (s.keys) parts.push("키");
    if (s.vendor.length) parts.push(`벤더 정의 ${s.vendor.join(" ")}`);
    if (s.reportIds.length) parts.push(`리포트 ID ${s.reportIds.length}개`);
    if (!s.ok) parts.push(`해석 오류: ${s.error}`);
    return parts.join(" · ");
  }

  // ------------------------------------------------------------ device fields
  const WIRELESS_RE = /receiver|dongle|wireless|2\.4\s*g|lightspeed|hyperspeed|무선|동글|수신기/i;
  const speedName = (s) => ({ high: "High Speed (480 Mbit/s)", full: "Full Speed (12 Mbit/s)", low: "Low Speed (1.5 Mbit/s)" })[s] || "";

  // declaredHz(dut) = BenchPollrate.declaredHzOf (passed in so this file has no dependency)
  function summary(col, dut = {}, declaredHz = null) {
    if (!col || !col.desc) return null;
    const d = col.desc;
    const serial = utf16(d.serial);
    // the serial number never becomes the product name: a product string equal to the serial (older firmware sent
    // the serial as the product when both used one string index) is dropped
    const p0 = utf16(d.product);
    const product = p0 !== null && serial && p0 === serial ? null : p0;
    const vid = (d.vid || "").toLowerCase(), pid = (d.pid || "").toLowerCase();
    const interfaces = Object.keys(col.raw.rdesc)
      .sort((a, b) => Number(a) - Number(b))
      .map((k) => {
        const bytes = hexBytes(col.raw.rdesc[k]);
        const s = parseReport(bytes);
        return { if: Number(k), len: bytes.length, adv: col.rdescAdv[k] ?? null, summary: s, text: rdescText(s) };
      });
    const hz = typeof declaredHz === "function" ? declaredHz(dut) : null;
    const anyVendor = interfaces.some((x) => x.summary.vendor.length);
    const wireless = product && WIRELESS_RE.test(product) ? { guess: true, why: `제품 문자열 ‘${product}’` } : { guess: false, why: "" };
    return {
      complete: col.done && !col.gaps,
      gaps: col.gaps,
      manufacturer: "",
      manufacturerIndex: Number(d.i_mfr) || 0,
      product: product || "",
      productRead: product !== null,
      serial: serial || "",
      vidPid: vid && pid ? `${vid}:${pid}` : "",
      bcdDevice: d.bcd_dev || "",
      bcdDeviceText: bcdText(d.bcd_dev),
      bcdUsb: d.bcd_usb || "",
      bcdUsbText: bcdText(d.bcd_usb),
      speed: d.speed || dut.speed || "",
      speedText: speedName(d.speed || dut.speed),
      declaredPollHz: hz === null || hz === undefined ? null : Math.round(hz * 1000) / 1000,
      maxPowerMa: Number.isFinite(Number(d.max_power)) ? Number(d.max_power) * 2 : null,
      interfaces,
      vendorCollections: anyVendor,
      wireless,
    };
  }

  // the editable page fields and what fills them: { key: [label, value] }
  const FIELDS = ["manufacturer", "product", "vidPid", "bcdDevice", "declaredPoll", "speed"];
  function fieldValues(s) {
    if (!s) return null;
    return {
      manufacturer: s.manufacturer,
      product: s.product,
      vidPid: s.vidPid,
      bcdDevice: s.bcdDevice ? (s.bcdDeviceText ? `${s.bcdDevice} (${s.bcdDeviceText})` : s.bcdDevice) : "",
      declaredPoll: s.declaredPollHz ? `${s.declaredPollHz} Hz` : "",
      speed: s.speed,
    };
  }

  // session.dutInfo for the exports: the fields as finally shown (user edits included) with where each came from,
  // the descriptor summary and the raw descriptors (JSON). The serial number is left out on purpose.
  function forSession(s, fields, sources, col) {
    if (!fields) return null;
    return {
      fields: { ...fields },
      source: { ...sources },
      auto: s
        ? {
            complete: s.complete,
            vidPid: s.vidPid,
            product: s.product,
            bcdDevice: s.bcdDevice,
            bcdUsb: s.bcdUsb,
            speed: s.speed,
            declaredPollHz: s.declaredPollHz,
            maxPowerMa: s.maxPowerMa,
            serialPresent: !!s.serial,
            manufacturerString: s.manufacturerIndex ? "not read (Windows does not read it either)" : "none",
            wirelessGuess: s.wireless.guess,
            interfaces: s.interfaces.map((x) => ({ if: x.if, len: x.len, adv: x.adv, text: x.text, buttons: x.summary.buttons, xBits: x.summary.xBits, yBits: x.summary.yBits, vendor: x.summary.vendor })),
          }
        : null,
      raw: col && col.desc ? { dev: col.raw.dev, cfg: col.raw.cfg, rdesc: { ...col.raw.rdesc } } : null,
    };
  }

  return { collector, feed, hexBytes, utf16, bcdText, parseReport, rdescText, summary, FIELDS, fieldValues, forSession, WIRELESS_RE };
});
