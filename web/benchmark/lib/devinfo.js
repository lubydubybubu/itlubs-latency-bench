/* DUT information from the board (firmware 0.11.9+, DUTINFO, firmware/h743/include/devinfo.h).
 *
 * After enumeration the board sends what it already read from the DUT (it asks the device for nothing extra, so
 * the DUT still sees a Windows-like host, firmware/h743/ENUMERATION.md):
 *   DUTDESC;vid=;pid=;bcd_usb=;bcd_dev=;...;speed=;...;product=<UTF-16LE hex|none>;serial=<present|none>
 *   DUTRAW;kind=<dev|cfg|rdesc>;[if=;]len=;...;off=;hex=      raw descriptors in chunks
 *   DUTINFO;state=done;lines=<n>
 * Here: collect those lines, decode the strings, summarize each HID report descriptor (buttons, X/Y bits, wheel,
 * vendor-defined collections) and build the device fields the page shows and exports.
 *
 * Names come from the device's own descriptor strings only. There is no VID:PID -> product table: no list with a
 * clear open license was found (docs/device-auto-info.md), so nothing is looked up. The manufacturer string is not
 * read by the board (Windows' hub driver does not read it either): the page leaves that field to the user.
 * The serial number's text is never kept, shown, logged or exported (it identifies one unit): firmware 0.11.10 sends
 * only serial=present|none, and for 0.11.9 (which sent the hex) the parser (BenchProtocol.scrubDutDesc) and scrubDesc
 * here drop it; a product string that repeats the serial (the DUT string rule, productIsSerial: equal or containing it
 * after normalization) is dropped too, and the product is shown only as its normalized text. Every amount is bounded
 * (LIMITS) before it is stored.
 * Pure functions; window.BenchDevInfo in the browser, module.exports under node. */
