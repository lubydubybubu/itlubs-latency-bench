// End-to-end: web/benchmark driven in headless Chromium against the virtual board (lib/mock-board.js), both
// measurement modes: connect -> run -> results -> export. One test also drives the real Web Serial code path
// through a fake navigator.serial backed by the same mock board.
// Run from web/: npx playwright test   (SCREENSHOT_DIR=benchmark/screenshots also writes the PR screenshots)
import { test, expect } from "@playwright/test";
import { pathToFileURL } from "node:url";
import { readFileSync, mkdirSync, existsSync } from "node:fs";
import { createServer } from "node:http";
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

async function connectMock(page, fw = "0.11.11") {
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

// web/benchmark over http (the worker clock needs it); headers: extra response headers (CSP)
async function serveBench(headers = {}) {
  const root = path.resolve(import.meta.dirname, "..");
  const types = { ".html": "text/html; charset=utf-8", ".js": "text/javascript; charset=utf-8", ".css": "text/css; charset=utf-8" };
  const server = createServer((req, res) => {
    const rel = decodeURIComponent(new URL(req.url, "http://x").pathname).replace(/^\/+/, "") || "index.html";
    const file = path.resolve(root, rel);
    if (!file.startsWith(root) || !existsSync(file)) return void res.writeHead(404).end();
    res.writeHead(200, { "content-type": types[path.extname(file)] || "application/octet-stream", ...headers }).end(readFileSync(file));
  });
  await new Promise((r) => server.listen(0, "127.0.0.1", r));
  return { url: `http://127.0.0.1:${server.address().port}/index.html`, close: () => server.close() };
}

const csvBody = (text) => text.replace(/^﻿/, "").trim().split("\r\n").filter((l) => !l.startsWith("# "));

test("click/key mode: connect, run, stats, histogram, CSV and JSON export", async ({ page }) => {
  const errors = await open(page);
  await connectMock(page);
  // 기기 정보 (fw 0.11.9 DUTINFO): filled from the virtual DUT's descriptors, editable; the manufacturer is typed
  await expect(page.locator("#devProduct")).toHaveValue("Virtual Mouse");
  await expect(page.locator("#devVidPid")).toHaveValue("1209:7d00");
  await expect(page.locator("#devBcdDevice")).toHaveValue("0105 (1.05)");
  await expect(page.locator("#devDeclaredPoll")).toHaveValue("1000 Hz");
  await expect(page.locator("#devSpeed")).toHaveValue("full");
  await expect(page.locator("#devManufacturer")).toHaveValue("");
  await expect(page.locator("#devProduct")).toHaveAttribute("data-source", "auto");
  await expect(page.locator("#devInfoNote")).toContainText("인터페이스 0: mouse · 버튼 5 · X/Y 16/16비트");
  await page.fill("#devManufacturer", "가상 제조사");
  await expect(page.locator("#devManufacturer")).toHaveAttribute("data-source", "user");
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
  expect(csv.text).toContain("# firmware,0.11.11");
  expect(csv.text).toContain("# virtual_board,yes");
  expect(csv.text).toContain("# hold_ms,15");
  expect(csv.text).toContain("# dut_manufacturer,가상 제조사");
  expect(csv.text).toContain("# dut_product,Virtual Mouse");
  expect(csv.text).toContain("# dut_vid_pid,1209:7d00");
  expect(csv.text).toContain("# dut_info_source,manufacturer=user product=auto vidPid=auto bcdDevice=auto declaredPoll=auto speed=auto");
  const rows = csvBody(csv.text);
  expect(rows[0]).toBe("index,edge,latency_us,flag,flag_text,basis,onset,onset_us,motion_us,total_us,drive,drive_us,target,stim,blk,iv_us,hold_us,phase_us,dt_us,slide,slide_us,e2e_us,wake_us,gap_us,gap_check");
  expect(rows.length).toBe(61);
  const json = JSON.parse((await download(page, "#exportJson")).text);
  expect(json.samples.length).toBe(60);
  expect(json.settings).toMatchObject({ mode: "click", target: "b1", wiring: "gnd", onset: "sense", intervalMs: 40, holdMs: 15, count: 30 });
  expect(json.meta.device_name).toBe("가상 유선 마우스");
  expect(json.dutInfo.fields.manufacturer).toBe("가상 제조사");
  expect(json.dutInfo.raw.rdesc["0"]).toMatch(/^05010902a101/);
  expect(errors).toEqual([]);
});

test("sensor mode: connect, run, latency and MOTION stats, CSV and JSON export", async ({ page }) => {
  const errors = await open(page);
  await connectMock(page);
  await page.fill("#deviceName", "가상 센서 지그");
  await page.click("#tabSensor");
  await expect(page.locator("#sensorForm")).toBeVisible();
  await expect(page.locator("#solDuration")).toHaveAttribute("max", "100");
  await page.fill("#solInterval", "90"); // 90 x 20 % = 15 + 3 ms: wait-free (protocol.js solWaitFree)
  await page.fill("#solDuration", "15");
  await page.fill("#solCount", "30");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("30 / 30 회", { timeout: 15_000 });
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)");
  const sent = await page.evaluate(() => window.benchApp.t.board.sent);
  expect(sent).toContain("SOLRUN 90 15 30");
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
  // 0.11.8 slide-start contact (J21): end-to-end card next to the MOTION-based one, with the difference
  // owner decision 2026-12-31: the end-to-end card is the headline (first), MOTION -> report the breakdown value
  await expect(page.locator('.stat-card[data-series="latency"] .t')).toHaveText("MOTION → HID 리포트 (센서 감지 이후 지연 · 보조: MCU·USB 쪽)");
  const e2e = page.locator('.stat-card[data-series="e2e"]');
  await expect(page.locator(".stat-card").first()).toHaveAttribute("data-series", "e2e");
  await expect(e2e).toHaveAttribute("data-headline", "end_to_end");
  await expect(e2e.locator(".t")).toHaveText("슬라이드 시작 → HID 리포트 (종단 지연 · 대표값)");
  await expect(e2e.locator('[data-key="mean"]')).toContainText("µs");
  // the 실 폴링레이트 (report period) comes from MOTION -> report only; the end-to-end card shows its spread, no polling rate
  await expect(e2e.locator('[data-eff="hz"]')).toHaveCount(0);
  await expect(e2e.locator(".keynum").nth(1).locator(".k")).toHaveText("종단 지연 산포 (표준편차, 폴링레이트 아님)");
  await expect(page.locator('.stat-card[data-series="latency"] .eff-key .k')).toHaveText("실 폴링레이트 (MOTION 기준)");
  await expect(e2e.locator('[data-key="diff"]')).toContainText("µs");
  await expect(e2e.locator('[data-key="mcu"]')).toContainText("µs");
  await expect(e2e.locator('[data-e2e="detail"]')).toContainText("≈ 센서 쪽 (슬라이드 시작 → MOTION");
  await expect(e2e.locator('[data-e2e="detail"]')).toHaveAttribute("data-slide", "contact");
  await expect(page.locator("#resultMeta")).toContainText("센서 지연 대표값: 종단 지연");
  await expect(page.locator("#sampleHead th").nth(1)).toHaveText("종단 지연 (µs)");
  expect(json.meta.headline_kind).toBe("end_to_end");
  expect(json.meta.eff_poll_primary_series).toBe("latency");
  expect(json.meta.e2e_eff_poll_hz).toBeUndefined();
  expect(csv.text).toContain("# headline_kind,end_to_end\r\n");
  expect(json.samples.every((s) => s.slide === "contact")).toBe(true);
  const ok = json.samples.filter((s) => s.flag === 0);
  expect(ok.length).toBeGreaterThan(20);
  // latency_us is whole µs on the RES line; e2e_us / wake_us carry three decimals
  expect(ok.every((s) => s.e2eUs > s.latencyUs && Math.abs(s.e2eUs - s.latencyUs - s.wakeUs) <= 1)).toBe(true);
  expect(csvBody(csv.text)[0]).toMatch(/,slide,slide_us,e2e_us,wake_us,gap_us,gap_check$/);
  expect(csv.text).toContain(`# e2e_count,${ok.length}\r\n`);
  expect(errors).toEqual([]);
});

test("sensor mode on a 0.11.7 board: no slide-start fields, no end-to-end card", async ({ page }) => {
  const errors = await open(page, { fw: "0.11.7" });
  await connectMock(page, "0.11.7");
  await page.fill("#deviceName", "가상 센서 지그 (옛 펌웨어)");
  await page.click("#tabSensor");
  await page.fill("#solInterval", "90");
  await page.fill("#solDuration", "15");
  await page.fill("#solCount", "10");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  await expect(page.locator('.stat-card[data-series="latency"]')).toHaveCount(1);
  await expect(page.locator('.stat-card[data-series="e2e"]')).toHaveCount(0);
  // no J21 rows: the MOTION-based value stands in, labelled 센서 감지 이후 and not end-to-end
  const lat = page.locator('.stat-card[data-series="latency"]');
  await expect(lat).toHaveAttribute("data-headline", "motion_after_detect");
  await expect(lat.locator(".t")).toHaveText("MOTION → HID 리포트 (센서 감지 이후 지연 · 대표값 대신 표시)");
  await expect(lat.locator('[data-headline="note"]')).toContainText("종단 지연이 아닙니다");
  await expect(page.locator("#resultMeta")).toContainText("종단 지연 없음 (J21 측정 없음)");
  const json = JSON.parse((await download(page, "#exportJson")).text);
  expect(json.meta.headline_kind).toBe("motion_after_detect");
  expect(json.meta.eff_poll_primary_series).toBe("latency");
  await expect(lat.locator(".eff-key .k")).toHaveText("실 폴링레이트 (MOTION 기준)");
  expect(errors).toEqual([]);
});

test("sensor mode on 0.11.8+ without J21 (slide=none on every row): no empty end-to-end card", async ({ page }) => {
  const errors = await open(page, { slide: false });
  await connectMock(page);
  await page.fill("#deviceName", "가상 센서 지그 (J21 없음)");
  await page.click("#tabSensor");
  await page.fill("#solInterval", "90");
  await page.fill("#solDuration", "15");
  await page.fill("#solCount", "10");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  await expect(page.locator('.stat-card[data-series="motion"]')).toHaveCount(1);
  await expect(page.locator('.stat-card[data-series="e2e"]')).toHaveCount(0);
  await expect(page.locator('.stat-card[data-series="latency"]')).toHaveAttribute("data-headline", "motion_after_detect");
  await expect(page.locator("#sampleHead th").nth(1)).toHaveText("MOTION → 리포트 (µs)");
  expect(errors).toEqual([]);
});

