// lib/VENDOR.md: every script the page serves (lib/*.js) has a SHA-256 entry that matches the file. The site sync
// copies only listed files with matching hashes, first-party ones included, so a new or changed lib/*.js without
// its entry must fail here (web-test CI job) and not on the site.
// Run: node --test web/benchmark/test/   — hashes: sha256sum web/benchmark/lib/*.js
import { test } from "node:test";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { readFileSync, readdirSync, existsSync } from "node:fs";

const lib = new URL("../lib/", import.meta.url);
const sha = (name) => createHash("sha256").update(readFileSync(new URL(name, lib))).digest("hex");

// | `file.js` | `<sha256>` | origin | license |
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

test("VENDOR.md lists every served lib/*.js with its current SHA-256, and nothing else", () => {
  const e = entries();
  const files = readdirSync(lib).filter((f) => /\.(m?js|cjs)$/.test(f)).sort();
  assert.ok(files.length > 0);
  const problems = [];
  for (const f of files) {
    const h = sha(f);
    if (!e.has(f)) problems.push(`missing entry: | \`${f}\` | \`${h}\` | first-party | |`);
    else if (e.get(f) !== h) problems.push(`hash mismatch: ${f} is ${h}, VENDOR.md says ${e.get(f)}`);
  }
  for (const f of e.keys()) if (!existsSync(new URL(f, lib))) problems.push(`entry without a file: ${f}`);
  for (const [f, h] of e) if (!/^[0-9a-f]{64}$/.test(h)) problems.push(`not a SHA-256: ${f} ${h}`);
  assert.deepEqual(problems, [], `lib/VENDOR.md is out of date:\n${problems.join("\n")}`);
});

test("every script the page loads is a listed lib/*.js", () => {
  const e = entries();
  const html = readFileSync(new URL("../index.html", import.meta.url), "utf8");
  const srcs = [...html.matchAll(/<script\b[^>]*\bsrc="([^"]+)"/g)].map((m) => m[1]);
  assert.ok(srcs.length > 0);
  for (const s of srcs) {
    const m = /^lib\/([a-z-]+\.js)$/.exec(s);
    if (m) assert.ok(e.has(m[1]), `${s} is not in lib/VENDOR.md`);
  }
  // the worker is loaded by URL from lib/heartbeat.js
  assert.ok(e.has("heartbeat-worker.js"));
});