(function (root, factory) {
  const api = factory();
  if (typeof module === "object" && module.exports) module.exports = api;
  else root.BenchDevInfo = api;
})(typeof self !== "undefined" ? self : this, function () {
  "use strict";

  // Limits, checked before anything is stored (the firmware keeps under them, firmware/h743/include/devinfo.h): a set
  // past one keeps what fit, the rest is dropped and the set is marked incomplete ("limit").
  const LIMITS = {
    lineChars: 1024, // one DUTDESC / DUTRAW line (the firmware's longest is 760)
    strHex: 252, // product string: 126 bytes, as the firmware keeps
    ifNumMax: 31, // bInterfaceNumber 0..31
    ifaces: 8, // report descriptors per set
    descBytes: 1024, // per descriptor
    setBytes: 10240, // every descriptor of the set together
    lines: 128, // lines per set
  };
  // Strict values: plain decimal (no sign, space, leading zero, exponent or hex) up to max, or null
  const dec = (v, max) => (typeof v === "string" && /^(0|[1-9][0-9]{0,4})$/.test(v) && Number(v) <= max ? Number(v) : null);
  const hex4 = (v) => typeof v === "string" && /^[0-9a-f]{4}$/i.test(v);
  // the DUTDESC fields kept and the rule each value must meet (anything else is dropped, the set marked "format");
  // the product has its own limit, the serial is only present / none
  const DESC_RULES = {
    vid: hex4,
    pid: hex4,
    bcd_usb: hex4,
    bcd_dev: hex4,
    langid: hex4,
    speed: (v) => v === "high" || v === "full" || v === "low",
    cfg_total: (v) => dec(v, 65535) !== null,
  };
  for (const k of ["class", "subclass", "protocol", "mps0", "ncfg", "i_mfr", "i_product", "i_serial", "cfg_attr", "max_power"]) DESC_RULES[k] = (v) => dec(v, 255) !== null;

  function collector() {
    return { desc: null, raw: { dev: "", cfg: "", rdesc: {} }, rdescAdv: {}, declared: { dev: null, cfg: null, rdesc: {} }, cfgTotal: null, gaps: 0, problems: [], done: false, lines: 0, bytes: 0 };
  }

  const isHex = (s) => typeof s === "string" && s.length % 2 === 0 && /^[0-9a-f]*$/i.test(s);
  const problem = (col, p) => {
    if (col.problems.indexOf(p) < 0) col.problems.push(p);
  };
  // characters of the line the fields came from (tag and separators included): a second check for fields fed here
  // straight; lines from the board are measured as received, before any parsing, by BenchProtocol.parseLine
  const lineChars = (m) => Object.keys(m.f).reduce((n, k) => n + k.length + String(m.f[k]).length + 2, m.type.length);

  // DUTDESC fields as kept: known keys whose values meet DESC_RULES, the product within its limit and never equal to
  // the serial, serial = present | none. The protocol parser already scrubbed the serial (P.scrubDutDesc); fields
  // given here straight (tests, a saved line) get the same treatment.
  function scrubDesc(col, f) {
    const out = {};
    for (const k of Object.keys(DESC_RULES)) {
      if (f[k] === undefined) continue;
      if (DESC_RULES[k](f[k])) out[k] = f[k].toLowerCase();
      else problem(col, String(f[k]).length > 16 ? "limit" : "format");
    }
    const ser = f.serial;
    const has = ser !== undefined && ser !== "" && ser !== "none";
    let product = f.product === undefined ? "none" : String(f.product);
    if (product !== "none" && product.length > LIMITS.strHex) {
      problem(col, "limit");
      product = "none";
    } else if (product !== "none" && (!isHex(product) || product.length % 4)) {
      problem(col, "format");
      product = "none";
    }
    // 0.11.9 sent the serial's hex: the one rule decides (0.11.10+ decided on the board, serial=present)
    if (has && ser !== "present" && productIsSerial(product, ser)) product = "none";
    out.product = product;
    out.serial = has ? "present" : "none";
    return out;
  }

  // one parsed board line ({ type: "dutdesc" | "dutraw" | "dutinfo", f: fields, reject? }) -> true when the set is
  // complete. reject = "limit" (the line as received was longer than LIMITS.lineChars) or "format" (a key twice, or
  // not a plain lower-case name): BenchProtocol.parseLine drops the whole line before reading any value, and the set
  // is marked incomplete. Every value is checked before it is used or stored; a line with a bad value is dropped.
  function feed(col, m) {
    if (!col || !m || !m.f) return false;
    if (m.type === "dutdesc") {
      // a new DUTDESC starts a new set (DUTINFO sent again, or another device)
      const fresh = collector();
      Object.assign(col, fresh);
      col.lines = 1;
      if (m.reject) {
        problem(col, m.reject);
        col.desc = { product: "none", serial: "none" };
        return false;
      }
      if (lineChars(m) > LIMITS.lineChars) problem(col, "limit");
      col.desc = scrubDesc(col, m.f);
      if (m.f.serial !== undefined) m.f.serial = col.desc.serial; // the parsed line keeps no serial text either
      return false;
    }
    if (!col.desc) return false; // chunks without their DUTDESC (page connected mid-stream): ignored
    if (col.done) return false; // after DUTINFO done, lines until the next DUTDESC are ignored (the set stays as it was)
    if (m.type === "dutraw") {
      const f = m.f;
      col.lines++;
      if (m.reject) {
        problem(col, m.reject);
        return false;
      }
      if (col.lines > LIMITS.lines || lineChars(m) > LIMITS.lineChars) {
        problem(col, "limit");
        return false;
      }
      if (!isHex(f.hex)) {
        col.gaps++;
        problem(col, "format");
        return false;
      }
      // len: plain decimal up to LIMITS.descBytes (the device descriptor: exactly 18); anything else drops the line
      const len = dec(f.len, LIMITS.descBytes);
      if (len === null || (f.kind === "dev" && len !== 18)) {
        col.gaps++;
        problem(col, "length");
        return false;
      }
      const off = dec(f.off, LIMITS.descBytes - 1);
      if (off === null) {
        col.gaps++;
        problem(col, "order");
        return false;
      }
      // the declared len must stay the same on every chunk of one descriptor
      const declare = (prev) => {
        if (prev !== null && prev !== undefined && prev !== len) {
          col.gaps++;
          problem(col, "length");
        }
        return prev !== null && prev !== undefined ? prev : len;
      };
      const add = (have) => {
        // chunks arrive in order; one that does not continue the bytes so far marks the descriptor incomplete
        if (off * 2 !== have.length) {
          col.gaps++;
          problem(col, "order");
          return have;
        }
        const bytes = f.hex.length / 2;
        if (have.length / 2 + bytes > LIMITS.descBytes || col.bytes + bytes > LIMITS.setBytes) {
          problem(col, "limit");
          return have;
        }
        col.bytes += bytes;
        return have + f.hex.toLowerCase();
      };
      if (f.kind === "dev") {
        col.declared.dev = declare(col.declared.dev);
        col.raw.dev = add(col.raw.dev);
      } else if (f.kind === "cfg") {
        const total = f.total === undefined ? null : dec(f.total, 65535);
        if (f.total !== undefined && total === null) {
          problem(col, "format");
          return false;
        }
        col.declared.cfg = declare(col.declared.cfg);
        col.raw.cfg = add(col.raw.cfg);
        if (total !== null) col.cfgTotal = total;
      } else if (f.kind === "rdesc") {
        // interface numbers: plain decimal 0..31, at most LIMITS.ifaces of them
        const ifn = dec(f.if, LIMITS.ifNumMax);
        const adv = f.adv === undefined ? null : dec(f.adv, 65535);
        if (ifn === null) {
          problem(col, /^[1-9][0-9]*$/.test(f.if || "") ? "limit" : "format");
          return false;
        }
        if (f.adv !== undefined && adv === null) {
          problem(col, "format");
          return false;
        }
        const k = String(ifn);
        if (col.raw.rdesc[k] === undefined && Object.keys(col.raw.rdesc).length >= LIMITS.ifaces) {
          problem(col, "limit");
          return false;
        }
        col.declared.rdesc[k] = declare(col.declared.rdesc[k]);
        col.raw.rdesc[k] = add(col.raw.rdesc[k] || "");
        if (adv !== null) col.rdescAdv[k] = adv;
      } else {
        problem(col, "format");
      }
      return false;
    }
    if (m.type === "dutinfo" && (m.reject || m.f.state === "done")) {
      // a DUTINFO line that was dropped still ends the set (incomplete)
      if (m.reject) problem(col, m.reject);
      // lines= counts the lines before DUTINFO: a missing line means an incomplete set
      else if (dec(m.f.lines, LIMITS.lines) !== col.lines) {
        col.gaps++;
        problem(col, "order");
      }
      // every descriptor must hold the bytes its len= declared
      const check = (declared, hex) => {
        if (declared !== null && declared !== undefined && declared * 2 !== hex.length) {
          col.gaps++;
          problem(col, "length");
        }
      };
      check(col.declared.dev, col.raw.dev);
      check(col.declared.cfg, col.raw.cfg);
      for (const k of Object.keys(col.raw.rdesc)) check(col.declared.rdesc[k], col.raw.rdesc[k]);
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

  // ------------------------------------------------------------ the DUT string rule (0.11.11)
  // One rule, the same as the firmware's (firmware/h743/include/strnorm.h), both checked against the shared table
  // firmware/h743/test/vectors/dut-strings.tsv:
  //   1. decode the UTF-16LE payload   2. drop control characters and NUL (U+0000..U+001F, U+007F..U+009F)
  //   3. drop whitespace at both ends  4. collapse every run of whitespace inside to one U+0020
  //   5. compare with ASCII case folded (A-Z = a-z, nothing else)
  // The product string is withheld when, after this rule, it equals the serial number string, or contains it and the
  // serial has at least MIN_SERIAL characters (a serial that is empty after the rule hides nothing). The page shows and
  // exports only the normalized product text (normText), never the raw string.
  const MIN_SERIAL = 4;
  const isCtl = (u) => u < 0x20 || (u >= 0x7f && u < 0xa0);
  const isWs = (u) => u === 0x20 || u === 0xa0 || u === 0x1680 || (u >= 0x2000 && u <= 0x200a) || u === 0x2028 || u === 0x2029 || u === 0x202f || u === 0x205f || u === 0x3000 || u === 0xfeff;
  // steps 1-4: UTF-16LE hex -> the normalized text; "none" / not UTF-16LE hex -> null
  function normText(hex) {
    if (hex === undefined || hex === null || hex === "none" || !isHex(hex) || hex.length % 4) return null;
    const units = [];
    let pending = false; // whitespace seen after the last kept character
    for (let i = 0; i < hex.length; i += 4) {
      const u = parseInt(hex.slice(i + 2, i + 4) + hex.slice(i, i + 2), 16);
      if (isCtl(u)) continue;
      if (isWs(u)) {
        pending = units.length > 0;
        continue;
      }
      if (pending) units.push(0x20);
      pending = false;
      units.push(u);
    }
    let s = "";
    for (const u of units) s += String.fromCharCode(u);
    return s;
  }
  // step 5
  const foldText = (s) => s.replace(/[A-Z]/g, (c) => c.toLowerCase());
  // the rule on two UTF-16LE hex strings (firmware 0.11.9 sent both): true = withhold the product
  function productIsSerial(productHex, serialHex) {
    const p = normText(productHex), s = normText(serialHex);
    if (p === null || !s) return false;
    const pf = foldText(p), sf = foldText(s);
    return pf === sf || (sf.length >= MIN_SERIAL && pf.indexOf(sf) >= 0);
  }
  // older name: the normalized text
  const utf16 = normText;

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
        // the whole item (3 header bytes + bDataSize) must be there
        if (i + 2 >= bytes.length || i + 3 + bytes[i + 1] > bytes.length) return Object.assign(r, { ok: false, error: "truncated long item" });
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
    // the serial number is only present / none here (scrubDesc): its text is never kept, and a product string that
    // repeated it was already dropped
    const serialPresent = d.serial === "present";
    const product = utf16(d.product);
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
    // incomplete: "limit" (past LIMITS, the rest dropped), "length" (bytes != declared len, an invalid len, or a report
    // descriptor that ends inside an item), "format" (a key twice, a value that breaks its rule), "order" (a line
    // missing or out of order), "pending" (no DUTINFO done yet)
    const problems = col.problems.slice();
    if (interfaces.some((x) => /^truncated/.test(x.summary.error)) && problems.indexOf("length") < 0) problems.push("length");
    if (!col.done) problems.push("pending");
    return {
      complete: problems.length === 0,
      problems,
      gaps: col.gaps,
      manufacturer: "",
      manufacturerIndex: Number(d.i_mfr) || 0,
      product: product || "",
      productRead: product !== null,
      serialPresent,
      vidPid: vid && pid ? `${vid}:${pid}` : "",
      bcdDevice: d.bcd_dev || "",
      bcdDeviceText: bcdText(d.bcd_dev),
      bcdUsb: d.bcd_usb || "",
      bcdUsbText: bcdText(d.bcd_usb),
      speed: d.speed || dut.speed || "",
      speedText: speedName(d.speed || dut.speed),
      declaredPollHz: hz === null || hz === undefined ? null : Math.round(hz * 1000) / 1000,
      maxPowerMa: d.max_power !== undefined ? Number(d.max_power) * 2 : null,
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
            serialPresent: !!s.serialPresent,
            manufacturerString: s.manufacturerIndex ? "not read (Windows does not read it either)" : "none",
            wirelessGuess: s.wireless.guess,
            interfaces: s.interfaces.map((x) => ({ if: x.if, len: x.len, adv: x.adv, text: x.text, buttons: x.summary.buttons, xBits: x.summary.xBits, yBits: x.summary.yBits, vendor: x.summary.vendor })),
          }
        : null,
      raw: col && col.desc ? { dev: col.raw.dev, cfg: col.raw.cfg, rdesc: { ...col.raw.rdesc } } : null,
    };
  }

  // why a set is incomplete, for the page note
  const PROBLEM_TEXT = { limit: "불완전(상한 초과): 받을 수 있는 양을 넘은 줄은 버렸습니다", length: "불완전(길이 불일치): 디스크립터 바이트 수가 선언과 다르거나 len이 잘못되었습니다", format: "불완전(형식 오류): 규칙에 맞지 않는 줄·값은 버렸습니다", order: "일부 줄이 빠졌습니다", pending: "아직 다 받지 못했습니다" };

  return { LIMITS, PROBLEM_TEXT, MIN_SERIAL, collector, feed, hexBytes, normText, foldText, productIsSerial, utf16, bcdText, parseReport, rdescText, summary, FIELDS, fieldValues, forSession, WIRELESS_RE };
});
