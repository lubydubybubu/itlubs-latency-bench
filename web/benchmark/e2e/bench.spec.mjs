// End-to-end: web/benchmark driven in headless Chromium against the virtual board (lib/mock-board.js), both
// measurement modes: connect -> run -> results -> export. One test also drives the real Web Serial code path
// through a fake navigator.serial backed by the same mock board.
// Run from web/: npx playwright test   (SCREENSHOT_DIR=benchmark/screenshots also writes the PR screenshots)
import { test, expect } from "@playwright/test";
import { pathToFileURL } from "node:url";
import { readFileSync, mkdirSync } from "node:fs";
import path from "node:path";

const PAGE = pathToFileURL(path.resolve(import.meta.dirname, "../index.html")).href;
const shots = process.env.SCREENSHOT_DIR ? path.resolve(import.meta.dirname, "../..", process.env.SCREENSHOT_DIR) : null;

async function open(page, mockOptions = {}) {
  await page.addInitScript((o) => {
    window.BENCH_MOCK_OPTIONS = o;
  }, { seed: 42, ...mockOptions });
  const errors = [];
  page.on("pageerror", (e) => errors.push(e.message));
  page.on("console", (m) => m.type() === "error" && errors.push(m.text()));
  await page.goto(PAGE);
  return errors;
}

async function connectMock(page, fw = "0.11.3") {
  await page.check("#useMock");
  await page.click("#connectBtn");
  await expect(page.locator("#connPill")).toHaveText("가상 보드 연결됨");
  await expect(page.locator("#infoFw")).toHaveText(`itlubs-bench-${fw} · 지원`);
  await expect(page.locator("#infoDut")).toContainText("준비됨");
}

async function download(page, button) {
  const [dl] = await Promise.all([page.waitForEvent("download"), page.click(button)]);
  const file = await dl.path();
  return { name: dl.suggestedFilename(), text: readFileSync(file, "utf8") };
}

const csvBody = (text) => text.replace(/^﻿/, "").trim().split("\r\n").filter((l) => !l.startsWith("# "));

test("click/key mode: connect, run, stats, histogram, CSV and JSON export", async ({ page }) => {
  const errors = await open(page);
  await connectMock(page);
  await page.fill("#deviceName", "가상 유선 마우스");
  await page.fill("#clickInterval", "40");
  await page.fill("#clickHold", "15");
  await page.fill("#clickCount", "30");
  await expect(page.locator("#jp6Note")).toContainText("JP6");
  await expect(page.locator("#offsetNote")).toContainText("0.67 µs");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("30 / 30 회", { timeout: 15_000 });
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)");
  await expect(page.locator("#runState")).toContainText("준비됨");

  const sent = await page.evaluate(() => window.benchApp.t.board.sent);
  expect(sent).toEqual(expect.arrayContaining(["STATUS", "DUTPOLL BINTERVAL", "CLICKCH b1 gnd sense", "CLICKRUN 40 15 30"]));
  expect(sent.indexOf("CLICKCH b1 gnd sense")).toBeLessThan(sent.indexOf("CLICKRUN 40 15 30"));

  // 60 RES rows (press + release per cycle), stats per edge = rows without a flag
  await expect(page.locator("#sampleRows tr")).toHaveCount(60);
  const samples = await page.evaluate(() => window.benchApp.session.samples);
  for (const edge of ["press", "release"]) {
    const ok = samples.filter((s) => s.edge === edge && s.flag === 0).length;
    const card = page.locator(`.stat-card[data-series="${edge}"]`);
    await expect(card.locator('tr[data-stat="개수"] td').nth(1)).toHaveText(new RegExp(`^${ok}( \\(제외 \\d+\\))?$`));
    await expect(card.locator(".basis")).toHaveText("기준: 스위치 노드 엣지 (SENSE)");
    for (const k of ["최소", "평균", "중앙값", "p95", "p99", "최대", "표준편차"]) await expect(card.locator(`tr[data-stat="${k}"] td`).nth(1)).toHaveText(/\d.* µs$/);
  }
  await expect(page.locator("#histSeries button")).toHaveCount(2);
  await page.click('#histSeries button[data-series="release"]');
  await expect(page.locator('#histSeries button[data-series="release"]')).toHaveAttribute("aria-pressed", "true");
  await page.click('#histSeries button[data-series="press"]');

  await expect(page.locator("#dbSave")).toBeDisabled();
  await expect(page.locator("#dbNote")).toContainText("아직 연결되지 않았습니다");

  const csv = await download(page, "#exportCsv");
  expect(csv.name).toMatch(/^itlubs-h743_click_.+_virtual\.csv$/);
  expect(csv.text).toContain("# device_name,가상 유선 마우스");
  expect(csv.text).toContain("# firmware,0.11.3");
  expect(csv.text).toContain("# virtual_board,yes");
  expect(csv.text).toContain("# hold_ms,15");
  const rows = csvBody(csv.text);
  expect(rows[0]).toBe("index,edge,latency_us,flag,flag_text,basis,onset,onset_us,motion_us,total_us,drive,drive_us,target,stim,blk,iv_us,hold_us,phase_us,dt_us");
  expect(rows.length).toBe(61);
  const json = JSON.parse((await download(page, "#exportJson")).text);
  expect(json.samples.length).toBe(60);
  expect(json.settings).toMatchObject({ mode: "click", target: "b1", wiring: "gnd", onset: "sense", intervalMs: 40, holdMs: 15, count: 30 });
  expect(json.meta.device_name).toBe("가상 유선 마우스");
  expect(errors).toEqual([]);
});

test("sensor mode: connect, run, latency and MOTION stats, CSV and JSON export", async ({ page }) => {
  const errors = await open(page);
  await connectMock(page);
  await page.fill("#deviceName", "가상 센서 지그");
  await page.click("#tabSensor");
  await expect(page.locator("#sensorForm")).toBeVisible();
  await expect(page.locator("#solDuration")).toHaveAttribute("max", "498");
  await page.fill("#solInterval", "40");
  await page.fill("#solDuration", "15");
  await page.fill("#solCount", "30");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("30 / 30 회", { timeout: 15_000 });
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)");
  const sent = await page.evaluate(() => window.benchApp.t.board.sent);
  expect(sent).toContain("SOLRUN 40 15 30");
  await expect(page.locator("#sampleRows tr")).toHaveCount(30);
  await expect(page.locator('.stat-card[data-series="latency"] .basis')).toHaveText("기준: MOTION 엣지 (J13)");
  await expect(page.locator('.stat-card[data-series="motion"] tr[data-stat="개수"] td').nth(1)).toHaveText("30");
  const csv = await download(page, "#exportCsv");
  expect(csv.name).toMatch(/^itlubs-h743_sensor_.+_virtual\.csv$/);
  expect(csv.text).toContain("# mode,sensor (SOLRUN)");
  expect(csv.text).toContain("# duration_ms,15");
  expect(csvBody(csv.text).length).toBe(31);
  const json = JSON.parse((await download(page, "#exportJson")).text);
  expect(json.stats.motion.count).toBe(30);
  expect(json.samples.every((s) => s.motionUs > 0)).toBe(true);
  expect(errors).toEqual([]);
});

test("limits: the page never sends a solenoid or hold time beyond the firmware guard", async ({ page }) => {
  await open(page);
  await connectMock(page);
  await page.fill("#deviceName", "x");
  await page.click("#tabSensor");
  await page.fill("#solInterval", "1000");
  await page.fill("#solDuration", "499");
  await page.click("#startBtn");
  await expect(page.locator('.alert[data-key="run"]')).toContainText("최대 498 ms");
  await page.click("#tabClick");
  await page.fill("#clickInterval", "1000");
  await page.fill("#clickHold", "600");
  await page.click("#startBtn");
  await expect(page.locator('.alert[data-key="run"]')).toContainText("최대 498 ms");
  const sent = await page.evaluate(() => window.benchApp.t.board.sent);
  expect(sent.filter((l) => /^(SOLRUN|CLICKRUN|CLICKCH|EMOUT|EMRUN)/.test(l))).toEqual([]);
});

test("STOP mid-run waits for STOPPED; partial results still export", async ({ page }) => {
  await open(page);
  await connectMock(page);
  await page.fill("#deviceName", "stop test");
  await page.fill("#clickInterval", "50");
  await page.fill("#clickHold", "20");
  await page.fill("#clickCount", "1000");
  await page.click("#startBtn");
  await expect.poll(() => page.evaluate(() => window.benchApp.session?.samples.length || 0)).toBeGreaterThan(4);
  await page.click("#stopBtn");
  await expect(page.locator("#progressText")).toContainText("중지됨 (STOPPED)");
  await expect(page.locator("#startBtn")).toBeEnabled();
  const csv = await download(page, "#exportCsv");
  expect(csv.text).toContain("# end,stopped");
});

test("unsupported firmware: connect works, measuring is refused", async ({ page }) => {
  await open(page, { fw: "0.10.3" });
  await page.check("#useMock");
  await page.click("#connectBtn");
  await expect(page.locator('.alert[data-key="fw"]')).toContainText("0.10.3");
  await expect(page.locator("#infoFw")).toContainText("지원 안 함");
  await expect(page.locator("#startBtn")).toBeDisabled();
});

test("guard trip from the board is shown and blocks the next run", async ({ page }) => {
  await open(page);
  await connectMock(page);
  await page.evaluate(() => window.benchApp.t.board.tripGuard("max_on"));
  await expect(page.locator('.alert[data-key="guard"]')).toContainText("안전 가드 작동 (max_on)");
  await expect(page.locator("#infoGuard")).toContainText("래치됨");
  await expect(page.locator("#startBtn")).toBeDisabled();
});

