// The 잇럽 site sync (itlubs-web scripts/benchmark-sync) rules, applied here to every served web/benchmark file so
// a rejection fails the web-test CI job before merge instead of on the site:
//   - no dynamic import: the word "import" followed by optional spaces and "(" anywhere, comments and strings included
//   - no \u or \x escape in a .js file, comments and strings included (use String.fromCharCode)
//   - no inline scripts or inline event handlers in HTML, every script a relative lib/*.js (or app.js)
//   - no external URLs (the one http://localhost literal in app.js is the allowed exception)
//   - no .mjs served
//   - lib/VENDOR.md lists every lib/*.js with its current SHA-256, first-party files included, and nothing else
// Served = everything under web/benchmark except the dev-only folders below (tests, e2e, tools, screenshots).
// Run: node --test web/benchmark/test/   — hashes: sha256sum web/benchmark/lib/*.js
import { test } from "node:test";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { readFileSync, readdirSync, existsSync, statSync } from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const root = fileURLToPath(new URL("../", import.meta.url));
const lib = new URL("../lib/", import.meta.url);
const NOT_SERVED = new Set(["test", "e2e", "tools", "screenshots", "node_modules"]);
const TEXT = /\.(html|js|css|md|json|txt|svg)$/;

function served(dir = root, rel = "") {
  const out = [];
  for (const name of readdirSync(dir).sort()) {
    const r = rel ? `${rel}/${name}` : name;
    const full = path.join(dir, name);
    if (statSync(full).isDirectory()) {
      if (!rel && NOT_SERVED.has(name)) continue;
      out.push(...served(full, r));
    } else out.push(r);
  }
  return out;
}
const files = served();
const read = (r) => readFileSync(path.join(root, r), "utf8");
// line numbers of every match, for a message that points at the place
function hits(text, re) {
  const out = [];
  text.split("\n").forEach((l, i) => {
    if (re.test(l)) out.push(`${i + 1}: ${l.trim().slice(0, 120)}`);
  });
  return out;
}

test("sync rules: the served set is what the page needs", () => {
  for (const f of ["index.html", "app.js", "app.css", "lib/VENDOR.md", "lib/motion.js", "lib/heartbeat-worker.js"]) assert.ok(files.includes(f), f);
  assert.deepEqual(files.filter((f) => !TEXT.test(f)), [], "only text files are served");
});

test("sync rules: no dynamic import — \"import\" is never followed by \"(\" in a served file", () => {
  const bad = [];
  for (const f of files) for (const h of hits(read(f), /\bimport\s*\(/)) bad.push(`${f}:${h}`);
  assert.deepEqual(bad, []);
});

test("sync rules: no \\u or \\x escapes in served .js (comments and strings too)", () => {
  const bad = [];
  for (const f of files.filter((f) => f.endsWith(".js"))) for (const h of hits(read(f), /\\[ux]/)) bad.push(`${f}:${h}`);
  assert.deepEqual(bad, []);
});

test("sync rules: no .mjs served; no inline scripts or handlers; scripts are relative and listed", () => {
  assert.deepEqual(files.filter((f) => /\.mjs$/.test(f)), []);
  const vendor = entries();
  for (const f of files.filter((f) => f.endsWith(".html"))) {
    const html = read(f);
    assert.doesNotMatch(html, /<script(?![^>]*\bsrc=)[^>]*>/i, `${f}: inline script`);
    assert.doesNotMatch(html, /\son[a-z]+\s*=/i, `${f}: inline handler`);
    for (const [, s] of html.matchAll(/<script\b[^>]*\bsrc="([^"]+)"/gi)) {
      assert.match(s, /^(app\.js|lib\/[a-z-]+\.js)$/, `${f}: script ${s}`);
      if (s.startsWith("lib/")) assert.ok(vendor.has(s.slice(4)), `${f}: ${s} is not in lib/VENDOR.md`);
    }
  }
});