test("sensor mode with every slide-start signal uncertain: the end-to-end card says so", async ({ page }) => {
  const errors = await open(page, { slide: "ambiguous" });
  await connectMock(page);
  await page.fill("#deviceName", "가상 센서 지그 (접점 불확실)");
  await page.click("#tabSensor");
  await page.fill("#solInterval", "90");
  await page.fill("#solDuration", "15");
  await page.fill("#solCount", "10");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  const e2e = page.locator('.stat-card[data-series="e2e"]');
  await expect(e2e).toHaveCount(1);
  const detail = e2e.locator('[data-e2e="detail"]');
  await expect(detail).toHaveAttribute("data-slide", "ambiguous");
  await expect(detail).toContainText("10행 모두 불확실합니다");
  await expect(detail).not.toContainText("접점 신호가 없습니다");
  await expect(page.locator('.stat-card[data-series="latency"]')).toHaveAttribute("data-headline", "motion_after_detect");
  expect(errors).toEqual([]);
});

// "SN1": iProduct = iSerialNumber (0.11.9 sent it as the serial and as the product). "SN72819": the product
// "SN72819 " (trailing space) at another index (itlubs-web #76; the DUT string rule, 0.11.11)
const SERIAL_CASES = [
  { fw: "0.11.11", sn: "SN1", opts: { dutSerial: "SN1", dutProductIsSerial: true } },
  { fw: "0.11.9", sn: "SN1", opts: { dutSerial: "SN1", dutProductIsSerial: true } },
  { fw: "0.11.11", sn: "SN72819", opts: { dutSerial: "SN72819", dutProduct: "SN72819 " } },
  { fw: "0.11.9", sn: "SN72819", opts: { dutSerial: "SN72819", dutProduct: "SN72819 " } },
];
for (const { fw, sn, opts } of SERIAL_CASES) {
  test(`기기 정보 on fw ${fw}, serial ${sn}: the serial number (and a product string that repeats it) is nowhere on the page, the log or the exports`, async ({ page }) => {
    const snHex = Buffer.from(sn, "utf16le").toString("hex");
    const errors = await open(page, { fw, ...opts });
    await connectMock(page, fw);
    await expect(page.locator("#devVidPid")).toHaveValue("1209:7d00");
    await expect(page.locator("#devInfoNote")).toContainText("시리얼 번호 있음 (값은 표시하거나 내보내지 않음)");
    await expect(page.locator("#devProduct")).toHaveValue("");
    // the DUT information lines are summarized in the log, never shown as sent
    await expect(page.locator("#log")).toContainText("(기기 정보 수신: ");
    await expect(page.locator("#log")).not.toContainText("DUTDESC");
    await page.fill("#deviceName", "시리얼 시험");
    await page.fill("#clickInterval", "40");
    await page.fill("#clickHold", "15");
    await page.fill("#clickCount", "5");
    await startAndFinish(page);
    const csv = (await download(page, "#exportCsv")).text;
    const json = (await download(page, "#exportJson")).text;
    await page.click("#devInfoReload");
    await expect(page.locator("#log")).toContainText("(기기 정보 수신: ");
    const dom = await page.evaluate(() => {
      const values = [...document.querySelectorAll("input, textarea, select")].map((e) => e.value).join("\n");
      return [document.documentElement.outerHTML, document.documentElement.textContent, values, JSON.stringify(window.benchApp.log || [])].join("\n");
    });
    const log = await page.locator("#log").textContent();
    for (const [where, text] of [["dom", dom], ["log", log], ["csv", csv], ["json", json]]) {
      expect(text.toLowerCase().includes(snHex), `${where}: serial hex`).toBe(false);
      expect(text.toLowerCase().includes(sn.toLowerCase()), `${where}: serial text`).toBe(false);
    }
    expect(JSON.parse(json).dutInfo.auto.serialPresent).toBe(true);
    expect(errors).toEqual([]);
  });
}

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

test("solenoid limit (0.11.6): live check with a valid setting, nothing sent over it, board card shows the limit", async ({ page }) => {
  await open(page);
  await connectMock(page);
  await expect(page.locator("#infoSol")).toHaveText("기본 · 1회 최대 100 ms · 듀티 20 %");
  await page.fill("#deviceName", "x");
  await page.click("#tabSensor");
  await expect(page.locator("#solDuration")).toHaveValue("50");
  await expect(page.locator("#solCheck")).toHaveAttribute("data-warn", "false");
  await page.selectOption("#stimMode", "fixed");
  await page.fill("#solInterval", "300");
  await page.fill("#solDuration", "150");
  await expect(page.locator("#solCheck")).toHaveAttribute("data-warn", "true");
  await expect(page.locator("#solCheck")).toContainText("솔레노이드 구동 150 ms가 솔레노이드 한계(1회 최대 100 ms)를 넘습니다");
  await expect(page.locator("#solCheck")).toContainText("솔레노이드 구동을 60 ms 이하로 줄이기");
  await page.click("#startBtn");
  await expect(page.locator('.alert[data-key="run"]')).toContainText("솔레노이드 한계");
  await page.fill("#solDuration", "80");
  await expect(page.locator("#solCheck")).toContainText("듀티) 26");
  await expect(page.locator("#solCheck")).toContainText("간격을 400 ms 이상으로 늘리기");
  await page.click("#startBtn");
  // a tighter limit set on the board from a terminal is picked up from STATE and kept
  await page.evaluate(() => window.benchApp.t.board.write("SOLLIM 50 10\r\n"));
  await expect(page.locator("#infoSol")).toHaveText("사용자 값 · 1회 최대 50 ms · 듀티 10 %", { timeout: 5000 });
  await page.fill("#solInterval", "300");
  await page.fill("#solDuration", "40");
  await expect(page.locator("#solCheck")).toContainText("듀티) 13");
  await expect(page.locator("#solCheck")).toContainText("솔레노이드 한계(보드 사용자 값) 10 %");
  const sent = await page.evaluate(() => window.benchApp.t.board.sent);
  expect(sent.filter((l) => /^(SOLRUN|EMRUN|EMOUT)/.test(l))).toEqual([]);
});

test("solenoid credit (PR #32): the default random run is narrowed to a wait-free range; one that could wait is refused in Korean", async ({ page }) => {
  await open(page);
  await connectMock(page);
  await page.fill("#deviceName", "x");
  await page.click("#tabSensor");
  // defaults: 300 / 50 ms, 1010 cycles, RAND ±40 % -> 265-335 / 50 ms (mean interval 300 kept)
  await expect(page.locator("#solInterval")).toHaveValue("300");
  await expect(page.locator("#solCount")).toHaveValue("1010");
  await expect(page.locator("#stimSpread")).toHaveValue("40");
  await expect(page.locator("#solCheck")).toHaveAttribute("data-warn", "false");
  await expect(page.locator("#solCheck")).toContainText("크레딧 대기가 없도록 무작위 범위를 좁혔습니다: 간격 265–335 ms, 구동 50 ms 고정");
  await page.click("#startBtn");
  await expect.poll(() => page.evaluate(() => window.benchApp.t.board.sent.filter((l) => /^(STIM|SOLRUN)/.test(l)))).toEqual(["STIM RAND 265 335 50 50", "SOLRUN 300 50 1010"]);
  await page.click("#stopBtn");
  await expect(page.locator("#startBtn")).toBeEnabled({ timeout: 5000 });
  // A/B with the fixed A block at exactly 20 % (250 / 50): it could wait, so the page refuses it
  await page.selectOption("#stimMode", "ab");
  await page.fill("#solInterval", "250");
  await expect(page.locator("#solCheck")).toHaveAttribute("data-warn", "true");
  await expect(page.locator("#solCheck")).toContainText("A/B의 고정 블록 50/250 ms는 솔레노이드 듀티 한계 20 %에 너무 가까워");
  await expect(page.locator("#solCheck")).toContainText("간격을 265 ms 이상으로 늘리기");
  // fixed timing at 250 / 50 only gets a note
  await page.selectOption("#stimMode", "fixed");
  await expect(page.locator("#solCheck")).toHaveAttribute("data-warn", "false");
  await expect(page.locator("#solCheck")).toContainText("간격을 265 ms 이상으로 하세요");
});