test("Web Serial path: fake navigator.serial backed by the mock board", async ({ page }) => {
  await page.addInitScript(() => {
    const calls = (window.__serial = { filters: null, written: "", opened: null });
    const port = {
      getInfo: () => ({ usbVendorId: 0x1209, usbProductId: 0x0001 }),
      async open(opts) {
        calls.opened = opts;
        const board = new window.BenchMockBoard.MockBoard({ seed: 3 });
        const enc = new TextEncoder();
        let ctrl;
        this.readable = new ReadableStream({ start: (c) => (ctrl = c), cancel: () => board.close() });
        // the board's lines arrive in arbitrary chunks, like USB packets
        board.onLine = (l) => {
          const b = enc.encode(`${l}\r\n`);
          const cut = Math.max(1, b.length >> 1);
          ctrl.enqueue(b.slice(0, cut));
          ctrl.enqueue(b.slice(cut));
        };
        this.writable = new WritableStream({
          write: (chunk) => {
            const s = new TextDecoder().decode(chunk);
            calls.written += s;
            board.write(s);
          },
        });
      },
      async close() {},
    };
    Object.defineProperty(navigator, "serial", { value: { requestPort: async (o) => ((calls.filters = o.filters), port) } });
  });
  await page.goto(PAGE);
  await expect(page.locator("#useMock")).not.toBeChecked();
  await page.click("#connectBtn");
  await expect(page.locator("#connPill")).toHaveText("보드 연결됨");
  await expect(page.locator("#infoLink")).toHaveText("Web Serial · CONTROL CDC");
  await expect(page.locator("#infoFw")).toHaveText("itlubs-bench-0.11.3 · 지원");
  const serial = await page.evaluate(() => window.__serial);
  expect(serial.filters).toEqual([{ usbVendorId: 0x1209, usbProductId: 0x0001 }]);
  await page.fill("#deviceName", "serial path");
  await page.fill("#clickInterval", "40");
  await page.fill("#clickHold", "15");
  await page.fill("#clickCount", "5");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("5 / 5 회", { timeout: 10_000 });
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)");
  const written = await page.evaluate(() => window.__serial.written);
  expect(written).toContain("STATUS\r\nDUTPOLL BINTERVAL\r\nCLICKCH b1 gnd sense\r\nSTIM RAND 24 56 9 21\r\nCLICKRUN 40 15 5\r\n");
  await expect(page.locator("#sampleRows tr")).toHaveCount(10);
  await page.click("#disconnectBtn");
  await expect(page.locator("#connPill")).toHaveText("연결 안 됨");
});

// STOP path 1: STOP pressed while the page is still configuring (config reply delayed). Nothing of the start
// sequence may be sent after the STOP, and the page must end idle with the board confirmed stopped.
for (const mode of ["click", "sensor"]) {
  test(`STOP during configuration (${mode}): no run command after STOP`, async ({ page }) => {
    const tag = mode === "click" ? "CLICKCH" : "DUTPOLL";
    await open(page, { replyDelayMs: { [tag]: 800 } });
    await connectMock(page);
    await page.fill("#deviceName", "stop during config");
    if (mode === "sensor") await page.click("#tabSensor");
    await page.click("#startBtn");
    await expect(page.locator("#runState")).toHaveText("보드 설정 중…");
    await expect(page.locator("#stopBtn")).toBeEnabled();
    await page.click("#stopBtn");
    await expect(page.locator("#runState")).toContainText("준비됨");
    await page.waitForTimeout(2500); // past the delayed reply and the reply timeout
    const sent = await page.evaluate(() => window.benchApp.t.board.sent.filter((l) => l !== "STATUS"));
    const stopAt = sent.indexOf("STOP");
    expect(stopAt).toBeGreaterThan(-1);
    expect(sent.slice(stopAt + 1).filter((l) => /^(CLICKCH|CLICKRUN|SOLRUN|DUTPOLL|STIM)/.test(l))).toEqual([]);
    expect(sent.some((l) => /^(CLICKRUN|SOLRUN)/.test(l))).toBe(false);
    expect(await page.evaluate(() => window.benchApp.t.board.run)).toBeNull();
    await expect(page.locator("#stopBtn")).toBeEnabled();
    await expect(page.locator("#startBtn")).toBeEnabled();
  });
}

// STOP path 2a: the RUN reply is lost but the board runs anyway. The page must keep Stop available, send STOP
// on the reply timeout and only allow a new start once STOPPED confirms the board is idle.
test("missing RUN reply: page sends STOP on the timeout and resets", async ({ page }) => {
  await open(page, { dropReplies: ["RUN"], flagRate: 0 });
  await connectMock(page);
  await page.fill("#deviceName", "lost RUN");
  await page.fill("#clickCount", "1000");
  await page.click("#startBtn");
  await expect.poll(() => page.evaluate(() => !!window.benchApp.t.board.run)).toBe(true);
  await expect(page.locator("#stopBtn")).toBeEnabled();
  await expect(page.locator("#startBtn")).toBeDisabled();
  await expect(page.locator('.alert[data-key="run"]')).toContainText("STOP을 보냈습니다", { timeout: 5000 });
  await expect(page.locator("#runState")).toContainText("준비됨");
  const sent = await page.evaluate(() => window.benchApp.t.board.sent.filter((l) => l !== "STATUS"));
  expect(sent.indexOf("STOP")).toBeGreaterThan(sent.indexOf("CLICKRUN 100 40 1000"));
  expect(await page.evaluate(() => window.benchApp.t.board.run)).toBeNull();
  await expect(page.locator("#stopBtn")).toBeEnabled();
});

// STOP path 2b: the link drops mid-run (no chance to send STOP), the board keeps running; on reconnect the page
// sees STATE;run=1 and stops it before anything else.
test("reconnect mid-run: page finds the active run and stops it", async ({ page }) => {
  await open(page, { flagRate: 0 });
  await connectMock(page);
  await page.fill("#deviceName", "reconnect");
  await page.fill("#clickCount", "1000");
  await page.click("#startBtn");
  await expect.poll(() => page.evaluate(() => window.benchApp.session?.samples.length || 0)).toBeGreaterThan(2);
  await page.evaluate(() => window.benchApp.t.onGone(new Error("케이블 분리 (시험)")));
  await expect(page.locator("#connPill")).toHaveText("연결 안 됨");
  expect(await page.evaluate(() => !!window.benchApp.t)).toBe(false);
  await page.waitForTimeout(300);
  await page.click("#connectBtn");
  await expect(page.locator('.alert[data-key="reconnect"]')).toContainText("STOP을 보냈습니다");
  await expect(page.locator("#runState")).toContainText("준비됨");
  const sent = await page.evaluate(() => window.benchApp.t.board.sent.filter((l) => l !== "STATUS"));
  expect(sent.at(-1)).toBe("STOP");
  expect(await page.evaluate(() => window.benchApp.t.board.run)).toBeNull();
  await expect(page.locator("#startBtn")).toBeEnabled();
});

// A run the page did not start (or lost track of) shows up in STATE;run=1: Stop is offered, Start is blocked.
test("board running while the page is idle: Start blocked until STOPPED and a fresh STATUS", async ({ page }) => {
  await open(page, { flagRate: 0 });
  await connectMock(page);
  await page.fill("#deviceName", "foreign run");
  await expect(page.locator("#stopBtn")).toBeEnabled();
  await page.evaluate(() => window.benchApp.t.board.write("SOLRUN 100 50 1000\r\n"));
  await expect(page.locator('.alert[data-key="boardrun"]')).toContainText("보드가 측정 중입니다", { timeout: 5000 });
  await expect(page.locator("#stopBtn")).toBeEnabled();
  await expect(page.locator("#startBtn")).toBeDisabled();
  await page.click("#stopBtn");
  await expect(page.locator("#runState")).toContainText("준비됨");
  expect(await page.evaluate(() => window.benchApp.t.board.run)).toBeNull();
  await expect(page.locator("#startBtn")).toBeEnabled();
});

// Disconnect is one-way: re-review repro of a42da95. STOPPED is lost and a late DONE arrives while the page is
// disconnecting; that DONE must not re-enable Start (which let a new run survive teardown with Stop disabled).
test("late DONE during disconnect with lost STOPPED: Start never re-enables, no new run", async ({ page }) => {
  await open(page, { replyDelayMs: { DONE: 800 }, dropReplies: ["STOPPED"], flagRate: 0 });
  await connectMock(page);
  await page.fill("#deviceName", "disconnect race");
  await page.fill("#clickCount", "1");
  await page.click("#startBtn");
  await expect(page.locator("#runState")).toHaveText("측정 중…");
  await expect.poll(() => page.evaluate(() => window.benchApp.t.board.run)).toBeNull(); // board finished, DONE still in flight
  await page.click("#stopBtn");
  await page.click("#disconnectBtn");
  const states = [];
  const t0 = Date.now();
  while (Date.now() - t0 < 1800) {
    const st = await page.evaluate(() => ({ link: window.benchApp.link, start: document.getElementById("startBtn").disabled, stop: document.getElementById("stopBtn").disabled, connect: document.getElementById("connectBtn").disabled }));
    states.push(st);
    // try to start anyway (a click on a disabled button does nothing; start() itself must refuse too)
    await page.evaluate(() => document.getElementById("startBtn").click());
    await page.waitForTimeout(50);
  }
  expect(await page.evaluate(() => window.benchApp.log.some((l) => l.startsWith("DONE;")))).toBe(true); // the late DONE did arrive
  for (const st of states) {
    expect(st.start).toBe(true);
    if (st.link === "disconnecting") expect(st).toMatchObject({ stop: true, connect: true });
  }
  await expect(page.locator("#connPill")).toHaveText("연결 안 됨", { timeout: 5000 });
  await expect(page.locator("#startBtn")).toBeDisabled();
  const sent = await page.evaluate(() => window.benchApp.log.filter((l) => l.startsWith("> ")).map((l) => l.slice(2)).filter((l) => l !== "STATUS"));
  expect(sent.filter((l) => /^(CLICKRUN|SOLRUN)/.test(l))).toEqual(["CLICKRUN 100 40 1"]);
  expect(sent.at(-1)).toBe("STOP");
});

