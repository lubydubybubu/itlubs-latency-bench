/* Page-flow helpers for the v0.9 measurement page: which step the person is on, run progress (elapsed / ETA),
 * friendly messages for Web Serial and firmware problems, and the remembered settings. Pure functions (no DOM,
 * no board I/O, nothing here can enable a control); window.BenchUi in the browser, module.exports under node. */
(function (root, factory) {
  const api = factory();
  if (typeof module === "object" && module.exports) module.exports = api;
  else root.BenchUi = api;
})(typeof self !== "undefined" ? self : this, function () {
  "use strict";

  // ------------------------------------------------------------ steps
  const STEPS = [
    { key: "connect", label: "연결" },
    { key: "dut", label: "DUT 확인" },
    { key: "setup", label: "모드·횟수" },
    { key: "run", label: "측정" },
    { key: "result", label: "결과·내보내기" },
  ];

  // s: { link, busy, fwOk, dutReady, nameSet, hasResults }
  // -> { current, steps: [{ key, label, state: done|current|todo|warn, hint }] }
  // Display only: the page's own start checks (canStart) stay the only gate.
  function stepState(s) {
    const connected = s.link === "connected";
    const done = {
      connect: connected,
      dut: connected && !!s.fwOk && !!s.dutReady,
      setup: connected && !!s.fwOk && !!s.nameSet,
      run: !!s.hasResults,
      result: false,
    };
    let current;
    if (s.busy) current = "run";
    else if (!connected) current = "connect";
    else if (!s.fwOk || !s.dutReady) current = "dut";
    else if (s.hasResults) current = "result";
    else if (!s.nameSet) current = "setup";
    else current = "run";
    const hints = {
      connect: connected ? "연결됨" : s.link === "connecting" ? "연결 중…" : s.link === "disconnecting" ? "연결 해제 중…" : "보드를 연결하세요",
      dut: !connected ? "연결 후 확인" : !s.fwOk ? "펌웨어 문제" : !s.dutReady ? "DUT 없음 (J6)" : "준비됨",
      setup: !s.nameSet ? "기기 이름 필요" : "확인됨",
      run: s.busy ? "측정 중" : s.hasResults ? "완료" : "대기",
      result: s.hasResults ? "저장 가능" : "결과 없음",
    };
    const steps = STEPS.map((st) => {
      let state = st.key === current ? "current" : done[st.key] ? "done" : "todo";
      if (st.key === "dut" && connected && (!s.fwOk || !s.dutReady) && state !== "current") state = "warn";
      return { key: st.key, label: st.label, state, hint: hints[st.key] };
    });
    return { current, steps };
  }

  // ------------------------------------------------------------ progress
  // "m:ss" (or "h:mm:ss"); null / negative / NaN -> "—"
  function formatDuration(ms) {
    if (ms === null || ms === undefined || !Number.isFinite(ms) || ms < 0) return "—";
    const t = Math.round(ms / 1000);
    const h = Math.floor(t / 3600);
    const m = Math.floor((t % 3600) / 60);
    const sec = String(t % 60).padStart(2, "0");
    return h ? `${h}:${String(m).padStart(2, "0")}:${sec}` : `${m}:${sec}`;
  }

  // { count, done, startedMs, nowMs, cycleMs } -> { pct, elapsedMs, etaMs }
  // ETA: from the measured pace once a few cycles are in, else from the configured cycle time.
  function progress(o) {
    const count = Math.max(0, o.count || 0);
    const done = Math.min(count, Math.max(0, o.done || 0));
    const pct = count ? (100 * done) / count : 0;
    const elapsedMs = Number.isFinite(o.startedMs) && Number.isFinite(o.nowMs) ? Math.max(0, o.nowMs - o.startedMs) : null;
    let etaMs = null;
    if (count && done >= count) etaMs = 0;
    else if (count && done >= 3 && elapsedMs) etaMs = (elapsedMs / done) * (count - done);
    else if (count && o.cycleMs > 0) etaMs = o.cycleMs * (count - done);
    return { pct, elapsedMs, etaMs };
  }

  // ------------------------------------------------------------ messages
  // What went wrong opening or talking to the port, and what to do next (Korean, one line each).
  function serialError(e) {
    const name = (e && e.name) || "";
    const msg = String((e && e.message) || e || "");
    if (name === "NotFoundError") return { kind: "info", text: "포트를 고르지 않았습니다. 다시 ‘보드 연결’을 누르고 목록에서 보드(VID 1209 / PID 0001)를 고르세요. 목록이 비어 있으면 USB-C ‘PC 연결 (웹, 전원)’ 포트에 꽂았는지 확인하세요." };
    if (name === "SecurityError") return { kind: "error", text: "브라우저가 시리얼 포트 접근을 막았습니다. 보안 주소(https) 또는 localhost에서 열었는지, 사이트 권한에서 ‘시리얼 포트’가 차단되지 않았는지 확인하세요." };
    if (name === "InvalidStateError" || name === "NetworkError" || /failed to open|already open|busy|access denied/i.test(msg))
      return { kind: "error", text: "포트를 열 수 없습니다. 다른 프로그램(시리얼 모니터, 다른 탭의 이 페이지 등)이 포트를 쓰고 있을 수 있습니다. 그 프로그램을 닫고, USB 케이블을 뽑았다 다시 꽂은 뒤 다시 연결하세요." };
    if (/Web Serial/.test(msg)) return { kind: "error", text: msg };
    return { kind: "error", text: `연결 실패: ${msg || name || "알 수 없는 오류"}. USB 케이블과 포트를 확인하고 다시 연결하세요.` };
  }

  // the port went away while connected
  function linkLost(e) {
    const msg = String((e && e.message) || e || "");
    return `보드 연결이 끊겼습니다${msg ? ` (${msg})` : ""}. USB 케이블이 빠졌거나 보드가 재시작했을 수 있습니다. 케이블을 확인하고 ‘보드 연결’을 다시 누르세요. 다시 연결하면 진행 중이던 측정은 페이지가 STOP으로 멈춥니다.`;
  }

  // next step after a firmware check (BenchProtocol.checkFirmware result); "" when supported
  function firmwareAdvice(check) {
    if (!check || check.ok) return "";
    if (!check.fw) return `${check.message} → 보드 전원과 USB 연결을 확인하고 연결 해제 후 다시 연결하세요. 계속되면 보드를 다시 켜 보세요.`;
    return `${check.message} → firmware/h743의 0.11.x 펌웨어를 보드에 올린 뒤 다시 연결하세요.`;
  }

  // ------------------------------------------------------------ remembered settings
  const SETTINGS_KEY = "itlubs-bench.settings.v1";
  // ids of the setup controls that are remembered, with what a stored value must look like
  const FIELDS = {
    clickTarget: /^(b[1-5]|k)$/,
    clickKey: /^\d{1,3}$/,
    clickWiring: /^(gnd|vcc|matrix)$/,
    clickOnset: /^(sense|act)$/,
    clickInterval: /^\d{1,5}$/,
    clickHold: /^\d{1,3}$/,
    clickCount: /^\d{1,6}$/,
    clickPoll: /^(binterval|frame)$/,
    solInterval: /^\d{1,5}$/,
    solDuration: /^\d{1,3}$/,
    solCount: /^\d{1,6}$/,
    solPoll: /^(binterval|frame)$/,
    solPollrate: /^(true|false)$/,
    stimMode: /^(fixed|rand|ab)$/,
    stimSpread: /^\d{1,2}$/,
    stimBlock: /^\d{1,6}$/,
    stimSeed: /^(|0x[0-9a-fA-F]{1,8}|\d{1,10})$/,
    closerMode: /^(switch|hall)$/,
    measureMode: /^(rest|continuous)$/,
    dutWireless: /^(true|false)$/,
  };

  // stored JSON text -> { mode, fields: { id: string } } with only well-formed entries (never throws)
  function parseSettings(text) {
    const out = { mode: "click", fields: {} };
    let o;
    try {
      o = JSON.parse(text || "null");
    } catch (_) {
      return out;
    }
    if (!o || typeof o !== "object") return out;
    if (o.mode === "click" || o.mode === "sensor") out.mode = o.mode;
    const f = o.fields && typeof o.fields === "object" ? o.fields : {};
    for (const [id, re] of Object.entries(FIELDS)) if (typeof f[id] === "string" && re.test(f[id])) out.fields[id] = f[id];
    return out;
  }
  function serializeSettings(mode, fields) {
    const clean = {};
    for (const [id, re] of Object.entries(FIELDS)) if (typeof fields[id] === "string" && re.test(fields[id])) clean[id] = fields[id];
    return JSON.stringify({ mode: mode === "sensor" ? "sensor" : "click", fields: clean });
  }

  return { STEPS, stepState, formatDuration, progress, serialError, linkLost, firmwareAdvice, SETTINGS_KEY, FIELDS, parseSettings, serializeSettings };
});