test("solenoid limit on a 0.11.5 board: the page keeps the default limit itself and says why", async ({ page }) => {
  await open(page, { fw: "0.11.5" });
  await connectMock(page, "0.11.5");
  await expect(page.locator("#infoSol")).toHaveText("펌웨어에 없음 (페이지가 100 ms · 20 %로 막음)");
  await page.fill("#deviceName", "x");
  await page.click("#tabSensor");
  await expect(page.locator("#solCheck")).toContainText("0.11.6 이상으로 올리세요");
  await page.selectOption("#stimMode", "fixed");
  await page.fill("#solInterval", "300");
  await page.fill("#solDuration", "150");
  await page.click("#startBtn");
  await expect(page.locator('.alert[data-key="run"]')).toContainText("솔레노이드 한계(1회 최대 100 ms)");
  const sent = await page.evaluate(() => window.benchApp.t.board.sent);
  expect(sent.filter((l) => /^SOLRUN/.test(l))).toEqual([]);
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
  await expect(page.locator("#infoFw")).toHaveText("itlubs-bench-0.11.11 · 지원");
  // the DUT was enumerated before the page connected: the page asks for DUTINFO and fills 기기 정보
  await expect(page.locator("#devProduct")).toHaveValue("Virtual Mouse");
  expect((await page.evaluate(() => window.__serial)).written).toContain("DUTINFO\r\n");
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
  // a fresh STATUS opens the start sequence and another checks the board right before STIM + CLICKRUN
  expect(written).toContain("STATUS\r\nDUTPOLL BINTERVAL\r\nCLICKCH b1 gnd sense\r\nSTATUS\r\nSTIM RAND 24 56 9 21\r\nCLICKRUN 40 15 5\r\n");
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
test("reconnect mid-run (0.11.4 board, keeps running without a host): page finds the active run and stops it", async ({ page }) => {
  await open(page, { flagRate: 0, fw: "0.11.4" });
  await connectMock(page, "0.11.4");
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
  await page.evaluate(() => window.benchApp.t.board.write("SOLRUN 250 50 1000\r\n"));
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
  await page.fill("#solInterval", "90"); // 90 x 20 % = 15 + 3 ms: wait-free (protocol.js solWaitFree)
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
  expect(sent.indexOf("POLLRATE 4000")).toBeLessThan(sent.indexOf("SOLRUN 90 15 30"));
  expect(sent.indexOf("POLLRATE OFF")).toBeGreaterThan(sent.indexOf("SOLRUN 90 15 30")); // not full: OFF after DONE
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
  await page.fill("#solInterval", "90"); // 90 x 20 % = 15 + 3 ms: wait-free (protocol.js solWaitFree)
  await page.fill("#solDuration", "15");
  await page.fill("#solCount", "5");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  const sent = await page.evaluate(() => window.benchApp.t.board.sent);
  expect(sent.some((l) => l.startsWith("POLLRATE"))).toBe(false);
  expect(sent).toContain("SOLRUN 90 15 5");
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
  await page.fill("#solInterval", "90"); // 90 x 20 % = 15 + 3 ms: wait-free (protocol.js solWaitFree)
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
  await page.fill("#solInterval", "90"); // 90 x 20 % = 15 + 3 ms: wait-free (protocol.js solWaitFree)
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

const EFF_NOTE = "지연 표준편차로 추정한 값이며, 스위치 디바운스·센서 프레임 등 다른 흔들림이 섞이면 실제보다 낮게 나옴. 시작 엣지가 리포트 주기에 맞물리면(모션 싱크 등) 높게 나오므로, 호스트 폴링레이트의 1.3배(표본이 적으면 더 큰 배수)를 넘으면 경고합니다.";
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
  await page.fill("#solInterval", "40");
  await page.fill("#solDuration", "5"); // wait-free: 40 x 20 % = 5 + 3 ms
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

// docs/firmware-behavior-notes.md F1: a MOTION edge timed to the report (motion sync) makes the latency nearly constant;
// the 실 폴링레이트 then reads far above the 1 kHz host polling, which the page and the exports flag
test("motion-sync DUT: 실 폴링레이트 above the host polling rate is flagged (위상 고정 의심), with the device settings exported", async ({ page }) => {
  const errors = await open(page, { flagRate: 0, motionSync: true });
  await connectMock(page);
  await page.fill("#deviceName", "가상 모션 싱크");
  await page.fill("#deviceSettings", "폴링 1000 Hz, 모션 싱크 켬");
  await page.click("#tabSensor");
  await page.uncheck("#solPollrate");
  await page.fill("#solInterval", "40");
  await page.fill("#solDuration", "5");
  await page.fill("#solCount", "60");
  await expect(page.locator("#solCheck")).not.toContainText("쉬는 시간");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  const card = page.locator('.stat-card[data-series="latency"]');
  await expect(card.locator('[data-eff="hz"]')).toHaveText(/Hz \(위상 고정 의심\)$/);
  await expect(card.locator('[data-eff="over"]')).toContainText("호스트 폴링레이트 1,000 Hz");
  const json = JSON.parse((await download(page, "#exportJson")).text);
  expect(json.stats.latency.effPolling.over).toBe(true);
  expect(json.meta.eff_poll_bound_hz).toBe(1000);
  expect(json.meta.latency_eff_poll_warn).toMatch(/phase-locked/);
  expect(json.meta.device_settings).toBe("폴링 1000 Hz, 모션 싱크 켬");
  // a rest of a second or more between drives gets the idle note (notes only: the run is still allowed)
  await page.fill("#solInterval", "1500");
  await expect(page.locator("#solCheck")).toContainText("쉬는 시간이 최대 약");
  await expect(page.locator("#solCheck")).toHaveAttribute("data-warn", "false");
  expect(errors).toEqual([]);
});

test("ordinary DUT: no 위상 고정 warning on the 실 폴링레이트", async ({ page }) => {
  const errors = await open(page, { flagRate: 0 });
  await connectMock(page);
  await page.fill("#deviceName", "가상 보통 마우스");
  await page.click("#tabSensor");
  await page.uncheck("#solPollrate");
  await page.fill("#solInterval", "40");
  await page.fill("#solDuration", "5");
  await page.fill("#solCount", "60");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  const card = page.locator('.stat-card[data-series="latency"]');
  await expect(card.locator('[data-eff="hz"]')).toHaveText(/ Hz$/);
  await expect(card.locator('[data-eff="over"]')).toHaveCount(0);
  const json = JSON.parse((await download(page, "#exportJson")).text);
  expect(json.stats.latency.effPolling.over).toBe(false);
  expect(json.meta.latency_eff_poll_warn).toBeUndefined();
  expect(errors).toEqual([]);
});

test("continuous-use mode: preset timings, separate label, warm-up rows left out, _continuous export; rest restores the timings", async ({ page }) => {
  const errors = await open(page);
  await connectMock(page);
  await page.fill("#deviceName", "가상 연속 사용");
  const before = { iv: await page.inputValue("#clickInterval"), hold: await page.inputValue("#clickHold") };
  await page.selectOption("#measureMode", "continuous");
  await expect(page.locator("#clickInterval")).toHaveValue("45");
  await expect(page.locator("#clickHold")).toHaveValue("20");
  await expect(page.locator("#stimSpread")).toHaveValue("10");
  await expect(page.locator("#measureHint")).toContainText("50 ms 미만");
  await page.fill("#clickCount", "30");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  await expect(page.locator('.stat-card[data-series="press"] .t')).toHaveText("누름 (press) · 연속 사용");
  await expect(page.locator("#resultMeta")).toContainText("측정 방식: 연속 사용");
  await expect(page.locator("#contCheck")).toHaveAttribute("data-cont", "ok");
  const csv = await download(page, "#exportCsv");
  expect(csv.name).toMatch(/^itlubs-h743_click_continuous_.+_virtual\.csv$/);
  expect(csv.text).toMatch(/# measure_mode,continuous/);
  expect(csvBody(csv.text).length).toBe(61); // every row exported; only the statistics leave the warm-up out
  const json = JSON.parse((await download(page, "#exportJson")).text);
  expect(json.settings.measure).toBe("continuous");
  expect(json.stats.press.count).toBe(20);
  await page.selectOption("#measureMode", "rest");
  await expect(page.locator("#clickInterval")).toHaveValue(before.iv);
  await expect(page.locator("#clickHold")).toHaveValue(before.hold);
  expect(errors).toEqual([]);
});

test("continuous-use mode: a delayed cycle (measured gap over 50 ms) is flagged and left out of the statistics", async ({ page }) => {
  const errors = await open(page, { flagRate: 0, lateCycles: { 20: 40 } });
  await connectMock(page);
  await page.fill("#deviceName", "가상 연속 사용 (늦은 주기)");
  await page.selectOption("#measureMode", "continuous");
  await page.fill("#clickCount", "30");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  const check = page.locator("#contCheck");
  await expect(check).toHaveAttribute("data-cont", "flagged");
  await expect(check).toHaveAttribute("data-warn", "true");
  await expect(check).toContainText("50 ms 이상 1행");
  const csv = await download(page, "#exportCsv");
  expect(csv.text).toContain("# continuous_gap_over_rows,1\r\n");
  expect(csv.text).toMatch(/# continuous_qualified,no/);
  const over = csvBody(csv.text).filter((l) => l.endsWith(",over"));
  expect(over.length).toBe(1);
  expect(over[0]).toMatch(/^20,press,/);
  const json = JSON.parse((await download(page, "#exportJson")).text);
  expect(json.stats.press.count).toBe(19); // 30 - 10 warm-up - the late press
  expect(json.stats.release.count).toBe(20);
  expect(json.samples.length).toBe(60);
  expect(errors).toEqual([]);
});

test("continuous-use mode on a 0.11.7 board (no gap_us): warned in Korean, start refused, nothing sent", async ({ page }) => {
  const errors = await open(page, { fw: "0.11.7" });
  await connectMock(page, "0.11.7");
  await page.fill("#deviceName", "가상 연속 사용 (옛 펌웨어)");
  await page.selectOption("#measureMode", "continuous");
  const hint = page.locator("#measureHint");
  await expect(hint).toHaveAttribute("data-warn", "true");
  await expect(hint).toContainText("연속 사용 측정에는 펌웨어 0.11.8 이상이 필요합니다 (지금 0.11.7)");
  const before = await page.evaluate(() => window.benchApp.t.board.sent.length);
  await page.click("#startBtn");
  await expect(page.locator('#alerts .alert.error[data-key="run"]')).toContainText("연속 사용 측정에는 펌웨어 0.11.8 이상이 필요합니다");
  const sent = await page.evaluate((n) => window.benchApp.t.board.sent.slice(n), before);
  expect(sent.filter((l) => /^(CLICKCH|CLICKRUN|SOLRUN|STIM)/.test(l))).toEqual([]);
  // rest-then-press still runs on the same board
  await page.selectOption("#measureMode", "rest");
  await expect(hint).toHaveAttribute("data-warn", "false");
  await page.fill("#clickCount", "5");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  expect(errors).toEqual([]);
});

test("max size: a 100,000-click continuous session (200,000 rows) renders and exports without an error", async ({ page }) => {
  test.setTimeout(180_000);
  const errors = await open(page, { flagRate: 0 });
  await connectMock(page);
  await page.fill("#deviceName", "가상 연속 사용 (최대 크기)");
  await page.selectOption("#measureMode", "continuous");
  await page.fill("#clickCount", "12");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  // the finished run grown to the page's maximum (LIMITS.click.maxCount clicks), then the result screen drawn again
  await page.evaluate(() => {
    const app = window.benchApp;
    const s = app.session;
    const [press, release] = [s.samples.find((x) => x.edge === "press"), s.samples.find((x) => x.edge === "release")];
    const n = 100000;
    const rows = new Array(2 * n);
    for (let i = 1; i <= n; i++) {
      const lat = 300 + ((i * 37) % 1000);
      rows[2 * i - 2] = Object.assign({}, press, { index: i, latencyUs: lat, gapUs: i === 500 ? 61000 : 25000 + (i % 7) * 1000 });
      rows[2 * i - 1] = Object.assign({}, release, { index: i, latencyUs: lat - 100, gapUs: 20000 });
    }
    s.samples = rows;
    s.settings.count = n;
    s.lastIndex = n;
    app.render();
  });
  const check = page.locator("#contCheck");
  await expect(check).toBeVisible();
  await expect(check).toHaveAttribute("data-cont", "flagged");
  await expect(check).toContainText("50 ms 이상 1행");
  await expect(check).toContainText("실제 쉬는 시간 최대 61.0 ms");
  await expect(check).toContainText("199979/199980행 사용");
  await expect(page.locator("#progressText")).toContainText("결과 200000줄");
  const csv = await download(page, "#exportCsv");
  expect(csvBody(csv.text).length).toBe(200001);
  expect(csv.text).toContain("# continuous_gap_max_us,61000\r\n");
  const json = JSON.parse((await download(page, "#exportJson")).text);
  expect(json.samples.length).toBe(200000);
  expect(json.meta.measure_warmup_raw_rows).toBe(20);
  expect(errors).toEqual([]);
});

test("wireless DUT: prefilled from 기기 설정, no 위상 고정 warning or bound, standard-settings fill", async ({ page }) => {
  const errors = await open(page, { flagRate: 0, motionSync: true });
  await connectMock(page);
  await page.fill("#deviceName", "가상 무선 마우스");
  await expect(page.locator("#dutWireless")).not.toBeChecked();
  await page.click("#deviceSettingsFill");
  await expect(page.locator("#deviceSettings")).toHaveValue(/^연결 유선, 펌웨어 \?, 폴링 \? Hz\(최대 \? Hz\), DPI 1600, /);
  await page.fill("#deviceSettings", "무선 2.4G, 폴링 1000 Hz, 모션 싱크 켬");
  await expect(page.locator("#dutWireless")).toBeChecked();
  // with 무선 기기 checked the fill uses the wireless template (polling value per run, dongle firmware, wireless mode)
  await page.fill("#deviceSettings", "");
  await page.click("#deviceSettingsFill");
  await expect(page.locator("#deviceSettings")).toHaveValue("연결 2.4G 동글, 펌웨어 ?(동글 ?), 폴링 ? Hz(최대 ? Hz), DPI 1600, 모션 싱크 끔, LOD 낮음(? mm), 디바운스 최소(? ms), 성능 모드 ?, 경기 모드 ?, 무선 모드 ?");
  await page.fill("#deviceSettings", "무선 2.4G, 폴링 1000 Hz(최대 4000 Hz), 모션 싱크 켬");
  await page.click("#tabSensor");
  await page.uncheck("#solPollrate");
  await page.fill("#solInterval", "40");
  await page.fill("#solDuration", "5");
  await page.fill("#solCount", "60");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 15_000 });
  const card = page.locator('.stat-card[data-series="latency"]');
  await expect(card.locator('[data-eff="hz"]')).toHaveText(/ Hz$/);
  await expect(card.locator('[data-eff="over"]')).toHaveCount(0);
  await expect(page.locator("#resultMeta")).toContainText("무선 기기");
  const json = JSON.parse((await download(page, "#exportJson")).text);
  expect(json.meta.wireless).toBe("yes");
  expect(json.meta.eff_poll_bound_hz).toBe("");
  expect(json.meta.latency_eff_poll_warn).toBeUndefined();
  // the user's own choice wins over the prefill
  await page.uncheck("#dutWireless");
  await page.fill("#deviceSettings", "무선 동글");
  await expect(page.locator("#dutWireless")).not.toBeChecked();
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
  await expect(page.locator("#chipFw")).toContainText("0.11.11");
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
    app.t.board.write("SOLRUN 250 50 1000\r\n");
    return { run: !!app.t.board.run, phase: app.phase, boardRun: !!app.boardRun, statusBefore };
  });
  expect(r).toMatchObject({ run: true, phase: "idle", boardRun: false });
  await page.keyboard.press("Escape");
  const after = await page.evaluate(() => {
    const sent = window.benchApp.t.board.sent;
    const stop = sent.lastIndexOf("STOP");
    return { status: sent.slice(0, stop).filter((l) => l === "STATUS").length, stop, solrun: sent.lastIndexOf("SOLRUN 250 50 1000") };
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
  await page.fill("#solDuration", "80");
  await page.locator("#solDuration").blur();
  await page.uncheck("#solPollrate");
  await page.fill("#deviceName", "기억할 이름");
  await page.locator("#deviceName").blur();
  await page.reload();
  await expect(page.locator("#tabSensor")).toHaveAttribute("aria-selected", "true");
  await expect(page.locator("#sensorForm")).toBeVisible();
  await expect(page.locator("#solDuration")).toHaveValue("80");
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
  await expect(page.locator("#solDuration")).toHaveValue("50");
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
  await page.fill("#solInterval", "75"); // wait-free: 75 x 20 % = 12 + 3 ms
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

// ------------------------------------------------------------ firmware 0.11.5 safety: closer limits, fail-safe stops
// lines the page itself wrote (the tests also write to the virtual board directly, as a terminal would)
// 상단 바: a same-origin link back to the backoffice and a light/dark toggle that follows the system until used,
// is remembered (localStorage) and repaints the canvas charts
test("상단 바: 백오피스 link, theme follows the system, toggle is saved and repaints the histogram", async ({ page }) => {
  await page.emulateMedia({ colorScheme: "dark" });
  const errors = await open(page, { seed: 11 });
  await expect(page.locator(".appbar a")).toHaveText("← 백오피스");
  await expect(page.locator(".appbar a")).toHaveAttribute("href", "/");
  const bg = () => page.evaluate(() => getComputedStyle(document.body).backgroundColor);
  const hist = () => page.evaluate(() => document.getElementById("hist").toDataURL());
  await expect(page.locator("html")).not.toHaveAttribute("data-theme", /./);
  await expect(page.locator("#themeBtn")).toHaveAttribute("aria-pressed", "true");
  expect(await bg()).toBe("rgb(20, 23, 27)");
  await connectMock(page);
  await page.fill("#deviceName", "가상 보드 예시 (실측 아님)");
  await page.fill("#clickInterval", "30");
  await page.fill("#clickHold", "12");
  await page.fill("#clickCount", "100");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 30_000 });
  if (shots) {
    mkdirSync(shots, { recursive: true });
    await fullShot(page, "theme-dark.png");
  }
  const darkHist = await hist();
  await page.click("#themeBtn");
  await expect(page.locator("html")).toHaveAttribute("data-theme", "light");
  await expect(page.locator("#themeBtn")).toHaveAttribute("aria-pressed", "false");
  expect(await bg()).toBe("rgb(245, 246, 248)");
  expect(await page.evaluate(() => localStorage.getItem("itlubs-bench-theme"))).toBe("light");
  expect(await hist()).not.toBe(darkHist); // axis text and bars were redrawn in the light colours
  await expect(page.locator(".stat-card").first()).toBeVisible(); // the cards survive the rebuild
  if (shots) await fullShot(page, "theme-light.png");
  // the board connection is untouched by the toggle
  await expect(page.locator("#connPill")).toHaveText("가상 보드 연결됨");
  await page.reload();
  await expect(page.locator("html")).toHaveAttribute("data-theme", "light");
  expect(await bg()).toBe("rgb(245, 246, 248)");
  await page.click("#themeBtn");
  await expect(page.locator("html")).toHaveAttribute("data-theme", "dark");
  expect(await bg()).toBe("rgb(20, 23, 27)");
  expect(errors).toEqual([]);
});

test("theme toggles both ways when storage writes fail", async ({ page }) => {
  await page.emulateMedia({ colorScheme: "light" });
  await page.addInitScript(() => {
    Storage.prototype.setItem = () => { throw new Error("storage blocked"); };
  });
  const errors = await open(page);
  const button = page.locator("#themeBtn");
  await button.click();
  await expect(page.locator("html")).toHaveAttribute("data-theme", "dark");
  await expect(button).toHaveAttribute("aria-pressed", "true");
  await button.click();
  await expect(page.locator("html")).toHaveAttribute("data-theme", "light");
  await expect(button).toHaveAttribute("aria-pressed", "false");
  expect(errors).toEqual([]);
});

// Start a click run and wait for THIS run's DONE: after an earlier run #progressText still reads 완료 (DONE), so
// waiting on that text alone can return before the new run's lines are even sent (a race CI hit). Waits for one more
// CLICKRUN on the virtual board, then for the session that run opened to end done.
async function startAndFinish(page) {
  const runs = () => page.evaluate(() => window.benchApp.t.board.sent.filter((l) => l.startsWith("CLICKRUN")).length);
  const before = await runs();
  await page.click("#startBtn");
  await expect.poll(runs, { timeout: 10_000 }).toBe(before + 1);
  await expect.poll(() => page.evaluate(() => (window.benchApp.session || {}).end), { timeout: 10_000 }).toBe("done");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 10_000 });
}

// lines the page sent other than its status queries (STATUS; DUTINFO, fw 0.11.9: asked once on connect for a DUT already enumerated)
const nonStatus = (page) => page.evaluate(() => window.benchApp.log.filter((l) => l.startsWith("> ")).map((l) => l.slice(2)).filter((l) => l !== "STATUS" && l !== "DUTINFO"));

test("closer limits: a plan over the 50 % duty is explained with a valid setting before start; nothing goes to the board", async ({ page }) => {
  const errors = await open(page, { flagRate: 0 });
  await connectMock(page);
  await expect(page.locator("#infoCloser")).toHaveText("일반 스위치 · 1회 최대 498 ms · 듀티 50 %");
  await expect(page.locator("#infoHb")).toContainText("10 s 안에 PC 신호 필요 · 페이지가 2 s마다 STATUS");
  await expect(page.locator("#infoHb")).toContainText("안전 정지 없음");
  await expect(page.locator("#infoReset")).toHaveText("전원 투입 (POR) (por)");
  await expect(page.locator("#closerInfo")).toContainText("보드: 일반 스위치 · 1회 최대 498 ms · 듀티 50 %");
  await page.fill("#deviceName", "duty");
  await page.selectOption("#stimMode", "fixed");
  await page.fill("#clickInterval", "100");
  await page.fill("#clickHold", "51");
  // shown live under the settings, before anything is sent
  await expect(page.locator("#closerCheck")).toContainText("누름 유지/간격(듀티) 51 %가 최대 50 %를 넘습니다 (펌웨어 클로저 한계, 일반 스위치)");
  await expect(page.locator("#closerCheck")).toContainText("누름 유지를 50 ms 이하로 줄이기 또는 간격을 102 ms 이상으로 늘리기");
  await expect(page.locator("#closerCheck")).toHaveAttribute("data-warn", "true");
  await page.click("#startBtn");
  await expect(page.locator('.alert[data-key="run"]')).toContainText("최대 50 %");
  await expect(page.locator('.alert[data-key="run"]')).toContainText("간격을 102 ms 이상으로 늘리기");
  expect((await nonStatus(page)).filter((l) => /^(CLICKCH|CLICKRUN|STIM|DUTPOLL|CLOSERLIM)/.test(l))).toEqual([]);
  // RAND: the range mean (36-84 / 85-140 ms = 53.3 %) is refused even though the board would only see CLICKRUN 100 60
  await page.selectOption("#stimMode", "rand");
  await page.fill("#clickHold", "60");
  await expect(page.locator("#closerCheck")).toContainText("무작위 범위의 평균 듀티 53.3 %");
  // the default random settings pass, with a note on the worst random cycle
  await page.fill("#clickHold", "40");
  await expect(page.locator("#closerCheck")).toHaveAttribute("data-warn", "false");
  await expect(page.locator("#closerCheck")).toContainText("56/60 ms");
  await page.fill("#clickInterval", "50");
  await page.fill("#clickHold", "25");
  await page.selectOption("#stimMode", "fixed");
  await page.fill("#clickCount", "10");
  await expect(page.locator("#closerCheck")).toHaveText("");
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 10_000 });
  expect(await nonStatus(page)).toContain("CLICKRUN 50 25 10");
  expect(errors).toEqual([]);
});