test("no board line can enable Start or leave the disconnecting state", async ({ page }) => {
  await open(page, { dropReplies: ["STOPPED"], flagRate: 0 });
  await connectMock(page);
  await page.fill("#deviceName", "disconnecting");
  await page.fill("#clickCount", "1000");
  await page.click("#startBtn");
  await expect(page.locator("#runState")).toHaveText("측정 중…");
  await page.click("#disconnectBtn");
  await expect(page.locator("#connPill")).toHaveText("연결 해제 중…");
  const lines = [
    "DONE;count=1;capture=board-host",
    "STATE;fw=itlubs-bench-0.11.0;tb_hz=200000000;ctl=3;run=0;drops=0;guard_latched=0;guard_crit_cyc=21;dut=configured;dut_vid=1209;dut_pid=7d00;dut_speed=full;dut_binterval=1;dut_period_us=1000;dut_lost=0;dut_resync=0",
    "RUN;mode=click;actuator=closer;interval_ms=100;duration_ms=40;count=1;target=b1;wiring=gnd;onset=sense;capture=board-host",
    "CLICKCH;target=b1;wiring=gnd;onset=sense",
    "RES;1,700,0;edge=press;onset=sense;onset_us=0.700;total_us=700.700;target=b1",
    "ERR;cmd=GUARD;reason=max_on;trips=1",
    "DUT;state=configured;vid=1209;pid=7d00;speed=full;ifaces=1;poll=binterval",
  ];
  for (const l of lines) {
    await page.evaluate((x) => window.benchApp.t.board.onLine(x), l);
    await page.waitForTimeout(20);
    const st = await page.evaluate(() => ({ link: window.benchApp.link, start: document.getElementById("startBtn").disabled, stop: document.getElementById("stopBtn").disabled, connect: document.getElementById("connectBtn").disabled, disconnect: document.getElementById("disconnectBtn").disabled }));
    expect(st, l).toEqual({ link: "disconnecting", start: true, stop: true, connect: true, disconnect: true });
  }
  // STOPPED answers the disconnect's STOP: the only way out is teardown to "off", never back to connected
  await page.evaluate(() => window.benchApp.t.board.onLine("STOPPED"));
  await expect(page.locator("#connPill")).toHaveText("연결 안 됨");
  expect(await page.evaluate(() => window.benchApp.link)).toBe("off");
  await expect(page.locator("#startBtn")).toBeDisabled();
  await expect(page.locator("#connectBtn")).toBeEnabled();
});

// Review of b72fd02: a delayed DONE from run one arrives during run two. Completions carry no run id; the
// page must not end run two on it, must keep Stop, keep Start blocked, and disconnect must still send STOP.
test("delayed DONE from run one during run two: ignored, Stop kept, Start blocked, disconnect sends STOP", async ({ page }) => {
  await open(page, { replyDelayMs: { DONE: 1000 }, flagRate: 0 });
  await connectMock(page);
  await page.fill("#deviceName", "late DONE");
  await page.fill("#clickCount", "1");
  await page.click("#startBtn");
  await expect.poll(() => page.evaluate(() => window.benchApp.t.board.sent.includes("CLICKRUN 100 40 1"))).toBe(true);
  await expect.poll(() => page.evaluate(() => window.benchApp.t.board.run)).toBeNull(); // run one done on the board
  await page.click("#stopBtn"); // before its DONE arrives
  await expect(page.locator("#runState")).toContainText("준비됨"); // STOPPED, then a fresh STATUS run=0
  await page.fill("#clickCount", "1000");
  await page.click("#startBtn");
  await expect(page.locator("#runState")).toHaveText("측정 중…");
  // the late DONE;count=1 of run one arrives during run two
  await expect.poll(() => page.evaluate(() => window.benchApp.log.some((l) => l.startsWith("DONE;count=1"))), { timeout: 3000 }).toBe(true);
  await page.waitForTimeout(300);
  expect(await page.evaluate(() => !!window.benchApp.t.board.run)).toBe(true);
  await expect(page.locator("#runState")).toHaveText("측정 중…");
  await expect(page.locator("#stopBtn")).toBeEnabled();
  await expect(page.locator("#startBtn")).toBeDisabled();
  const before = await page.evaluate(() => window.benchApp.t.board.sent.filter((l) => l === "STOP").length);
  const board = await page.evaluateHandle(() => window.benchApp.t.board);
  await page.click("#disconnectBtn");
  await expect(page.locator("#connPill")).toHaveText("연결 안 됨");
  expect(await board.evaluate((b) => b.sent.filter((l) => l === "STOP").length)).toBe(before + 1);
  expect(await board.evaluate((b) => b.run)).toBeNull();
});

// Invariant: Stop is enabled in every connected state (idle, configuring, running, stopping, unconfirmed), and
// an unsolicited DONE or STATE never enables Start.
test("Stop is enabled in every connected state; unsolicited DONE/STATE never enable Start", async ({ page }) => {
  await open(page, { replyDelayMs: { CLICKCH: 600 }, dropReplies: [], flagRate: 0 });
  await connectMock(page);
  await page.fill("#deviceName", "stop everywhere");
  const seen = new Set();
  const check = async () => {
    const st = await page.evaluate(() => ({ link: window.benchApp.link, phase: window.benchApp.phase, stop: document.getElementById("stopBtn").disabled }));
    if (st.link === "connected") {
      expect(st.stop, st.phase).toBe(false);
      seen.add(st.phase);
    }
  };
  await check(); // idle
  await page.fill("#clickCount", "1000");
  await page.click("#startBtn");
  await check(); // configuring (CLICKCH reply delayed)
  await expect(page.locator("#runState")).toHaveText("측정 중…");
  await check(); // running
  // stopping, then unconfirmed: STOPPED lost for this STOP
  await page.evaluate(() => (window.benchApp.t.board.o.dropReplies = ["STOPPED"]));
  await page.click("#stopBtn");
  await check();
  await expect(page.locator("#runState")).toContainText("STOP 확인 없음", { timeout: 4000 });
  await check();
  expect([...seen].sort()).toEqual(["configuring", "idle", "running", "stopping", "unconfirmed"]);
  // unsolicited lines: nothing was asked, so nothing may enable Start
  // (one synchronous block, so no STATUS poll can interleave; a reply to a real query would be legitimate)
  // act right after a STATUS poll went out, so the next one is ~2 s away
  const polls = await page.evaluate(() => window.benchApp.t.board.sent.filter((l) => l === "STATUS").length);
  await expect.poll(() => page.evaluate(() => window.benchApp.t.board.sent.filter((l) => l === "STATUS").length), { intervals: [20] }).toBeGreaterThan(polls);
  await page.waitForTimeout(100); // its STATE reply has been handled
  const r = await page.evaluate(() => {
    const app = window.benchApp;
    app.idleOk = false;
    app.statusQ.length = 0;
    const b = app.t.board;
    b.onLine("DONE;count=1000;capture=board-host");
    const afterDone = { idleOk: app.idleOk, start: document.getElementById("startBtn").disabled, stop: document.getElementById("stopBtn").disabled };
    app.statusQ.length = 0; // drop the STATUS the DONE just queued: this STATE does not answer it
    b.onLine("STATE;fw=itlubs-bench-0.11.0;tb_hz=200000000;ctl=3;run=0;drops=0;guard_latched=0;guard_crit_cyc=21;dut=configured;dut_vid=1209;dut_pid=7d00;dut_speed=full;dut_binterval=1;dut_period_us=1000;dut_lost=0;dut_resync=0");
    return { afterDone, afterState: { idleOk: app.idleOk, start: document.getElementById("startBtn").disabled, stop: document.getElementById("stopBtn").disabled } };
  });
  expect(r.afterDone).toEqual({ idleOk: false, start: true, stop: false });
  expect(r.afterState).toEqual({ idleOk: false, start: true, stop: false });
});

const csvMeta = (text) =>
  Object.fromEntries(
    text
      .replace(/^\uFEFF/, "")
      .split("\r\n")
      .filter((l) => l.startsWith("# "))
      .map((l) => {
        const i = l.indexOf(",");
        return [l.slice(2, i), l.slice(i + 1)];
      }),
  );
const r3 = (v) => Math.round(v * 1000) / 1000;

