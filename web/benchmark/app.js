/* itlubs-bench v0.9 measurement page: Web Serial (or the virtual board) <-> lib/protocol.js.
 * DOM only here; protocol, stats, export, upload and the mock board are in lib/ and unit-tested. */
(function () {
  "use strict";
  const P = window.BenchProtocol;
  const S = window.BenchStats;
  const X = window.BenchExport;
  const U = window.BenchUpload;
  const M = window.BenchMockBoard;
  const PR = window.BenchPollrate;
  const UI = window.BenchUi;
  const $ = (id) => document.getElementById(id);
  const PAGE = "itlubs-bench web 1.0.0 (web/benchmark)";
  const REPLY_MS = 1500;
  const STOP_MS = 2000;
  const STATUS_EVERY_MS = 2000;
  // POLLRATE (firmware 0.11.1+): intervals per capture, how long a person gets to move the mouse, how long the
  // interval dump may take once asked for
  const POLL_N = 4000;
  const POLL_WINDOW_MS = 8000;
  const POLL_DUMP_MS = 5000;

  const app = {
    t: null, // transport { kind, send(line), close() }
    // Two explicit states drive every control (syncControls):
    //   link:  off -> connecting -> connected -> disconnecting -> off. Only connect() leaves "off" and only
    //          teardown() leaves "disconnecting" (always to "off"); no board line (DONE, STOPPED, STATE...) can
    //          move it, and while it is not "connected" board lines change nothing but pending waits.
    //   phase: run phase while connected: idle | configuring | running | stopping | unconfirmed | polling.
    //          polling = a stand-alone POLLRATE capture (no actuator moves; Start stays off, Stop stays on, STOP
    //          discards the capture on the board).
    // Invariants (board lines are not tied to a run, so none of them may unlock anything by itself):
    //   - Stop is enabled whenever the link is connecting or connected; STOP on an idle board is harmless.
    //   - Disconnect always sends STOP and waits briefly for STOPPED.
    //   - Start needs idleOk: a STATE;run=0 that answers a STATUS this page sent after the last event that
    //     could mean "a run may be active" (connect, start, STOP, RUN, DONE, STOPPED, STATE run=1, timeouts).
    //     DONE / STOPPED / STATE never set it by themselves; they only clear it and ask again.
    //   - DONE ends the current session only if its count= matches the run's count (firmware prints no run id).
    // Start is allowed only in: link connected, phase idle, idleOk, firmware supported, guard not latched.
    link: "off",
    phase: "idle",
    boardRun: null, // last run= / RUN / DONE seen: for messages only, never for enabling anything
    idleOk: false,
    idleEpoch: 0, // bumped by unconfirmIdle(); a STATE counts only if its STATUS was sent in the same epoch
    statusQ: [], // epochs of the STATUS queries sent and not yet answered (the board answers in order)
    op: 0, // start-sequence token: STOP, disconnect and guard trips bump it, so a pending start sends nothing more
    mode: "click",
    board: { fw: "", fwCheck: null, tbHz: null, guardLatched: 0, drops: 0 },
    dut: { state: "", vid: "", pid: "", speed: "", binterval: null, periodUs: null, poll: "", lost: 0, resync: 0, rate: null },
    guardTrips: [],
    session: null,
    waiters: [],
    statusTimer: null,
    stopTimer: null,
    log: [],
    series: null,
    alerts: new Map(),
    // Polling-rate ownership: every finished capture is one summary with a seq number, the connection it was
    // measured on and the DUT's vid/pid. A session owns its own copy (session.polling): a sensor run's capture,
    // or the live stand-alone result taken when the session starts (or attached once afterwards if the session
    // has none). Exports read only session.polling. app.poll is the live result of this connection and DUT:
    // cleared on connect, disconnect, firmware change and DUT change. On screen the newest result wins.
    conn: 0, // bumped on every connect
    pollSeq: 0,
    poll: null, // live: latest finished capture on this connection (stand-alone or sensor run)
    pollCap: null, // POLLRATE capture in progress { source, col, dut, session, resolve }
  };

  // ------------------------------------------------------------ alerts
  function alert(key, kind, text) {
    if (!text) app.alerts.delete(key);
    else app.alerts.set(key, { kind, text });
    const box = $("alerts");
    box.textContent = "";
    for (const [k, a] of app.alerts) {
      const div = document.createElement("div");
      div.className = `alert ${a.kind}`;
      div.dataset.key = k;
      div.textContent = a.text;
      box.appendChild(div);
    }
  }

  // ------------------------------------------------------------ transports
  function makeSendQueue(write) {
    let chain = Promise.resolve();
    return (line) => {
      const p = chain.then(() => write(line));
      chain = p.catch(() => {});
      return p;
    };
  }

  async function openSerial() {
    if (!("serial" in navigator)) throw new Error("이 브라우저는 Web Serial을 지원하지 않습니다. Chrome 또는 Edge 데스크톱에서 여세요 (또는 가상 보드를 켜세요).");
    const port = await navigator.serial.requestPort({ filters: [P.USB_IDS] });
    await port.open({ baudRate: 115200 });
    const t = { kind: "serial", port, reader: null, onLine: null, onGone: null, closing: false };
    const enc = new TextEncoder();
    t.send = makeSendQueue(async (line) => {
      if (!port.writable) throw new Error("포트에 쓸 수 없습니다.");
      const w = port.writable.getWriter();
      try {
        await w.write(enc.encode(`${line}\r\n`));
      } finally {
        w.releaseLock();
      }
    });
    t.close = async () => {
      t.closing = true;
      try { await t.reader?.cancel(); } catch (_) { /* already gone */ }
      try { await port.close(); } catch (_) { /* already closed */ }
    };
    (async () => {
      const dec = new TextDecoder();
      let buf = "";
      try {
        while (port.readable) {
          t.reader = port.readable.getReader();
          try {
            for (;;) {
              const { value, done } = await t.reader.read();
              if (done) break;
              buf += dec.decode(value, { stream: true });
              const parts = buf.split(/\r\n|\n|\r/);
              buf = parts.pop();
              for (const line of parts) if (line.trim() && t.onLine) t.onLine(line);
            }
          } finally {
            t.reader.releaseLock();
          }
          if (t.closing) break;
        }
      } catch (e) {
        if (!t.closing && t.onGone) t.onGone(e);
        return;
      }
      if (!t.closing && t.onGone) t.onGone(new Error("포트가 닫혔습니다."));
    })();
    return t;
  }

  // one virtual board per page: like real hardware it keeps running across disconnect / reconnect
  let mockBoard = null;
  function openMock() {
    const opts = Object.assign({ seed: (Date.now() & 0xffff) || 1 }, window.BENCH_MOCK_OPTIONS || {});
    const board = (mockBoard ||= new M.MockBoard(opts));
    const t = { kind: "mock", board, onLine: null, onGone: null };
    board.onLine = (line) => t.onLine && t.onLine(line);
    t.send = makeSendQueue(async (line) => board.write(`${line}\r\n`));
    t.close = async () => board.detach();
    return t;
  }

  // every line to the board goes through here: firmware limits are checked again right before writing
  async function send(line) {
    const why = P.checkCommand(line);
    if (why) throw new Error(`보내지 않음: ${line} (${why})`);
    if (!app.t) throw new Error("보드가 연결되어 있지 않습니다.");
    logLine(`> ${line}`);
    if (line !== "STATUS") return app.t.send(line);
    const tok = { epoch: app.idleEpoch };
    app.statusQ.push(tok);
    try {
      await app.t.send(line);
    } catch (e) {
      app.statusQ = app.statusQ.filter((x) => x !== tok);
      throw e;
    }
  }

  // wait for the first board line accepted by match(msg, line) (registered before the command is sent)
  // op: the start sequence waiting (invalidate() rejects its waiters at once)
  function expect(match, ms, what, op = null) {
    let w;
    const p = new Promise((resolve, reject) => {
      w = { match, resolve, reject, op };
      w.timer = setTimeout(() => {
        app.waiters = app.waiters.filter((x) => x !== w);
        reject(new Error(`보드 응답 없음 (${what})`));
      }, ms);
      app.waiters.push(w);
    });
    p.cancel = () => {
      clearTimeout(w.timer);
      app.waiters = app.waiters.filter((x) => x !== w);
    };
    return p;
  }
  async function request(line, match, what, op = null) {
    const reply = expect(match, REPLY_MS, what, op);
    try {
      await send(line);
    } catch (e) {
      reply.cancel();
      throw e;
    }
    return reply;
  }

  // ------------------------------------------------------------ connect / disconnect
  function setLink(next) {
    const ok = { off: ["connecting"], connecting: ["connected", "off"], connected: ["disconnecting", "off"], disconnecting: ["off"] };
    if (next !== app.link && !ok[app.link].includes(next)) throw new Error(`link ${app.link} -> ${next}`);
    app.link = next;
    syncControls();
  }

  async function connect() {
    if (app.link !== "off") return;
    const mock = $("useMock").checked;
    app.phase = "idle";
    setLink("connecting");
    alert("conn", "", "");
    try {
      const t = mock ? openMock() : await openSerial();
      if (app.link !== "connecting") return void (await t.close());
      app.t = t;
      app.conn++;
      clearLivePoll();
      t.onLine = (line) => onLine(t, line);
      t.onGone = (e) => {
        if (app.t !== t) return;
        alert("conn", "error", UI.linkLost(e));
        teardown();
      };
      app.board = { fw: "", fwCheck: null, tbHz: null, guardLatched: 0, drops: 0 };
      app.dut = { state: "", vid: "", pid: "", speed: "", binterval: null, periodUs: null, poll: "", lost: 0, resync: 0, rate: null };
      app.guardTrips = [];
      app.boardRun = null;
      app.statusQ = [];
      unconfirmIdle(); // only the STATUS reply below can confirm the board idle
      let st = null;
      try {
        st = await request("STATUS", (m) => m.type === "state", "STATUS");
      } catch (_) {
        st = null;
      }
      app.board.fwCheck = P.checkFirmware(st ? st.fw : null);
      alert("fw", app.board.fwCheck.ok ? "" : "error", UI.firmwareAdvice(app.board.fwCheck));
      if (app.link !== "connecting" || app.t !== t) return; // torn down meanwhile (cable pulled)
      app.statusTimer = setInterval(() => {
        if (app.link === "connected" && app.phase !== "configuring") send("STATUS").catch(() => {});
      }, STATUS_EVERY_MS);
      setLink("connected");
      setPhase("idle");
      // reconnect while a run is still active (cable pulled, page reloaded, reply lost): stop it first
      if (st && st.run) {
        alert("reconnect", "warn", "연결해 보니 보드가 측정 중이었습니다. 안전을 위해 STOP을 보냈습니다.");
        stop();
      }
    } catch (e) {
      const why = UI.serialError(e);
      alert("conn", why.kind, why.text);
      await teardown();
    }
  }

  // a run may be active (or the page cannot tell): Start stays off until a fresh STATUS says run=0
  function unconfirmIdle() {
    app.idleOk = false;
    app.idleEpoch++;
  }
  function queryStatus() {
    if ((app.link === "connected" || app.link === "connecting") && app.t) send("STATUS").catch(() => {});
  }

  // Disconnecting is one-way: from here only teardown() (-> off) changes the link, whatever the board sends.
  // It always sends STOP, whatever the page believes about the board.
  async function disconnect() {
    if (app.link !== "connected" && app.link !== "connecting") return;
    if (!app.t) return;
    setLink("disconnecting");
    unconfirmIdle();
    invalidate();
    clearInterval(app.statusTimer);
    app.statusTimer = null;
    clearTimeout(app.stopTimer);
    app.stopTimer = null;
    const ack = expect((m) => m.type === "stopped", STOP_MS, "STOPPED");
    try {
      await send("STOP");
      await ack;
      endSession("stopped");
    } catch (e) {
      ack.cancel();
      alert("stop", "error", `연결을 끊기 전 STOP 확인을 받지 못했습니다 (${e.message}). 보드 동작을 확인하세요.`);
    }
    await teardown();
  }

  // abandon any pending start sequence: its waiters reject now and it checks app.op after every await
  function invalidate() {
    app.op++;
    for (const w of app.waiters.filter((x) => x.op !== null)) {
      clearTimeout(w.timer);
      w.reject(new Error("중지됨"));
    }
    app.waiters = app.waiters.filter((x) => x.op === null);
  }

  async function teardown() {
    invalidate();
    clearInterval(app.statusTimer);
    clearTimeout(app.stopTimer);
    app.statusTimer = null;
    app.stopTimer = null;
    for (const w of app.waiters) {
      clearTimeout(w.timer);
      w.reject(new Error("연결 해제"));
    }
    app.waiters = [];
    const t = app.t;
    app.t = null;
    dropCapture("연결이 끊겨 폴링레이트 덤프를 받지 못했습니다.");
    clearLivePoll();
    if (app.session && app.session.end === "running") endSession("incomplete");
    app.boardRun = null;
    unconfirmIdle();
    app.statusQ = [];
    if (t) await t.close();
    alert("dutwarn", "", "");
    alert("boardrun", "", "");
    alert("reconnect", "", "");
    app.phase = "idle";
    setLink("off");
    setPhase("idle");
  }

  // ------------------------------------------------------------ board lines
  function logLine(line) {
    app.log.push(line);
    if (app.log.length > 400) app.log.splice(0, app.log.length - 400);
    scheduleLog();
  }
  let logPending = false;
  function scheduleLog() {
    if (logPending) return;
    logPending = true;
    requestAnimationFrame(() => {
      logPending = false;
      $("log").textContent = app.log.join("\n");
    });
  }

  function onLine(t, line) {
    if (t !== app.t) return; // a closed transport
    logLine(line.trim());
    const m = P.parseLine(line);
    if (!m) return;
    const w = app.waiters.find((x) => x.match(m, line));
    if (w) {
      clearTimeout(w.timer);
      app.waiters = app.waiters.filter((x) => x !== w);
      w.resolve(m);
    }
    // disconnecting: the line may answer the STOP above, but it never changes state or controls
    if (app.link !== "connected" && app.link !== "connecting") return;
    switch (m.type) {
      case "state":
        app.board.fw = m.fw;
        app.board.tbHz = m.tbHz;
        app.board.drops = m.drops;
        app.board.guardLatched = m.guardLatched;
        if (!app.board.fwCheck || app.board.fwCheck.fw?.raw !== m.fw) {
          if (app.board.fwCheck) clearLivePoll(); // another firmware answered: nothing measured before is live
          app.board.fwCheck = P.checkFirmware(m.fw);
          alert("fw", app.board.fwCheck.ok ? "" : "error", UI.firmwareAdvice(app.board.fwCheck));
        }
        Object.assign(app.dut, { state: m.dut, lost: m.dutLost, resync: m.dutResync });
        if (m.dut !== "configured" || !sameDut(app.poll && app.poll.dut, { vid: m.dutVid, pid: m.dutPid })) clearLivePoll();
        if (m.dut === "configured") Object.assign(app.dut, { vid: m.dutVid, pid: m.dutPid, speed: m.dutSpeed, binterval: m.dutBinterval, periodUs: m.dutPeriodUs });
        else app.dut.rate = null;
        if (!m.guardLatched) alert("guard", "", "");
        app.boardRun = m.run;
        {
          const tok = app.statusQ.shift(); // the STATUS this line answers; none = unsolicited
          if (m.run) unconfirmIdle();
          else if (tok && tok.epoch === app.idleEpoch) app.idleOk = true;
        }
        if (m.run && app.phase === "idle")
          alert("boardrun", "error", "보드가 측정 중입니다 (이 페이지가 시작하지 않았거나 응답을 놓쳤습니다). 중지 (STOP)를 누르세요.");
        else if (!m.run) alert("boardrun", "", "");
        setPhase(app.phase);
        break;
      case "dut":
        app.dut.state = m.state === "detached" ? "idle" : m.state === "attached" ? "enum" : m.state;
        if (m.state !== "configured" || !sameDut(app.poll && app.poll.dut, m)) clearLivePoll();
        if (m.state === "configured") Object.assign(app.dut, { vid: m.vid, pid: m.pid, speed: m.speed, poll: m.poll || app.dut.poll });
        if (m.state === "error") alert("dut", "error", `DUT 열거 실패: ${m.step} / ${m.reason}\n→ J6에 꽂힌 기기의 USB 케이블을 뽑았다 다시 꽂으세요. 계속되면 다른 케이블이나 허브 없는 직결로 시험하세요.`);
        else alert("dut", "", "");
        if (m.state !== "configured") app.dut.rate = null;
        renderBoard();
        break;
      case "dutif":
        if (m.fields.polled === "1") Object.assign(app.dut, { binterval: Number(m.fields.binterval), periodUs: Number(m.fields.period_us) });
        renderBoard();
        break;
      case "dutrate":
        app.dut.rate = m;
        renderBoard();
        break;
      case "dutpoll":
        app.dut.poll = m.mode;
        renderBoard();
        break;
      case "err":
        if (m.cmd === "GUARD") {
          app.board.guardLatched = 1;
          app.guardTrips.push(`${m.reason}${m.trips ? ` #${m.trips}` : ""}`);
          alert("guard", "error", `안전 가드 작동 (${m.reason}): 보드가 출력을 강제로 껐습니다. 측정을 멈추고 솔레노이드·배선을 확인하세요. 가드가 풀릴 때까지 측정을 막습니다.\n→ 구동 시간·누름 유지가 498 ms 이하인지, 솔레노이드가 걸려 있지 않은지 확인하세요. 계속 래치되어 있으면 보드 전원을 껐다 켜세요.`);
          renderBoard();
          if (app.phase === "running" || app.phase === "configuring") stop();
        } else if (m.cmd === "RX") {
          alert("rx", "warn", `보드가 명령 줄을 버렸습니다 (dropped=${m.dropped}).`);
        } else if (app.phase !== "configuring") {
          alert("err", "warn", `보드 오류: ${line.trim()}`);
        }
        break;
      case "res":
        onResult(m.sample);
        break;
      case "prd":
      case "pollrate":
        if (app.pollCap && app.pollCap.col.add(m)) finishCapture(app.pollCap);
        break;
      case "run":
        app.boardRun = true;
        unconfirmIdle();
        syncControls();
        break;
      case "done": {
        // completions carry no run id; count= is the only thing that ties DONE to a run
        unconfirmIdle();
        const s = app.session;
        const mine = s && s.end === "running" && m.count === s.settings.count && (app.phase === "running" || app.phase === "stopping" || app.phase === "unconfirmed");
        if (mine) {
          app.boardRun = false;
          endSession("done");
          setPhase("idle");
          // sensor run with a POLLRATE capture: the board prints it now (held during the run); if it is not
          // full yet, OFF makes it print what it has
          if (app.pollCap && app.pollCap.session === s) collectAfterRun(app.pollCap);
        } else {
          logLine(`(DONE;count=${m.count} does not match the current run: ignored)`);
          syncControls();
        }
        queryStatus();
        break;
      }
      case "stopped":
        dropCapture("STOP: 보드가 폴링레이트 캡처를 버렸습니다.");
        unconfirmIdle();
        queryStatus();
        app.boardRun = false;
        clearTimeout(app.stopTimer);
        app.stopTimer = null;
        alert("stop", "", "");
        alert("boardrun", "", "");
        endSession("stopped");
        setPhase("idle");
        break;
      default:
        break;
    }
  }

  function onResult(sample) {
    const s = app.session;
    if (!s || s.end !== "running" || sample.mode !== s.settings.mode) return;
    sample.basis = P.basisOf(sample, s.settings.wiring);
    s.samples.push(sample);
    s.lastIndex = Math.max(s.lastIndex || 0, sample.index);
    scheduleRender();
  }

  // ------------------------------------------------------------ run
  function formSettings() {
    const n = (id) => Number($(id).value);
    if (app.mode === "sensor")
      return P.planSensor({ intervalMs: n("solInterval"), durationMs: n("solDuration"), count: n("solCount"), dutPoll: $("solPoll").value, pollN: sensorPollN() });
    let target = $("clickTarget").value;
    if (target === "k") target = `k${$("clickKey").value.trim()}`;
    return P.planClick({ target, wiring: $("clickWiring").value, onset: $("clickOnset").value, intervalMs: n("clickInterval"), holdMs: n("clickHold"), count: n("clickCount"), dutPoll: $("clickPoll").value });
  }

  function startBlockedReason() {
    if (app.link !== "connected") return app.link === "disconnecting" ? "연결 해제 중…" : app.link === "connecting" ? "연결 중…" : "보드를 연결하세요.";
    if (!app.board.fwCheck || !app.board.fwCheck.ok) return app.board.fwCheck ? app.board.fwCheck.message : "펌웨어 확인 전입니다.";
    if (app.board.guardLatched) return "안전 가드가 래치되어 있습니다. 보드가 해제할 때까지 기다리세요.";
    if (!app.idleOk) return app.boardRun ? "보드가 측정 중입니다. 중지 (STOP)를 누르세요." : "보드가 멈춰 있는지 확인하는 중입니다 (STATUS).";
    return "";
  }

  function canStart() {
    return app.link === "connected" && app.phase === "idle" && !startBlockedReason();
  }

  async function start() {
    if (!canStart()) return;
    const blocked = startBlockedReason();
    if (blocked) return alert("run", "error", blocked);
    const name = $("deviceName").value.trim();
    if (!name) {
      $("deviceName").setAttribute("aria-invalid", "true");
      $("deviceNameHint").textContent = "측정 기기 이름을 입력하세요.";
      $("deviceName").scrollIntoView({ block: "center" });
      $("deviceName").focus();
      return alert("run", "error", "측정 기기 이름을 입력하세요 (결과 파일에 기록됩니다).\n→ 3단계 ‘측정 기기 이름’ 칸에 모델명을 적고 다시 ‘측정 시작’을 누르세요.");
    }
    const plan = formSettings();
    if (plan.error) return alert("run", "error", `${plan.error}\n→ 3단계 설정을 고친 뒤 다시 ‘측정 시작’을 누르세요.`);
    alert("run", "", "");
    alert("err", "", "");
    alert("dutwarn", app.dut.state === "configured" ? "" : "warn", app.dut.state === "configured" ? "" : app.mode === "sensor" ? "DUT가 열거되지 않았습니다. MOTION 시각(구동 → MOTION)만 기록되고 지연은 플래그 3이 됩니다." : "DUT가 열거되지 않았습니다. 결과는 모두 플래그 3(DUT 없음)이 됩니다.");
    const op = ++app.op;
    unconfirmIdle();
    // still this start, not stopped / disconnected meanwhile: checked after every await and right before
    // each line is queued, so nothing of the sequence is sent after a STOP
    const alive = () => app.op === op && app.link === "connected" && app.phase === "configuring" && !!app.t;
    setPhase("configuring");
    dropCapture("새 측정을 시작해 이전 폴링레이트 덤프를 버렸습니다.");
    let pollCap = null;
    let pollNote = plan.settings.mode !== "sensor" ? "" : !P.hasPollrate(app.board.fw) ? noPollrateNote() : !plan.settings.pollN ? "센서 측정 중 폴링레이트 기록을 껐습니다." : "";
    try {
      const lines = plan.lines;
      for (const line of lines.slice(0, -1)) {
        const cmd = line.split(" ")[0];
        if (!alive()) return;
        const isReply = { DUTPOLL: (m) => m.type === "dutpoll", POLLRATE: (m) => m.type === "pollrate" && m.state === "armed", CLICKCH: (m) => m.type === "clickch" }[cmd];
        const reply = await request(line, (m, raw) => isReply(m) || raw.startsWith(`ERR;cmd=${cmd}`), cmd, op);
        if (!alive()) return;
        if (reply.type === "err" && cmd === "POLLRATE") {
          // no polling capture is no reason to refuse the latency run
          pollNote = `보드가 POLLRATE를 거부했습니다 (${reply.reason}): 실측 폴링레이트 없음.`;
          continue;
        }
        if (reply.type === "err") throw new Error(`${line} → ERR ${reply.reason}`);
        if (cmd === "CLICKCH" && !P.clickchMatches(reply, plan.settings)) throw new Error(`${line} → 보드 설정이 다릅니다`);
        if (cmd === "POLLRATE") pollCap = newCapture("sensor");
      }
      const runLine = lines[lines.length - 1];
      const runCmd = runLine.split(" ")[0];
      if (!alive()) return;
      app.session = {
        page: PAGE,
        deviceName: name,
        mock: app.t.kind === "mock",
        startedAt: new Date().toISOString(),
        finishedAt: "",
        end: "running",
        board: { fw: app.board.fwCheck.fw.version, tbHz: app.board.tbHz },
        dut: { ...app.dut, rate: undefined },
        settings: plan.settings,
        samples: [],
        lastIndex: 0,
        polling: pollNote ? PR.summary({ dut: app.dut, note: pollNote }) : liveForSession(),
        conn: app.conn,
      };
      if (pollCap) pollCap.session = app.session;
      app.series = null;
      render();
      if (!alive()) return;
      const reply = await request(runLine, (m, raw) => m.type === "run" || raw.startsWith(`ERR;cmd=${runCmd}`), runCmd, op);
      if (!alive()) return;
      if (reply.type === "err") throw new Error(`${runLine} → ERR ${reply.reason}`);
      setPhase("running");
    } catch (e) {
      if (!alive()) return; // stopped or disconnected meanwhile: that path owns the state
      if (app.session && app.session.end === "running") endSession("incomplete");
      // a reply went missing or the board refused: it may still have started (the firmware activates a run
      // before it writes RUN), so always STOP and wait for STOPPED before another start
      alert("run", "error", `측정을 시작하지 못했습니다: ${e.message} · 안전을 위해 STOP을 보냈습니다.`);
      stop();
    }
  }

  async function stop() {
    if (!app.t || (app.link !== "connected" && app.link !== "connecting")) return;
    invalidate(); // a pending start sends nothing more
    unconfirmIdle();
    if (app.link === "connecting") {
      // connect() is still checking the board: just send STOP; STOPPED and the next STATUS settle the state
      send("STOP").catch((e) => alert("stop", "error", `STOP 전송 실패: ${e.message}`));
      return syncControls();
    }
    setPhase("stopping");
    clearTimeout(app.stopTimer);
    app.stopTimer = setTimeout(() => {
      app.stopTimer = null;
      if (app.phase !== "stopping") return;
      alert("stop", "error", "보드가 2초 안에 STOPPED로 답하지 않았습니다. 측정이 계속되고 있을 수 있습니다. 다시 중지하거나 연결을 확인하세요.");
      setPhase("unconfirmed");
    }, STOP_MS);
    try {
      await send("STOP");
    } catch (e) {
      clearTimeout(app.stopTimer);
      alert("stop", "error", `STOP 전송 실패: ${e.message}`);
      setPhase("unconfirmed");
    }
  }

  function endSession(end) {
    const s = app.session;
    if (!s || s.end !== "running") return;
    s.end = end;
    s.finishedAt = new Date().toISOString();
    render();
  }

  // ------------------------------------------------------------ polling rate (POLLRATE, firmware 0.11.1+)
  function noPollrateNote(fw = app.board.fw) {
    return `펌웨어 ${fw ? P.parseFw(fw).version : "?"}에는 POLLRATE가 없어 실측 폴링레이트를 낼 수 없습니다 (0.11.1 이상 필요).`;
  }
  function sensorPollN() {
    return $("solPollrate").checked && P.hasPollrate(app.board.fw) && app.dut.state === "configured" ? POLL_N : 0;
  }
  function newCapture(source) {
    const cap = { source, col: PR.collector(), dut: { ...app.dut, rate: undefined }, session: null, conn: app.conn, measuredAt: new Date().toISOString() };
    cap.finished = new Promise((resolve) => (cap.resolve = resolve));
    app.pollCap = cap;
    return cap;
  }
  function finishCapture(cap) {
    if (app.pollCap !== cap) return;
    app.pollCap = null;
    clearTimeout(cap.timer);
    const sum = PR.summary({ dut: cap.dut, capture: cap.col.result(), source: cap.source === "sensor" ? "sensor-run" : "standalone", measuredAt: cap.measuredAt });
    sum.dut = { vid: cap.dut.vid, pid: cap.dut.pid };
    sum.seq = ++app.pollSeq;
    sum.conn = cap.conn;
    if (cap.conn === app.conn) app.poll = sum; // newest live result, whatever its source
    if (cap.session) cap.session.polling = sum; // a sensor run owns its own capture
    else attachStandalone(sum);
    cap.resolve(true);
    render();
  }
  const sameDut = (a, b) => !!a && !!b && a.vid === b.vid && a.pid === b.pid;
  function clearLivePoll() {
    app.poll = null;
  }
  // the live result, if it may go into a session started now on this connection
  function liveForSession() {
    const p = app.poll;
    return p && p.conn === app.conn && P.hasPollrate(app.board.fw) && sameDut(p.dut, app.dut) ? p : null;
  }
  // a stand-alone result measured after a session ended fills that session once, if it has no measurement of its own
  function attachStandalone(sum) {
    const s = app.session;
    if (!s || s.end === "running" || s.conn !== sum.conn || (s.polling && s.polling.analysis) || !sameDut(sum.dut, s.dut) || !P.hasPollrate(s.board.fw)) return;
    s.polling = sum;
  }
  // the board discarded the capture (STOP), the link went away or a new run replaced it
  function dropCapture(note) {
    const cap = app.pollCap;
    if (!cap) return;
    app.pollCap = null;
    clearTimeout(cap.timer);
    if (cap.session && !cap.session.polling) cap.session.polling = PR.summary({ dut: cap.dut, note });
    cap.resolve(false);
  }
  // after DONE of a sensor run: OFF (harmless if the dump is already on its way), then wait for it
  function collectAfterRun(cap) {
    cap.timer = setTimeout(() => dropCapture("폴링레이트 덤프가 제시간에 오지 않았습니다."), POLL_DUMP_MS);
    if (!cap.col.done) send("POLLRATE OFF").catch(() => dropCapture("POLLRATE OFF를 보내지 못했습니다."));
  }
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

  function canPoll() {
    return canStart() && P.hasPollrate(app.board.fw) && app.dut.state === "configured";
  }

  // Stand-alone measurement: arm, the person moves the mouse, the board prints the intervals when it has
  // POLL_N of them; after POLL_WINDOW_MS OFF makes it print what it has. STOP (Stop button) discards it.
  async function pollStart() {
    if (!canPoll()) return;
    alert("poll", "", "");
    const op = ++app.op;
    const alive = () => app.op === op && app.link === "connected" && app.phase === "polling" && !!app.t;
    setPhase("polling");
    dropCapture("");
    const cap = newCapture("standalone");
    try {
      const reply = await request(`POLLRATE ${POLL_N}`, (m, raw) => (m.type === "pollrate" && m.state === "armed") || raw.startsWith("ERR;cmd=POLLRATE"), "POLLRATE", op);
      if (!alive()) return;
      if (reply.type === "err") throw new Error(`POLLRATE → ERR ${reply.reason}`);
      let got = await Promise.race([cap.finished, sleep(POLL_WINDOW_MS).then(() => null)]);
      if (!alive()) return;
      if (got === null) {
        const off = await request("POLLRATE OFF", (m, raw) => (m.type === "pollrate" && (m.state === "dumping" || m.state === "idle")) || raw.startsWith("ERR;cmd=POLLRATE"), "POLLRATE OFF", op);
        if (!alive()) return;
        if (off.type === "err") throw new Error(`POLLRATE OFF → ERR ${off.reason}`);
        got = await Promise.race([cap.finished, sleep(POLL_DUMP_MS).then(() => null)]);
        if (!alive()) return;
        if (got === null) throw new Error("간격 덤프가 제시간에 오지 않았습니다");
      }
      if (!got) throw new Error("캡처가 버려졌습니다");
      setPhase("idle");
    } catch (e) {
      if (!alive()) return; // STOP or disconnect owns the state
      dropCapture("");
      alert("poll", "error", `리포트 간격 측정 실패: ${e.message}`);
      setPhase("idle");
    }
  }

  const NOT_MEASURED = "아직 실측하지 않았습니다. ‘리포트 간격 측정’을 누르고 마우스를 몇 초 동안 계속 움직이세요.";
  // what a session exports: only what it owns, never the live state
  function sessionPolling(s) {
    if (s.polling) return s.polling;
    return PR.summary({ dut: s.dut || {}, note: P.hasPollrate(s.board.fw) ? "이 측정 세션에는 폴링레이트 측정값이 없습니다." : noPollrateNote(s.board.fw) });
  }
  // what the panel shows: the newest measurement among the live result (this connection) and the session's own
  // (when the session belongs to this connection, or nothing is connected); else why there is none
  function pollingShown(s) {
    const live = app.t && app.poll && app.poll.conn === app.conn ? app.poll : null;
    const own = s && s.polling && (!app.t || s.conn === app.conn) ? s.polling : null;
    const measured = [live, own].filter((p) => p && p.analysis).sort((a, b) => (b.seq || 0) - (a.seq || 0));
    if (measured.length) return measured[0];
    if (own) return own;
    if (app.t) return PR.summary({ dut: app.dut, note: !app.board.fw ? "" : !P.hasPollrate(app.board.fw) ? noPollrateNote() : NOT_MEASURED });
    return s ? sessionPolling(s) : null;
  }

  // ------------------------------------------------------------ export
  function download(name, type, body) {
    const blob = new Blob([body], { type });
    const a = document.createElement("a");
    a.href = URL.createObjectURL(blob);
    a.download = name;
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(a.href), 1000);
  }
  function exportSession(kind) {
    if (!app.session || !app.session.samples.length) return;
    const s = { ...app.session, polling: sessionPolling(app.session) };
    if (kind === "csv") download(X.filename(s, "csv"), "text/csv;charset=utf-8", "﻿" + X.toCsv(s));
    else download(X.filename(s, "json"), "application/json", X.toJson(s));
  }

  // ------------------------------------------------------------ render
  const fmt = (v, d = 1) => (v === null || v === undefined || !Number.isFinite(v) ? "—" : v.toLocaleString("ko-KR", { minimumFractionDigits: d, maximumFractionDigits: d }));

  function setPhase(p) {
    app.phase = p;
    syncControls();
    renderBoard();
    render();
  }

  // The only place that enables or disables controls: a pure function of link, phase and board state.
  function syncControls() {
    const L = app.link;
    const p = app.phase;
    const connected = L === "connected";
    const busy = connected && (p === "configuring" || p === "running" || p === "stopping" || p === "unconfirmed" || p === "polling");
    $("connectBtn").disabled = L !== "off";
    $("useMock").disabled = L !== "off";
    $("disconnectBtn").disabled = !connected;
    $("startBtn").disabled = !canStart();
    $("pollBtn").disabled = !canPoll();
    $("pollBtn").title = connected && app.board.fw && !P.hasPollrate(app.board.fw) ? noPollrateNote() : "";
    // Stop: always while connecting or connected (STOP on an idle board is harmless); while disconnecting the
    // disconnect itself sends STOP and nothing is enabled
    $("stopBtn").disabled = !(L === "connected" || L === "connecting");
    const lock = busy || L === "disconnecting";
    $("tabClick").disabled = lock;
    $("tabSensor").disabled = lock;
    for (const el of document.querySelectorAll("#setupCard input, #setupCard select")) el.disabled = lock || (el.id === "clickKey" && $("clickTarget").value !== "k");
    const pill = $("connPill");
    const kind = app.t ? (app.t.kind === "mock" ? "mock" : "on") : "off";
    pill.dataset.kind = L === "off" ? "off" : L === "connected" ? kind : "busy";
    pill.textContent = { off: "연결 안 됨", connecting: "연결 중…", disconnecting: "연결 해제 중…", connected: kind === "mock" ? "가상 보드 연결됨" : "보드 연결됨" }[L];
    // why a control is off, next to it (title for hover, inline text where there is room)
    const blocked = startBlockedReason();
    $("startBtn").title = connected && p === "idle" ? blocked : busy ? "측정이 끝나거나 정지한 뒤에 시작할 수 있습니다." : blocked;
    $("pollWhy").textContent = !connected ? "" : busy ? "" : !P.hasPollrate(app.board.fw) && app.board.fw ? noPollrateNote() : app.dut.state !== "configured" ? "DUT가 준비되어야 잴 수 있습니다." : blocked;
    $("lockHint").hidden = !busy;
    $("resetSettings").disabled = lock;
    const dock = $("runDock");
    dock.dataset.busy = String(busy);
    dock.dataset.tone = connected && (p === "unconfirmed" || (p === "idle" && app.boardRun)) ? "error" : connected && p === "idle" && blocked ? "warn" : "";
    renderStatus();
    renderSteps();
    $("runState").textContent = !connected
      ? { off: "보드를 연결하세요.", connecting: "연결 중…", disconnecting: "연결 해제 중 (STOP 확인 대기)…" }[L]
      : {
          idle: startBlockedReason() || "준비됨. 설정을 확인하고 측정을 시작하세요.",
          configuring: "보드 설정 중…",
          running: "측정 중…",
          stopping: "STOP 보냄, STOPPED 기다리는 중…",
          unconfirmed: "STOP 확인 없음: 보드가 아직 움직일 수 있습니다. 다시 중지하세요.",
          polling: "리포트 간격 측정 중: 마우스를 계속 움직이세요 (최대 8초)…",
        }[p];
  }

  // header chips: firmware, DUT and guard at a glance (details stay in cards 1 and 2)
  function chip(id, kind, text, title) {
    const el = $(id);
    el.dataset.kind = kind;
    el.lastElementChild.textContent = text;
    el.title = title;
  }
  function renderStatus() {
    const on = !!app.t && app.link === "connected";
    const b = app.board;
    const d = app.dut;
    if (!on) chip("chipFw", "off", "—", "펌웨어: 연결 후 확인");
    else if (!b.fwCheck) chip("chipFw", "busy", "확인 중", "펌웨어 확인 중");
    else chip("chipFw", b.fwCheck.ok ? "ok" : "error", b.fwCheck.fw ? b.fwCheck.fw.version : "응답 없음", b.fwCheck.message);
    const dutText = { off: "호스트 꺼짐", idle: "없음", enum: "열거 중", configured: "준비됨", error: "열거 실패" };
    if (!on) chip("chipDut", "off", "—", "DUT: 연결 후 확인");
    else
      chip(
        "chipDut",
        d.state === "configured" ? "ok" : d.state === "error" ? "error" : d.state === "enum" ? "busy" : "warn",
        d.state === "configured" ? `${d.vid}:${d.pid}` : dutText[d.state] || d.state || "?",
        d.state === "configured" ? `DUT 준비됨 · ${d.vid}:${d.pid} · ${d.speed}-speed` : "DUT가 J6에 꽂혀 열거되어야 지연을 잴 수 있습니다.",
      );
    if (!on) chip("chipGuard", "off", "—", "안전 가드: 연결 후 확인");
    else chip("chipGuard", b.guardLatched ? "error" : "ok", b.guardLatched ? "래치됨" : "정상", b.guardLatched ? "안전 가드가 래치되어 측정을 막고 있습니다." : `안전 가드 정상 (최대 ${P.LIMITS.maxOnMs} ms)`);
  }

  function renderSteps() {
    const busy = app.link === "connected" && app.phase !== "idle";
    const s = app.session;
    const st = UI.stepState({
      link: app.link,
      busy,
      fwOk: !!(app.board.fwCheck && app.board.fwCheck.ok),
      dutReady: app.dut.state === "configured",
      nameSet: !!$("deviceName").value.trim(),
      hasResults: !!(s && s.samples.length && s.end !== "running"),
    });
    for (const x of st.steps) {
      const li = document.querySelector(`#steps li[data-step="${x.key}"]`);
      li.dataset.state = x.state;
      li.querySelector("small").textContent = x.hint;
      const btn = li.querySelector("button");
      if (x.state === "current") btn.setAttribute("aria-current", "step");
      else btn.removeAttribute("aria-current");
      btn.title = `${x.label}: ${x.hint}`;
    }
    const cards = { connect: "connCard", dut: "dutCard", setup: "setupCard", run: "runDock", result: "resultCard" };
    for (const [k, id] of Object.entries(cards)) $(id).dataset.current = String(k === st.current && id !== "runDock");
  }

  function renderBoard() {
    const b = app.board;
    const d = app.dut;
    const on = !!app.t;
    $("infoLink").textContent = on ? (app.t.kind === "mock" ? "가상 보드 (시험용, 실측 아님)" : "Web Serial · CONTROL CDC") : "—";
    $("infoFw").textContent = b.fwCheck ? `${b.fw || "없음"} · ${b.fwCheck.ok ? "지원" : "지원 안 함"}` : "—";
    $("infoTb").textContent = b.tbHz ? `${(b.tbHz / 1e6).toFixed(0)} MHz (TIM2, 64비트)` : "—";
    $("infoGuard").textContent = !on ? "—" : b.guardLatched ? `래치됨 · 측정 막음${app.guardTrips.length ? ` (${app.guardTrips.join(", ")})` : ""}` : `정상 · 최대 ${P.LIMITS.maxOnMs} ms${app.guardTrips.length ? ` · 작동 이력 ${app.guardTrips.join(", ")}` : ""}`;
    const dutName = { off: "호스트 꺼짐", idle: "연결 없음", enum: "열거 중", configured: "준비됨", error: "열거 실패" };
    $("infoDut").textContent = !on ? "—" : d.state === "configured" ? `준비됨 · ${d.vid}:${d.pid} · ${d.speed}-speed · bInterval ${d.binterval ?? "?"} (${d.periodUs ?? "?"} µs)` : dutName[d.state] || d.state || "?";
    $("infoPoll").textContent = !on ? "—" : d.poll === "frame" ? "매 (마이크로)프레임" : d.poll === "binterval" ? "bInterval (PC와 같음)" : "bInterval (기본)";
    $("infoRate").textContent = d.rate && d.rate.meanUs ? `평균 ${fmt(d.rate.meanUs, 1)} µs (${fmt(d.rate.minUs, 0)}–${fmt(d.rate.maxUs, 0)})` : "—";
    $("infoLost").textContent = on ? `${d.lost} · ${d.resync}` : "—";
    syncControls();
  }

  let renderPending = false;
  function scheduleRender() {
    if (renderPending) return;
    renderPending = true;
    requestAnimationFrame(() => {
      renderPending = false;
      render();
    });
  }

  // elapsed / remaining under the progress bar (ticks once a second while a run is active)
  function renderProgressTime() {
    const s = app.session;
    const el = $("progressTime");
    if (!s) return void (el.textContent = "");
    const count = s.settings.count;
    const done = s.end === "done" ? count : Math.min(count, s.lastIndex || 0);
    const startedMs = Date.parse(s.startedAt);
    const nowMs = s.end === "running" ? Date.now() : Date.parse(s.finishedAt) || Date.now();
    const pr = UI.progress({ count, done, startedMs, nowMs, cycleMs: s.settings.intervalMs });
    el.textContent =
      s.end === "running"
        ? `경과 ${UI.formatDuration(pr.elapsedMs)} · 남은 시간 약 ${UI.formatDuration(pr.etaMs)} · ${pr.pct.toFixed(0)}%`
        : `걸린 시간 ${UI.formatDuration(pr.elapsedMs)}`;
  }
  let tick = null;
  function syncTicker() {
    const want = !!(app.session && app.session.end === "running");
    if (want && !tick) tick = setInterval(renderProgressTime, 1000);
    else if (!want && tick) {
      clearInterval(tick);
      tick = null;
    }
  }

  // planned run time shown under the settings (interval × count)
  function renderEstimates() {
    const est = (interval, count) => {
      const i = Number($(interval).value);
      const c = Number($(count).value);
      return i > 0 && c > 0 ? `예상 소요 약 ${UI.formatDuration(i * c)} (간격 ${i} ms × ${c}회)` : "";
    };
    $("clickEst").textContent = est("clickInterval", "clickCount");
    $("solEst").textContent = est("solInterval", "solCount");
  }

  // empty cards for the selected mode before the first run, so the result area keeps its shape when data arrives
  function placeholderSeries() {
    const css = getComputedStyle(document.documentElement);
    const c = (v) => css.getPropertyValue(v).trim();
    return app.mode === "sensor"
      ? [
          { key: "latency", label: "MOTION → HID 리포트 (지연)", color: c("--press"), basis: "", values: [], total: 0, eff: true },
          { key: "motion", label: "솔레노이드 구동 → MOTION", color: c("--release"), basis: "", values: [], total: 0 },
        ]
      : [
          { key: "press", label: "누름 (press)", color: c("--press"), basis: "", values: [], total: 0, eff: true },
          { key: "release", label: "뗌 (release)", color: c("--release"), basis: "", values: [], total: 0, eff: true },
        ];
  }

  // series of the session: { key, label, color, basis, values }
  function seriesList(s) {
    if (!s) return [];
    const css = getComputedStyle(document.documentElement);
    const v = X.seriesOf(s);
    const set = s.settings;
    if (set.mode === "sensor")
      return [
        { key: "latency", label: "MOTION → HID 리포트 (지연)", color: css.getPropertyValue("--press").trim(), basis: P.BASIS_LABEL.motion, values: v.latency, total: s.samples.length, eff: true },
        { key: "motion", label: "솔레노이드 구동 → MOTION", color: css.getPropertyValue("--release").trim(), basis: "구동 시작(SW 엣지 또는 명령) 기준, 참고값", values: v.motion, total: s.samples.length },
      ];
    const basisFor = (edge) => {
      const one = s.samples.find((x) => x.edge === edge);
      if (one) return P.BASIS_LABEL[one.basis];
      return P.BASIS_LABEL[set.onset === "act" || (set.wiring === "matrix" && edge === "release") ? "cmd" : set.wiring === "matrix" ? "scan" : "node"];
    };
    const n = (edge) => s.samples.filter((x) => x.edge === edge).length;
    return [
      { key: "press", label: "누름 (press)", color: css.getPropertyValue("--press").trim(), basis: basisFor("press"), values: v.press, total: n("press"), eff: true },
      { key: "release", label: "뗌 (release)", color: css.getPropertyValue("--release").trim(), basis: basisFor("release"), values: v.release, total: n("release"), eff: true },
    ];
  }

  function render() {
    const s = app.session;
    syncTicker();
    // progress
    const count = s ? s.settings.count : 0;
    const shown = s ? Math.min(count, s.end === "done" ? count : s.lastIndex || 0) : 0;
    $("progressBar").style.width = count ? `${(100 * shown) / count}%` : "0";
    $("progress").setAttribute("aria-valuenow", String(count ? Math.round((100 * shown) / count) : 0));
    const endText = { done: "완료 (DONE)", stopped: "중지됨 (STOPPED)", incomplete: "중단됨", running: "" };
    $("progressText").textContent = s ? `${shown} / ${count} 회 · 결과 ${s.samples.length}줄${endText[s.end] ? ` · ${endText[s.end]}` : ""}` : "0 / 0";
    $("runDock").dataset.end = s ? s.end : "";
    renderProgressTime();
    $("sampleCount").textContent = s ? `(${s.samples.length}줄)` : "";
    // meta
    if (s) {
      const set = s.settings;
      const what = set.mode === "sensor" ? `센서 · 간격 ${set.intervalMs} ms · 구동 ${set.durationMs} ms · ${set.count}회` : `${set.target.startsWith("k") ? `키 usage ${set.target.slice(1)}` : `버튼 ${set.target.slice(1)}`} · ${set.wiring} · 온셋 ${set.onset} · 간격 ${set.intervalMs} ms · 유지 ${set.holdMs} ms · ${set.count}회`;
      $("resultMeta").textContent = `${s.deviceName} · ${what} · FW ${s.board.fw}${s.mock ? " · 가상 보드 (실측 아님)" : ""}`;
    } else $("resultMeta").textContent = "아직 측정 결과가 없습니다.";
    const has = !!(s && s.samples.length);
    const busy = app.phase === "running" || app.phase === "configuring" || app.phase === "stopping" || app.phase === "unconfirmed" || app.phase === "polling";
    $("exportCsv").disabled = !has || busy;
    $("exportJson").disabled = !has || busy;
    const exportWhy = !has ? "측정 결과가 생기면 저장할 수 있습니다." : busy ? "측정이 끝나거나 정지한 뒤에 저장할 수 있습니다." : "";
    $("exportCsv").title = exportWhy || "결과를 CSV로 저장 (엑셀에서 열림)";
    $("exportJson").title = exportWhy || "결과를 JSON으로 저장 (설정·통계·샘플 전체)";
    $("dbSave").disabled = !U.enabled;
    $("dbSave").title = U.enabled ? "" : U.reason;
    $("dbNote").textContent = U.enabled ? "" : U.reason;
    renderStats(s);
    renderPoll(s);
    renderTable(s);
  }

  // Polling rate: headline = 1e6 / mean interval, with the interval std and the rate spread from it; median,
  // min/max, off-nominal share and the excluded idle gaps as details; the descriptor rate as a small note.
  function renderPoll(s) {
    const box = $("pollPanel");
    box.textContent = "";
    if (!s && !app.poll && !app.t) return;
    const p = app.phase === "polling" ? null : pollingShown(s);
    const a = p && p.analysis && p.analysis.ok ? p.analysis : null;
    const card = document.createElement("div");
    card.className = "stat-card poll-card";
    card.dataset.series = "poll";
    card.innerHTML = `<h3><i></i><span class="t">리포트 간격 측정 (참고)</span></h3><p class="poll-sub" data-poll="sub">결과의 ‘실 폴링레이트’는 지연 표준편차에서 계산한 값입니다. 이 칸은 리포트 간격을 따로 잰 보조값입니다.</p><div class="basis"></div><div class="big"></div><div class="spread"></div><table><tbody></tbody></table><p class="poll-note"></p>`;
    card.querySelector("i").style.background = getComputedStyle(document.documentElement).getPropertyValue("--muted").trim();
    const at = p && p.measuredAt ? new Date(p.measuredAt).toLocaleTimeString("ko-KR", { hour12: false }) : "";
    const src = (p && p.source === "sensor-run" ? "센서 측정 중 (솔레노이드가 센서를 움직인 구간)" : p && p.source === "standalone" ? "단독 측정 (손으로 움직인 구간)" : "") + (at ? ` · ${at}` : "");
    card.querySelector(".basis").textContent = app.phase === "polling" ? "측정 중: 마우스를 계속 움직이세요…" : a ? `기준: 리포트 간격 평균 (멈춘 구간 제외) · ${src}` : "";
    const big = card.querySelector(".big");
    big.dataset.poll = "hz";
    big.textContent = a ? `${fmt(a.hz, 1)} Hz` : "—";
    const spread = card.querySelector(".spread");
    spread.dataset.poll = "spread";
    spread.textContent = a ? `평균 간격 ${fmt(a.meanUs, 3)} µs · 표준편차 ${fmt(a.stdUs, 3)} µs → ±${fmt(a.hzSpread, 1)} Hz (${fmt(a.hzLow, 0)}–${a.hzHigh === null ? "?" : fmt(a.hzHigh, 0)} Hz)` : "";
    if (a) {
      const rows = [
        ["median", "중앙값 간격", `${fmt(a.medianUs, 3)} µs (${fmt(a.medianHz, 0)} Hz)`],
        ["minmax", "최소 · 최대 간격", `${fmt(a.minUs, 3)} · ${fmt(a.maxUs, 3)} µs`],
        ["off", `기준 벗어난 간격 (> ${a.offFactor}× 중앙값)`, `${fmt(100 * a.offNominalShare, 2)} % (${a.offNominal})`],
        ["used", "사용한 간격", `${a.used}${a.idleGaps ? ` (멈춘 구간 ${a.idleGaps}개 제외, > ${fmt(a.idleThresholdUs / 1000, 1)} ms)` : ""}${p.skipped ? ` · 손실로 건너뜀 ${p.skipped}` : ""}`],
      ];
      const tb = card.querySelector("tbody");
      for (const [key, k, v] of rows) {
        const tr = document.createElement("tr");
        tr.dataset.poll = key;
        tr.innerHTML = "<td></td><td></td>";
        tr.children[0].textContent = k;
        tr.children[1].textContent = v;
        tb.appendChild(tr);
      }
    }
    const notes = [];
    if (p && p.note) notes.push(p.note);
    if (p && p.analysis && !p.analysis.ok) notes.push(p.analysis.reason);
    if (p && p.declaredHz) notes.push(`참고: 디스크립터 선언값 ${fmt(p.declaredHz, 0)} Hz (${p.speed}-speed, bInterval ${p.binterval}). 실제 값이 아닙니다.`);
    const note = card.querySelector(".poll-note");
    note.dataset.poll = "note";
    note.textContent = notes.join(" ");
    box.appendChild(card);
  }

  // 실 폴링레이트: 1e6 / (√12 · σ) from this series' valid latencies. The card leads with three numbers (평균, 표준편차,
  // 실 폴링레이트); the formula line stays visible, the p1–p99 cross-check, the caveat and the full table sit behind
  // an expander (its open state survives the re-render on every result line).
  const EFF_NOTE = "지연 표준편차로 추정한 값이며, 스위치 디바운스·센서 프레임 등 다른 흔들림이 섞이면 실제보다 낮게 나옴.";
  const openDetails = new Set();
  function keyTile(label, value, cls = "", attrs = {}) {
    const d = document.createElement("div");
    d.className = `keynum ${cls}`.trim();
    const k = document.createElement("span");
    k.className = "k";
    k.textContent = label;
    const v = document.createElement("span");
    v.className = "v";
    v.textContent = value;
    for (const [a, x] of Object.entries(attrs)) v.setAttribute(a, x);
    d.append(k, v);
    return d;
  }
  function moreBox(key, summary) {
    const det = document.createElement("details");
    det.dataset.open = key;
    det.open = openDetails.has(key);
    det.addEventListener("toggle", () => (det.open ? openDetails.add(key) : openDetails.delete(key)));
    const sm = document.createElement("summary");
    sm.textContent = summary;
    det.appendChild(sm);
    return det;
  }

  // what the cards / table were last built from: STATUS lines re-render every 2 s, but the cards only change
  // with the data, so they keep their DOM (keyboard focus on an expander, text selection) in between
  const built = { stats: null, table: null };
  const sameBuild = (k, v) => {
    const prev = built[k];
    built[k] = v;
    return !!prev && Object.keys(v).every((x) => prev[x] === v[x]);
  };

  function renderStats(s) {
    if (sameBuild("stats", { s, n: s ? s.samples.length : 0, end: s ? s.end : "", series: app.series, mode: app.mode })) return;
    const placeholder = !s;
    const list = placeholder ? placeholderSeries() : seriesList(s);
    const box = $("stats");
    box.textContent = "";
    for (const sr of list) {
      const st = S.summarize(sr.values);
      const card = document.createElement("div");
      card.className = "stat-card";
      card.dataset.series = sr.key;
      if (placeholder) card.dataset.empty = "true";
      const excluded = sr.total - st.count;
      card.innerHTML = `<h3><i></i><span class="t"></span></h3><div class="basis"></div>`;
      card.querySelector(".t").textContent = sr.label;
      card.querySelector(".basis").textContent = placeholder ? "측정하면 여기에 평균·표준편차·실 폴링레이트가 나옵니다." : `기준: ${sr.basis}`;
      const keys = document.createElement("div");
      keys.className = "keynums";
      keys.append(keyTile("평균", st.count ? `${fmt(st.mean, 1)} µs` : "—", "", { "data-key": "mean" }), keyTile("표준편차", st.count > 1 ? `${fmt(st.std, 1)} µs` : "—", "", { "data-key": "std" }));
      const more = moreBox(`stats-${sr.key}`, "상세 통계 (최소·중앙값·p95·p99·최대)");
      if (sr.eff) {
        const e = S.effectivePolling(sr.values);
        const few = e.count < S.EFF_MIN_COUNT;
        const eff = document.createElement("div");
        eff.className = "eff";
        eff.dataset.eff = "block";
        keys.appendChild(keyTile("실 폴링레이트", placeholder ? "—" : e.ok ? `${fmt(e.hz, 1)} Hz` : few ? "표본 부족" : "—", "eff-key", { "data-eff": "hz", class: "v eff-hz" }));
        eff.appendChild(keys);
        const detail = document.createElement("div");
        detail.className = "eff-detail";
        detail.dataset.eff = "detail";
        detail.textContent = placeholder
          ? `실 폴링레이트 = 1e6 / (√12·σ), 유효 표본 ${S.EFF_MIN_COUNT}개 이상일 때 계산합니다.`
          : e.ok
            ? `평균 ${fmt(st.mean, 1)} µs · 표준편차 ${fmt(e.stdUs, 1)} µs → T_eff = √12·σ = ${fmt(e.tEffUs, 1)} µs`
            : few
              ? `유효 표본 ${e.count}개 (${S.EFF_MIN_COUNT}개 이상 필요)`
              : e.reason;
        eff.appendChild(detail);
        const range = document.createElement("div");
        range.className = "eff-range";
        range.dataset.eff = "range";
        range.textContent = e.ok && e.rangeHz ? `범위 기준 (p1–p99 ${fmt(e.rangeUs, 1)} µs): ${fmt(e.rangeHz, 0)} Hz` : "";
        const note = document.createElement("p");
        note.className = "eff-note";
        note.dataset.eff = "note";
        note.textContent = EFF_NOTE;
        eff.appendChild(more);
        more.append(range, note);
        card.appendChild(eff);
      } else {
        keys.appendChild(keyTile("중앙값", st.count ? `${fmt(st.median, 1)} µs` : "—", "", { "data-key": "median" }));
        card.append(keys, more);
      }
      const rows = [
        ["개수", st.count ? `${st.count}${excluded ? ` (제외 ${excluded})` : ""}` : `0${excluded ? ` (제외 ${excluded})` : ""}`],
        ["최소", `${fmt(st.min, 1)} µs`],
        ["평균", `${fmt(st.mean, 1)} µs`],
        ["중앙값", `${fmt(st.median, 1)} µs`],
        ["p95", `${fmt(st.p95, 1)} µs`],
        ["p99", `${fmt(st.p99, 1)} µs`],
        ["최대", `${fmt(st.max, 1)} µs`],
        ["표준편차", `${fmt(st.std, 1)} µs`],
      ];
      const table = document.createElement("table");
      const tb = document.createElement("tbody");
      table.appendChild(tb);
      for (const [k, v] of rows) {
        const tr = document.createElement("tr");
        tr.innerHTML = "<td></td><td></td>";
        tr.children[0].textContent = k;
        tr.children[1].textContent = v;
        tr.dataset.stat = k;
        tb.appendChild(tr);
      }
      more.appendChild(table);
      box.appendChild(card);
    }
    if (placeholder) {
      $("histSeries").textContent = "";
      app.series = null;
      return drawHistogram(null);
    }
    // histogram series buttons
    const seg = $("histSeries");
    if (!list.find((x) => x.key === app.series)) app.series = list.length ? list[0].key : null;
    seg.textContent = "";
    for (const sr of list) {
      const b = document.createElement("button");
      b.textContent = sr.label;
      b.dataset.series = sr.key;
      b.setAttribute("aria-pressed", String(sr.key === app.series));
      b.addEventListener("click", () => {
        app.series = sr.key;
        renderStats(app.session);
        const again = $("histSeries").querySelector(`button[data-series="${sr.key}"]`);
        if (again) again.focus(); // the buttons were rebuilt: keep keyboard focus on the chosen one
      });
      seg.appendChild(b);
    }
    drawHistogram(list.find((x) => x.key === app.series));
  }

  function drawHistogram(sr) {
    lastHist = sr;
    const cv = $("hist");
    const dpr = window.devicePixelRatio || 1;
    const w = cv.clientWidth || 600;
    const h = cv.clientHeight || 220;
    cv.width = Math.round(w * dpr);
    cv.height = Math.round(h * dpr);
    const g = cv.getContext("2d");
    g.setTransform(dpr, 0, 0, dpr, 0, 0);
    g.clearRect(0, 0, w, h);
    const css = getComputedStyle(document.documentElement);
    const muted = css.getPropertyValue("--muted").trim();
    const line = css.getPropertyValue("--line").trim();
    g.font = "12px system-ui, sans-serif";
    if (!sr || !sr.values.length) {
      g.fillStyle = muted;
      g.textAlign = "center";
      g.fillText(sr ? "아직 유효한 지연값이 없습니다." : "측정을 시작하면 지연 분포가 여기에 그려집니다.", w / 2, h / 2);
      $("hist").setAttribute("aria-label", "지연 히스토그램 (값 없음)");
      return;
    }
    const hist = S.histogram(sr.values);
    const text = css.getPropertyValue("--text").trim();
    const card = css.getPropertyValue("--card").trim();
    const pad = { l: 56, r: 18, t: 22, b: 44 };
    const pw = w - pad.l - pad.r;
    const ph = h - pad.t - pad.b;
    const maxC = Math.max(...hist.counts);
    const bw = pw / hist.counts.length;
    // y: nice count ticks with light gridlines
    const yStep = S.niceStep(Math.max(1, maxC / 4));
    const yMax = Math.max(yStep, Math.ceil(maxC / yStep) * yStep);
    const y = (c) => pad.t + ph - (c / yMax) * ph;
    g.textAlign = "right";
    g.textBaseline = "middle";
    for (let c = 0; c <= yMax + 1e-9; c += yStep) {
      g.strokeStyle = line;
      g.globalAlpha = c ? 0.6 : 1;
      g.beginPath();
      g.moveTo(pad.l, Math.round(y(c)) + 0.5);
      g.lineTo(pad.l + pw, Math.round(y(c)) + 0.5);
      g.stroke();
      g.globalAlpha = 1;
      g.fillStyle = muted;
      g.fillText(fmt(c, 0), pad.l - 6, y(c));
    }
    g.textBaseline = "alphabetic";
    g.fillStyle = sr.color;
    hist.counts.forEach((c, i) => {
      const bh = (c / yMax) * ph;
      g.fillRect(pad.l + i * bw + 1, pad.t + ph - bh, Math.max(1, bw - 2), bh);
    });
    // x: bin edges in µs
    g.fillStyle = muted;
    g.textAlign = "center";
    const ticks = Math.min(hist.counts.length, Math.max(2, Math.floor(pw / 80)));
    const step = Math.ceil(hist.counts.length / ticks);
    for (let i = 0; i <= hist.counts.length; i += step) g.fillText(fmt(hist.start + i * hist.width, hist.width < 1 ? 2 : 0), pad.l + i * bw, pad.t + ph + 16);
    // mean and median markers
    const st = S.summarize(sr.values);
    const span = hist.counts.length * hist.width;
    const xOf = (v) => pad.l + ((v - hist.start) / span) * pw;
    // mean (dashed) and median (dotted): lines in the plot, values in a legend at the top right
    const marks = [[st.mean, "평균", [6, 4]], [st.median, "중앙값", [1.5, 3]]].filter((m) => Number.isFinite(m[0]));
    g.strokeStyle = text;
    g.lineWidth = 1.5;
    for (const [v, , dash] of marks) {
      const x = Math.round(xOf(v)) + 0.5;
      g.setLineDash(dash);
      g.beginPath();
      g.moveTo(x, pad.t);
      g.lineTo(x, pad.t + ph);
      g.stroke();
    }
    g.textAlign = "left";
    let lx = pad.l + pw;
    for (const [v, label, dash] of marks.slice().reverse()) {
      const t = `${label} ${fmt(v, 1)} µs`;
      const tw = g.measureText(t).width;
      lx -= tw;
      g.fillStyle = card;
      g.fillRect(lx - 26, pad.t - 12, tw + 30, 16);
      g.fillStyle = text;
      g.fillText(t, lx, pad.t);
      g.setLineDash(dash);
      g.beginPath();
      g.moveTo(lx - 22, pad.t - 4);
      g.lineTo(lx - 4, pad.t - 4);
      g.stroke();
      lx -= 40;
    }
    g.setLineDash([]);
    g.lineWidth = 1;
    // axis titles with units
    g.fillStyle = muted;
    g.textAlign = "center";
    g.fillText(`${sr.label} (µs) · 유효 표본 ${sr.values.length}개 · 구간 폭 ${fmt(hist.width, hist.width < 1 ? 2 : 0)} µs`, pad.l + pw / 2, pad.t + ph + 36);
    g.save();
    g.translate(14, pad.t + ph / 2);
    g.rotate(-Math.PI / 2);
    g.fillText("횟수", 0, 0);
    g.restore();
    $("hist").setAttribute("aria-label", `${sr.label} 지연 히스토그램: 유효 표본 ${sr.values.length}개, 평균 ${fmt(st.mean, 1)} µs, 중앙값 ${fmt(st.median, 1)} µs`);
  }

  let lastHist = null;
  const ROW_CAP = 1000;
  function renderTable(s) {
    if (sameBuild("table", { s, n: s ? s.samples.length : 0, mode: app.mode })) return;
    const head = $("sampleHead");
    const body = $("sampleRows");
    const sensor = s ? s.settings.mode === "sensor" : app.mode === "sensor";
    const cols = sensor ? ["#", "지연 (µs)", "플래그", "구동 → MOTION (µs)", "전체 (µs)", "구동 기준"] : ["#", "구분", "지연 (µs)", "플래그", "온셋", "명령 → 온셋 (µs)", "전체 (µs)"];
    head.innerHTML = `<tr>${cols.map(() => "<th></th>").join("")}</tr>`;
    [...head.querySelectorAll("th")].forEach((th, i) => (th.textContent = cols[i]));
    body.textContent = "";
    if (!s || !s.samples.length) {
      const tr = document.createElement("tr");
      tr.innerHTML = `<td colspan="${cols.length}"></td>`;
      tr.firstChild.textContent = "아직 샘플이 없습니다.";
      body.appendChild(tr);
      return;
    }
    const rows = s.samples.slice(-ROW_CAP).reverse();
    const frag = document.createDocumentFragment();
    for (const x of rows) {
      const tr = document.createElement("tr");
      if (x.flag) tr.className = "flagged";
      const flag = x.flag ? `${x.flag} ${P.FLAGS[x.flag] || "?"}` : "0";
      const cells = sensor
        ? [x.index, x.flag ? "—" : fmt(x.latencyUs, 0), flag, fmt(x.motionUs, 3), fmt(x.totalUs, 3), x.drive === "sense" ? "SW 엣지" : x.drive === "cmd" ? "명령" : x.drive]
        : [x.index, x.edge === "press" ? "누름" : "뗌", x.flag ? "—" : fmt(x.latencyUs, 0), flag, x.onset, fmt(x.onsetUs, 3), fmt(x.totalUs, 3)];
      for (const [i, c] of cells.entries()) {
        const td = document.createElement("td");
        td.textContent = String(c);
        if (!sensor && i === 1) td.className = x.edge === "press" ? "edge-press" : "edge-release";
        if (c === flag && x.flag) td.classList.add("flag-bad");
        tr.appendChild(td);
      }
      frag.appendChild(tr);
    }
    body.appendChild(frag);
    if (s.samples.length > ROW_CAP) {
      const tr = document.createElement("tr");
      tr.innerHTML = `<td colspan="${cols.length}"></td>`;
      tr.firstChild.textContent = `최근 ${ROW_CAP}줄만 표시합니다. 전체는 CSV/JSON에 있습니다.`;
      body.appendChild(tr);
    }
  }

  // ------------------------------------------------------------ form
  function setMode(mode) {
    app.mode = mode;
    for (const [id, m] of [["tabClick", "click"], ["tabSensor", "sensor"]]) {
      $(id).setAttribute("aria-selected", String(mode === m));
      $(id).tabIndex = mode === m ? 0 : -1; // roving tabindex: arrow keys move between the tabs
    }
    $("clickForm").hidden = mode !== "click";
    $("sensorForm").hidden = mode !== "sensor";
    if (!app.session) {
      renderTable(null);
      renderStats(null);
    }
  }

  // ------------------------------------------------------------ remembered settings (this browser only)
  const DEFAULTS = {};
  function fieldValue(id) {
    const el = $(id);
    return el.type === "checkbox" ? String(el.checked) : String(el.value);
  }
  function setFieldValue(id, v) {
    const el = $(id);
    if (el.type === "checkbox") el.checked = v === "true";
    else if (el.tagName === "SELECT" && ![...el.options].some((o) => o.value === v)) return;
    else el.value = v;
  }
  function saveSettings() {
    const fields = {};
    for (const id of Object.keys(UI.FIELDS)) fields[id] = fieldValue(id);
    try {
      localStorage.setItem(UI.SETTINGS_KEY, UI.serializeSettings(app.mode, fields));
    } catch (_) { /* storage blocked */ }
  }
  function loadSettings() {
    let text = null;
    try {
      text = localStorage.getItem(UI.SETTINGS_KEY);
    } catch (_) { /* storage blocked */ }
    const st = UI.parseSettings(text);
    for (const [id, v] of Object.entries(st.fields)) setFieldValue(id, v);
    return st.mode;
  }
  function resetSettings() {
    for (const [id, v] of Object.entries(DEFAULTS)) setFieldValue(id, v);
    try {
      localStorage.removeItem(UI.SETTINGS_KEY);
    } catch (_) { /* storage blocked */ }
    syncControls();
    renderEstimates();
    alert("settings", "info", "설정을 기본값으로 되돌렸습니다 (횟수 1010회).");
    setTimeout(() => alert("settings", "", ""), 4000);
  }

  function init() {
    const sel = $("clickTarget");
    for (const [v, label] of [...P.BUTTONS, ["k", "키보드 키 (usage)"]]) {
      const o = document.createElement("option");
      o.value = v;
      o.textContent = label;
      sel.appendChild(o);
    }
    for (const id of Object.keys(UI.FIELDS)) DEFAULTS[id] = fieldValue(id);
    const savedMode = loadSettings();
    sel.addEventListener("change", syncControls);
    $("clickWiring").addEventListener("change", () => $("jp6Note").classList.toggle("warn", true));
    $("tabClick").addEventListener("click", () => {
      setMode("click");
      saveSettings();
    });
    $("tabSensor").addEventListener("click", () => {
      setMode("sensor");
      saveSettings();
    });
    $("setupCard").querySelector('[role="tablist"]').addEventListener("keydown", (ev) => {
      const tabs = [$("tabClick"), $("tabSensor")];
      const i = tabs.indexOf(document.activeElement);
      if (i < 0) return;
      const next = { ArrowRight: (i + 1) % 2, ArrowLeft: (i + 1) % 2, Home: 0, End: 1 }[ev.key];
      if (next === undefined || tabs[next].disabled) return;
      ev.preventDefault();
      tabs[next].focus();
      tabs[next].click();
    });
    for (const id of Object.keys(UI.FIELDS))
      $(id).addEventListener("change", () => {
        saveSettings();
        renderEstimates();
      });
    for (const id of ["clickInterval", "clickCount", "solInterval", "solCount"]) $(id).addEventListener("input", renderEstimates);
    $("resetSettings").addEventListener("click", resetSettings);
    $("connectBtn").addEventListener("click", connect);
    $("disconnectBtn").addEventListener("click", disconnect);
    $("startBtn").addEventListener("click", start);
    $("pollBtn").addEventListener("click", pollStart);
    $("stopBtn").addEventListener("click", stop);
    $("exportCsv").addEventListener("click", () => exportSession("csv"));
    $("exportJson").addEventListener("click", () => exportSession("json"));
    $("dbSave").addEventListener("click", () => {
      U.upload(app.session).catch((e) => alert("db", "info", e.message));
    });
    try {
      const name = localStorage.getItem("itlubs-bench.deviceName");
      if (name) $("deviceName").value = name;
    } catch (_) { /* storage blocked */ }
    $("deviceName").addEventListener("change", () => {
      try { localStorage.setItem("itlubs-bench.deviceName", $("deviceName").value.trim()); } catch (_) { /* storage blocked */ }
    });
    $("deviceName").addEventListener("input", () => {
      if ($("deviceName").value.trim()) {
        $("deviceName").removeAttribute("aria-invalid");
        $("deviceNameHint").textContent = "";
        alert("run", "", "");
      }
      renderSteps();
    });
    // step bar: jump to the section of that step
    for (const btn of document.querySelectorAll("#steps button"))
      btn.addEventListener("click", () => {
        const target = $(btn.dataset.target);
        const smooth = !window.matchMedia("(prefers-reduced-motion: reduce)").matches;
        target.scrollIntoView({ behavior: smooth ? "smooth" : "auto", block: "start" });
        // always the section heading, never a button: for the dock that is #runTitle, so a held Enter on the step
        // cannot carry over to Start; Start needs its own Tab + activation
        const heading = target.querySelector("h2");
        if (heading) {
          heading.tabIndex = -1;
          heading.focus({ preventScroll: true });
        }
      });
    // a held Enter/Space (key repeat) never activates a button: every click needs its own key press
    document.addEventListener(
      "keydown",
      (ev) => {
        if (ev.repeat && (ev.key === "Enter" || ev.key === " ") && ev.target instanceof Element && ev.target.closest("button, [role=tab]")) ev.preventDefault();
      },
      true,
    );
    // Esc = the Stop button: same enabled check, same stop() path. Not gated on the local phase/boardRun, which can
    // be stale (a lost RUN reply); STOP is always harmless.
    document.addEventListener("keydown", (ev) => {
      if (ev.key !== "Escape" || $("stopBtn").disabled) return;
      ev.preventDefault();
      stop();
    });
    if (!("serial" in navigator)) {
      $("useMock").checked = true;
      $("connHint").textContent = "이 브라우저는 Web Serial을 지원하지 않습니다 (Chrome·Edge 데스크톱 필요). 가상 보드로만 시험할 수 있습니다.";
    }
    // resize: only the canvas depends on the width; the cards keep their DOM (focus, open expanders)
    let resizePending = false;
    window.addEventListener("resize", () => {
      if (resizePending) return;
      resizePending = true;
      requestAnimationFrame(() => {
        resizePending = false;
        drawHistogram(lastHist);
      });
    });
    setMode(savedMode);
    renderEstimates();
    setPhase("idle");
  }

  window.benchApp = app; // for the e2e test and the console
  init();
})();