test("클로저 모드 홀 센서: sends CLOSERLIM HALL, shows the active limits, checks runs against 20 ms / 10 %, resends after a board reset", async ({ page }) => {
  const errors = await open(page, { flagRate: 0 });
  await connectMock(page);
  await page.fill("#deviceName", "hall keyboard");
  await expect(page.locator("#closerMode")).toHaveValue("switch");
  await expect(page.locator("#hallHelp summary")).toHaveText("홀 센서 출력에 직접 물릴 때 (요약)");
  await page.click("#hallHelp summary");
  await expect(page.locator("#hallHelp")).toContainText("시간 한계일 뿐 전류를 허용해 주지 않습니다");
  await expect(page.locator("#hallHelp")).toContainText("B = 같은 센서의 GND");
  await expect(page.locator("#hallHelp")).toContainText("B = 같은 센서의 VDD");
  await expect(page.locator("#hallHelp")).toContainText("기계식");
  await expect(page.locator('#hallHelp a[href="../../hardware/README.md"]')).toHaveCount(1);
  await page.selectOption("#closerMode", "hall");
  await expect(page.locator("#infoCloser")).toHaveText("홀 센서 · 1회 최대 20 ms · 듀티 10 %");
  expect(await nonStatus(page)).toEqual(["CLOSERLIM HALL"]);
  await expect(page.locator('.alert[data-key="closer"]')).toContainText("홀 센서 (1회 최대 20 ms, 듀티 10 %)");
  // default 100 / 40 does not fit HALL: reason + suggestion, nothing sent
  await expect(page.locator("#closerCheck")).toContainText("무작위 유지 최대 56 ms가 클로저 한계(홀 센서: 1회 최대 20 ms)를 넘습니다");
  await page.click("#startBtn");
  await expect(page.locator('.alert[data-key="run"]')).toContainText("누름 유지를 10 ms 이하로 줄이기");
  expect((await nonStatus(page)).filter((l) => /^(CLICKCH|CLICKRUN)/.test(l))).toEqual([]);
  await page.fill("#clickInterval", "200");
  await page.fill("#clickHold", "14");
  await page.fill("#clickCount", "8");
  await startAndFinish(page);
  let sent = await nonStatus(page);
  expect(sent.filter((l) => l.startsWith("CLOSERLIM"))).toEqual(["CLOSERLIM HALL"]); // the board is already at HALL
  expect(sent).toContain("CLICKRUN 200 14 8");
  await expect(page.locator("#resultMeta")).toContainText("클로저 홀 센서 (20 ms/10 %)");
  const json = JSON.parse((await download(page, "#exportJson")).text);
  expect(json.meta.closer_profile).toBe("hall");
  expect(json.meta.closer_max_ms).toBe(20);
  expect(json.meta.closer_duty_pct).toBe(10);
  expect(json.meta.failsafe).toBe("");
  // the board resets (watchdog): limits back to SWITCH, reset cause shown, HALL goes out again before the next run
  await page.evaluate(() => window.benchApp.t.board.reboot("iwdg"));
  await expect(page.locator('.alert[data-key="reset"]')).toContainText("워치독 (IWDG)", { timeout: 5000 });
  await expect(page.locator("#infoReset")).toHaveText("워치독 (IWDG): 펌웨어가 멈춰 재시작됨 (iwdg)");
  await expect(page.locator("#infoReset")).toHaveAttribute("data-warn", "true");
  await expect(page.locator("#infoCloser")).toHaveText("일반 스위치 · 1회 최대 498 ms · 듀티 50 %");
  await expect(page.locator("#closerMode")).toHaveValue("hall");
  await expect(page.locator("#closerInfo")).toContainText("측정 시작 때 CLOSERLIM HALL을 보냅니다");
  await startAndFinish(page);
  sent = await nonStatus(page);
  const last = sent.lastIndexOf("CLOSERLIM HALL");
  expect(sent.slice(last)).toEqual(["CLOSERLIM HALL", "DUTPOLL BINTERVAL", "CLICKCH b1 gnd sense", "STIM RAND 120 280 8 20", "CLICKRUN 200 14 8"]);
  await expect(page.locator("#infoCloser")).toHaveText("홀 센서 · 1회 최대 20 ms · 듀티 10 %");
  if (shots) {
    mkdirSync(shots, { recursive: true });
    await page.locator("#connCard").screenshot({ path: path.join(shots, "closer-board-info.png") });
    await page.locator("#clickForm").screenshot({ path: path.join(shots, "closer-mode.png") });
  }
  // back to SWITCH by hand
  await page.selectOption("#closerMode", "switch");
  await expect(page.locator("#infoCloser")).toHaveText("일반 스위치 · 1회 최대 498 ms · 듀티 50 %");
  expect((await nonStatus(page)).at(-1)).toBe("CLOSERLIM SWITCH");
  expect(errors).toEqual([]);
});