test("stand-alone polling rate (8 kHz virtual mouse): mean-based Hz with std and spread, exported with the next run", async ({ page }) => {
  const errors = await open(page, { dutSpeed: "high", dutBinterval: 1, dutPeriodUs: 125 });
  await connectMock(page);
  const panel = page.locator("#pollPanel");
  await expect(panel.locator('[data-poll="note"]')).toContainText("아직 실측하지 않았습니다");
  await expect(panel.locator('[data-poll="hz"]')).toHaveText("—");
  await expect(page.locator("#pollBtn")).toBeEnabled();
  await page.click("#pollBtn");
  await expect(page.locator("#runState")).toContainText("리포트 간격 측정 중");
  await expect(page.locator("#startBtn")).toBeDisabled();
  await expect(page.locator("#pollBtn")).toBeDisabled();
  await expect(page.locator("#stopBtn")).toBeEnabled();
  await expect(panel.locator('[data-poll="hz"]')).toHaveText(/^7,9\d\d\.\d Hz$/, { timeout: 10_000 });
  await expect(page.locator("#runState")).toContainText("준비됨");
  const a = await page.evaluate(() => window.benchApp.poll.analysis);
  expect(a.ok).toBe(true);
  expect(a.hz).toBeCloseTo(1e6 / a.meanUs, 9);
  expect(a.medianHz).toBeGreaterThan(7990);
  await expect(panel.locator('[data-poll="spread"]')).toContainText(`표준편차 ${a.stdUs.toLocaleString("ko-KR", { minimumFractionDigits: 3, maximumFractionDigits: 3 })} µs`);
  await expect(panel.locator('[data-poll="spread"]')).toHaveText(/→ ±[\d.,]+ Hz \([\d,]+–[\d,]+ Hz\)$/);
  await expect(panel.locator('tr[data-poll="median"]')).toContainText("8,000 Hz");
  await expect(panel.locator('tr[data-poll="off"]')).toContainText("1.5× 중앙값");
  await expect(panel.locator('[data-poll="note"]')).toHaveText("참고: 디스크립터 선언값 8,000 Hz (high-speed, bInterval 1). 실제 값이 아닙니다.");
  await expect(panel.locator(".basis")).toContainText("단독 측정");
  const sent = await page.evaluate(() => window.benchApp.t.board.sent);
  expect(sent).toContain("POLLRATE 4000");
  expect(sent).not.toContain("POLLRATE OFF"); // full capture: the board printed it by itself

  // the next latency run exports it
  await page.fill("#deviceName", "가상 8k 마우스");
  await page.fill("#clickInterval", "20");
  await page.fill("#clickHold", "8");
  await page.fill("#clickCount", "5");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  await expect(panel.locator('[data-poll="hz"]')).toHaveText(/^7,9\d\d\.\d Hz$/);
  const meta = csvMeta((await download(page, "#exportCsv")).text);
  expect(Number(meta.poll_measured_hz)).toBe(r3(a.hz));
  expect(Number(meta.poll_interval_mean_us)).toBe(r3(a.meanUs));
  expect(Number(meta.poll_interval_std_us)).toBe(r3(a.stdUs));
  expect(Number(meta.poll_hz_spread)).toBe(r3(a.hzSpread));
  expect(meta.poll_source).toBe("standalone");
  expect(meta.poll_declared_hz).toBe("8000");
  expect(meta.poll_intervals_used).toBe(String(a.used));
  const json = JSON.parse((await download(page, "#exportJson")).text);
  expect(json.polling.analysis.hz).toBe(a.hz);
  expect(json.polling.analysis.stdUs).toBe(a.stdUs);
  expect(json.polling.intervalsUs.length).toBe(4000);
  expect(errors).toEqual([]);
});

test("sensor mode records the polling rate while the solenoid moves the sensor (idle gaps between pushes left out)", async ({ page }) => {
  const errors = await open(page, { flagRate: 0 });
  await connectMock(page);
  await page.fill("#deviceName", "가상 센서 지그");
  await page.click("#tabSensor");
  await expect(page.locator("#solPollrate")).toBeChecked();
  await page.fill("#solInterval", "40");
  await page.fill("#solDuration", "15");
  await page.fill("#solCount", "30");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  const panel = page.locator("#pollPanel");
  await expect(panel.locator('[data-poll="hz"]')).toHaveText(/^9\d\d\.\d Hz$/, { timeout: 10_000 });
  await expect(panel.locator(".basis")).toContainText("센서 측정 중");
  await expect(panel.locator('tr[data-poll="used"]')).toContainText("멈춘 구간 29개 제외");
  const sent = await page.evaluate(() => window.benchApp.t.board.sent);
  expect(sent.indexOf("POLLRATE 4000")).toBeGreaterThan(-1);
  expect(sent.indexOf("POLLRATE 4000")).toBeLessThan(sent.indexOf("SOLRUN 40 15 30"));
  expect(sent.indexOf("POLLRATE OFF")).toBeGreaterThan(sent.indexOf("SOLRUN 40 15 30")); // not full: OFF after DONE
  const json = JSON.parse((await download(page, "#exportJson")).text);
  expect(json.polling.source).toBe("sensor-run");
  expect(json.polling.analysis.ok).toBe(true);
  expect(json.polling.analysis.idleGaps).toBe(29);
  expect(json.settings.pollN).toBe(4000);
  expect(json.meta.poll_measured_hz).toBe(r3(json.polling.analysis.hz));
  expect(errors).toEqual([]);
});

test("firmware 0.11.0: still accepted, measured polling rate unavailable (declared value as a note only)", async ({ page }) => {
  const errors = await open(page, { fw: "0.11.0" });
  await connectMock(page, "0.11.0");
  await expect(page.locator("#runState")).toContainText("준비됨");
  await expect(page.locator("#pollBtn")).toBeDisabled();
  const panel = page.locator("#pollPanel");
  await expect(panel.locator('[data-poll="hz"]')).toHaveText("—");
  await expect(panel.locator('[data-poll="note"]')).toContainText("펌웨어 0.11.0에는 POLLRATE가 없어 실측 폴링레이트를 낼 수 없습니다");
  await expect(panel.locator('[data-poll="note"]')).toContainText("디스크립터 선언값 1,000 Hz");
  await page.fill("#deviceName", "구 펌웨어");
  await page.click("#tabSensor");
  await page.fill("#solInterval", "40");
  await page.fill("#solDuration", "15");
  await page.fill("#solCount", "5");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  const sent = await page.evaluate(() => window.benchApp.t.board.sent);
  expect(sent.some((l) => l.startsWith("POLLRATE"))).toBe(false);
  expect(sent).toContain("SOLRUN 40 15 5");
  const csv = (await download(page, "#exportCsv")).text;
  const meta = csvMeta(csv);
  expect(meta.poll_measured_hz).toBe("");
  expect(meta.poll_note).toContain("펌웨어 0.11.0에는 POLLRATE가 없어");
  expect(meta.poll_declared_hz).toBe("1000");
  expect(errors).toEqual([]);
});

test("STOP during a stand-alone polling capture: STOPPED, capture discarded, Start back", async ({ page }) => {
  const errors = await open(page, { pollStandaloneMs: 5000 });
  await connectMock(page);
  await page.click("#pollBtn");
  await expect(page.locator("#runState")).toContainText("리포트 간격 측정 중");
  await page.waitForTimeout(500);
  await page.click("#stopBtn");
  await expect(page.locator("#runState")).toContainText("준비됨", { timeout: 5_000 });
  const r = await page.evaluate(() => ({ pr: window.benchApp.t.board.pr, poll: window.benchApp.poll, cap: window.benchApp.pollCap, sent: window.benchApp.t.board.sent }));
  expect(r.pr).toBeNull();
  expect(r.poll).toBeNull();
  expect(r.cap).toBeNull();
  expect(r.sent.slice(r.sent.indexOf("STOP"))).not.toContain("POLLRATE OFF");
  await expect(page.locator("#startBtn")).toBeEnabled();
  await expect(page.locator("#pollBtn")).toBeEnabled();
  await page.waitForTimeout(5_500); // the board's capture would have finished by now: nothing arrives
  await expect(page.locator('#pollPanel [data-poll="hz"]')).toHaveText("—");
  expect(errors).toEqual([]);
});

test("reconnect to a 0.11.0 board: the previous polling rate is gone from the panel and from new exports", async ({ page }) => {
  const errors = await open(page);
  await connectMock(page);
  await page.click("#pollBtn");
  await expect(page.locator('#pollPanel [data-poll="hz"]')).toHaveText(/^9\d\d\.\d Hz$/, { timeout: 10_000 });
  await page.evaluate(() => (window.__board = window.benchApp.t.board));
  await page.click("#disconnectBtn");
  await expect(page.locator("#connPill")).toHaveText("연결 안 됨");
  await page.evaluate(() => (window.__board.o.fw = "0.11.0")); // same VID/PID, older firmware
  await page.click("#connectBtn");
  await expect(page.locator("#infoFw")).toHaveText("itlubs-bench-0.11.0 · 지원");
  await expect(page.locator("#pollBtn")).toBeDisabled();
  const panel = page.locator("#pollPanel");
  await expect(panel.locator('[data-poll="hz"]')).toHaveText("—");
  await expect(panel.locator('[data-poll="note"]')).toContainText("펌웨어 0.11.0에는 POLLRATE가 없어");
  expect(await page.evaluate(() => window.benchApp.poll)).toBeNull();
  await page.fill("#deviceName", "재연결");
  await page.click("#tabSensor");
  await page.fill("#solInterval", "40");
  await page.fill("#solDuration", "15");
  await page.fill("#solCount", "5");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  await expect(panel.locator('[data-poll="hz"]')).toHaveText("—");
  const meta = csvMeta((await download(page, "#exportCsv")).text);
  expect(meta.poll_measured_hz).toBe("");
  expect(meta.poll_interval_mean_us).toBe("");
  expect(meta.poll_note).toContain("0.11.0에는 POLLRATE가 없어");
  const json = JSON.parse((await download(page, "#exportJson")).text);
  expect(json.polling.analysis).toBeNull();
  expect(json.meta.poll_measured_hz).toBe("");
  expect(errors).toEqual([]);
});

test("a fresh stand-alone measurement wins on screen over a sensor run's; the saved sensor export stays as it was", async ({ page }) => {
  const errors = await open(page, { flagRate: 0 });
  await connectMock(page);
  await page.fill("#deviceName", "두 번 측정");
  await page.click("#tabSensor");
  await page.fill("#solInterval", "40");
  await page.fill("#solDuration", "15");
  await page.fill("#solCount", "30");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  const panel = page.locator("#pollPanel");
  await expect(panel.locator(".basis")).toContainText("센서 측정 중", { timeout: 10_000 });
  await expect(panel.locator('[data-poll="hz"]')).toHaveText(/^9\d\d\.\d Hz$/);
  const before = JSON.parse((await download(page, "#exportJson")).text).polling;
  expect(before.source).toBe("sensor-run");
  // the mouse is switched to 8 kHz (same device), then measured stand-alone
  await page.evaluate(() => (window.benchApp.t.board.o.dutPeriodUs = 125));
  await page.click("#pollBtn");
  await expect(panel.locator('[data-poll="hz"]')).toHaveText(/^7,9\d\d\.\d Hz$/, { timeout: 10_000 });
  await expect(panel.locator(".basis")).toContainText("단독 측정");
  const after = JSON.parse((await download(page, "#exportJson")).text).polling;
  expect(after).toEqual(before);
  const meta = csvMeta((await download(page, "#exportCsv")).text);
  expect(meta.poll_source).toBe("sensor-run");
  expect(Number(meta.poll_measured_hz)).toBe(r3(before.analysis.hz));
  expect(errors).toEqual([]);
});

