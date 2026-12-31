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