test("a board set to HALL elsewhere (terminal) pulls the control to HALL; the page never loosens it on its own", async ({ page }) => {
  await open(page, { flagRate: 0 });
  await connectMock(page);
  await page.fill("#deviceName", "terminal hall");
  await page.evaluate(() => window.benchApp.t.board.write("CLOSERLIM HALL\r\n"));
  await expect(page.locator("#closerMode")).toHaveValue("hall", { timeout: 5000 });
  await expect(page.locator('.alert[data-key="closer"]')).toContainText("‘클로저 모드’를 홀 센서 출력으로 맞췄습니다");
  // a custom terminal profile tighter than HALL: the page checks against it and sends no CLOSERLIM
  await page.evaluate(() => window.benchApp.t.board.write("CLOSERLIM 10 5\r\n"));
  await expect(page.locator("#infoCloser")).toHaveText("사용자 한계 · 1회 최대 10 ms · 듀티 5 %");
  await page.fill("#clickInterval", "200");
  await page.fill("#clickHold", "14");
  await expect(page.locator("#closerCheck")).toContainText("사용자 한계: 1회 최대 10 ms");
  await page.selectOption("#stimMode", "fixed");
  await page.fill("#clickHold", "10");
  await page.fill("#clickCount", "3");
  await startAndFinish(page);
  const sent = await nonStatus(page);
  expect(sent.filter((l) => l.startsWith("CLOSERLIM"))).toEqual([]);
  expect(sent).toContain("CLICKRUN 200 10 3");
});

test("클로저 모드 홀 센서: a reset just before Start (no STATE seen yet) still runs under HALL: fresh STATUS, CLOSERLIM, verify", async ({ page }) => {
  const errors = await open(page, { flagRate: 0 });
  await connectMock(page);
  await page.fill("#deviceName", "reset race");
  await page.selectOption("#closerMode", "hall");
  await expect(page.locator("#infoCloser")).toHaveText("홀 센서 · 1회 최대 20 ms · 듀티 10 %");
  await page.fill("#clickInterval", "200");
  await page.fill("#clickHold", "14");
  await page.fill("#clickCount", "8");
  // the watchdog resets the board and Start is pressed before the next heartbeat STATUS: the page still believes HALL
  await page.evaluate(() => {
    window.benchApp.t.board.reboot("iwdg");
    document.getElementById("startBtn").click();
  });
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 10_000 });
  const sent = await nonStatus(page);
  const last = sent.lastIndexOf("CLOSERLIM HALL");
  expect(last).toBeGreaterThan(0);
  expect(sent.slice(last)).toEqual(["CLOSERLIM HALL", "DUTPOLL BINTERVAL", "CLICKCH b1 gnd sense", "STIM RAND 120 280 8 20", "CLICKRUN 200 14 8"]);
  // a fresh STATUS opened the start sequence, another came right before STIM + CLICKRUN
  const log = await page.evaluate(() => window.benchApp.log.filter((l) => l.startsWith("> ")).map((l) => l.slice(2)));
  const run = log.lastIndexOf("CLICKRUN 200 14 8");
  expect(log.slice(run - 2, run + 1)).toEqual(["STATUS", "STIM RAND 120 280 8 20", "CLICKRUN 200 14 8"]);
  expect(log.slice(log.lastIndexOf("CLOSERLIM HALL") - 1, log.lastIndexOf("CLOSERLIM HALL") + 1)).toEqual(["STATUS", "CLOSERLIM HALL"]);
  expect(await page.evaluate(() => window.benchApp.t.board.cl.prof)).toBe("hall");
  expect(errors).toEqual([]);
});