const EFF_NOTE = "지연 표준편차로 추정한 값이며, 스위치 디바운스·센서 프레임 등 다른 흔들림이 섞이면 실제보다 낮게 나옴.";
const koHz = (v) => `${v.toLocaleString("ko-KR", { minimumFractionDigits: 1, maximumFractionDigits: 1 })} Hz`;

test("실 폴링레이트 from the click/key latencies (1 kHz virtual mouse): press and release cards, CSV and JSON", async ({ page }) => {
  const errors = await open(page, { flagRate: 0 });
  await connectMock(page);
  await page.fill("#deviceName", "가상 1k 마우스");
  await page.fill("#clickInterval", "20");
  await page.fill("#clickHold", "8");
  await page.fill("#clickCount", "80");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  const samples = await page.evaluate(() => window.benchApp.session.samples);
  const meta = csvMeta((await download(page, "#exportCsv")).text);
  for (const edge of ["press", "release"]) {
    const v = samples.filter((x) => x.edge === edge && x.flag === 0).map((x) => x.latencyUs);
    const n = v.length;
    const mean = v.reduce((a, b) => a + b, 0) / n;
    const std = Math.sqrt(v.reduce((a, b) => a + (b - mean) ** 2, 0) / (n - 1));
    const hz = 1e6 / (Math.sqrt(12) * std);
    expect(hz).toBeGreaterThan(850);
    expect(hz).toBeLessThan(1150);
    const eff = page.locator(`.stat-card[data-series="${edge}"] .eff`);
    await expect(eff.locator('[data-eff="hz"]')).toHaveText(koHz(hz));
    await expect(eff.locator('[data-eff="detail"]')).toContainText("T_eff = √12·σ");
    await expect(eff.locator('[data-eff="detail"]')).toContainText(`표준편차 ${std.toLocaleString("ko-KR", { minimumFractionDigits: 1, maximumFractionDigits: 1 })} µs`);
    await expect(eff.locator('[data-eff="range"]')).toHaveText(/^범위 기준 \(p1–p99 [\d,.]+ µs\): [\d,]+ Hz$/);
    await expect(eff.locator('[data-eff="note"]')).toHaveText(EFF_NOTE);
    expect(Number(meta[`${edge}_eff_poll_hz`])).toBe(r3(hz));
    expect(Number(meta[`${edge}_t_eff_us`])).toBeCloseTo(Math.sqrt(12) * std, 2);
    expect(Number(meta[`${edge}_mean_us`])).toBeCloseTo(mean, 2);
    expect(Number(meta[`${edge}_eff_poll_range_hz`])).toBeGreaterThan(800);
  }
  // the report-interval panel stays, labelled as the secondary measurement
  await expect(page.locator(".poll-card h3")).toHaveText("리포트 간격 측정 (참고)");
  await expect(page.locator("#pollBtn")).toHaveText("리포트 간격 측정");
  const json = JSON.parse((await download(page, "#exportJson")).text);
  expect(json.stats.press.effPolling.ok).toBe(true);
  expect(json.stats.press.effPolling.hz).toBeCloseTo(1e6 / (Math.sqrt(12) * json.stats.press.std), 6);
  expect(errors).toEqual([]);
});

test("실 폴링레이트 from the sensor latencies (8 kHz virtual mouse); too few samples -> 표본 부족", async ({ page }) => {
  const errors = await open(page, { flagRate: 0, dutSpeed: "high", dutBinterval: 1, dutPeriodUs: 125 });
  await connectMock(page);
  await page.fill("#deviceName", "가상 8k 센서");
  await page.click("#tabSensor");
  await page.uncheck("#solPollrate");
  await page.fill("#solInterval", "20");
  await page.fill("#solDuration", "8");
  await page.fill("#solCount", "100");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  const card = page.locator('.stat-card[data-series="latency"]');
  await expect(card.locator('[data-eff="hz"]')).toHaveText(/^[78],\d{3}\.\d Hz$/);
  await expect(card.locator('[data-eff="note"]')).toHaveText(EFF_NOTE);
  await expect(page.locator('.stat-card[data-series="motion"] .eff')).toHaveCount(0);
  const json = JSON.parse((await download(page, "#exportJson")).text);
  const e = json.stats.latency.effPolling;
  expect(e.count).toBe(100);
  expect(e.hz).toBeGreaterThan(7200);
  expect(e.hz).toBeLessThan(8800);
  await expect(card.locator('[data-eff="hz"]')).toHaveText(koHz(e.hz));
  expect(json.meta.latency_eff_poll_hz).toBe(r3(e.hz));
  expect(json.meta.latency_t_eff_us).toBe(r3(e.tEffUs));

  await page.fill("#solCount", "10");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("10 / 10 회", { timeout: 15_000 });
  await expect(card.locator('[data-eff="hz"]')).toHaveText("표본 부족");
  await expect(card.locator('[data-eff="detail"]')).toHaveText("유효 표본 10개 (30개 이상 필요)");
  expect(errors).toEqual([]);
});

// ---------------------------------------------------------------- usability (step flow, dock, settings, messages)

const stepState = (page, key) => page.locator(`#steps li[data-step="${key}"]`);

test("step flow and status bar follow connect, DUT, name, run and results; disabled controls say why", async ({ page }) => {
  const errors = await open(page);
  await page.evaluate(() => localStorage.clear());
  await expect(stepState(page, "connect")).toHaveAttribute("data-state", "current");
  await expect(page.locator("#chipFw")).toHaveAttribute("data-kind", "off");
  await expect(page.locator("#startBtn")).toBeDisabled();
  await expect(page.locator("#startBtn")).toHaveAttribute("title", "보드를 연결하세요.");
  await expect(page.locator("#exportCsv")).toHaveAttribute("title", "측정 결과가 생기면 저장할 수 있습니다.");
  // result cards keep their shape before the first run (placeholder press / release cards)
  await expect(page.locator("#stats .stat-card")).toHaveCount(2);
  await expect(page.locator('#stats .stat-card[data-series="press"] [data-eff="hz"]')).toHaveText("—");
  await page.fill("#deviceName", "");
  await connectMock(page);
  await expect(page.locator("#chipFw")).toHaveAttribute("data-kind", "ok");
  await expect(page.locator("#chipFw")).toContainText("0.11.3");
  await expect(page.locator("#chipDut")).toHaveAttribute("data-kind", "ok");
  await expect(page.locator("#chipDut")).toContainText("1209:");
  await expect(page.locator("#chipGuard")).toContainText("정상");
  await expect(stepState(page, "connect")).toHaveAttribute("data-state", "done");
  await expect(stepState(page, "dut")).toHaveAttribute("data-state", "done");
  await expect(stepState(page, "setup")).toHaveAttribute("data-state", "current");
  await expect(page.locator("#setupCard")).toHaveAttribute("data-current", "true");
  // Start without a name: inline hint on the field, nothing sent
  await page.click("#startBtn");
  await expect(page.locator("#deviceName")).toHaveAttribute("aria-invalid", "true");
  await expect(page.locator("#deviceNameHint")).toHaveText("측정 기기 이름을 입력하세요.");
  await expect(page.locator('.alert[data-key="run"]')).toContainText("측정 기기 이름");
  await page.fill("#deviceName", "단계 시험");
  await expect(page.locator("#deviceName")).not.toHaveAttribute("aria-invalid", "true");
  await expect(page.locator('.alert[data-key="run"]')).toHaveCount(0);
  await expect(stepState(page, "run")).toHaveAttribute("data-state", "current");
  await page.fill("#clickInterval", "40");
  await page.fill("#clickHold", "15");
  await page.fill("#clickCount", "40");
  await page.click("#startBtn");
  await expect(page.locator("#lockHint")).toBeVisible();
  await expect(page.locator("#exportCsv")).toHaveAttribute("title", /측정이 끝나거나 정지한 뒤/);
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  await expect(page.locator("#lockHint")).toBeHidden();
  await expect(stepState(page, "result")).toHaveAttribute("data-state", "current");
  await expect(stepState(page, "run")).toHaveAttribute("data-state", "done");
  await expect(page.locator("#progressTime")).toHaveText(/^걸린 시간 \d+:\d\d$/);
  await expect(page.locator("#progress")).toHaveAttribute("aria-valuenow", "100");
  // the key numbers lead the card and agree with the export
  const json = JSON.parse((await download(page, "#exportJson")).text);
  const ko1 = (v) => `${v.toLocaleString("ko-KR", { minimumFractionDigits: 1, maximumFractionDigits: 1 })} µs`;
  for (const edge of ["press", "release"]) {
    const card = page.locator(`.stat-card[data-series="${edge}"]`);
    await expect(card.locator('[data-key="mean"]')).toHaveText(ko1(json.stats[edge].mean));
    await expect(card.locator('[data-key="std"]')).toHaveText(ko1(json.stats[edge].std));
    // details (min, p95, ...) sit behind an expander that stays open across re-renders
    const more = card.locator('details[data-open^="stats-"]');
    await expect(more.locator('tr[data-stat="p95"]')).toBeHidden();
    await more.locator("summary").click();
    await expect(more.locator('tr[data-stat="p95"]')).toBeVisible();
  }
  await page.click('#histSeries button[data-series="release"]'); // re-renders the cards
  await expect(page.locator('.stat-card[data-series="press"] tr[data-stat="p95"]')).toBeVisible();
  // resizing redraws only the histogram: the cards (and an expander being read) stay as they are
  const cardEl = await page.locator('.stat-card[data-series="press"]').elementHandle();
  await page.setViewportSize({ width: 1000, height: 900 });
  await page.evaluate(() => new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r))));
  expect(await cardEl.evaluate((el) => el.isConnected)).toBe(true);
  await expect(page.locator("#hist")).toHaveAttribute("aria-label", /뗌 \(release\) 지연 히스토그램: 유효 표본 \d+개, 평균/);
  // step buttons jump to their section
  await page.click('#steps li[data-step="connect"] button');
  await expect(page.locator("#connTitle")).toBeFocused();
  expect(errors).toEqual([]);
});