test("sync rules: no external URLs (only the http://localhost literal in app.js)", () => {
  const bad = [];
  for (const f of files.filter((f) => f !== "lib/VENDOR.md")) {
    const text = read(f);
    text.split("\n").forEach((l, i) => {
      // every URL on the line; app.js may keep its http://localhost literal (a hint for running the page locally)
      const urls = l.match(/\b(https?|wss?|ftp):\/\/[^\s"'`)]*/gi) || [];
      for (const u of urls) if (!(f === "app.js" && /^http:\/\/localhost\b/.test(u))) bad.push(`${f}:${i + 1}: ${u}`);
    });
    for (const h of hits(text, /(src|href|action)\s*=\s*["']?\/\/|url\(\s*["']?\/\//i)) bad.push(`${f}:${h}`);
  }
  assert.deepEqual(bad, []);
  assert.equal((read("app.js").match(/http:\/\/localhost/g) || []).length, 1, "the http://localhost literal stays one");
});

// | `file.js` | `<sha256>` | origin | notes |
function entries() {
  const md = readFileSync(new URL("VENDOR.md", lib), "utf8");
  const out = new Map();
  for (const line of md.split(/\r?\n/)) {
    const m = /^\|\s*`([^`]+)`\s*\|\s*`([^`]*)`\s*\|/.exec(line);
    if (!m) continue;
    assert.ok(!out.has(m[1]), `VENDOR.md: ${m[1]} listed twice`);
    out.set(m[1], m[2]);
  }
  return out;
}
const sha = (name) => createHash("sha256").update(readFileSync(new URL(name, lib))).digest("hex");

test("sync rules: lib/VENDOR.md lists every served lib/*.js with its current SHA-256, and nothing else", () => {
  const e = entries();
  const libJs = readdirSync(lib).filter((f) => /\.(m?js|cjs)$/.test(f)).sort();
  assert.ok(libJs.length > 0);
  const problems = [];
  for (const f of libJs) {
    const h = sha(f);
    if (!e.has(f)) problems.push(`missing entry: | \`${f}\` | \`${h}\` | first-party | |`);
    else if (e.get(f) !== h) problems.push(`hash mismatch: ${f} is ${h}, VENDOR.md says ${e.get(f)}`);
  }
  for (const f of e.keys()) if (!existsSync(new URL(f, lib))) problems.push(`entry without a file: ${f}`);
  for (const [f, h] of e) if (!/^[0-9a-f]{64}$/.test(h)) problems.push(`not a SHA-256: ${f} ${h}`);
  assert.deepEqual(problems, [], `lib/VENDOR.md is out of date:\n${problems.join("\n")}`);
  assert.ok(e.has("heartbeat-worker.js"), "the worker (loaded by URL from lib/heartbeat.js) is listed");
});

// the rules themselves catch what the sync rejected (main b93842c)
test("sync rules: the patterns match the rejected lines and not their fixes", () => {
  assert.match(" *   export and import (same columns", /\bimport\s*\(/);
  assert.doesNotMatch(" *   export/import, same columns", /\bimport\s*\(/);
  assert.match('download(x, "text/csv", "\\uFEFF" + y)', /\\[ux]/);
  assert.doesNotMatch("String.fromCharCode(0xfeff) + y", /\\[ux]/);
  assert.match("a\\x41", /\\[ux]/);
});

// ------------------------------------------------------------ no spread arguments in calls
// f(...list) passes every element as a separate argument; past the engine's argument-count limit it throws RangeError.
// Two site reviews blocked a deploy on it: Math.min(...v) over motion samples (PR #36) and Math.max(...gaps) over a
// 100,000-click continuous run (itlubs-web PR #68 on 26eda68). Served code therefore never spreads into a call or
// `new`, bounded or not: write a loop (or concat for short lists). Array literals [...a], object spreads {...o},
// rest parameters (...args) => and destructuring [a, ...rest] = are fine. Nothing is allowlisted; if a case is ever
// truly bounded and a loop is worse, add it to ALLOWED as "file:line text" with a comment saying what bounds it.
const ALLOWED = new Set([]);

// blank out comments, strings, template-literal text and regex literals (same length, newlines kept), so the bracket
// scan below sees code only
function codeOnly(src) {
  const out = src.split("");
  const blank = (a, b) => {
    for (let k = a; k < b; k++) if (out[k] !== "\n") out[k] = " ";
  };
  const tmpl = []; // brace depth at each open ${ of a template literal
  let depth = 0, i = 0, prev = ""; // prev: last significant code char, for regex-vs-division
  const regexOk = () => prev === "" || /[(,=:[!&|?{};+\-*%<>~^]/.test(prev) || /\b(return|typeof|case|in|of|void|delete|throw)$/.test(src.slice(Math.max(0, i - 7), i).trimEnd());
  const templateText = () => {
    // at i: just after ` or after the } closing a ${ }; runs to the closing ` or the next ${
    const s = i;
    while (i < src.length) {
      if (src[i] === "\\") i += 2;
      else if (src[i] === "`") { blank(s, i); i++; prev = "`"; return; }
      else if (src[i] === "$" && src[i + 1] === "{") { blank(s, i); i += 2; tmpl.push(depth); depth++; prev = "{"; return; }
      else i++;
    }
    blank(s, i);
  };
  while (i < src.length) {
    const c = src[i], n = src[i + 1];
    if (c === "/" && n === "/") { const e = src.indexOf("\n", i); const end = e < 0 ? src.length : e; blank(i, end); i = end; }
    else if (c === "/" && n === "*") { const e = src.indexOf("*/", i + 2); const end = e < 0 ? src.length : e + 2; blank(i, end); i = end; }
    else if (c === '"' || c === "'") {
      let j = i + 1;
      while (j < src.length && src[j] !== c && src[j] !== "\n") j += src[j] === "\\" ? 2 : 1;
      blank(i + 1, j); i = j + 1; prev = c;
    } else if (c === "`") { i++; templateText(); }
    else if (c === "/" && regexOk()) {
      let j = i + 1, cls = false;
      while (j < src.length && src[j] !== "\n" && (cls || src[j] !== "/")) {
        if (src[j] === "\\") j++;
        else if (src[j] === "[") cls = true;
        else if (src[j] === "]") cls = false;
        j++;
      }
      blank(i + 1, j); i = j + 1; prev = "/";
    } else {
      if (c === "{") depth++;
      else if (c === "}") {
        depth--;
        if (tmpl.length && tmpl[tmpl.length - 1] === depth) { tmpl.pop(); out[i] = " "; i++; templateText(); continue; }
      }
      if (!/\s/.test(c)) prev = c;
      i++;
    }
  }
  return out.join("");
}

// every "..." whose innermost open bracket is the "(" of a call or new (not of a parameter list or a grouping)
function spreadArgs(src) {
  const code = codeOnly(src);
  const lines = src.split("\n");
  const lineOf = (k) => code.slice(0, k).split("\n").length;
  const out = [];
  for (const m of code.matchAll(/\.\.\./g)) {
    let k = m.index - 1, need = 0, open = -1;
    for (; k >= 0; k--) {
      const c = code[k];
      if (c === ")" || c === "]" || c === "}") need++;
      else if (c === "(" || c === "[" || c === "{") {
        if (need === 0) { open = k; break; }
        need--;
      }
    }
    if (open < 0 || code[open] !== "(") continue; // [...a], {...o}
    // the matching ")" — a parameter list if "=>" or "{" (function body) follows
    let d = 0, close = -1;
    for (let j = open; j < code.length; j++) {
      if (code[j] === "(") d++;
      else if (code[j] === ")" && --d === 0) { close = j; break; }
    }
    const after = code.slice(close + 1).trimStart();
    if (after.startsWith("=>") || after.startsWith("{")) continue;
    const before = code.slice(0, open).trimEnd();
    // a call: f(  obj.f(  f()(  a[i](  new X(  — not a grouping ( after an operator, comma, keyword or line start
    if (!/[\w$)\]]$/.test(before) || /\b(return|typeof|case|in|of|void|delete|throw|await|yield|if|while|for|switch|catch|function)$/.test(before)) continue;
    const ln = lineOf(m.index);
    out.push(`${ln}: ${lines[ln - 1].trim().slice(0, 120)}`);
  }
  return out;
}

test("no spread arguments: served .js never spreads into a call (f(...list) throws RangeError on long lists)", () => {
  const bad = [];
  for (const f of files.filter((f) => f.endsWith(".js"))) for (const h of spreadArgs(read(f))) if (!ALLOWED.has(`${f}:${h}`)) bad.push(`${f}:${h}`);
  assert.deepEqual(bad, [], `spread arguments (use a loop; see the comment above ALLOWED):\n${bad.join("\n")}`);
});

test("no spread arguments: the scan catches the rejected lines and passes what is fine", () => {
  const caught = [
    "const m = gaps.length ? Math.max(...gaps) : null;", // itlubs-web PR #68
    "const lo = Math.min(...v);", // PR #36
    "out.push(...stimMeta(session));",
    "ticks.push(...chunks.get(i));",
    "const s = String.fromCharCode(...bytes);",
    "const d = new Date(...parts);",
    "f(a, ...rest);",
    "obj.m(1)(...xs);",
    "a[0](...xs);",
    "const x = Math.max(\n  ...gaps\n);",
    "const t = `${Math.max(...gaps)} us`;",
  ];
  for (const s of caught) assert.equal(spreadArgs(s).length, 1, s);
  const fine = [
    "const a = [...gaps];",
    "const o = { ...base, x: 1 };",
    "const f = (...args) => args.length;",
    "function g(a, ...rest) { return rest; }",
    "const [cmd, ...args] = s.split(' ');",
    "const n = [x, ...ys].length;",
    "f([...a]);",
    "f({ ...o });",
    "// Math.max(...gaps) in a comment",
    "const s = 'Math.max(...gaps)';",
    "const t = `Math.max(...gaps)`;",
    "const r = /\\(\\.\\.\\./;",
    "return (...a) => a;",
    "const s = '...'; f(x);",
  ];
  for (const s of fine) assert.deepEqual(spreadArgs(s), [], s);
});