test("클로저 모드: tighter custom board limits are kept, looser ones are tightened to the component-wise minimum", async ({ page }) => {
  await open(page, { flagRate: 0 });
  await connectMock(page);
  await page.fill("#deviceName", "custom limits");
  // a terminal line to the board once it is idle again (a run just done: STATUS run=0 seen, Start back)
  const board = async (l) => {
    await expect(page.locator("#startBtn")).toBeEnabled();
    await page.evaluate((l) => window.benchApp.t.board.write(`${l}\r\n`), l);
  };
  const boardCl = () => page.evaluate(() => (({ prof, maxMs, duty }) => ({ prof, maxMs, duty }))(window.benchApp.t.board.cl));
  // CLOSERLIM 10 5 from a terminal, then 홀 센서 chosen: the board stays at 10 ms / 5 %, nothing is sent
  await board("CLOSERLIM 10 5");
  await expect(page.locator("#infoCloser")).toHaveText("사용자 한계 · 1회 최대 10 ms · 듀티 5 %");
  await page.selectOption("#closerMode", "hall");
  await expect(page.locator('.alert[data-key="closer"]')).toContainText("보드가 이미 더 엄격한 한계(사용자 한계: 1회 최대 10 ms, 듀티 5 %)라 그대로 둡니다");
  expect((await nonStatus(page)).filter((l) => l.startsWith("CLOSERLIM"))).toEqual([]);
  expect(await boardCl()).toEqual({ prof: "custom", maxMs: 10, duty: 5 });
  await page.selectOption("#stimMode", "fixed");
  await page.fill("#clickInterval", "200");
  await page.fill("#clickHold", "10");
  await page.fill("#clickCount", "3");
  await startAndFinish(page);
  expect((await nonStatus(page)).filter((l) => l.startsWith("CLOSERLIM"))).toEqual([]);
  expect(await boardCl()).toEqual({ prof: "custom", maxMs: 10, duty: 5 });
  // a looser custom board (100 ms / 30 %) with 홀 센서 chosen: Start sets HALL first
  await board("CLOSERLIM 100 30");
  await expect(page.locator("#infoCloser")).toHaveText("사용자 한계 · 1회 최대 100 ms · 듀티 30 %");
  await expect(page.locator("#closerInfo")).toContainText("측정 시작 때 CLOSERLIM HALL을 보냅니다");
  await startAndFinish(page);
  let sent = await nonStatus(page);
  expect(sent.slice(sent.lastIndexOf("CLOSERLIM HALL"))).toEqual(["CLOSERLIM HALL", "DUTPOLL BINTERVAL", "CLICKCH b1 gnd sense", "STIM FIXED", "CLICKRUN 200 10 3"]);
  expect(await boardCl()).toEqual({ prof: "hall", maxMs: 20, duty: 10 });
  // tighter in one value only (10 ms / 30 %): custom limits that keep both (10 ms / 10 %)
  await board("CLOSERLIM 10 30");
  await expect(page.locator("#infoCloser")).toHaveText("사용자 한계 · 1회 최대 10 ms · 듀티 30 %");
  await expect(page.locator("#closerInfo")).toContainText("측정 시작 때 CLOSERLIM 10 10을 보냅니다");
  await startAndFinish(page);
  sent = await nonStatus(page);
  expect(sent).toContain("CLOSERLIM 10 10");
  expect(await boardCl()).toEqual({ prof: "custom", maxMs: 10, duty: 10 });
  await expect(page.locator("#resultMeta")).toContainText("10 ms/10 %");
  // the page set those custom limits itself: 일반 스위치 returns them to SWITCH
  await page.selectOption("#closerMode", "switch");
  await expect(page.locator("#infoCloser")).toHaveText("일반 스위치 · 1회 최대 498 ms · 듀티 50 %");
});

test("클로저 모드: while a CLOSERLIM is pending, Start and the mode control are blocked (no shared reply)", async ({ page }) => {
  const errors = await open(page, { flagRate: 0, replyDelayMs: { CLOSERLIM: 1000 } });
  await connectMock(page);
  await page.fill("#deviceName", "busy");
  await expect(page.locator("#startBtn")).toBeEnabled();
  await page.selectOption("#closerMode", "hall");
  await expect(page.locator("#startBtn")).toBeDisabled();
  await expect(page.locator("#closerMode")).toBeDisabled();
  await expect(page.locator("#startBtn")).toHaveAttribute("title", /클로저 한계를 바꾸는 중/);
  await expect(page.locator("#infoCloser")).toHaveText("홀 센서 · 1회 최대 20 ms · 듀티 10 %", { timeout: 5000 });
  await expect(page.locator("#startBtn")).toBeEnabled();
  await expect(page.locator("#closerMode")).toBeEnabled();
  expect((await nonStatus(page)).filter((l) => l.startsWith("CLOSERLIM"))).toEqual(["CLOSERLIM HALL"]);
  expect(errors).toEqual([]);
});

test("firmware 0.11.4: no closer limits on the board, the page keeps 498 ms / 50 % and refuses the hall mode", async ({ page }) => {
  await open(page, { flagRate: 0, fw: "0.11.4" });
  await connectMock(page, "0.11.4");
  await page.fill("#deviceName", "old fw");
  await expect(page.locator("#infoCloser")).toHaveText("펌웨어에 없음 (페이지가 498 ms · 50 %로 막음)");
  await expect(page.locator("#infoReset")).toHaveText("없음 (펌웨어 0.11.4, 0.11.5부터)");
  await page.selectOption("#closerMode", "hall");
  await expect(page.locator("#closerInfo")).toContainText("0.11.5 이상 필요");
  await page.click("#startBtn");
  await expect(page.locator('.alert[data-key="run"]')).toContainText("클로저 한계(CLOSERLIM)가 없어 홀 센서 출력을 구동할 수 없습니다");
  expect((await nonStatus(page)).filter((l) => /^(CLOSERLIM|CLICKCH|CLICKRUN)/.test(l))).toEqual([]);
  await page.selectOption("#closerMode", "switch");
  await page.selectOption("#stimMode", "fixed");
  await page.fill("#clickHold", "51");
  await page.click("#startBtn");
  await expect(page.locator('.alert[data-key="run"]')).toContainText("최대 50 %");
});

test("fail-safe heartbeat: a page that stops talking gets a board stop, a Korean explanation and an exportable partial run", async ({ page }) => {
  const errors = await open(page, { flagRate: 0 });
  await connectMock(page);
  await page.evaluate(() => window.benchApp.t.board.write("HEARTBEAT 2000\r\n"));
  await page.fill("#deviceName", "frozen tab");
  await page.fill("#clickInterval", "50");
  await page.fill("#clickHold", "20");
  await page.fill("#clickCount", "1000");
  await page.click("#startBtn");
  await expect.poll(() => page.evaluate(() => window.benchApp.session?.samples.length || 0)).toBeGreaterThan(4);
  // the tab "freezes": no more STATUS (as if the browser stopped every timer of the page)
  await page.evaluate(() => window.benchApp.statusTimer.stop());
  await expect(page.locator('.alert[data-key="failsafe"]')).toContainText("PC 응답 없음으로 보드가 측정을 멈췄습니다 (하트비트 2 s)", { timeout: 6000 });
  await expect(page.locator('.alert[data-key="failsafe"]')).toContainText("모든 출력이 꺼졌습니다");
  await expect(page.locator('.alert[data-key="failsafe"]')).toContainText("PC 절전을 끄고");
  await expect(page.locator("#progressText")).toContainText("중지됨 (STOPPED) · 보드 안전 정지 (heartbeat)");
  await expect(page.locator("#infoHb")).toContainText("안전 정지 1회 (마지막: heartbeat)");
  await expect(page.locator("#startBtn")).toBeEnabled();
  expect(await page.evaluate(() => window.benchApp.t.board.run)).toBeNull();
  const csv = await download(page, "#exportCsv");
  expect(csv.text).toContain("# end,stopped");
  expect(csv.text).toContain("# failsafe,heartbeat");
  expect(csv.text).toContain("# closer_profile,switch");
  // a new run clears the message
  await page.evaluate(() => window.benchApp.t.board.write("HEARTBEAT 10000\r\n"));
  await page.fill("#clickCount", "3");
  await page.click("#startBtn");
  await expect(page.locator('.alert[data-key="failsafe"]')).toHaveCount(0);
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 10_000 });
  expect(errors).toEqual([]);
});

test("heartbeat in normal use: STATUS keeps a 3 s board heartbeat alive through a run, configuring included", async ({ page }) => {
  await open(page, { flagRate: 0, replyDelayMs: { CLICKCH: 1200 } });
  await connectMock(page);
  await page.evaluate(() => window.benchApp.t.board.write("HEARTBEAT 3000\r\n"));
  await page.fill("#deviceName", "alive");
  await page.fill("#clickInterval", "40");
  await page.fill("#clickHold", "15");
  await page.fill("#clickCount", "200"); // ~8 s
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 20_000 });
  const log = await page.evaluate(() => window.benchApp.log);
  expect(log.some((l) => l.includes("FAILSAFE"))).toBe(false);
  // STATUS kept its 2 s pace while running
  const statuses = await page.evaluate(() => window.benchApp.t.board.sent.filter((l) => l === "STATUS").length);
  expect(statuses).toBeGreaterThanOrEqual(4);
});

test("heartbeat at the 2 s minimum: STATUS every hb_ms / 3 survives a STATUS delivered 100 ms late", async ({ page }) => {
  const errors = await open(page, { flagRate: 0 });
  await connectMock(page);
  await page.evaluate(() => window.benchApp.t.board.write("HEARTBEAT 2000\r\n"));
  await expect.poll(() => page.evaluate(() => window.benchApp.statusTimer.every)).toBe(666);
  await expect(page.locator("#infoHb")).toContainText("2 s 안에 PC 신호 필요 · 페이지가 0.666 s마다 STATUS");
  // every second STATUS reaches the board 100 ms late (lines keep their order)
  await page.evaluate(() => {
    const t = window.benchApp.t;
    const orig = t.send;
    let n = 0;
    let q = Promise.resolve();
    t.send = (l) => (q = q.then(() => new Promise((r) => setTimeout(r, l === "STATUS" && ++n % 2 === 0 ? 100 : 0))).then(() => orig(l)));
  });
  await page.fill("#deviceName", "hb 2000");
  await page.fill("#clickInterval", "40");
  await page.fill("#clickHold", "15");
  await page.fill("#clickCount", "200"); // ~8 s
  await page.click("#startBtn");
  await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 20_000 });
  const log = await page.evaluate(() => window.benchApp.log);
  expect(log.some((l) => l.includes("FAILSAFE"))).toBe(false);
  expect(errors).toEqual([]);
});