test("run dock: Stop stays on screen anywhere on the page, shows elapsed and ETA, and Esc stops the run", async ({ page }) => {
  await page.setViewportSize({ width: 1280, height: 720 });
  const errors = await open(page);
  await connectMock(page);
  await page.fill("#deviceName", "dock");
  await page.fill("#clickInterval", "50");
  await page.fill("#clickHold", "20");
  await expect(page.locator("#clickEst")).toHaveText("예상 소요 약 0:51 (평균 주기 약 50 ms × 1010회)");
  await page.click("#startBtn");
  await expect(page.locator("#runState")).toHaveText("측정 중…");
  await expect(page.locator("#runDock")).toHaveAttribute("data-busy", "true");
  for (const where of ["top", "bottom"]) {
    await page.evaluate((w) => window.scrollTo(0, w === "top" ? 0 : document.body.scrollHeight), where);
    await expect(page.locator("#stopBtn")).toBeInViewport();
    await expect(page.locator("#stopBtn")).toBeEnabled();
  }
  await expect(page.locator("#progressTime")).toHaveText(/^경과 \d+:\d\d · 남은 시간 약 \d+:\d\d · \d+%$/);
  await page.locator("#deviceName").evaluate((el) => el.blur());
  await page.keyboard.press("Escape");
  await expect(page.locator("#progressText")).toContainText("중지됨 (STOPPED)");
  await expect(page.locator("#runState")).toContainText("준비됨");
  const sent = await page.evaluate(() => window.benchApp.t.board.sent);
  expect(sent.filter((l) => l === "STOP").length).toBeGreaterThanOrEqual(1);
  // Esc on an idle connected page behaves like the (enabled) Stop button: one harmless STOP, no run command
  const stops = sent.filter((l) => l === "STOP").length;
  await page.keyboard.press("Escape");
  await expect.poll(() => page.evaluate(() => window.benchApp.t.board.sent.filter((l) => l === "STOP").length)).toBe(stops + 1);
  await expect(page.locator("#runState")).toContainText("준비됨");
  const runs = await page.evaluate(() => window.benchApp.t.board.sent.filter((l) => /^(CLICKRUN|SOLRUN)/.test(l)).length);
  expect(runs).toBe(1);
  expect(errors).toEqual([]);
});

// Review of 10af883: a held Enter on the 측정 step moved focus to Start and the key repeat started a run.
test("keyboard: a held Enter on the 측정 step focuses the dock heading and never starts a run", async ({ page }) => {
  const errors = await open(page, { flagRate: 0 });
  await connectMock(page);
  await page.fill("#deviceName", "held enter");
  await expect(page.locator("#startBtn")).toBeEnabled();
  await page.locator('#steps li[data-step="run"] button').focus();
  await page.keyboard.down("Enter");
  await page.waitForTimeout(500);
  await page.keyboard.down("Enter"); // key repeat (Playwright marks a second down of a held key as repeat)
  await page.keyboard.up("Enter");
  await page.waitForTimeout(300);
  await expect(page.locator("#runTitle")).toBeFocused();
  const sent = await page.evaluate(() => window.benchApp.t.board.sent);
  expect(sent.filter((l) => /^(CLICKRUN|SOLRUN)/.test(l))).toEqual([]);
  await expect(page.locator("#runState")).toContainText("준비됨");
  // Tab from the heading reaches Start, and a separate press starts the run
  await page.locator("#runTitle").focus();
  await page.keyboard.press("Tab");
  await expect(page.locator("#startBtn")).toBeFocused();
  await page.keyboard.press("Enter");
  await expect.poll(() => page.evaluate(() => window.benchApp.t.board.sent.filter((l) => /^(CLICKRUN|SOLRUN)/.test(l)).length)).toBe(1);
  await page.click("#stopBtn");
  await expect(page.locator("#runState")).toContainText("준비됨");
  expect(errors).toEqual([]);
});

// Review of 10af883: Esc was gated on the local phase/boardRun, so a board run whose RUN reply was lost (page still
// idle until the next STATUS) was not stopped by Esc even though the Stop button was enabled and worked.
test("Esc stops a board run the page has not seen yet (RUN reply lost), before the next STATUS", async ({ page }) => {
  const errors = await open(page, { dropReplies: ["RUN"], flagRate: 0 });
  await connectMock(page);
  await page.fill("#deviceName", "esc lost RUN");
  await page.locator("#deviceName").evaluate((el) => el.blur());
  // act right after a STATUS poll went out, so the next one is ~2 s away
  const polls = await page.evaluate(() => window.benchApp.t.board.sent.filter((l) => l === "STATUS").length);
  await expect.poll(() => page.evaluate(() => window.benchApp.t.board.sent.filter((l) => l === "STATUS").length), { intervals: [20] }).toBeGreaterThan(polls);
  await page.waitForTimeout(100); // its STATE reply has been handled
  const r = await page.evaluate(() => {
    const app = window.benchApp;
    const statusBefore = app.t.board.sent.filter((l) => l === "STATUS").length;
    app.t.board.write("SOLRUN 100 50 1000\r\n");
    return { run: !!app.t.board.run, phase: app.phase, boardRun: !!app.boardRun, statusBefore };
  });
  expect(r).toMatchObject({ run: true, phase: "idle", boardRun: false });
  await page.keyboard.press("Escape");
  const after = await page.evaluate(() => {
    const sent = window.benchApp.t.board.sent;
    const stop = sent.lastIndexOf("STOP");
    return { status: sent.slice(0, stop).filter((l) => l === "STATUS").length, stop, solrun: sent.lastIndexOf("SOLRUN 100 50 1000") };
  });
  expect(after.status).toBe(r.statusBefore); // no STATUS poll before the STOP: the page still thought it was idle
  expect(after.stop).toBeGreaterThan(after.solrun);
  await expect.poll(() => page.evaluate(() => window.benchApp.t.board.run)).toBeNull();
  await expect(page.locator("#runState")).toContainText("준비됨");
  expect(errors).toEqual([]);
});

test("settings are remembered in this browser; 기본값으로 restores the defaults (count 1010)", async ({ page }) => {
  const errors = await open(page);
  await page.evaluate(() => localStorage.clear());
  await page.reload();
  await expect(page.locator("#clickCount")).toHaveValue("1010");
  await expect(page.locator("#solCount")).toHaveValue("1010");
  await page.selectOption("#clickTarget", "b2");
  await page.fill("#clickCount", "500");
  await page.locator("#clickCount").blur();
  await page.click("#tabSensor");
  await page.fill("#solDuration", "120");
  await page.locator("#solDuration").blur();
  await page.uncheck("#solPollrate");
  await page.fill("#deviceName", "기억할 이름");
  await page.locator("#deviceName").blur();
  await page.reload();
  await expect(page.locator("#tabSensor")).toHaveAttribute("aria-selected", "true");
  await expect(page.locator("#sensorForm")).toBeVisible();
  await expect(page.locator("#solDuration")).toHaveValue("120");
  await expect(page.locator("#solPollrate")).not.toBeChecked();
  await expect(page.locator("#clickTarget")).toHaveValue("b2");
  await expect(page.locator("#clickCount")).toHaveValue("500");
  await expect(page.locator("#deviceName")).toHaveValue("기억할 이름");
  // a stored value the page does not know is ignored
  await page.evaluate(() => localStorage.setItem("itlubs-bench.settings.v1", JSON.stringify({ mode: "click", fields: { clickHold: "9999", clickCount: "77" } })));
  await page.reload();
  await expect(page.locator("#clickHold")).toHaveValue("40");
  await expect(page.locator("#clickCount")).toHaveValue("77");
  await page.click("#resetSettings");
  await expect(page.locator("#clickCount")).toHaveValue("1010");
  await expect(page.locator("#solDuration")).toHaveValue("150");
  await expect(page.locator("#deviceName")).toHaveValue("기억할 이름");
  await page.reload();
  await expect(page.locator("#clickCount")).toHaveValue("1010");
  expect(errors).toEqual([]);
});

test("keyboard: arrow keys switch the mode tabs, focus is visible", async ({ page }) => {
  await open(page);
  await page.focus("#tabClick");
  await page.keyboard.press("ArrowRight");
  await expect(page.locator("#tabSensor")).toBeFocused();
  await expect(page.locator("#tabSensor")).toHaveAttribute("aria-selected", "true");
  await expect(page.locator("#tabSensor")).toHaveAttribute("tabindex", "0");
  await expect(page.locator("#tabClick")).toHaveAttribute("tabindex", "-1");
  await expect(page.locator("#sensorForm")).toBeVisible();
  const outline = await page.locator("#tabSensor").evaluate((el) => getComputedStyle(el).outlineStyle);
  expect(outline).toBe("solid");
  await page.keyboard.press("Home");
  await expect(page.locator("#tabClick")).toHaveAttribute("aria-selected", "true");
});

test("Web Serial: a port held by another program gives a friendly message with the next step", async ({ page }) => {
  await page.addInitScript(() => {
    const port = {
      async open() {
        const e = new Error("Failed to open serial port.");
        e.name = "NetworkError";
        throw e;
      },
      async close() {},
    };
    Object.defineProperty(navigator, "serial", { value: { requestPort: async () => port } });
  });
  const errors = await open(page);
  await page.click("#connectBtn");
  const a = page.locator('.alert[data-key="conn"]');
  await expect(a).toHaveClass(/error/);
  await expect(a).toContainText("포트를 열 수 없습니다");
  await expect(a).toContainText("다시 연결하세요");
  await expect(page.locator("#connPill")).toHaveText("연결 안 됨");
  await expect(page.locator("#connectBtn")).toBeEnabled();
  expect(errors).toEqual([]);
});