test("background tab: opened from disk the heartbeat is a page timer, and a hidden tab during a run says what will happen", async ({ page }) => {
  await open(page, { flagRate: 0 });
  await connectMock(page);
  expect(await page.evaluate(() => window.benchApp.statusTimer.kind)).toBe("timer");
  await expect(page.locator("#infoHb")).toContainText("탭이 앞에 있을 때만 확실 (파일로 열림)");
  await page.fill("#deviceName", "hidden");
  await page.fill("#clickCount", "1000");
  await page.click("#startBtn");
  await expect(page.locator("#runState")).toHaveText("측정 중…");
  const setVis = (v) =>
    page.evaluate((v) => {
      Object.defineProperty(document, "visibilityState", { configurable: true, get: () => v });
      document.dispatchEvent(new Event("visibilitychange"));
    }, v);
  await setVis("hidden");
  await expect(page.locator('.alert[data-key="hidden"]')).toContainText("보드가 10초 안에 측정을 안전하게 멈춥니다(FAILSAFE heartbeat)");
  await setVis("visible");
  await expect(page.locator('.alert[data-key="hidden"]')).toHaveCount(0);
  await page.click("#stopBtn");
  await expect(page.locator("#runState")).toContainText("준비됨");
});

test("background tab over http: the worker clock keeps STATUS going with the page's own timer gone (throttled)", async ({ page }) => {
  const server = await serveBench();
  try {
    await page.addInitScript(() => (window.BENCH_MOCK_OPTIONS = { seed: 5, flagRate: 0 }));
    const errors = [];
    page.on("pageerror", (e) => errors.push(e.message));
    await page.goto(server.url);
    await page.check("#useMock");
    await page.click("#connectBtn");
    await expect(page.locator("#connPill")).toHaveText("가상 보드 연결됨");
    await expect.poll(() => page.evaluate(() => window.benchApp.statusTimer.kind)).toBe("worker");
    await expect(page.locator("#infoHb")).toContainText("백그라운드에서도 유지 (워커)");
    await page.evaluate(() => window.benchApp.t.board.write("HEARTBEAT 3000\r\n"));
    // the clocks restart at hb_ms / 3 once the board reports it; wait for that (and the new worker) first
    await expect.poll(() => page.evaluate(() => window.benchApp.statusTimer.every)).toBe(1000);
    await expect.poll(() => page.evaluate(() => window.benchApp.statusTimer.kind)).toBe("worker");
    // the main-thread clock is gone, as in a throttled hidden tab; only the worker drives STATUS now
    await page.evaluate(() => clearInterval(window.benchApp.statusTimer.timer));
    await page.fill("#deviceName", "worker");
    await page.fill("#clickInterval", "40");
    await page.fill("#clickHold", "15");
    await page.fill("#clickCount", "200");
    await page.click("#startBtn");
    await expect(page.locator("#progressText")).toContainText("완료 (DONE)", { timeout: 20_000 });
    const st = await page.evaluate(() => ({ ticks: window.benchApp.statusTimer.ticks, log: window.benchApp.log.filter((l) => l.includes("FAILSAFE")) }));
    expect(st.log).toEqual([]);
    expect(st.ticks.worker).toBeGreaterThanOrEqual(3);
    expect(errors).toEqual([]);
  } finally {
    server.close();
  }
});

test("background tab on a site whose CSP blocks the worker: timer clock, and the warning says the background clock is unavailable (not file://)", async ({ page }) => {
  const server = await serveBench({ "content-security-policy": "default-src 'self'; script-src 'self'; worker-src 'none'" });
  try {
    await page.addInitScript(() => (window.BENCH_MOCK_OPTIONS = { seed: 5, flagRate: 0 }));
    const errors = [];
    page.on("pageerror", (e) => errors.push(e.message));
    await page.goto(server.url);
    await page.check("#useMock");
    await page.click("#connectBtn");
    await expect(page.locator("#connPill")).toHaveText("가상 보드 연결됨");
    await page.waitForTimeout(500);
    expect(await page.evaluate(() => window.benchApp.statusTimer.kind)).toBe("timer");
    await expect(page.locator("#infoHb")).toContainText("탭이 앞에 있을 때만 확실 (백그라운드 클록(워커) 사용 불가)");
    await page.fill("#deviceName", "csp");
    await page.fill("#clickCount", "1000");
    await page.click("#startBtn");
    await expect(page.locator("#runState")).toHaveText("측정 중…");
    await page.evaluate(() => {
      Object.defineProperty(document, "visibilityState", { configurable: true, get: () => "hidden" });
      document.dispatchEvent(new Event("visibilitychange"));
    });
    const hidden = page.locator('.alert[data-key="hidden"]');
    await expect(hidden).toContainText("백그라운드 하트비트(워커)를 쓸 수 없어(사이트 보안 설정 등으로 막힘)");
    await expect(hidden).toContainText("이 탭을 화면에 보이게 앞에 두세요");
    await expect(hidden).not.toContainText("file://");
    await page.click("#stopBtn");
    await expect(page.locator("#runState")).toContainText("준비됨");
    expect(errors).toEqual([]);
  } finally {
    server.close();
  }
});

test("fail-safe port: the leftover stop from the previous connection is shown as information and the page connects normally", async ({ page }) => {
  const errors = await open(page, { flagRate: 0 });
  await connectMock(page);
  await page.fill("#deviceName", "port");
  await page.fill("#clickCount", "1000");
  await page.click("#startBtn");
  await expect.poll(() => page.evaluate(() => window.benchApp.session?.samples.length || 0)).toBeGreaterThan(2);
  await page.evaluate(() => window.benchApp.t.onGone(new Error("탭 닫힘 (시험)")));
  await expect(page.locator("#connPill")).toHaveText("연결 안 됨");
  await page.click("#connectBtn");
  await expect(page.locator('.alert[data-key="failsafe"]')).toContainText("이전 연결에서: 시리얼 포트가 닫혀 보드가 측정을 멈췄습니다");
  await expect(page.locator('.alert[data-key="failsafe"]')).toHaveClass(/info/);
  await expect(page.locator('.alert[data-key="reconnect"]')).toHaveCount(0); // the board had stopped by itself
  await expect(page.locator("#startBtn")).toBeEnabled();
  await expect(page.locator("#infoHb")).toContainText("안전 정지 1회 (마지막: port)");
  const log = await page.evaluate(() => window.benchApp.log);
  expect(log.indexOf("ERR;cmd=FAILSAFE;reason=port")).toBeLessThan(log.indexOf("STOPPED"));
  expect(errors).toEqual([]);
});

for (const [why, act, text] of [
  ["dut", (b) => b.detachDut(), "측정 중 DUT(J6)가 분리되어 보드가 측정을 멈췄습니다"],
  ["guard", (b) => b.tripGuard("pulse"), "안전 가드가 작동해 보드가 측정을 멈췄습니다"],
]) {
  test(`fail-safe ${why} during a run: Korean reason and next step, session ends stopped`, async ({ page }) => {
    await open(page, { flagRate: 0 });
    await connectMock(page);
    await page.fill("#deviceName", why);
    await page.click("#tabSensor");
    await page.fill("#solCount", "1000");
    await page.click("#startBtn");
    await expect.poll(() => page.evaluate(() => window.benchApp.session?.samples.length || 0)).toBeGreaterThan(2);
    await page.evaluate(`(${act.toString()})(window.benchApp.t.board)`);
    await expect(page.locator('.alert[data-key="failsafe"]')).toContainText(text);
    await expect(page.locator('.alert[data-key="failsafe"]')).toContainText("→ ");
    await expect(page.locator("#progressText")).toContainText(`보드 안전 정지 (${why})`);
    expect(await page.evaluate(() => window.benchApp.session.failsafe)).toBe(why);
    expect(await page.evaluate(() => window.benchApp.t.board.run)).toBeNull();
  });
}