test("old firmware: the alert says which firmware to flash", async ({ page }) => {
  await open(page, { fw: "0.10.3" });
  await page.check("#useMock");
  await page.click("#connectBtn");
  await expect(page.locator('.alert[data-key="fw"]')).toContainText("0.11.x 펌웨어를 보드에 올린 뒤 다시 연결하세요");
  await expect(page.locator("#chipFw")).toHaveAttribute("data-kind", "error");
  await expect(stepState(page, "dut")).toHaveAttribute("data-state", "current");
  await expect(page.locator("#startBtn")).toHaveAttribute("title", /0\.10\.3/);
});

// full page with the sticky header and run dock where a reader expects them: grow the viewport to the page height
async function fullShot(page, file) {
  const vp = page.viewportSize();
  const h = await page.evaluate(() => document.documentElement.scrollHeight);
  const frames = () => page.evaluate(() => new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r))));
  await page.setViewportSize({ width: vp.width, height: h });
  await page.evaluate(() => window.scrollTo(0, 0));
  await frames(); // the histogram redraws at the new size
  await page.screenshot({ path: path.join(shots, file) });
  await page.setViewportSize(vp);
  await frames();
}

test("screenshots of both modes with virtual-board data", async ({ page }) => {
  test.skip(!shots, "set SCREENSHOT_DIR to write the screenshots");
  mkdirSync(shots, { recursive: true });
  await page.setViewportSize({ width: 1280, height: 800 });
  await open(page, { seed: 11 });
  await connectMock(page);
  await page.fill("#deviceName", "가상 보드 예시 (실측 아님)");
  await page.click("#pollBtn");
  await expect(page.locator('#pollPanel [data-poll="hz"]')).toHaveText(/Hz$/, { timeout: 10_000 });
  await page.fill("#clickInterval", "30");
  await page.fill("#clickHold", "12");
  await page.fill("#clickCount", "200");
  await page.click("#startBtn");
  await page.waitForFunction(() => window.benchApp.session && window.benchApp.session.lastIndex >= 60, null, { timeout: 10_000 });
  await page.screenshot({ path: path.join(shots, "running.png") });
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 30_000 });
  await fullShot(page, "click-mode.png");
  await page.click("#tabSensor");
  await page.fill("#solInterval", "30");
  await page.fill("#solDuration", "12");
  await page.fill("#solCount", "200");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 30_000 });
  await expect(page.locator(".poll-card .basis")).toContainText("센서 측정 중", { timeout: 10_000 });
  await fullShot(page, "sensor-mode.png");
  await page.locator(".poll-card").screenshot({ path: path.join(shots, "polling-rate.png") });
  const eff = page.locator('.stat-card[data-series="latency"]');
  await eff.locator("details summary").click();
  await eff.screenshot({ path: path.join(shots, "eff-polling.png") });
});

// ------------------------------------------------------------ stimulus timing (STIM, firmware 0.11.3+)
const metaOf = (text, key) => {
  const line = text.replace(/^﻿/, "").split("\r\n").find((l) => l.startsWith(`# ${key},`));
  return line === undefined ? undefined : line.slice(key.length + 3);
};

test("stimulus: RAND is the default, STIM goes right before CLICKRUN, seed shown, cycle fields exported", async ({ page }) => {
  const errors = await open(page, { flagRate: 0 });
  await connectMock(page);
  await expect(page.locator("#stimMode")).toHaveValue("rand");
  await expect(page.locator("#stimMode")).toBeEnabled();
  await page.fill("#deviceName", "rand");
  await page.fill("#clickInterval", "40");
  await page.fill("#clickHold", "15");
  await page.fill("#clickCount", "20");
  await page.fill("#stimSeed", "0x1234");
  await expect(page.locator("#stimRange")).toContainText("무작위: 간격 24–56 ms · 누름 9–21 ms · 위상 0–999 µs");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  const sent = await page.evaluate(() => window.benchApp.t.board.sent);
  const i = (l) => sent.indexOf(l);
  expect(i("STIM RAND 24 56 9 21 0x00001234")).toBeGreaterThan(i("CLICKCH b1 gnd sense"));
  expect(i("CLICKRUN 40 15 20")).toBe(i("STIM RAND 24 56 9 21 0x00001234") + 1);
  await expect(page.locator("#resultMeta")).toContainText("자극 무작위 · 간격 24–56 ms · 유지 9–21 ms · seed 0x00001234 (cmd)");
  await expect(page.locator('.stat-card[data-series="press"] [data-eff="stim"]')).toHaveCount(0);
  await expect(page.locator("#abPanel .ab-card")).toHaveCount(0);
  const samples = await page.evaluate(() => window.benchApp.session.samples);
  expect(samples.every((x) => x.stim === "rand" && x.blk === 0 && x.ivUs >= 24000 && x.ivUs <= 56000 && x.holdUs >= 9000 && x.holdUs <= 21000 && x.phaseUs <= 999)).toBe(true);
  expect(samples[0].dtUs).toBe(null);
  const csv = await download(page, "#exportCsv");
  expect(metaOf(csv.text, "stim_mode")).toBe("rand");
  expect(metaOf(csv.text, "stim_seed")).toBe("0x00001234");
  expect(metaOf(csv.text, "stim_seed_src")).toBe("cmd");
  expect(metaOf(csv.text, "stim_iv_min_ms")).toBe("24");
  expect(metaOf(csv.text, "stim_clamped")).toBe("0");
  expect(metaOf(csv.text, "eff_poll_rows")).toBe("all (randomized stimulus)");
  const rows = csvBody(csv.text);
  const head = rows[0].split(",");
  const r3 = rows[3].split(",");
  expect(r3[head.indexOf("stim")]).toBe("rand");
  expect(Number(r3[head.indexOf("dt_us")])).toBeGreaterThan(24000);
  const json = JSON.parse((await download(page, "#exportJson")).text);
  expect(json.stim).toMatchObject({ stim: "rand", seed: "0x00001234", seedSrc: "cmd", ivMinMs: 24, ivMaxMs: 56, holdMinMs: 9, holdMaxMs: 21, clamped: false });
  expect(json.settings.stim).toMatchObject({ mode: "rand", ivMin: 24, ivMax: 56 });
  expect(json.samples[2]).toMatchObject({ stim: "rand", blk: 0 });
  expect(json.ab).toBe(null);

  // fixed: STIM FIXED is sent, and the 실 폴링레이트 card warns about phase lock
  await page.selectOption("#stimMode", "fixed");
  await expect(page.locator("#stimSeed")).toBeDisabled();
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  const sent2 = await page.evaluate(() => window.benchApp.t.board.sent);
  expect(sent2.lastIndexOf("STIM FIXED")).toBe(sent2.lastIndexOf("CLICKRUN 40 15 20") - 1);
  await expect(page.locator('.stat-card[data-series="press"] [data-eff="stim"]')).toContainText("고정 간격: USB 폴링과 위상 고정 가능");
  expect(errors).toEqual([]);
});

test("stimulus: a range the board clamps (clamped=1) is shown with the clamped values and exported", async ({ page }) => {
  const errors = await open(page, { flagRate: 0, stimIvMaxMs: 50 });
  await connectMock(page);
  await page.fill("#deviceName", "clamp");
  await page.fill("#clickInterval", "40");
  await page.fill("#clickHold", "15");
  await page.fill("#clickCount", "10");
  await page.click("#startBtn");
  await expect(page.locator('.alert[data-key="stim"]')).toContainText("clamped=1");
  await expect(page.locator('.alert[data-key="stim"]')).toContainText("간격 24–50 ms");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  await expect(page.locator("#resultMeta")).toContainText("잘림(clamped)");
  await expect(page.locator("#resultMeta")).toContainText("seed 0x");
  const csv = await download(page, "#exportCsv");
  expect(metaOf(csv.text, "stim_clamped")).toBe("1");
  expect(metaOf(csv.text, "stim_iv_max_ms")).toBe("50");
  expect(metaOf(csv.text, "stim_seed_src")).toBe("hw");
  expect(errors).toEqual([]);
});

test("firmware 0.11.2: STIM is off with a hint, the run is fixed and nothing STIM is sent", async ({ page }) => {
  const errors = await open(page, { fw: "0.11.2" });
  await connectMock(page, "0.11.2");
  await expect(page.locator("#stimMode")).toBeDisabled();
  await expect(page.locator("#stimWhy")).toContainText("0.11.3 이상 필요");
  await page.fill("#deviceName", "old");
  await page.fill("#clickInterval", "40");
  await page.fill("#clickHold", "15");
  await page.fill("#clickCount", "5");
  await expect(page.locator("#clickEst")).toContainText("간격 40 ms × 5회");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  const sent = await page.evaluate(() => window.benchApp.t.board.sent);
  expect(sent.filter((l) => l.startsWith("STIM"))).toEqual([]);
  await expect(page.locator("#resultMeta")).toContainText("자극 고정 (펌웨어에 STIM 없음)");
  const csv = await download(page, "#exportCsv");
  expect(metaOf(csv.text, "stim_mode")).toBe("fixed (firmware without STIM)");
  const samples = await page.evaluate(() => window.benchApp.session.samples);
  expect(samples.every((x) => x.stim === "fixed" && x.ivUs === null)).toBe(true);
  expect(errors).toEqual([]);
});