// ------------------------------------------------------------ 모션 플롯 tab (MCAP, firmware 0.11.7+; supplementary)
test("모션 플롯 tab: record on the virtual board, stats and plots, CSV export and import, latency start stays off", async ({ page }) => {
  const errors = await open(page, { preset: "hs-8k" });
  await connectMock(page);
  await page.fill("#deviceName", "가상 8 kHz 마우스");
  await page.click("#tabMotion");
  await expect(page.locator("#tabMotion")).toHaveAttribute("aria-selected", "true");
  await expect(page.locator("#motionForm")).toBeVisible();
  await expect(page.locator("#clickForm")).toBeHidden();
  await expect(page.locator("#stimBox")).toBeHidden();
  await expect(page.locator("#motionForm")).toContainText("기본 지표는 결과의 ‘실 폴링레이트’");
  // the latency Start is off in this tab, with the reason
  await expect(page.locator("#startBtn")).toBeDisabled();
  await expect(page.locator("#startBtn")).toHaveAttribute("title", /모션 플롯 탭/);
  await page.fill("#motionSecs", "2");
  await page.click("#motionBtn");
  await expect(page.locator("#runState")).toContainText("모션 기록 중");
  await expect(page.locator("#motionBtn")).toBeDisabled();
  await expect(page.locator("#tabClick")).toBeDisabled();
  await expect(page.locator("#motionStats .mtile")).not.toHaveCount(0, { timeout: 15_000 });
  await expect(page.locator("#runState")).not.toContainText("모션 기록 중");
  const rate = page.locator("#motionStats .mtile", { hasText: "리포트율" });
  await expect(rate.locator("b")).toHaveText(/^[78],\d{3} Hz$/);
  await expect(page.locator("#motionStats .mtile", { hasText: "건너뜀 간격" })).toBeVisible();
  await expect(page.locator("#motionStats .mtile", { hasText: "링크 구멍" }).locator("b")).toHaveText("0곳");
  await expect(page.locator('.alert[data-key="motion"]')).toHaveCount(0);
  await expect(page.locator("#motionMeta")).toContainText("보드 기록");
  await expect(page.locator("#motionMeta")).toContainText("가상 보드 (실측 아님)");
  for (const id of ["mpInterval", "mpHist", "mpXY", "mpPath"]) expect(await page.locator(`#${id}`).evaluate((c) => c.width > 0 && c.height > 0)).toBe(true);
  expect(await page.locator("#log").textContent()).not.toContain("MCD;"); // thousands of packed lines are not logged
  const csv = await download(page, "#motionCsv");
  expect(csv.name).toMatch(/^itlubs-motion-.+\.csv$/);
  expect(csv.text.charCodeAt(0)).toBe(0xfeff); // BOM for Excel (String.fromCharCode: the site sync forbids escapes)
  const body = csv.text.replace(/^﻿/, "");
  expect(body.split("\n")[0]).toMatch(/^"# itlubs-bench motion capture/);
  expect(body.split("\n")[2]).toBe("index,t_us,dt_us,dx,dy,buttons,wheel,flags");
  // import it back: same numbers
  const before = await rate.locator("b").textContent();
  await page.setInputFiles("#motionImport", { name: "back.csv", mimeType: "text/csv", buffer: Buffer.from(csv.text) });
  await expect(page.locator("#motionMeta")).toContainText("CSV 불러옴 (back.csv)");
  await expect(rate.locator("b")).toHaveText(before);
  await page.setInputFiles("#motionImport", { name: "bad.csv", mimeType: "text/csv", buffer: Buffer.from("index,latency\n") });
  await expect(page.locator('.alert[data-key="motion"]')).toContainText("CSV 불러오기 실패");
  // back to the latency tabs: Start works again
  await page.click("#tabClick");
  await expect(page.locator("#stimBox")).toBeVisible();
  await expect(page.locator("#startBtn")).toBeEnabled();
  expect(errors).toEqual([]);
  if (shots) {
    await page.click("#tabMotion");
    await page.addStyleTag({ content: ".top, .dock { display: none !important; }" }); // sticky bars would cover the panel
    await page.locator("#motionForm").screenshot({ path: path.join(shots, "motion-plot.png") });
  }
});

test("모션 플롯 tab: STOP discards the recording; firmware before 0.11.7 says why; CSV import works without a board", async ({ page }) => {
  await open(page, { mcapDeliverMs: 4000 });
  await page.click("#tabMotion");
  await expect(page.locator("#motionWhy")).toContainText("CSV 불러오기는 언제나 가능");
  await connectMock(page);
  await page.fill("#motionSecs", "5");
  await page.click("#motionBtn");
  await expect(page.locator("#runState")).toContainText("모션 기록 중");
  await page.click("#stopBtn");
  await expect(page.locator("#runState")).not.toContainText("모션 기록 중");
  await expect(page.locator("#motionMeta")).toHaveText("아직 기록이 없습니다.");
  expect(await page.evaluate(() => window.benchApp.t.board.mc)).toBeNull();
  await page.click("#disconnectBtn");
  await expect(page.locator("#connPill")).toHaveText("연결 안 됨");
});

for (const [order, preset, hz] of [
  ["kbd-first", "hs-8k", 8000],
  ["mouse-first", "hs-8k", 8000],
  ["kbd-first", "hs-hb2", 16000],
]) {
  test(`모션 플롯 tab: composite DUT (${order}, ${preset}): statistics use the mouse interface the board recorded`, async ({ page }) => {
    const errors = await open(page, { preset, dutComposite: order });
    await connectMock(page);
    // re-plug: DUT + one DUTIF per interface (the keyboard's 1 ms must not become the mouse's reference)
    await page.evaluate(() => window.benchApp.t.board.attachDut());
    await expect(page.locator("#infoDut")).toContainText("준비됨");
    await expect(page.locator("#infoDut")).toContainText(order === "kbd-first" ? "(1000 µs)" : preset === "hs-8k" ? "(125 µs)" : "(62.5 µs)");
    await page.click("#tabMotion");
    await page.fill("#motionSecs", "2");
    await page.click("#motionBtn");
    await expect(page.locator("#motionStats .mtile")).not.toHaveCount(0, { timeout: 15_000 });
    const mi = order === "kbd-first" ? 1 : 0;
    await expect(page.locator("#motionMeta")).toContainText(`인터페이스 ${mi}`);
    await expect(page.locator("#motionMeta")).toContainText(preset === "hs-8k" ? "선언 리포트 주기 125" : "선언 리포트 주기 62.5");
    const tile = (t) => page.locator("#motionStats .mtile", { hasText: t });
    const rateText = await tile("리포트율").locator("b").textContent();
    const rate = Number(rateText.replace(/[^\d]/g, ""));
    expect(Math.abs(rate - hz) / hz).toBeLessThan(0.05);
    await expect(tile("지터 p99")).toContainText("(선언)");
    if (preset === "hs-hb2") {
      await expect(tile("건너뜀 간격").locator("b")).toHaveText("고대역: 분류 안 함");
      await expect(tile("중복 간격").locator("b")).toHaveText("고대역: 분류 안 함");
    } else {
      await expect(tile("중복 간격").locator("b")).toHaveText(/^[0-2]개$/);
      await expect(tile("지터 p99")).toContainText("기준 125");
    }
    // CSV keeps the interface and its reference
    const csv = await download(page, "#motionCsv");
    await page.setInputFiles("#motionImport", { name: "back.csv", mimeType: "text/csv", buffer: Buffer.from(csv.text) });
    await expect(page.locator("#motionMeta")).toContainText("CSV 불러옴 (back.csv)");
    await expect(page.locator("#motionMeta")).toContainText(`인터페이스 ${mi}`);
    await expect(tile("리포트율").locator("b")).toHaveText(rateText);
    expect(errors).toEqual([]);
  });
}

test("모션 플롯 tab: lines lost at the end are a gap and a warning, never 0", async ({ page }) => {
  await open(page, { preset: "hs-8k", mcapCutTail: 2, mcapHoldLines: 3 });
  await connectMock(page);
  await page.click("#tabMotion");
  await page.fill("#motionSecs", "2");
  await page.click("#motionBtn");
  await expect(page.locator("#motionStats .mtile")).not.toHaveCount(0, { timeout: 15_000 });
  const gaps = page.locator("#motionStats .mtile", { hasText: "링크 구멍" });
  await expect(gaps.locator("b")).toHaveText("2곳");
  await expect(gaps).toContainText("줄 5");
  await expect(gaps).toContainText("끝 잘림");
  await expect(gaps).toHaveAttribute("data-warn", "true");
  const al = page.locator('.alert[data-key="motion"]');
  await expect(al).toContainText("PC가 기록 일부를 받지 못했습니다");
  await expect(al).toContainText("끝부분 잘림");
  // the CSV keeps the loss: imported, it still warns
  const csv = await download(page, "#motionCsv");
  await page.setInputFiles("#motionImport", { name: "lost.csv", mimeType: "text/csv", buffer: Buffer.from(csv.text) });
  await expect(page.locator("#motionMeta")).toContainText("CSV 불러옴 (lost.csv)");
  await expect(al).toContainText("끝부분 잘림");
  await expect(gaps.locator("b")).toHaveText("2곳");
});

test("모션 플롯 tab: CSV import is bounded (t_us 1e22, size cap) and a device name with , and = round-trips as one cell", async ({ page }) => {
  const errors = await open(page, { preset: "hs-8k" });
  await page.click("#tabMotion");
  const al = page.locator('.alert[data-key="motion"]');
  const head = "# itlubs-bench motion capture\n# meta {\"format\":1}\nindex,t_us,dt_us,dx,dy,buttons,wheel,flags\n";
  // the review's row: refused at once, the tab keeps working
  await page.setInputFiles("#motionImport", { name: "huge-t.csv", mimeType: "text/csv", buffer: Buffer.from(head + "0,1e22,0,0,0,0,0,0\n") });
  await expect(al).toContainText("CSV 불러오기 실패");
  await expect(al).toContainText("읽을 수 없습니다");
  await page.setInputFiles("#motionImport", { name: "late.csv", mimeType: "text/csv", buffer: Buffer.from(head + "0,0,0,0,0,0,0,0\n1,1e22,0,0,0,0,0,0\n") });
  await expect(al).toContainText("5번째 줄을 읽을 수 없습니다");
  expect(await page.evaluate(() => 1 + 1)).toBe(2); // not hung
  // larger than the cap: refused from file.size before reading (cap lowered for the test: a real 33 MB upload is
  // too heavy for the CI browser; the cap itself is unit-tested)
  const cap = await page.evaluate(() => window.BenchMotion.CSV.maxBytes);
  expect(cap).toBe(32 * 1024 * 1024);
  await page.evaluate(() => (window.BenchMotion.CSV.maxBytes = 4096));
  await page.setInputFiles("#motionImport", { name: "big.csv", mimeType: "text/csv", buffer: Buffer.alloc(8192, 0x20) });
  await expect(al).toContainText("파일이 너무 큽니다");
  await page.evaluate((c) => (window.BenchMotion.CSV.maxBytes = c), cap);
  // record with a device name that would split into cells and start a formula
  await connectMock(page);
  await page.fill("#deviceName", "abc,=1+1,xyz");
  await page.fill("#motionSecs", "1");
  await page.click("#motionBtn");
  await expect(page.locator("#motionStats .mtile")).not.toHaveCount(0, { timeout: 15_000 });
  const csv = await download(page, "#motionCsv");
  const lines = csv.text.replace(String.fromCharCode(0xfeff), "").split("\n");
  // one RFC 4180 cell: quoted, inner quotes doubled
  expect(lines[1]).toMatch(/^"# meta \{.*""device"":""abc,=1\+1,xyz"".*\}"$/);
  await page.setInputFiles("#motionImport", { name: "back.csv", mimeType: "text/csv", buffer: Buffer.from(csv.text) });
  await expect(page.locator("#motionMeta")).toContainText("CSV 불러옴 (back.csv)");
  await expect(page.locator("#motionMeta")).toContainText("abc,=1+1,xyz");
  expect(errors).toEqual([]);
});

test("모션 플롯 tab: firmware 0.11.6 has no MCAP", async ({ page }) => {
  await open(page, { fw: "0.11.6" });
  await connectMock(page, "0.11.6");
  await page.click("#tabMotion");
  await expect(page.locator("#motionBtn")).toBeDisabled();
  await expect(page.locator("#motionWhy")).toContainText("0.11.7 이상 필요");
});