// 13 pairs of 30-cycle blocks (A = fixed 12/4 ms, B = random), about 10 s per run
async function abRun(page, name) {
  await page.fill("#deviceName", name);
  await page.fill("#clickInterval", "12");
  await page.fill("#clickHold", "4");
  await page.selectOption("#stimMode", "ab");
  await page.fill("#stimBlock", "30");
  await page.fill("#stimSeed", "0xab");
  await page.fill("#clickCount", "780");
  await expect(page.locator("#stimAbNeed")).toContainText("완전한 쌍 13개 예정");
  await page.click("#startBtn");
  await expect(page.locator('#abPanel .badge[data-ab="verdict"]')).toHaveText("측정 중");
  await expect(page.locator("#progressText")).toContainText("780 / 780 회", { timeout: 45_000 });
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)");
  const sent = await page.evaluate(() => window.benchApp.t.board.sent);
  expect(sent.indexOf("CLICKRUN 12 4 780")).toBe(sent.indexOf("STIM AB 30 7 17 2 6 0x000000ab") + 1);
}

test("치팅 검사: a benchmark-detecting virtual DUT is flagged 패턴 감지 의심 (A faster)", async ({ page }) => {
  test.setTimeout(120_000);
  const errors = await open(page, { flagRate: 0 });
  await page.check("#useMock");
  await expect(page.locator("#mockRow")).toBeVisible();
  await page.check("#mockDetect");
  await connectMock(page);
  await expect(page.locator("#mockDetect")).toBeDisabled();
  await abRun(page, "cheater");
  const card = page.locator("#abPanel .ab-card");
  await expect(card.locator('.badge[data-ab="verdict"]')).toHaveText("패턴 감지 의심");
  await expect(card).toHaveAttribute("data-verdict", "suspect");
  await expect(card.locator('[data-ab-series="press"] tr[data-ab="pairs"] td').nth(1)).toHaveText("13");
  await expect(card.locator('[data-ab="rule"]')).toContainText("0.001/m");
  await expect(card.locator('[data-ab="rule"]')).toContainText("완전한 쌍 12개 이상");
  // each series' p method and pair count, not a blanket "exact"
  await expect(card.locator('[data-ab="rule"]')).toContainText("누름 (press) 정확 p · 13쌍, 뗌 (release) 정확 p · 13쌍");
  await expect(card.locator('[data-ab-series="press"] tr[data-ab="method"] td').nth(1)).toHaveText("정확 p · 13쌍");
  // the stat card: pooled headline labelled as such, the 실 폴링레이트 line with the B rows' own mean
  const pressCard = page.locator('.stat-card[data-series="press"]');
  await expect(pressCard.locator('.keynum:has([data-key="mean"]) .k')).toHaveText("평균 (A+B 전체)");
  await expect(pressCard.locator('.keynum:has([data-key="std"]) .k')).toHaveText("표준편차 (A+B 전체)");
  const bMean = await page.evaluate(() => window.BenchExport.effPolling(window.benchApp.session).press.meanUs);
  await expect(pressCard.locator('[data-eff="detail"]')).toContainText(`평균 ${bMean.toLocaleString("ko-KR", { minimumFractionDigits: 1, maximumFractionDigits: 1 })} µs`);
  const ab = await page.evaluate(() => window.BenchExport.abResult(window.benchApp.session));
  expect(ab.verdict).toBe("suspect");
  for (const k of ["press", "release"]) {
    expect(ab.series[k].meanA).toBeLessThan(ab.series[k].meanB);
    expect(ab.series[k].pFaster).toBeLessThanOrEqual(ab.alphaPerTest);
  }
  // 실 폴링레이트 from the B (randomized) rows only
  await expect(page.locator('.stat-card[data-series="press"] [data-eff="stim"]')).toContainText("B(무작위) 블록의 행만");
  const csv = await download(page, "#exportCsv");
  expect(metaOf(csv.text, "stim_mode")).toBe("ab");
  expect(metaOf(csv.text, "stim_block")).toBe("30");
  expect(metaOf(csv.text, "ab_verdict")).toBe("suspect");
  expect(metaOf(csv.text, "press_ab_verdict")).toBe("suspect");
  expect(metaOf(csv.text, "press_ab_pairs")).toBe("13");
  expect(Number(metaOf(csv.text, "press_ab_p_faster"))).toBeLessThanOrEqual(0.00025);
  expect(metaOf(csv.text, "eff_poll_rows")).toBe("B (randomized) blocks only");
  const json = JSON.parse((await download(page, "#exportJson")).text);
  expect(json.ab).toMatchObject({ verdict: "suspect", m: 4, minPairs: 12 });
  // CSV summary keys mean the same as JSON stats (A + B pooled); B / A split in their own fields
  expect(Number(metaOf(csv.text, "press_mean_us"))).toBe(r3(json.stats.press.mean));
  expect(Number(metaOf(csv.text, "press_eff_poll_mean_us"))).toBe(r3(json.stats.press.effPolling.meanUs));
  expect(Number(metaOf(csv.text, "press_a_mean_us"))).toBe(r3(json.stats.press.blockA.meanUs));
  expect(Number(metaOf(csv.text, "press_b_eff_poll_hz"))).toBe(r3(json.stats.press.blockB.hz));
  expect(json.stats.press.ab).toMatchObject({ pairs: 13, verdict: "suspect" });
  expect(new Set(json.samples.map((x) => x.blk)).size).toBe(26);
  if (shots) {
    mkdirSync(shots, { recursive: true });
    await page.setViewportSize({ width: 1180, height: 2400 }); // the sticky run dock off the card
    await card.screenshot({ path: path.join(shots, "ab-suspect.png") });
    await page.locator("#stimBox").screenshot({ path: path.join(shots, "stimulus.png") });
  }
  expect(errors).toEqual([]);
});

test("치팅 검사: a normal virtual DUT is not flagged (차이 없음); too few pairs -> 표본 부족", async ({ page }) => {
  test.setTimeout(120_000);
  const errors = await open(page, { flagRate: 0 });
  await connectMock(page);
  await abRun(page, "honest");
  const card = page.locator("#abPanel .ab-card");
  await expect(card.locator('.badge[data-ab="verdict"]')).toHaveText("차이 없음");
  const ab = await page.evaluate(() => window.BenchExport.abResult(window.benchApp.session));
  expect(ab.verdict).toBe("none");
  expect(ab.series.press.pairs).toBe(13);
  // 5 pairs: no verdict
  await page.fill("#clickCount", "300");
  await expect(page.locator("#stimAbNeed")).toContainText("표본 부족");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("300 / 300 회", { timeout: 30_000 });
  await expect(card.locator('.badge[data-ab="verdict"]')).toHaveText("표본 부족 (완전한 쌍 부족)");
  await expect(card.locator('[data-ab="sub"]')).toContainText("완전한 쌍 5개");
  // the recommended count for the block: 16 pairs
  await page.click("#stimUseRec");
  await expect(page.locator("#clickCount")).toHaveValue("960");
  // block 20: the warm-up leaves 18 rows < 20 per block, so no count can give a verdict
  await page.fill("#stimBlock", "20");
  await expect(page.locator("#stimAbNeed")).toContainText("18행만 남아");
  await expect(page.locator("#stimAbNeed")).toContainText("블록을 22 이상으로");
  await expect(page.locator("#stimAbNeed")).toHaveAttribute("data-warn", "true");
  await expect(page.locator("#stimUseRec")).toBeDisabled();
  await page.fill("#stimBlock", "22");
  await expect(page.locator("#stimAbNeed")).toContainText("20행 사용");
  await expect(page.locator("#stimUseRec")).toBeEnabled();
  await page.click("#stimUseRec");
  await expect(page.locator("#clickCount")).toHaveValue("704");
  expect(errors).toEqual([]);
});

test("high-bandwidth and fast virtual DUTs: decimal period, hb, declared rate with mult, POLLRATE by the mean", async ({ page }) => {
  const errors = await open(page);
  const cases = [
    ["hs-4k", "250 µs", "4,000 Hz", null],
    ["hs-8k", "125 µs", "8,000 Hz", null],
    ["hs-hb2", "62.5 µs", "16,000 Hz", "고대역 2×/마이크로프레임 (서비스 125 µs)"],
    ["hs-hb3", "41.666 µs", "24,000 Hz", "고대역 3×/마이크로프레임 (서비스 125 µs)"],
  ];
  for (const [preset, period, declared, hb] of cases) {
    await page.goto(PAGE);
    await page.check("#useMock");
    await page.selectOption("#mockDut", preset);
    await connectMock(page);
    await expect(page.locator("#infoDut")).toContainText(`high-speed · bInterval`);
    await expect(page.locator("#infoDut")).toContainText(`(${period})`);
    await expect(page.locator("#infoDeclared")).toContainText(declared);
    if (hb) await expect(page.locator("#infoDut")).toContainText(hb);
    await expect(page.locator("#infoDiag")).toContainText("큐 최대");
    if (preset === "hs-hb2") {
      await page.click("#pollBtn");
      await expect(page.locator('#pollPanel [data-poll="hz"]')).not.toHaveText("—", { timeout: 15_000 });
      const hz = Number((await page.locator('#pollPanel [data-poll="hz"]').textContent()).replace(/[^\d.]/g, ""));
      expect(Math.abs(hz - 16000) / 16000).toBeLessThan(0.02);
      await expect(page.locator('#pollPanel [data-poll="off"]')).toContainText("서비스 간격 125 µs");
      await expect(page.locator('#pollPanel [data-poll="note"]')).toContainText("고대역 DUT (2×)");
      await page.fill("#deviceName", "hb2");
      await page.fill("#clickInterval", "20");
      await page.fill("#clickHold", "8");
      await page.fill("#clickCount", "40");
      await page.click("#startBtn");
      await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
      await expect(page.locator('.stat-card[data-series="press"] [data-eff="stim"]')).toContainText("125 µs 서비스(약 8 kHz)가 상한");
      const csv = await download(page, "#exportCsv");
      expect(metaOf(csv.text, "dut_period_us")).toBe("62.5");
      expect(metaOf(csv.text, "poll_declared_hz")).toBe("16000");
      expect(metaOf(csv.text, "eff_poll_hb_note")).toContain("125 us service");
    }
    await page.click("#disconnectBtn");
    await expect(page.locator("#connPill")).toHaveText("연결 안 됨");
  }
  expect(errors).toEqual([]);
});
