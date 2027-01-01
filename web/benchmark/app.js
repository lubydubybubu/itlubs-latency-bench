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
  const AB = window.BenchAB;
  const HB = window.BenchHeartbeat;
  const MO = window.BenchMotion;
  const MP = window.BenchMotionPlot;
  const DI = window.BenchDevInfo;
  const $ = (id) => document.getElementById(id);
  const PAGE = "itlubs-bench web 1.0.0 (web/benchmark)";
  const REPLY_MS = 1500;
  const STOP_MS = 2000;
  const STATUS_EVERY_MS = 2000;
  // the board stops a run after hb_ms (default 10 s, 2 s at the least) without a byte from the host (firmware 0.11.5
  // FAILSAFE heartbeat). STATUS goes out every hb_ms / 3 (2 s at most, hbPeriod); while configuring (each line waits
  // for its reply) only after that long without a byte (CONFIG_QUIET_MS at most)
  const CONFIG_QUIET_MS = 4000;
  const HB_DEFAULT_MS = 10000;
  // POLLRATE (firmware 0.11.1+): intervals per capture, how long a person gets to move the mouse, how long the
  // interval dump may take once asked for
  const POLL_N = 4000;
  const POLL_WINDOW_MS = 8000;
  const POLL_DUMP_MS = 5000;
  // MCAP (firmware 0.11.7+, 모션 플롯 tab): how long a person gets to start moving, how long the stream may take to
  // finish after the window (the board streams while it records; this is only the tail and the done line)
  const MOTION_START_MS = 15000;
  const MOTION_TAIL_MS = 8000;

  // DUT as the board reports it. periodUs = report period polled for (DUTIF period_us / STATE dut_report_period_us,
  // may have decimals: 62.5), svcUs = service interval (bInterval), hb = transactions per service interval
  // ("1", "2", "3", "unsupported"; "" on firmware before 0.11.2), diag = STATE host diagnostics (0.11.2+)
  // board as it reports itself. closer = active closer limits { profile, maxMs, dutyPct, waits } (STATE closer_*, CLOSERLIM
  // replies; firmware 0.11.5+, null before), hbMs / failsafes / failsafe / reset = the 0.11.5 STATE tail ("" / null before)
  function newBoard() {
    return { fw: "", fwCheck: null, tbHz: null, guardLatched: 0, drops: 0, closer: null, hbMs: null, failsafes: null, failsafe: "", reset: "" };
  }
  function newDut() {
    return { state: "", vid: "", pid: "", speed: "", binterval: null, periodUs: null, svcUs: null, hb: "", mult: null, poll: "", lost: 0, resync: 0, rate: null, diag: null, ifs: {}, mainIf: null };
  }

  const app = {
    devInfo: null, // DUTINFO lines being collected (lib/devinfo.js), devSummary = the last complete set, devKey = its VID:PID
    devSummary: null,
    devKey: "",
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
    board: newBoard(),
    dut: newDut(),
    guardTrips: [],
    session: null,
    waiters: [],
    statusTimer: null, // BenchHeartbeat clock (main-thread interval + worker) while connected
    lastTx: 0, // performance.now() of the last line written to the board
    lastStatus: 0, // ... of the last STATUS
    runCtx: null, // { closer, stim } / { sol, stim } of the run being started: the CLICKRUN / SOLRUN send gate checks it again
    closerBusy: false, // a CLOSERLIM from the closer mode control is on its way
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
    // 모션 플롯 tab (supplementary): view = which tab group is shown (the latency mode stays in app.mode);
    // motion = the last capture shown { cap, an, path, meta }; motionCap = MCAP capture in progress
    view: "latency",
    motion: null,
    motionCap: null,
    mcdLines: 0, // MCD lines received (not logged one by one: thousands per capture)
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
  // the 가상 DUT select / 벤치마크 감지 checkbox (window.BENCH_MOCK_OPTIONS, set by the e2e tests, wins over them)
  function mockDutOptions() {
    const o = {};
    if ($("mockDut").value) o.preset = $("mockDut").value;
    if ($("mockDetect").checked) o.detect = true;
    return o;
  }
  function openMock() {
    const ui = mockDutOptions();
    const opts = Object.assign({ seed: (Date.now() & 0xffff) || 1 }, ui, window.BENCH_MOCK_OPTIONS || {});
    const uiKey = JSON.stringify(ui);
    if (mockBoard && mockBoard.uiKey !== uiKey && mockBoard.setDut({ detect: false, ...ui, ...(window.BENCH_MOCK_OPTIONS || {}) })) mockBoard.uiKey = uiKey;
    if (!mockBoard) {
      mockBoard = new M.MockBoard(opts);
      mockBoard.uiKey = uiKey;
    }
    const board = mockBoard;
    const t = { kind: "mock", board, onLine: null, onGone: null };
    const fn = (line) => t.onLine && t.onLine(line);
    // attach: lines the board held while no host was there (0.11.5 FAILSAFE port + STOPPED) come first, like a real board
    if (board.attach) board.attach(fn);
    else board.onLine = fn;
    t.send = makeSendQueue(async (line) => board.write(`${line}\r\n`));
    t.close = async () => board.detach();
    return t;
  }

  // every line to the board goes through here: firmware limits are checked again right before writing
  // tok (STATUS only): the token the reply's STATE carries (m.tok), for a wait on the reply to this very STATUS
  async function send(line, tok = null) {
    const why = P.checkCommand(line, (line.startsWith("CLICKRUN ") || line.startsWith("SOLRUN ")) && app.runCtx ? app.runCtx : {});
    if (why) throw new Error(`보내지 않음: ${line} (${why})`);
    if (!app.t) throw new Error("보드가 연결되어 있지 않습니다.");
    logLine(`> ${line}`);
    app.lastTx = performance.now();
    if (line === "STATUS") app.lastStatus = app.lastTx;
    if (line !== "STATUS") return app.t.send(line);
    tok = tok || { epoch: app.idleEpoch };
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
  // STATUS and the STATE that answers this very query (not a heartbeat's): the start sequence's fresh look at the board.
  // Its token never confirms Start by itself (epoch -1).
  async function freshStatus(op = null) {
    const tok = { epoch: -1 };
    const reply = expect((m) => m.type === "state" && m.tok === tok, REPLY_MS, "STATUS", op);
    try {
      await send("STATUS", tok);
    } catch (e) {
      reply.cancel();
      throw e;
    }
    return reply;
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
      app.board = newBoard();
      closerSetByPage = null;
      app.dut = newDut();
      devInfoReset(true); // what the user typed stays; the board's values come again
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
      startHeartbeat();
      setLink("connected");
      setPhase("idle");
      // a DUT that was enumerated before the page connected sent its DUTINFO lines to nobody: ask again (0.11.9+;
      // nothing is requested from the DUT, the board resends what it read at enumeration)
      if (st && !st.run && st.dut === "configured" && P.hasDevInfo(st.fw)) send("DUTINFO").catch(() => {});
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

  // ------------------------------------------------------------ heartbeat (STATUS every hb_ms / 3, 2 s at most, firmware 0.11.5 FAILSAFE heartbeat)
  // Both clocks of BenchHeartbeat call beat(); it sends at most one STATUS per period. While configuring, the start
  // sequence's own lines (each waits for its reply) keep the link busy and STATUS would interleave with them, so
  // STATUS goes out then only after CONFIG_QUIET_MS without any line. In every other connected state it always goes out.
  // The period follows the board's reported hb_ms: a third of it, 2 s at most, so one late tick or a STATUS delivered
  // late still leaves margin at the 2 s minimum.
  function hbPeriod() {
    const hb = app.board.hbMs >= 1 ? app.board.hbMs : HB_DEFAULT_MS;
    return Math.max(250, Math.min(STATUS_EVERY_MS, Math.floor(hb / 3)));
  }
  function beat() {
    if (app.link !== "connected" || !app.t) return;
    const now = performance.now();
    const every = hbPeriod();
    // two clocks call this: skip only a tick that comes well inside the period (the other clock just sent)
    if (now - app.lastStatus < every * 0.75) return;
    if (app.phase === "configuring" && now - app.lastTx < Math.min(CONFIG_QUIET_MS, every)) return;
    send("STATUS").catch(() => {});
  }
  function startHeartbeat() {
    stopHeartbeat();
    app.statusTimer = HB.start(beat, hbPeriod());
    app.statusTimer.every = hbPeriod();
  }
  function stopHeartbeat() {
    if (app.statusTimer) app.statusTimer.stop();
    app.statusTimer = null;
  }
  // the board reported another hb_ms: restart both clocks at the matching period
  function retuneHeartbeat() {
    if (app.statusTimer && app.statusTimer.every !== hbPeriod() && app.link === "connected") startHeartbeat();
  }
  // A hidden tab: with the worker clock STATUS keeps its pace. Without it the browser may slow the timer to once a
  // minute after a few minutes; the board then stops the run safely (FAILSAFE heartbeat). Say so, and why there is no
  // worker: a page opened from disk (file://), or a site that does not allow it (CSP worker-src / script-src).
  const fromDisk = () => location.protocol === "file:";
  function onVisibility() {
    if (document.visibilityState === "visible") {
      alert("hidden", "", "");
      return beat();
    }
    const running = app.link === "connected" && (app.phase === "running" || app.phase === "configuring");
    if (!running || (app.statusTimer && app.statusTimer.kind === "worker")) return;
    const hbS = (app.board.hbMs >= 1 ? app.board.hbMs : HB_DEFAULT_MS) / 1000;
    const stopText = `몇 분 뒤 브라우저가 STATUS 전송을 늦추면 보드가 ${hbS}초 안에 측정을 안전하게 멈춥니다(FAILSAFE heartbeat).`;
    alert(
      "hidden",
      "warn",
      fromDisk()
        ? `측정 중에 이 탭이 백그라운드로 갔습니다. 이 페이지를 파일로 열어(file://) 백그라운드 하트비트(워커)를 쓸 수 없어, ${stopText}\n→ 측정이 끝날 때까지 이 탭을 앞에 두거나, 페이지를 http://localhost 등 웹 서버로 여세요.`
        : `측정 중에 이 탭이 백그라운드로 갔습니다. 이 브라우저에서 백그라운드 하트비트(워커)를 쓸 수 없어(사이트 보안 설정 등으로 막힘), ${stopText}\n→ 측정이 끝날 때까지 이 탭을 화면에 보이게 앞에 두세요.`,
    );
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
    stopHeartbeat();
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
    stopHeartbeat();
    clearTimeout(app.stopTimer);
    app.stopTimer = null;
    for (const w of app.waiters) {
      clearTimeout(w.timer);
      w.reject(new Error("연결 해제"));
    }
    app.waiters = [];
    const t = app.t;
    app.t = null;
    dropCapture("연결이 끊겨 폴링레이트 덤프를 받지 못했습니다.");
    motionDrop();
    clearLivePoll();
    if (app.session && app.session.end === "running") endSession("incomplete");
    app.boardRun = null;
    unconfirmIdle();
    app.statusQ = [];
    if (t) await t.close();
    alert("dutwarn", "", "");
    alert("boardrun", "", "");
    alert("reconnect", "", "");
    alert("hidden", "", "");
    app.closerBusy = false;
    app.runCtx = null;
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
    if (line.startsWith("MCD;")) app.mcdLines++; // packed motion samples: counted, not logged (thousands per capture)
    else {
      // DUT information lines are not logged as sent (summarized when the set ends); serial=<value> is masked anywhere
      const shown = P.logText(line);
      if (shown) logLine(shown);
    }
    const m = P.parseLine(line);
    if (!m) return;
    if (m.type === "state") m.tok = app.statusQ.shift() || null; // the STATUS this line answers; none = unsolicited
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
        if (m.dut === "configured") {
          Object.assign(app.dut, { vid: m.dutVid, pid: m.dutPid, speed: m.dutSpeed, binterval: m.dutBinterval });
          // 0.11.2+: dut_period_us is the service interval, dut_report_period_us the report period (62.5 for hb 2)
          if (m.dutHb) Object.assign(app.dut, { periodUs: m.dutReportPeriodUs ?? m.dutPeriodUs, svcUs: m.dutPeriodUs, hb: m.dutHb, diag: m.diag });
          else Object.assign(app.dut, { periodUs: m.dutPeriodUs, svcUs: m.dutPeriodUs });
        } else app.dut.rate = null;
        if (!m.guardLatched) alert("guard", "", "");
        onSafetyState(m);
        app.boardRun = m.run;
        {
          const tok = m.tok;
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
        // DUTIF lines follow DUT;state=configured: the interface map starts over
        if (m.state === "configured" || m.state === "detached") Object.assign(app.dut, { ifs: {}, mainIf: null });
        // device information (DUTDESC...) follows a configured DUT; a detach leaves only what the user typed
        if (m.state === "configured") app.devInfo = DI.collector();
        else if (m.state === "detached") devInfoReset(true);
        if (m.state === "error") alert("dut", "error", `DUT 열거 실패: ${m.step} / ${m.reason}\n→ J6에 꽂힌 기기의 USB 케이블을 뽑았다 다시 꽂으세요. 계속되면 다른 케이블이나 허브 없는 직결로 시험하세요.`);
        else alert("dut", "", "");
        if (m.state !== "configured") app.dut.rate = null;
        renderBoard();
        break;
      case "dutif":
        // composite DUTs send one line per interface: keep each (the motion capture uses its own interface's); the
        // summary fields follow the first polled one, like STATE (a later keyboard must not overwrite a mouse)
        if (m.ifc !== "") app.dut.ifs = { ...app.dut.ifs, [m.ifc]: { periodUs: m.periodUs, svcUs: m.svcUs ?? m.periodUs, hb: m.hb, binterval: m.binterval, polled: m.polled } };
        if (m.polled && (app.dut.mainIf === null || app.dut.mainIf === m.ifc)) {
          app.dut.mainIf = m.ifc;
          Object.assign(app.dut, { binterval: m.binterval, periodUs: m.periodUs, svcUs: m.svcUs ?? m.periodUs, hb: m.hb || app.dut.hb, mult: m.mult });
        }
        renderBoard();
        break;
      case "dutdesc":
      case "dutraw":
      case "dutinfo":
        if (DI.feed(app.devInfo, m)) {
          devInfoApply();
          const s = app.devSummary;
          logLine(`(기기 정보 수신: ${app.devInfo.lines + 1}줄${s && !s.complete ? ` · 불완전: ${s.problems.join(", ")}` : ""})`);
        }
        break;
      case "dutrate":
        app.dut.rate = m;
        renderBoard();
        break;
      case "dutpoll":
        app.dut.poll = m.mode;
        renderBoard();
        break;
      case "heartbeat":
        if (m.ms) app.board.hbMs = m.ms;
        retuneHeartbeat();
        renderBoard();
        break;
      case "closerlim":
        app.board.closer = { profile: m.profile, maxMs: m.maxMs, dutyPct: m.dutyPct, waits: app.board.closer ? app.board.closer.waits : null };
        renderBoard();
        renderEstimates();
        break;
      case "err":
        if (m.cmd === "GUARD") {
          app.board.guardLatched = 1;
          app.guardTrips.push(`${m.reason}${m.trips ? ` #${m.trips}` : ""}`);
          alert("guard", "error", `안전 가드 작동 (${m.reason}): 보드가 출력을 강제로 껐습니다. 측정을 멈추고 솔레노이드·배선을 확인하세요. 가드가 풀릴 때까지 측정을 막습니다.\n→ 구동 시간·누름 유지가 498 ms 이하인지, 솔레노이드가 걸려 있지 않은지 확인하세요. 계속 래치되어 있으면 보드 전원을 껐다 켜세요.`);
          renderBoard();
          if (app.phase === "running" || app.phase === "configuring") stop();
        } else if (m.cmd === "FAILSAFE") {
          onFailsafe(m.reason);
        } else if (m.cmd === "DUTINFO") {
          $("devInfoNote").textContent = m.reason === "busy" ? "측정 중에는 기기 정보를 보내지 않습니다. 끝난 뒤 다시 받으세요." : m.reason === "nodut" ? "DUT가 준비되지 않았습니다." : `보드가 기기 정보를 보내지 않았습니다 (${m.reason}).`;
        } else if (m.cmd === "RX") {
          alert("rx", "warn", `보드가 명령 줄을 버렸습니다 (dropped=${m.dropped}).`);
        } else if (app.phase !== "configuring") {
          alert("err", "warn", `보드 오류: ${line.trim()}`);
        }
        break;
      case "res":
        onResult(m.sample);
        break;
      case "mcap":
      case "mcd":
        if (app.motionCap && app.motionCap.col.add(m)) motionFinish(app.motionCap);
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
          if (s.stim && m.seed && s.stim.seed && m.seed !== s.stim.seed) logLine(`(DONE seed ${m.seed} != RUN seed ${s.stim.seed})`);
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
        motionDrop();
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

  // ------------------------------------------------------------ board safety (firmware 0.11.5: closer limits, fail-safe stops)
  // STATE tail: active closer limits, heartbeat, fail-safe count, reset cause. A board set to HALL elsewhere (terminal)
  // pulls the closer mode control to HALL (the page never loosens the board's limits by itself).
  function onSafetyState(m) {
    const b = app.board;
    if (m.closerLim && m.closerMaxMs && m.closerDutyPct) {
      b.closer = { profile: m.closerLim, maxMs: m.closerMaxMs, dutyPct: m.closerDutyPct, waits: m.closerWaits };
      if (m.closerLim === "hall" && $("closerMode").value !== "hall" && !app.closerBusy && app.phase === "idle") {
        $("closerMode").value = "hall";
        saveSettings();
        alert("closer", "info", "보드가 홀 센서 한계(CLOSERLIM HALL: 1회 최대 20 ms, 듀티 10 %)로 설정되어 있어 ‘클로저 모드’를 홀 센서 출력으로 맞췄습니다.");
      }
    } else b.closer = null;
    // 0.11.6+: the solenoid limits the board enforces (null: older firmware, the page keeps the default itself)
    b.sol = m.solLim && m.solMaxMs && m.solDutyPct ? { profile: m.solLim, maxMs: m.solMaxMs, dutyPct: m.solDutyPct, waits: m.solWaits } : null;
    b.hbMs = m.hbMs;
    retuneHeartbeat();
    b.failsafes = m.failsafes;
    b.failsafe = m.failsafe;
    const prevReset = b.reset;
    b.reset = m.reset;
    if (m.reset && m.reset !== prevReset) {
      const bad = m.reset === "iwdg" || m.reset === "wwdg" || m.reset === "bor";
      alert("reset", bad ? "warn" : "", bad ? `보드가 마지막으로 ‘${P.RESET_CAUSES[m.reset]}’(reset=${m.reset})로 재시작했습니다. 그때 진행 중이던 측정은 끝까지 가지 못했습니다. 클로저 한계도 기본(일반 스위치)으로 돌아갔습니다.\n→ 계속되면 보드 전원과 USB 케이블을 확인하고, 반복되면 수신 로그를 첨부해 알려 주세요.` : "");
    }
    renderEstimates();
  }

  // ERR;cmd=FAILSAFE;reason=<why> (STOPPED follows and ends the session as stopped). A leftover of an earlier
  // connection (no run of this page active, e.g. reason=port right after a reconnect) is only information.
  function onFailsafe(reason) {
    const s = app.session;
    const active = !!(s && s.end === "running" && s.conn === app.conn);
    const msg = P.failsafeMessage(reason, { hbMs: app.board.hbMs, stale: !active && app.phase === "idle" });
    if (active) s.failsafe = reason;
    app.board.failsafe = reason;
    alert("failsafe", msg.kind, msg.text);
    renderBoard();
  }

  // ------------------------------------------------------------ closer mode (일반 스위치 / 홀 센서 출력, CLOSERLIM)
  const closerFw = () => !!app.board.fw && P.hasCloserLimits(app.board.fw);
  // the limits a click run started now will meet (page choice and board, whichever is tighter)
  function closerFor() {
    return P.closerLimits($("closerMode").value, closerFw() ? app.board.closer : null);
  }
  // CLOSERLIM line the start sequence sends (after a fresh STATUS): the component-wise minimum of the chosen mode and
  // the board's active limits (P.closerPlan). The board's own limits stay when they are at least as tight; the page
  // never loosens them on its way to a run.
  function closerCmdFor() {
    if (!closerFw() || !app.board.closer) return "";
    return P.closerPlan($("closerMode").value, app.board.closer).cmd;
  }
  // ------------------------------------------------------------ solenoid limits (firmware 0.11.6: per pulse, rolling duty)
  const solFw = () => !!app.board.fw && P.hasSolLimits(app.board.fw);
  // the limits a sensor run started now must meet: the board's (0.11.6+), or the default for older / unknown firmware
  const solFor = () => P.solLimits(solFw() ? app.board.sol : null);
  // custom limits this page set itself (closerPlan), so choosing 일반 스위치 again may return them to SWITCH
  let closerSetByPage = null;
  const sameLimits = (a, b) => !!a && !!b && a.maxMs === b.maxMs && a.dutyPct === b.dutyPct;
  // Send one CLOSERLIM line and wait for its reply (the board answers CLOSERLIM; or ERR;cmd=CLOSERLIM). The reply
  // must show limits at least as tight as target.
  async function sendCloserlim(cmd, target, op = null) {
    const r = await request(cmd, (m, raw) => m.type === "closerlim" || raw.startsWith("ERR;cmd=CLOSERLIM"), "CLOSERLIM", op);
    if (r.type === "err") throw new Error(r.reason === "busy" ? "보드가 측정 중이거나 클로저가 닫혀 있습니다 (busy)" : `${cmd} → ERR ${r.reason}`);
    const got = { maxMs: r.maxMs, dutyPct: r.dutyPct };
    if (!P.closerSatisfies(got, target)) throw new Error(`${cmd} → 보드 클로저 한계가 다릅니다 (${r.profile || "?"} ${r.maxMs ?? "?"} ms / ${r.dutyPct ?? "?"} %)`);
    closerSetByPage = r.profile === "custom" ? got : null;
    return r;
  }
  // The person changed the control: connected, idle and 0.11.5+ -> set the board now. 홀 센서 sets the component-wise
  // minimum of HALL and the board (a tighter board is kept as it is); 일반 스위치 returns a board at HALL (or at custom
  // limits this page set) to SWITCH and keeps custom limits set elsewhere (terminal). No change while one is pending
  // or a run is being started (the control is disabled then too).
  async function applyCloserMode() {
    renderEstimates();
    if (app.link !== "connected" || app.phase !== "idle" || !closerFw() || app.closerBusy) return;
    const sel = $("closerMode").value;
    const b = app.board.closer;
    let cmd, target;
    if (sel === "hall") ({ cmd, target } = P.closerPlan("hall", b));
    else if (!b || b.profile === "hall" || (b.profile === "custom" && sameLimits(b, closerSetByPage))) [cmd, target] = ["CLOSERLIM SWITCH", { ...P.CLOSER.switch }];
    else [cmd, target] = ["", b];
    if (!cmd) {
      const kept = b && b.profile !== sel;
      alert("closer", kept ? "info" : "", kept ? `보드가 이미 더 엄격한 한계(${P.closerName(b)}: 1회 최대 ${b.maxMs} ms, 듀티 ${b.dutyPct} %)라 그대로 둡니다. 측정은 이 한계로 검사합니다.` : "");
      return void renderEstimates();
    }
    app.closerBusy = true;
    syncControls();
    try {
      const r = await sendCloserlim(cmd, target);
      const hall = sel === "hall";
      alert("closer", hall ? "info" : "", hall ? `보드 클로저 한계: ${P.closerName(r)} (1회 최대 ${r.maxMs} ms, 듀티 ${r.dutyPct} %). 보드가 리셋되면 측정 시작 때 다시 보냅니다.` : "");
    } catch (e) {
      alert("closer", "error", `클로저 한계를 바꾸지 못했습니다: ${e.message}\n→ 측정이 멈춘 뒤 다시 고르세요.`);
    } finally {
      app.closerBusy = false;
      queryStatus();
      syncControls();
    }
  }
  // text under the control: what the board enforces and what the page will do
  function renderCloser() {
    const sel = $("closerMode").value;
    const b = app.board.closer;
    const connected = app.link === "connected" && !!app.board.fw;
    const name = (c) => `${P.CLOSER_NAME[c.profile] || c.profile} · 1회 최대 ${c.maxMs} ms · 듀티 ${c.dutyPct} %`;
    let text;
    if (!connected) text = `${sel === "hall" ? "홀 센서 출력" : "일반 스위치"}: ${name(P.CLOSER[sel] || P.CLOSER.switch)}. 연결하면 보드의 현재 한계를 보여 줍니다.`;
    else if (!closerFw()) text = sel === "hall" ? `펌웨어 ${P.parseFw(app.board.fw).version}에는 클로저 한계(CLOSERLIM)가 없어 홀 센서 출력 모드로 측정할 수 없습니다 (0.11.5 이상 필요).` : `펌웨어 ${P.parseFw(app.board.fw).version}: 보드에 클로저 한계가 없어 페이지가 1회 최대 498 ms · 듀티 50 %로 막습니다.`;
    else if (!b) text = "보드 한계 확인 중 (STATUS)…";
    else {
      const eff = closerFor();
      text = `보드: ${name(b)}${b.waits ? ` · 듀티로 늦춘 닫힘 ${b.waits}회` : ""}.`;
      const cmd = closerCmdFor();
      if (cmd) text += ` 측정 시작 때 ${cmd}을 보냅니다.`;
      else if (eff.profile !== sel) text += ` 이 측정은 더 엄격한 보드 한계(${name(eff)})로 검사합니다.`;
    }
    $("closerInfo").textContent = text;
    $("closerInfo").dataset.warn = String(connected && !closerFw() && sel === "hall");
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
  // ------------------------------------------------------------ stimulus timing (STIM, firmware 0.11.3+)
  // the run's own interval / hold for the selected mode
  function baseTiming(mode = app.mode) {
    const n = (id) => Number($(id).value);
    return mode === "sensor" ? { intervalMs: n("solInterval"), holdMs: n("solDuration"), count: n("solCount") } : { intervalMs: n("clickInterval"), holdMs: n("clickHold"), count: n("clickCount") };
  }
  // can STIM be used with the connected board? (not connected: the form stays editable, checked again at start)
  const stimAvailable = () => !app.board.fw || P.hasStim(app.board.fw);
  function noStimNote(fw = app.board.fw) {
    return `펌웨어 ${fw ? P.parseFw(fw).version : "?"}에는 STIM이 없어 고정 간격으로만 측정합니다 (무작위·치팅 검사는 0.11.3 이상 필요). 고정 간격은 USB 폴링과 위상이 고정되어 실 폴링레이트가 높게 나올 수 있습니다.`;
  }
  // the STIM request from the form, or { error }. null: firmware without STIM (nothing is sent, fixed pattern)
  function formStim(mode = app.mode) {
    if (!P.hasStim(app.board.fw) && app.board.fw) return null;
    const kind = $("stimMode").value;
    if (kind === "fixed") return { mode: "fixed" };
    const { intervalMs, holdMs } = baseTiming(mode);
    const spread = Number($("stimSpread").value);
    if (!Number.isInteger(spread) || spread < 5 || spread > 90) return { error: "무작위 범위는 5–90 %입니다." };
    const seed = P.parseSeed($("stimSeed").value);
    if (Number.isNaN(seed)) return { error: "seed는 0–0xffffffff (10진수 또는 0x16진수)입니다." };
    // sensor runs: ranges narrowed so no random cycle can wait for solenoid credit (protocol.js stimRanges)
    const r = P.stimRanges(intervalMs, holdMs, spread, mode === "sensor" ? solFor() : undefined);
    return { mode: kind, ...r, block: kind === "ab" ? Number($("stimBlock").value) : null, seed };
  }

  function formSettings() {
    const n = (id) => Number($(id).value);
    const stim = formStim();
    if (stim && stim.error) return { error: stim.error };
    // continuous use needs the measured gap_us (firmware 0.11.8+): refused before anything is sent
    const contFw = $("measureMode").value === "continuous" ? P.continuousFwError(app.board.fw) : "";
    if (contFw) return { error: contFw, contFwError: true };
    if (app.mode === "sensor")
      return P.planSensor({ intervalMs: n("solInterval"), durationMs: n("solDuration"), count: n("solCount"), dutPoll: $("solPoll").value, pollN: sensorPollN(), stim, stimSpread: Number($("stimSpread").value), sol: solFor(), measure: $("measureMode").value });
    let target = $("clickTarget").value;
    if (target === "k") target = `k${$("clickKey").value.trim()}`;
    if ($("closerMode").value === "hall" && app.board.fw && !closerFw())
      return { error: `펌웨어 ${P.parseFw(app.board.fw).version}에는 클로저 한계(CLOSERLIM)가 없어 홀 센서 출력을 구동할 수 없습니다. 0.11.5 이상으로 올리거나 ‘클로저 모드’를 일반 스위치로 두세요.` };
    return P.planClick({
      target,
      wiring: $("clickWiring").value,
      onset: $("clickOnset").value,
      intervalMs: n("clickInterval"),
      holdMs: n("clickHold"),
      count: n("clickCount"),
      measure: $("measureMode").value,
      dutPoll: $("clickPoll").value,
      stim,
      stimSpread: Number($("stimSpread").value),
      closer: closerFor(),
      closerCmd: "", // the start sequence sends it itself, after a fresh STATUS (start())
    });
  }

  // A/B count recommendation for a block size: a pair only counts when each of its blocks keeps
  // MIN_ROWS_PER_BLOCK valid rows after the warm-up, so a block shorter than AB.MIN_BLOCK never gives a verdict
  const PAIRS_WANTED = 16;
  function abRecommendation(block) {
    const rows = AB.usableRows(block);
    const usable = rows >= AB.MIN_ROWS_PER_BLOCK;
    return { rows, usable, count: usable ? 2 * PAIRS_WANTED * block : null, minCount: usable ? 2 * AB.MIN_PAIRS * block : null };
  }

  // ranges / A/B requirements under the stimulus controls
  function renderStim() {
    const kind = $("stimMode").value;
    const avail = stimAvailable();
    const st = avail ? formStim() : null;
    const { intervalMs, holdMs, count } = baseTiming();
    const unit = app.mode === "sensor" ? "구동" : "누름";
    let text = "";
    if (!avail) text = "고정: 매 주기 같은 간격·유지 (펌웨어에 STIM 없음).";
    else if (st && st.error) text = st.error;
    else if (kind === "fixed") text = `고정: 간격 ${intervalMs} ms · ${unit} ${holdMs} ms를 매 주기 그대로 (0.11.2까지의 동작). USB 폴링과 위상 고정될 수 있어 실 폴링레이트가 높게 나올 수 있습니다.`;
    else if (st && intervalMs > 0 && holdMs > 0) {
      const r = `간격 ${st.ivMin}–${st.ivMax} ms · ${unit} ${st.holdMin}–${st.holdMax} ms · 위상 0–999 µs`;
      text = kind === "ab" ? `A = 고정 ${intervalMs}/${holdMs} ms (+ 위상 0–999 µs), B = 무작위 ${r}. 블록 ${st.block || "?"}주기씩 A·B 쌍.` : `무작위: ${r}.`;
      if (st.seed !== null && st.seed !== undefined) text += ` seed ${P.seedHex(st.seed)} (재현).`;
    }
    $("stimRange").textContent = text;
    $("stimWhy").textContent = !avail ? noStimNote() : "";
    renderCloserCheck();
    const block = Number($("stimBlock").value);
    const ab = avail && kind === "ab" && block >= 1;
    $("stimAbRow").hidden = !ab;
    if (ab) {
      const rec = abRecommendation(block);
      const need = $("stimAbNeed");
      need.dataset.warn = rec.usable ? "" : "true";
      if (!rec.usable) need.textContent = `치팅 검사: 블록 ${block}주기는 각 블록 앞 ${AB.warmup(block)}주기(워밍업)를 빼면 ${rec.rows}행만 남아 블록당 ${AB.MIN_ROWS_PER_BLOCK}행을 채울 수 없습니다 → 완전한 쌍 0개, 항상 ‘표본 부족’이 됩니다. 블록을 ${AB.MIN_BLOCK} 이상으로 늘리세요.`;
      else {
        const pairs = Math.floor(count / (2 * block));
        need.textContent = `치팅 검사: 완전한 쌍 ${pairs}개 예정 (횟수 ${count} ÷ 블록 ${block}×2, 블록마다 워밍업 ${AB.warmup(block)}주기 빼고 ${rec.rows}행 사용). 판정에 ${AB.MIN_PAIRS}쌍(횟수 ${rec.minCount}) 이상 필요, ${PAIRS_WANTED}쌍(${rec.count}) 권장${pairs < AB.MIN_PAIRS ? " → 지금 설정이면 ‘표본 부족’이 됩니다" : ""}. 플래그된 행이 많으면 블록이 ${AB.MIN_ROWS_PER_BLOCK}행 아래로 떨어져 쌍이 빠집니다. DUT 폴링 1 kHz 이상일 때만 판정합니다.`;
      }
      $("stimUseRec").disabled = !rec.usable || count === rec.count || rec.count > P.LIMITS.click.maxCount || $("stimMode").disabled;
    }
  }

  // click mode: the closer limits checked live under the settings (same check as at start), with a valid setting
  function renderCloserCheck() {
    renderSolCheck();
    const el = $("closerCheck");
    renderCloser();
    if (app.mode !== "click") return void ((el.textContent = ""), (el.dataset.warn = "false"));
    const plan = formSettings();
    const closerProblem = plan.error && (plan.closerError || /클로저 한계|CLOSERLIM/.test(plan.error));
    el.dataset.warn = String(!!closerProblem);
    el.textContent = closerProblem ? `${plan.error}${plan.suggest ? ` ${plan.suggest.text}` : ""}` : plan.notes && plan.notes.length ? plan.notes.join(" ") : "";
  }

  // sensor mode: the solenoid limits checked live under the settings (same check as at start), with a valid setting
  function renderSolCheck() {
    const el = $("solCheck");
    if (app.mode !== "sensor") return void ((el.textContent = ""), (el.dataset.warn = "false"));
    const plan = formSettings();
    const problem = !!(plan.error && plan.solError);
    const old = app.board.fw && !solFw() ? `펌웨어 ${P.parseFw(app.board.fw).version}에는 솔레노이드 한계가 없어 페이지가 기본 한계(1회 ${P.SOLENOID.maxMs} ms · 듀티 ${P.SOLENOID.dutyPct} %)를 대신 지킵니다. 0.11.6 이상으로 올리세요.` : "";
    el.dataset.warn = String(problem);
    el.textContent = problem ? `${plan.error}${plan.suggest ? ` ${plan.suggest.text}` : ""}` : [...(plan.notes || []), old].filter(Boolean).join(" ");
  }

  function startBlockedReason() {
    if (app.link !== "connected") return app.link === "disconnecting" ? "연결 해제 중…" : app.link === "connecting" ? "연결 중…" : "보드를 연결하세요.";
    if (!app.board.fwCheck || !app.board.fwCheck.ok) return app.board.fwCheck ? app.board.fwCheck.message : "펌웨어 확인 전입니다.";
    if (app.board.guardLatched) return "안전 가드가 래치되어 있습니다. 보드가 해제할 때까지 기다리세요.";
    if (app.closerBusy) return "클로저 한계를 바꾸는 중입니다 (CLOSERLIM)…";
    if (!app.idleOk) return app.boardRun ? "보드가 측정 중입니다. 중지 (STOP)를 누르세요." : "보드가 멈춰 있는지 확인하는 중입니다 (STATUS).";
    return "";
  }

  function canStart() {
    return app.link === "connected" && app.phase === "idle" && !startBlockedReason();
  }

  async function start() {
    if (!canStart() || app.view === "motion") return;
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
    let plan = formSettings();
    if (plan.error) return alert("run", "error", `${plan.error}${plan.suggest ? `\n${plan.suggest.text}` : ""}\n→ 3단계 설정을 고친 뒤 다시 ‘측정 시작’을 누르세요.`);
    alert("run", "", "");
    alert("failsafe", "", "");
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
    let stimArmed = null;
    alert("stim", "", "");
    let pollNote = plan.settings.mode !== "sensor" ? "" : !P.hasPollrate(app.board.fw) ? noPollrateNote() : !plan.settings.pollN ? "센서 측정 중 폴링레이트 기록을 껐습니다." : "";
    try {
      // A fresh STATUS answering this start: the board is idle and (0.11.5+, click/key) reports its active closer limits.
      // Those decide the CLOSERLIM to send (the component-wise minimum of the chosen mode and the board, P.closerPlan),
      // and the run is planned again with the limits the board then enforces. Another fresh STATUS right before the run
      // line checks that they still hold (a board reset in between falls back to SWITCH).
      const closerRun = plan.settings.mode === "click";
      const checkBoard = async (when) => {
        const st = await freshStatus(op);
        if (!alive()) return false;
        if (st.run) throw new Error(`${when}: 보드가 측정 중입니다 (STATUS run=1)`);
        if (closerRun && closerFw() && !(st.closerLim && st.closerMaxMs >= 1 && st.closerDutyPct >= 1)) throw new Error(`${when}: STATUS에 보드 클로저 한계가 없습니다`);
        return true;
      };
      if (!(await checkBoard("시작 전 확인"))) return;
      if (closerRun && closerFw()) {
        const { cmd, target } = P.closerPlan($("closerMode").value, app.board.closer);
        if (cmd) {
          if (!alive()) return;
          await sendCloserlim(cmd, target, op);
          if (!alive()) return;
        }
        const again = formSettings();
        if (again.error) throw new Error(`${again.error}${again.suggest ? ` ${again.suggest.text}` : ""}`);
        plan = again;
      }
      const lines = plan.lines;
      const runCmd = lines[lines.length - 1].split(" ")[0];
      // the last look before the run: before STIM (armed right before the run line) or else the run line itself
      const verifyAt = lines.length >= 2 && lines[lines.length - 2].startsWith("STIM ") ? lines.length - 2 : lines.length - 1;
      const verify = async () => {
        if (!(await checkBoard(`${runCmd} 전 확인`))) return false;
        if (plan.settings.mode === "sensor" && solFw()) {
          // a tighter SOLLIM (terminal) since the plan was made: the board would refuse the run (reason=hold|duty)
          if (!app.board.sol) throw new Error(`${runCmd} 전 확인: STATUS에 보드 솔레노이드 한계가 없습니다`);
          const sc = P.solCheck(plan.settings.intervalMs, plan.settings.durationMs, plan.settings.stim, app.board.sol);
          if (sc.error) throw new Error(`보드 솔레노이드 한계가 바뀌었습니다 (1회 최대 ${app.board.sol.maxMs} ms · 듀티 ${app.board.sol.dutyPct} %): ${sc.error}`);
        }
        if (closerRun && closerFw() && !P.closerSatisfies(app.board.closer, plan.settings.closer)) {
          const b = app.board.closer;
          throw new Error(`보드 클로저 한계가 바뀌었습니다 (${P.closerName(b)} ${b.maxMs} ms / ${b.dutyPct} %, 필요 ${plan.settings.closer.maxMs} ms / ${plan.settings.closer.dutyPct} % 이하). 보드가 리셋되었을 수 있습니다`);
        }
        return true;
      };
      for (const [k, line] of lines.slice(0, -1).entries()) {
        const cmd = line.split(" ")[0];
        if (!alive()) return;
        if (k === verifyAt && !(await verify())) return;
        if (!alive()) return;
        const isReply = { DUTPOLL: (m) => m.type === "dutpoll", POLLRATE: (m) => m.type === "pollrate" && m.state === "armed", CLOSERLIM: (m) => m.type === "closerlim", CLICKCH: (m) => m.type === "clickch", STIM: (m) => m.type === "stim" }[cmd];
        const reply = await request(line, (m, raw) => isReply(m) || raw.startsWith(`ERR;cmd=${cmd}`), cmd, op);
        if (!alive()) return;
        if (reply.type === "err" && cmd === "POLLRATE") {
          // no polling capture is no reason to refuse the latency run
          pollNote = `보드가 POLLRATE를 거부했습니다 (${reply.reason}): 실측 폴링레이트 없음.`;
          continue;
        }
        if (reply.type === "err") throw new Error(`${line} → ERR ${reply.reason}`);
        if (cmd === "CLICKCH" && !P.clickchMatches(reply, plan.settings)) throw new Error(`${line} → 보드 설정이 다릅니다`);
        if (cmd === "STIM") {
          if (!P.stimMatches(reply, plan.settings.stim)) throw new Error(`${line} → 보드 자극 설정이 다릅니다 (${reply.mode || "?"})`);
          stimArmed = reply;
          alert(
            "stim",
            reply.clamped ? "warn" : "",
            reply.clamped ? `보드가 자극 범위를 안전 한계 안으로 잘랐습니다 (clamped=1): 간격 ${reply.ivMinMs}–${reply.ivMaxMs} ms · 유지 ${reply.holdMinMs}–${reply.holdMaxMs} ms${reply.block ? ` · 블록 ${reply.block}` : ""}. 잘린 값으로 측정합니다.` : "",
          );
        }
        if (cmd === "POLLRATE") pollCap = newCapture("sensor");
      }
      const runLine = lines[lines.length - 1];
      if (!alive()) return;
      if (verifyAt === lines.length - 1 && !(await verify())) return;
      app.runCtx = plan.settings.closer ? { closer: plan.settings.closer, stim: plan.settings.stim } : plan.settings.sol ? { sol: plan.settings.sol, stim: plan.settings.stim } : null;
      alert("closer", plan.notes && plan.notes.length ? "info" : "", (plan.notes || []).join(" "));
      app.session = {
        page: PAGE,
        deviceName: name,
        deviceSettings: $("deviceSettings").value.trim(),
        dutInfo: devInfoForSession(), // 기기 정보 fields as shown (auto or user), descriptor summary, raw descriptors
        wireless: $("dutWireless").checked, // marked by the user (or prefilled from 기기 설정): no comparison with the advertised rate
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
        stim: null, // the RUN line's stimulus fields (0.11.3+), null on older firmware
        stimArmed,
      };
      if (pollCap) pollCap.session = app.session;
      app.series = null;
      render();
      if (!alive()) return;
      const reply = await request(runLine, (m, raw) => m.type === "run" || raw.startsWith(`ERR;cmd=${runCmd}`), runCmd, op);
      if (!alive()) return;
      if (reply.type === "err") {
        // the page checks the same limits first, so this means the board's limits changed under it (terminal, reset)
        if (runCmd === "SOLRUN" && (reply.reason === "hold" || reply.reason === "duty"))
          throw new Error(`${runLine} → 보드가 솔레노이드 한계로 거부했습니다 (reason=${reply.reason}${reply.fields.max_ms ? `, 1회 최대 ${reply.fields.max_ms} ms, 듀티 ${reply.fields.duty_pct} %` : ""}). 보드 한계가 바뀌었을 수 있습니다: 보드 정보의 ‘솔레노이드 한계’를 보고 구동 시간이나 간격을 맞추세요`);
        if (runCmd === "SOLRUN" && reply.reason === "em_on")
          throw new Error(`${runLine} → 보드가 거부했습니다 (reason=em_on): EM OUT이 켜져 있습니다. 솔레노이드와 EM OUT은 같은 하드웨어 타이머를 써서 함께 구동할 수 없습니다. 터미널에서 \`EMOUT OFF\`를 보내거나 EM OUT의 500 ms 차단이 끝난 뒤 다시 시작하세요`);
        if (runCmd === "CLICKRUN" && (reply.reason === "hold" || reply.reason === "duty"))
          throw new Error(`${runLine} → 보드가 클로저 한계로 거부했습니다 (reason=${reply.reason}${reply.fields.duty_pct ? `, 듀티 ${reply.fields.duty_pct} %, 1회 최대 ${reply.fields.max_ms} ms` : ""}). 보드 한계가 바뀌었을 수 있습니다: 보드 정보의 ‘클로저 한계’를 보고 설정을 맞추세요`);
        throw new Error(`${runLine} → ERR ${reply.reason}`);
      }
      if (reply.stim) {
        const { stim, seed, seedSrc, block, ivMinMs, ivMaxMs, holdMinMs, holdMaxMs, phaseMaxUs, clamped } = reply;
        app.session.stim = { stim, seed, seedSrc, block, ivMinMs, ivMaxMs, holdMinMs, holdMaxMs, phaseMaxUs, clamped };
        const want = plan.settings.stim ? plan.settings.stim.mode : "fixed";
        if (stim !== want) alert("stim", "warn", `보드가 요청과 다른 자극 방식으로 시작했습니다 (${stim}, 요청 ${want}).`);
      }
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

  // ------------------------------------------------------------ 모션 플롯 (MCAP, firmware 0.11.7+; supplementary)
  const MOTION_VIEW_NOTE = "모션 플롯 탭: 위 ‘기록 시작’으로 기록합니다. 지연 측정은 ‘클릭·키 지연’ / ‘센서(움직임) 지연’ 탭에서 시작하세요.";
  function noMcapNote(fw = app.board.fw) {
    return `펌웨어 ${fw ? P.parseFw(fw).version : "?"}에는 모션 캡처(MCAP)가 없습니다 (0.11.7 이상 필요). CSV 불러오기는 됩니다.`;
  }
  function canMotion() {
    return canStart() && P.hasMcap(app.board.fw) && app.dut.state === "configured";
  }
  function motionDrop() {
    const cap = app.motionCap;
    if (!cap) return;
    app.motionCap = null;
    cap.resolve(false);
  }
  function motionFinish(cap) {
    if (app.motionCap !== cap) return;
    app.motionCap = null;
    logLine(`(모션 기록: MCD ${app.mcdLines}줄, 리포트 ${cap.col.count}개 받음)`);
    showMotion(cap.col.result(), { source: "board", fw: cap.fw, dut: cap.dut, device: cap.device, measuredAt: cap.measuredAt, secs: cap.secs, mock: cap.mock });
    cap.resolve(true);
  }
  // analysis against the captured interface's declared report period, else the median
  function showMotion(cap, meta) {
    const d = meta.dut || {};
    const nom = MO.nominal(cap, d);
    const an = MO.analyze(cap, { nominalUs: nom.periodUs, hb: nom.hb });
    app.motion = { cap, an, path: MO.path(cap), meta, nom };
    const l = cap.link;
    // lost lines are never hidden: a tail cut off (done n= / lines= beyond what arrived) counts too
    alert(
      "motion",
      MO.linkLoss(l) ? "warn" : "",
      MO.linkLoss(l)
        ? `PC가 기록 일부를 받지 못했습니다: 구멍 ${l.gaps}곳, 줄 ${l.missingLines}개, 리포트 ${l.missingSamples}개${l.badLines ? `, 깨진 줄 ${l.badLines}개` : ""}${l.tailLost ? " (끝부분 잘림)" : ""}. 구멍 앞뒤 간격은 통계에서 빠집니다. 다시 기록하거나 다른 USB 포트·케이블로 시험하세요.`
        : "",
    );
    renderMotion();
    syncControls();
  }
  const sleep2 = (ms) => new Promise((r) => setTimeout(r, ms));
  // Arm, the person moves the mouse; the board streams every report while it records and ends after the window
  // (board clock). STOP (Stop button / Esc) discards it on the board.
  async function motionStart() {
    if (!canMotion()) return;
    const secs = Number($("motionSecs").value);
    if (!Number.isInteger(secs) || secs < 1 || secs > 20) return alert("motion", "error", "기록 시간은 1–20초 사이의 정수로 넣으세요.");
    alert("motion", "", "");
    const op = ++app.op;
    const alive = () => app.op === op && app.link === "connected" && app.phase === "motion" && !!app.t;
    motionDrop();
    const cap = { col: MO.collector(), dut: { ...app.dut, rate: undefined, diag: undefined }, fw: app.board.fw, device: $("deviceName").value.trim(), measuredAt: new Date().toISOString(), secs, mock: app.t && app.t.kind === "mock" };
    cap.finished = new Promise((resolve) => (cap.resolve = resolve));
    app.motionCap = cap;
    app.mcdLines = 0;
    setPhase("motion");
    const meta = $("motionMeta");
    try {
      const reply = await request(`MCAP ${secs * 1000}`, (m, raw) => (m.type === "mcap" && m.state === "armed") || raw.startsWith("ERR;cmd=MCAP"), "MCAP", op);
      if (!alive()) return;
      if (reply.type === "err") throw new Error({ busy: "보드가 다른 측정 중입니다", nodut: "DUT가 없습니다", unknown: "이 펌웨어에는 MCAP가 없습니다", args: "인자 오류" }[reply.reason] || `MCAP → ERR ${reply.reason}`);
      // first motion
      const t0 = performance.now();
      while (!cap.col.started && performance.now() - t0 < MOTION_START_MS) {
        meta.textContent = `기록 대기: 마우스를 움직이면 시작합니다 (${Math.ceil((MOTION_START_MS - (performance.now() - t0)) / 1000)}초 남음)…`;
        if ((await Promise.race([cap.finished, sleep2(200).then(() => null)])) !== null) break;
        if (!alive()) return;
      }
      if (!alive()) return;
      if (!cap.col.started) {
        await request("MCAP OFF", (m, raw) => (m.type === "mcap" && (m.state === "idle" || m.state === "ending")) || raw.startsWith("ERR;cmd=MCAP"), "MCAP OFF", op).catch(() => null);
        if (!alive()) return;
        if (!cap.col.started) throw new Error(`${MOTION_START_MS / 1000}초 동안 움직임이 없었습니다`);
      }
      // the window, then the tail of the stream
      const t1 = performance.now();
      const deadline = secs * 1000 + MOTION_TAIL_MS;
      let got = null;
      while (got === null && performance.now() - t1 < deadline) {
        meta.textContent = `기록 중: 리포트 ${cap.col.count.toLocaleString("ko-KR")}개 받음 (${Math.min(secs, Math.floor((performance.now() - t1) / 1000))} / ${secs}초)…`;
        got = await Promise.race([cap.finished, sleep2(250).then(() => null)]);
        if (!alive()) return;
      }
      if (got === null) {
        // no done line in time: OFF ends it on the board; what arrives is still shown with its gaps counted
        await request("MCAP OFF", (m, raw) => (m.type === "mcap" && (m.state === "idle" || m.state === "ending")) || raw.startsWith("ERR;cmd=MCAP"), "MCAP OFF", op).catch(() => null);
        if (!alive()) return;
        got = await Promise.race([cap.finished, sleep2(POLL_DUMP_MS).then(() => null)]);
        if (!alive()) return;
        if (got === null) throw new Error("기록 끝 표시(MCAP;state=done)가 제시간에 오지 않았습니다");
      }
      if (!got) throw new Error("기록이 버려졌습니다");
      setPhase("idle");
      queryStatus();
    } catch (e) {
      if (!alive()) return; // STOP or disconnect owns the state
      motionDrop();
      alert("motion", "error", `모션 기록 실패: ${e.message}`);
      setPhase("idle");
      renderMotion();
    }
  }
  function motionExport() {
    const m = app.motion;
    if (!m) return;
    const d = m.meta.dut || {};
    const meta = { page: PAGE, source: m.meta.source, fw: m.meta.fw || "", device: m.meta.device || "", measured_at: m.meta.measuredAt || "", secs: m.meta.secs || null, mock: !!m.meta.mock, dut: { vid: d.vid || "", pid: d.pid || "", speed: d.speed || "", binterval: d.binterval ?? null, periodUs: d.periodUs ?? null, hb: d.hb || "" } };
    const name = (m.meta.device || "dut").replace(/[^\w가-힣.-]+/g, "_").slice(0, 40);
    const stamp = (m.meta.measuredAt || new Date().toISOString()).replace(/[:.]/g, "-").slice(0, 19);
    download(`itlubs-motion-${name}-${stamp}.csv`, "text/csv;charset=utf-8", String.fromCharCode(0xfeff) + MO.toCsv(m.cap, meta));
  }
  function motionImport(ev) {
    const file = ev.target.files && ev.target.files[0];
    if (!file) return;
    // size first: a file larger than the biggest capture is refused before a byte is read
    if (file.size > MO.CSV.maxBytes) {
      alert("motion", "error", `CSV 불러오기 실패: 파일이 너무 큽니다 (${fmt(file.size / 1024 / 1024, 1)} MB, 최대 ${MO.CSV.maxBytes / 1024 / 1024} MB). 이 페이지가 저장한 모션 플롯 CSV만 불러올 수 있습니다.`);
      ev.target.value = "";
      return;
    }
    file
      .text()
      .then((text) => {
        const { cap, meta } = MO.fromCsv(text);
        alert("motion", "", "");
        showMotion(cap, { source: "csv", fileName: file.name, fw: meta.fw, device: meta.device, measuredAt: meta.measured_at, secs: meta.secs, mock: meta.mock, dut: meta.dut || {} });
      })
      .catch((e) => alert("motion", "error", `CSV 불러오기 실패: ${e.message}`))
      .finally(() => (ev.target.value = ""));
  }
  function mtile(label, value, sub = "", warn = false) {
    const div = document.createElement("div");
    div.className = "mtile";
    div.dataset.warn = String(!!warn);
    const s1 = document.createElement("small");
    s1.textContent = label;
    const b = document.createElement("b");
    b.textContent = value;
    div.append(s1, b);
    if (sub) {
      const s2 = document.createElement("small");
      s2.textContent = sub;
      div.append(s2);
    }
    return div;
  }
  function renderMotion() {
    const m = app.motion;
    const box = $("motionStats");
    box.textContent = "";
    if (app.phase !== "motion") $("motionMeta").textContent = m ? motionMetaText(m) : "아직 기록이 없습니다.";
    if (m) {
      const a = m.an, cap = m.cap, b = cap.board, l = cap.link;
      const n = cap.t.length;
      const durS = n ? cap.t[n - 1] / 1e6 : 0;
      const pct = (x) => (x === null || x === undefined ? "—" : `${fmt(100 * x, 1)} %`);
      box.append(mtile("리포트", `${n.toLocaleString("ko-KR")}개`, `${fmt(durS, 2)} s 동안`));
      if (a.ok) {
        box.append(
          mtile("평균 간격", `${fmt(a.meanUs, 2)} µs`, `중앙값 ${fmt(a.medianUs, 2)} µs`),
          mtile("리포트율 (1e6 / 평균)", `${fmt(a.hz, 0)} Hz`, `중앙값 기준 ${fmt(a.medianHz, 0)} Hz`),
          mtile("지터 σ", `${fmt(a.stdUs, 2)} µs`, `간격 ${fmt(a.minUs, 1)} – ${fmt(a.maxUs, 1)} µs`),
          mtile("지터 p99", `${fmt(a.jitterP99Us, 2)} µs`, `|간격 − 기준 ${fmt(a.nominalUs, 2)} µs| (${a.nominalFrom === "declared" ? "선언" : "중앙값"})`),
          mtile("건너뜀 간격 (≈ k × 기준)", a.skipped === null ? "고대역: 분류 안 함" : `${a.skipped}개`, a.skipped === null ? "" : `빠진 리포트 약 ${a.missedReports}개`, a.skipped > 0),
          mtile("중복 간격 (≈ 0)", a.duplicated === null ? "고대역: 분류 안 함" : `${a.duplicated}개`, a.offNominal === null ? "" : `기준 밖 그 밖의 간격 ${a.offNominal}개`, a.duplicated > 0),
        );
      } else box.append(mtile("간격 통계", "계산 안 함", a.reason, true));
      box.append(
        mtile("움직임 0 리포트", `${a.zeroMotion}개`, pct(a.zeroShare)),
        mtile("통계에서 뺀 간격", `${(a.idleGaps || 0) + (a.lossExcluded || 0)}개`, `멈춤 ${a.idleGaps || 0} · 손실 가능 ${a.lossExcluded || 0}`),
        mtile("이동 거리", `${fmt(m.path.distance, 0)} counts`, `순 이동 ${fmt(m.path.net, 0)} counts`),
      );
      // what the board or the link lost: never hidden
      const drop = b ? b.drop : null, lost = b ? b.lost : null;
      box.append(
        mtile("보드 버퍼 넘침 (버린 리포트)", drop === null ? "—" : `${drop}개`, "CDC가 느려 보드가 버림", drop > 0),
        mtile("USB 손실 가능 표시", lost === null ? "—" : `${lost}개`, "보드 USB 호스트의 손실 플래그", lost > 0),
        mtile("링크 구멍 (PC가 못 받음)", `${l.gaps || 0}곳`, `줄 ${l.missingLines} · 리포트 ${l.missingSamples}개${l.badLines ? ` · 깨진 줄 ${l.badLines}` : ""}${l.tailLost ? " · 끝 잘림" : ""}`, MO.linkLoss(l)),
      );
      if (b && b.clip) box.append(mtile("값 잘림 (int16/int8)", `${b.clip}개`, "dx·dy ±32767, 휠 ±127 밖", true));
    }
    drawMotion();
  }
  function motionMetaText(m) {
    const mt = m.meta, d = mt.dut || {}, b = m.cap.board;
    const src = mt.source === "csv" ? `CSV 불러옴 (${mt.fileName || "파일"})` : "보드 기록";
    const nom = m.nom || {};
    const ifText = m.cap.ifc !== "" ? ` · 인터페이스 ${m.cap.ifc}` : "";
    const dut = d.vid ? `DUT ${d.vid}:${d.pid}${d.speed ? ` ${d.speed}` : ""}${ifText}${nom.periodUs ? ` · 선언 리포트 주기 ${fmt(Number(nom.periodUs), 2)} µs${Number(nom.hb) > 1 ? ` (고대역 ${nom.hb}×)` : ""}` : ""}` : `DUT 정보 없음${ifText}`;
    const why = b ? { time: "시간 끝", max: "샘플 한도", off: "중단(OFF)", dut: "DUT 빠짐" }[b.why] || b.why : "끝 표시 없음";
    return `${src} · ${mt.device || "기기 이름 없음"} · ${dut} · FW ${mt.fw || "?"} · ${mt.measuredAt ? new Date(mt.measuredAt).toLocaleString("ko-KR") : ""} · 끝: ${why}${mt.mock ? " · 가상 보드 (실측 아님)" : ""} · 보조 측정: 기본 폴링 지표는 결과의 실 폴링레이트`;
  }
  function drawMotion() {
    if ($("motionForm").hidden) return;
    const css = getComputedStyle(document.documentElement);
    const c = (n) => css.getPropertyValue(n).trim();
    const theme = { text: c("--text"), muted: c("--muted"), line: c("--line"), card: c("--card") };
    const m = app.motion;
    const none = app.phase === "motion" ? "기록 중…" : "기록하거나 CSV를 불러오면 여기에 그려집니다.";
    if (!m) {
      for (const id of ["mpInterval", "mpHist", "mpXY", "mpPath"]) MP.timeSeries($(id), theme, [], { empty: none });
      return;
    }
    const a = m.an;
    const iv = MO.intervalSeries(m.cap);
    const nominal = a.ok ? a.nominalUs : null;
    const yMax = a.ok ? Math.max(3 * nominal, a.p99Us * 1.5) : undefined;
    MP.timeSeries($("mpInterval"), theme, [{ x: iv.x, y: iv.y, color: c("--accent"), label: "간격 (µs)" }], { xLabel: "시간 (s)", yLabel: "간격 (µs)", yMin: 0, yMax, refs: nominal ? [{ v: nominal, label: `기준 ${fmt(nominal, 1)} µs` }] : [], empty: "간격이 없습니다." });
    const outside = a.ok ? a.hist.below + a.hist.above : 0;
    MP.bars($("mpHist"), theme, a.ok ? a.hist : null, { color: c("--accent"), xLabel: `간격 (µs, 멈춤·손실 구간 제외${outside ? ` · 범위 밖 ${outside}개: 짧음 ${a.hist.below} / 김 ${a.hist.above}` : ""})`, refs: a.ok ? [{ v: a.meanUs, label: `평균 ${fmt(a.meanUs, 1)}` }, { v: a.medianUs, label: `중앙값 ${fmt(a.medianUs, 1)}`, dash: [1.5, 3] }] : [], empty: a.reason || "값이 없습니다." });
    const ts = Array.from(m.cap.t, (t) => t / 1e6);
    MP.timeSeries($("mpXY"), theme, [{ x: ts, y: m.cap.dx, color: c("--press"), label: "dx" }, { x: ts, y: m.cap.dy, color: c("--release"), label: "dy" }], { xLabel: "시간 (s)", yLabel: "counts / 리포트" });
    MP.trail($("mpPath"), theme, m.path.x, m.path.y, { color: c("--accent") });
    $("mpInterval").setAttribute("aria-label", a.ok ? `리포트 간격 대 시간: 평균 ${fmt(a.meanUs, 1)} µs, σ ${fmt(a.stdUs, 2)} µs` : "리포트 간격 대 시간");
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
    const was = app.phase;
    app.phase = p;
    syncControls();
    renderBoard();
    render();
    if ((was === "motion") !== (p === "motion")) renderMotion(); // the 모션 플롯 status line follows the capture
  }

  // The only place that enables or disables controls: a pure function of link, phase and board state.
  function syncControls() {
    const L = app.link;
    const p = app.phase;
    const connected = L === "connected";
    const busy = connected && (p === "configuring" || p === "running" || p === "stopping" || p === "unconfirmed" || p === "polling" || p === "motion");
    $("connectBtn").disabled = L !== "off";
    $("useMock").disabled = L !== "off";
    $("disconnectBtn").disabled = !connected;
    $("startBtn").disabled = !canStart() || app.view === "motion";
    $("pollBtn").disabled = !canPoll();
    $("motionBtn").disabled = !canMotion();
    $("motionCsv").disabled = !app.motion || busy;
    $("pollBtn").title = connected && app.board.fw && !P.hasPollrate(app.board.fw) ? noPollrateNote() : "";
    // Stop: always while connecting or connected (STOP on an idle board is harmless); while disconnecting the
    // disconnect itself sends STOP and nothing is enabled
    $("stopBtn").disabled = !(L === "connected" || L === "connecting");
    const lock = busy || L === "disconnecting";
    $("tabClick").disabled = lock;
    $("tabSensor").disabled = lock;
    $("tabMotion").disabled = lock;
    const stimKind = $("stimMode").value;
    const stimOff = !stimAvailable();
    const stimDisabled = { stimMode: stimOff, stimSpread: stimOff || stimKind === "fixed", stimSeed: stimOff || stimKind === "fixed", stimBlock: stimOff || stimKind !== "ab" };
    for (const el of document.querySelectorAll("#setupCard input, #setupCard select")) el.disabled = lock || (el.id === "clickKey" && $("clickTarget").value !== "k") || !!stimDisabled[el.id] || (el.id === "closerMode" && app.closerBusy);
    $("mockDut").disabled = L !== "off";
    $("mockDetect").disabled = L !== "off";
    $("mockRow").hidden = !$("useMock").checked;
    renderStim();
    if (lock || stimOff) $("stimUseRec").disabled = true;
    const pill = $("connPill");
    const kind = app.t ? (app.t.kind === "mock" ? "mock" : "on") : "off";
    pill.dataset.kind = L === "off" ? "off" : L === "connected" ? kind : "busy";
    pill.textContent = { off: "연결 안 됨", connecting: "연결 중…", disconnecting: "연결 해제 중…", connected: kind === "mock" ? "가상 보드 연결됨" : "보드 연결됨" }[L];
    // why a control is off, next to it (title for hover, inline text where there is room)
    const blocked = startBlockedReason();
    $("startBtn").title = app.view === "motion" ? MOTION_VIEW_NOTE : connected && p === "idle" ? blocked : busy ? "측정이 끝나거나 정지한 뒤에 시작할 수 있습니다." : blocked;
    $("motionWhy").textContent = !connected ? "보드를 연결하면 기록할 수 있습니다 (CSV 불러오기는 언제나 가능)." : busy ? "" : app.board.fw && !P.hasMcap(app.board.fw) ? noMcapNote() : app.dut.state !== "configured" ? "DUT가 준비되어야 기록할 수 있습니다." : blocked;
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
          idle: startBlockedReason() || (app.view === "motion" ? MOTION_VIEW_NOTE : "준비됨. 설정을 확인하고 측정을 시작하세요."),
          configuring: "보드 설정 중…",
          running: "측정 중…",
          stopping: "STOP 보냄, STOPPED 기다리는 중…",
          unconfirmed: "STOP 확인 없음: 보드가 아직 움직일 수 있습니다. 다시 중지하세요.",
          polling: "리포트 간격 측정 중: 마우스를 계속 움직이세요 (최대 8초)…",
          motion: "모션 기록 중: 마우스를 움직이세요 (정지는 STOP)…",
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
    renderMeasure(); // the continuous-use firmware warning follows the connected board
    $("infoTb").textContent = b.tbHz ? `${(b.tbHz / 1e6).toFixed(0)} MHz (TIM2, 64비트)` : "—";
    renderSafetyInfo(on);
    $("infoGuard").textContent = !on ? "—" : b.guardLatched ? `래치됨 · 측정 막음${app.guardTrips.length ? ` (${app.guardTrips.join(", ")})` : ""}` : `정상 · 최대 ${P.LIMITS.maxOnMs} ms${app.guardTrips.length ? ` · 작동 이력 ${app.guardTrips.join(", ")}` : ""}`;
    const dutName = { off: "호스트 꺼짐", idle: "연결 없음", enum: "열거 중", configured: "준비됨", error: "열거 실패" };
    const hbN = Number(d.hb);
    const hbText = d.hb === "unsupported" ? " · 고대역 미지원 (마이크로프레임당 1회만 폴링)" : hbN > 1 ? ` · 고대역 ${hbN}×/마이크로프레임 (서비스 ${d.svcUs ?? "?"} µs)` : "";
    $("infoDut").textContent = !on ? "—" : d.state === "configured" ? `준비됨 · ${d.vid}:${d.pid} · ${d.speed}-speed · bInterval ${d.binterval ?? "?"} (${d.periodUs ?? "?"} µs)${hbText}` : dutName[d.state] || d.state || "?";
    const decl = on && d.state === "configured" ? PR.declaredHzOf(d) : null;
    $("infoDeclared").textContent = decl ? `${fmt(decl, decl % 1 ? 1 : 0)} Hz${hbN > 1 ? ` (8000 × ${hbN} / 2^(bInterval−1))` : ""} · 참고값` : "—";
    alert("dut-hb", d.hb === "unsupported" && on && d.state === "configured" ? "warn" : "", d.hb === "unsupported" && on && d.state === "configured" ? "DUT가 고대역(마이크로프레임당 여러 번) 엔드포인트인데 이 펌웨어 빌드는 1회만 폴링합니다 (hb=unsupported). 리포트가 덜 읽혀 지연이 실제보다 길게 나올 수 있습니다." : "");
    const g = d.diag;
    $("infoDiag").textContent = !on || !g ? "—" : `큐 최대 ${g.qMax ?? "?"} · ISR 최대 ${g.isrMaxCyc ?? "?"} cyc (평균 ${g.isrMeanCyc ?? "?"}) · RPTLOG 건너뜀 ${g.rptlogSkipped ?? "?"} · PID 이상 ${g.pidOdd ?? "?"}`;
    $("infoPoll").textContent = !on ? "—" : d.poll === "frame" ? "매 (마이크로)프레임" : d.poll === "binterval" ? "bInterval (PC와 같음)" : "bInterval (기본)";
    $("infoRate").textContent = d.rate && d.rate.meanUs ? `평균 ${fmt(d.rate.meanUs, 1)} µs (${fmt(d.rate.minUs, 0)}–${fmt(d.rate.maxUs, 0)})${Number(d.rate.hb) > 1 ? ` · 고대역 ${d.rate.hb}×` : ""}` : "—";
    $("infoLost").textContent = on ? `${d.lost} · ${d.resync}` : "—";
    syncControls();
  }

  // board card: closer limits, heartbeat / fail-safe stops, reset cause (firmware 0.11.5 STATE tail)
  function renderSafetyInfo(on) {
    const b = app.board;
    const v5 = on && closerFw();
    const old = on && b.fw && !v5 ? `없음 (펌웨어 ${P.parseFw(b.fw).version}, 0.11.5부터)` : "—";
    const c = b.closer;
    $("infoCloser").textContent = v5 && c ? `${P.CLOSER_NAME[c.profile] || c.profile} · 1회 최대 ${c.maxMs} ms · 듀티 ${c.dutyPct} %${c.waits ? ` · 듀티로 늦춘 닫힘 ${c.waits}회` : ""}` : on && b.fw && !v5 ? "펌웨어에 없음 (페이지가 498 ms · 50 %로 막음)" : "—";
    const s6 = on && solFw(), sl = b.sol;
    $("infoSol").textContent = s6 && sl ? `${sl.profile === "custom" ? "사용자 값" : "기본"} · 1회 최대 ${sl.maxMs} ms · 듀티 ${sl.dutyPct} %${sl.waits ? ` · 듀티로 늦춘 구동 ${sl.waits}회` : ""}` : on && b.fw && !s6 ? `펌웨어에 없음 (페이지가 ${P.SOLENOID.maxMs} ms · ${P.SOLENOID.dutyPct} %로 막음)` : "—";
    const hbKind = app.statusTimer ? (app.statusTimer.kind === "worker" ? "백그라운드에서도 유지 (워커)" : `탭이 앞에 있을 때만 확실 (${fromDisk() ? "파일로 열림" : "백그라운드 클록(워커) 사용 불가"})`) : "";
    const fs = b.failsafes ? ` · 안전 정지 ${b.failsafes}회 (마지막: ${b.failsafe && b.failsafe !== "none" ? b.failsafe : "?"})` : v5 ? " · 안전 정지 없음" : "";
    $("infoHb").textContent = v5 && b.hbMs ? `${b.hbMs / 1000} s 안에 PC 신호 필요 · 페이지가 ${hbPeriod() / 1000} s마다 STATUS${hbKind ? `, ${hbKind}` : ""}${fs}` : old;
    $("infoReset").textContent = v5 && b.reset ? `${P.RESET_CAUSES[b.reset] || b.reset} (${b.reset})` : old;
    $("infoReset").dataset.warn = String(v5 && (b.reset === "iwdg" || b.reset === "wwdg" || b.reset === "bor"));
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
    const pr = UI.progress({ count, done, startedMs, nowMs, cycleMs: s.settings.cycleMs || s.settings.intervalMs });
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
    const est = (mode, interval, count) => {
      const i = Number($(interval).value);
      const c = Number($(count).value);
      const st = stimAvailable() ? formStim(mode) : null;
      const cyc = st && !st.error ? P.cycleMs(st, i) : i;
      const how = !st || st.error || st.mode === "fixed" ? `간격 ${i} ms` : `평균 주기 약 ${fmt(cyc, 0)} ms`;
      return i > 0 && c > 0 && cyc > 0 ? `예상 소요 약 ${UI.formatDuration(cyc * c)} (${how} × ${c}회)` : "";
    };
    $("clickEst").textContent = est("click", "clickInterval", "clickCount");
    $("solEst").textContent = est("sensor", "solInterval", "solCount");
    renderStim();
  }

  // empty cards for the selected mode before the first run, so the result area keeps its shape when data arrives
  function placeholderSeries() {
    const css = getComputedStyle(document.documentElement);
    const c = (v) => css.getPropertyValue(v).trim();
    return app.mode === "sensor"
      ? [
          { key: "latency", label: "센서 지연 대표값 (J21 있으면 종단 지연, 없으면 센서 감지 이후 지연)", color: c("--press"), basis: "", values: [], total: 0, eff: true },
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
    const ev = X.seriesOf(s, { effective: true });
    const set = s.settings;
    if (set.mode === "sensor") {
      // owner decision 2026-12-31: the review headline is the end-to-end latency (J21 slide start -> first report);
      // MOTION -> report is a breakdown value (MCU·USB side). Without J21 rows it is shown, labelled 센서 감지 이후.
      // The 실 폴링레이트 (report period estimate) always comes from MOTION -> report: the end-to-end card has none,
      // its 표준편차 is labelled as the end-to-end spread (sensor jitter included, not a polling rate)
      const e2eHead = X.sensorHeadline(s).kind === "end_to_end";
      const latency = e2eHead
        ? { key: "latency", label: `MOTION → HID 리포트 (센서 감지 이후 지연 · 보조: MCU·USB 쪽)${contTag(s)}`, color: css.getPropertyValue("--press").trim(), basis: P.BASIS_LABEL.motion, values: v.latency, effValues: ev.latency, total: s.samples.length, eff: true, effSrc: "MOTION 기준" }
        : { key: "latency", label: `MOTION → HID 리포트 (센서 감지 이후 지연 · 대표값 대신 표시)${contTag(s)}`, color: css.getPropertyValue("--press").trim(), basis: P.BASIS_LABEL.motion, values: v.latency, effValues: ev.latency, total: s.samples.length, eff: true, effSrc: "MOTION 기준", headline: "motion_after_detect" };
      const e2e = hasSlideData(s)
        ? { key: "e2e", label: `슬라이드 시작 → HID 리포트 (종단 지연${e2eHead ? " · 대표값" : ""})${contTag(s)}`, color: css.getPropertyValue("--accent").trim(), basis: `${P.BASIS_LABEL.slide}: 판이 실제로 움직이기 시작한 순간, 센서 깨어남·모션 싱크 대기 포함`, values: v.e2e, effValues: ev.e2e, diff: v.wake, total: s.samples.length, headline: e2eHead ? "end_to_end" : "" }
        : null;
      const motion = { key: "motion", label: "솔레노이드 구동 → MOTION", color: css.getPropertyValue("--release").trim(), basis: "구동 시작(SW 엣지 또는 명령) 기준, 참고값", values: v.motion, total: s.samples.length };
      return e2eHead ? [e2e, latency, motion] : e2e ? [latency, e2e, motion] : [latency, motion];
    }
    const basisFor = (edge) => {
      const one = s.samples.find((x) => x.edge === edge);
      if (one) return P.BASIS_LABEL[one.basis];
      return P.BASIS_LABEL[set.onset === "act" || (set.wiring === "matrix" && edge === "release") ? "cmd" : set.wiring === "matrix" ? "scan" : "node"];
    };
    const n = (edge) => s.samples.filter((x) => x.edge === edge).length;
    return [
      { key: "press", label: `누름 (press)${contTag(s)}`, color: css.getPropertyValue("--press").trim(), basis: basisFor("press"), values: v.press, effValues: ev.press, total: n("press"), eff: true },
      { key: "release", label: `뗌 (release)${contTag(s)}`, color: css.getPropertyValue("--release").trim(), basis: basisFor("release"), values: v.release, effValues: ev.release, total: n("release"), eff: true },
    ];
  }

  // continuous-use sessions are labelled on every card (reported apart from the rest-then-press headline)
  const contTag = (s) => (s && X.isContinuous(s) ? " · 연속 사용" : "");
  // sensor sessions from 0.11.8 firmware carry the slide-start fields; the end-to-end card and column only when some
  // row has the contact or an uncertain signal (slide=none on every row, J21 not wired: no card, no empty values)
  const hasSlideData = (s) => !!s && X.slideStatus(s).kind !== "none";
  // wireless prefill from the 기기 설정 text: 무선 / wireless / 2.4 GHz / 동글 / dongle / 블루투스 / bluetooth
  const WIRELESS_RE = /무선|wireless|2\.4\s*g|동글|dongle|블루투스|bluetooth|\bbt\b|리시버|receiver/i;
  const WIRED_RE = /유선|wired/i;

  // continuous-use session: the measured idle gaps (gap_us) of every row past the warm-up, not the plan
  function renderContCheck(s) {
    const el = $("contCheck");
    const g = s && s.samples.length ? X.gapCheck(s) : null;
    el.hidden = !g;
    if (!g) return;
    const max = P.CONTINUOUS.maxGapMs;
    const maxText = g.maxGapUs === null ? "" : ` · 실제 쉬는 시간 최대 ${fmt(g.maxGapUs / 1000, 1)} ms`;
    el.dataset.cont = g.qualified ? "ok" : "flagged";
    el.dataset.warn = String(!g.qualified);
    el.textContent = g.qualified
      ? `연속 사용 확인: 예열 뒤 ${g.rows}행 모두 실제(측정) 쉬는 시간이 ${max} ms 미만${maxText}.`
      : `연속 사용 조건을 못 지킨 행이 있습니다: 실제 쉬는 시간 ${max} ms 이상 ${g.over}행, 측정값 없음(확인 불가) ${g.unverified}행${maxText}. 이 행들은 통계·치팅 검사에서 뺐습니다(${g.used}/${g.rows}행 사용, 원시 행은 내보내기에 그대로). 보드가 늦게 돌았거나 듀티 대기가 끼었을 수 있습니다.`;
  }

  // which rows the 실 폴링레이트 of this session uses, and its caveats (stimulus timing, high-bandwidth DUT)
  function effNotes(s) {
    if (!s) return [];
    const mode = (s.stim && s.stim.stim) || "fixed";
    const out = [];
    if (mode === "ab" || mode === "abx") out.push("A/B 실행: 실 폴링레이트는 B(무작위) 블록의 행만으로 계산했습니다.");
    else if (mode === "fixed") out.push("고정 간격: USB 폴링과 위상 고정 가능, 실 폴링레이트가 높게 나올 수 있음. 무작위(RAND)로 측정하면 이 문제가 없습니다.");
    if (Number((s.dut || {}).hb) > 1) out.push(`고대역 DUT (${s.dut.hb}×): 한 마이크로프레임의 리포트가 함께 나가므로 지연 기반 실 폴링레이트는 125 µs 서비스(약 8 kHz)가 상한입니다.`);
    if (s.wireless) out.push("무선 기기: 실 폴링레이트를 광고·선언 폴링레이트와 비교하지 않습니다. 기기·동글·보드 세 클럭을 지난 값이라 동글의 USB 폴링레이트보다 낮게 나오는 것이 정상입니다.");
    if (X.isContinuous(s)) out.push(`연속 사용: 처음 ${P.CONTINUOUS.warmup}회(예열)와 실제 쉬는 시간이 ${P.CONTINUOUS.maxGapMs} ms 이상이었거나 측정되지 않은 행은 통계에서 뺐습니다.`);
    return out;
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
    const fsText = s && s.failsafe ? ` · 보드 안전 정지 (${P.FAILSAFE[s.failsafe] ? s.failsafe : "?"})` : "";
    $("progressText").textContent = s ? `${shown} / ${count} 회 · 결과 ${s.samples.length}줄${endText[s.end] ? ` · ${endText[s.end]}` : ""}${fsText}` : "0 / 0";
    $("runDock").dataset.end = s ? s.end : "";
    renderProgressTime();
    $("sampleCount").textContent = s ? `(${s.samples.length}줄)` : "";
    // meta
    if (s) {
      const set = s.settings;
      const what = set.mode === "sensor" ? `센서 · 간격 ${set.intervalMs} ms · 구동 ${set.durationMs} ms · ${set.count}회` : `${set.target.startsWith("k") ? `키 usage ${set.target.slice(1)}` : `버튼 ${set.target.slice(1)}`} · ${set.wiring} · 온셋 ${set.onset} · 간격 ${set.intervalMs} ms · 유지 ${set.holdMs} ms · ${set.count}회${set.closer && set.closer.profile !== "switch" ? ` · 클로저 ${P.CLOSER_NAME[set.closer.profile] || set.closer.profile} (${set.closer.maxMs} ms/${set.closer.dutyPct} %)` : ""}`;
      const measure = X.isContinuous(s) ? `측정 방식: 연속 사용 (대표값 아님, 처음 ${P.CONTINUOUS.warmup}회 예열 제외)` : "측정 방식: 휴지 후 입력 (대표값)";
      const head = set.mode !== "sensor" ? "" : X.sensorHeadline(s).kind === "end_to_end" ? " · 센서 지연 대표값: 종단 지연 (J21 슬라이드 시작 → 리포트)" : " · 센서 지연: 종단 지연 없음 (J21 측정 없음), 센서 감지 이후 지연(MOTION → 리포트)으로 표시";
      $("resultMeta").textContent = `${s.deviceName} · ${what} · ${measure}${head} · ${stimText(s)} · FW ${s.board.fw}${s.wireless ? " · 무선 기기" : ""}${s.mock ? " · 가상 보드 (실측 아님)" : ""}`;
    } else $("resultMeta").textContent = "아직 측정 결과가 없습니다.";
    renderContCheck(s);
    const has = !!(s && s.samples.length);
    const busy = app.phase === "running" || app.phase === "configuring" || app.phase === "stopping" || app.phase === "unconfirmed" || app.phase === "polling" || app.phase === "motion";
    $("exportCsv").disabled = !has || busy;
    $("exportJson").disabled = !has || busy;
    const exportWhy = !has ? "측정 결과가 생기면 저장할 수 있습니다." : busy ? "측정이 끝나거나 정지한 뒤에 저장할 수 있습니다." : "";
    $("exportCsv").title = exportWhy || "결과를 CSV로 저장 (엑셀에서 열림)";
    $("exportJson").title = exportWhy || "결과를 JSON으로 저장 (설정·통계·샘플 전체)";
    $("dbSave").disabled = !U.enabled;
    $("dbSave").title = U.enabled ? "" : U.reason;
    $("dbNote").textContent = U.enabled ? "" : U.reason;
    renderAb(s);
    renderStats(s);
    renderPoll(s);
    renderTable(s);
  }

  function stimText(s) {
    const st = s.stim;
    if (!st) return s.settings.stim === null || s.settings.stim === undefined ? "자극 고정 (펌웨어에 STIM 없음)" : "자극 확인 전";
    const name = { fixed: "고정", rand: "무작위", ab: "치팅 검사 A/B", abx: "A/B (정확한 고정, 참고)" }[st.stim] || st.stim;
    if (st.stim === "fixed") return `자극 ${name}`;
    return `자극 ${name} · 간격 ${st.ivMinMs}–${st.ivMaxMs} ms · 유지 ${st.holdMinMs}–${st.holdMaxMs} ms${st.block ? ` · 블록 ${st.block}` : ""} · seed ${st.seed}${st.seedSrc ? ` (${st.seedSrc})` : ""}${st.clamped ? " · 잘림(clamped)" : ""}`;
  }

  // A/B (치팅 검사) verdict card: lib/abtest.js through BenchExport.abResult, computed once the run has ended
  const pct = (v) => (v === null || v === undefined ? "—" : v < 1e-4 ? v.toExponential(1) : fmt(v, 4));
  function renderAb(s) {
    const ab = s && s.stim && (s.stim.stim === "ab" || s.stim.stim === "abx");
    if (sameBuild("ab", { s, n: s ? s.samples.length : 0, end: s ? s.end : "", ab })) return;
    const box = $("abPanel");
    box.textContent = "";
    if (!ab) return;
    const card = document.createElement("div");
    card.className = "stat-card ab-card";
    card.dataset.series = "ab";
    const head = document.createElement("div");
    head.className = "ab-head";
    const h = document.createElement("h3");
    h.textContent = "치팅 검사 (A/B 비교)";
    const badge = document.createElement("span");
    badge.className = "badge";
    badge.dataset.ab = "verdict";
    head.append(h, badge);
    card.appendChild(head);
    const sub = document.createElement("p");
    sub.className = "ab-sub";
    sub.dataset.ab = "sub";
    card.appendChild(sub);
    if (s.end === "running") {
      badge.dataset.verdict = card.dataset.verdict = "running";
      badge.textContent = "측정 중";
      sub.textContent = "측정이 끝나면 블록 쌍으로 판정합니다.";
    } else {
      const r = X.abResult(s);
      badge.dataset.verdict = card.dataset.verdict = r.verdict;
      badge.textContent = r.text + (r.reasonText && r.verdict === "insufficient" ? ` (${r.reasonText})` : "");
      // a loop, not Math.min(...list): no spread arguments in served files (test/sync-rules.test.mjs)
      let pairs = Infinity;
      for (const t of Object.values(r.series)) if (t.pairs < pairs) pairs = t.pairs;
      sub.textContent = {
        suspect: "고정 패턴(A) 블록에서만 기기가 더 빠르거나 흔들림이 작습니다: 반복되는 벤치마크 패턴을 알아채고 모드를 바꾸는 것으로 의심됩니다. seed를 바꿔 한 번 더 확인하세요.",
        differs: "A/B에 차이는 있지만 A가 더 느리거나 넓습니다(패턴 감지 방향 아님). 온도·드리프트·배선을 확인하세요.",
        none: "고정 패턴(A)과 무작위(B) 사이에 유의한 차이가 없습니다.",
        insufficient: r.reason === "pairs" && s.stim && AB.usableRows(s.stim.block) < AB.MIN_ROWS_PER_BLOCK ? `블록 ${s.stim.block}주기는 앞 ${AB.warmup(s.stim.block)}주기(워밍업)를 빼면 ${AB.usableRows(s.stim.block)}행이라 블록당 ${AB.MIN_ROWS_PER_BLOCK}행을 채울 수 없습니다. 블록을 ${AB.MIN_BLOCK} 이상으로 늘리세요.` : r.reason === "pairs" ? `완전한 쌍 ${Number.isFinite(pairs) ? pairs : 0}개 (판정에 ${r.minPairs}개 이상, 권장 ${r.pairsWanted}개). 횟수를 블록 × ${2 * r.pairsWanted} 이상으로 늘리세요.` : r.reason === "slowpoll" ? "DUT 폴링이 1 kHz 미만이라 A 블록의 0–999 µs 위상이 폴링 주기를 덮지 못해 판정하지 않습니다." : `판정할 수 없습니다 (${r.reasonText}).`,
        reference: "ABX: A가 정확한 고정 패턴이라 USB 폴링과 위상 고정될 수 있어, 차이가 감지 때문인지 구분할 수 없습니다. 참고값만 보여 줍니다.",
      }[r.verdict];
      const grid = document.createElement("div");
      grid.className = "ab-series";
      const names = { press: "누름 (press)", release: "뗌 (release)", latency: "MOTION → HID 리포트 (센서 감지 이후 지연)" };
      for (const [k, t] of Object.entries(r.series)) {
        const sec = document.createElement("div");
        sec.dataset.abSeries = k;
        const h4 = document.createElement("h4");
        h4.textContent = names[k] || k;
        const tb = document.createElement("tbody");
        const rows = [
          ["pairs", "블록 쌍 (버림)", `${t.pairs}${t.dropped ? ` (${t.dropped})` : ""}`],
          ["n", "검정 표본 A / B", `${t.nA} / ${t.nB}`],
          ["mean", "평균 A / B (검정 표본)", `${fmt(t.meanA, 1)} / ${fmt(t.meanB, 1)} µs`],
          ["dmean", "Δ평균 (A−B) ± 쌍 간 σ", `${fmt(t.dMean, 1)} ± ${fmt(t.dMeanSd, 1)} µs`],
          ["sd", "σ A / B (검정 표본)", `${fmt(t.sdA, 1)} / ${fmt(t.sdB, 1)} µs (쌍별 비 ${fmt(t.sdRatio, 2)})`],
          ["eff", "실 폴링레이트 A / B (블록 전체 유효 행)", `${t.effA && t.effA.ok ? fmt(t.effA.hz, 0) : "—"} / ${t.effB && t.effB.ok ? fmt(t.effB.hz, 0) : "—"} Hz`],
          ["method", "p 계산", abMethodText(t)],
          ["pmean", "p (A 빠름 / 느림)", `${pct(t.pFaster)} / ${pct(t.pSlower)}`],
          ["psd", "p (A 좁음 / 넓음)", `${pct(t.pNarrower)} / ${pct(t.pWider)}`],
        ];
        for (const [key, a, b] of rows) {
          const tr = document.createElement("tr");
          tr.dataset.ab = key;
          tr.innerHTML = "<td></td><td></td>";
          tr.children[0].textContent = a;
          tr.children[1].textContent = b;
          tb.appendChild(tr);
        }
        const table = document.createElement("table");
        table.appendChild(tb);
        sec.append(h4, table);
        grid.appendChild(sec);
      }
      card.appendChild(grid);
      const rule = document.createElement("p");
      rule.className = "ab-rule";
      rule.dataset.ab = "rule";
      const methods = Object.entries(r.series).map(([k, t]) => `${names[k] || k} ${abMethodText(t)}`).join(", ");
      rule.textContent = `판정 규칙 (STIMULUS.md): 블록 쌍마다 A−B 평균 차와 ln σ 차를 구해 쌍 부호 뒤집기 검정을 합니다 (${methods || "쌍 없음"}; ${AB.EXACT_MAX_PAIRS}쌍까지 정확 p, 그 위는 몬테카를로 ${AB.MC_DRAWS.toLocaleString("ko-KR")}회). 검정 m = ${r.m}개, 각 p ≤ 0.001/m = ${r.alphaPerTest ? r.alphaPerTest.toExponential(2) : "—"}일 때만 셉니다. A가 빠르거나 좁으면 ‘패턴 감지 의심’, 반대 방향이면 ‘차이 있음’, 아니면 ‘차이 없음’. 완전한 쌍 ${r.minPairs}개 이상 필요(각 블록 앞 min(20, 블록/10) 주기 제외, 블록당 유효 20행 이상), DUT 폴링 1 kHz 미만은 판정 안 함. 실행 하나의 오판률 ≤ 0.001.`;
      card.appendChild(rule);
    }
    box.appendChild(card);
  }

  // how the p values of one series were computed (lib/abtest.js signFlip): exact enumeration or Monte Carlo
  function abMethodText(t) {
    const m = { exact: "정확 p", mc: "몬테카를로 p", none: "검정 없음", nonfinite: "비유한 통계량" }[t.method] || t.method;
    return `${m} · ${t.pairs}쌍`;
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
        ["off", `기준 벗어난 간격 (> ${a.offFactor}× ${a.offRef === "svc" ? `서비스 간격 ${fmt(a.offRefUs, 0)} µs` : "중앙값"})`, `${fmt(100 * a.offNominalShare, 2)} % (${a.offNominal})`],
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
    if (a && a.hb > 1) notes.push(`고대역 DUT (${a.hb}×): 한 마이크로프레임 안의 짧은 간격(~18 µs)과 나머지가 섞여 있어 중앙값은 기준이 아닙니다. 폴링레이트는 평균 간격으로 냅니다.`);
    if (s && s.wireless) notes.push("무선 기기: 선언(광고) 폴링레이트와 비교하지 않습니다.");
    else if (p && p.declaredHz) notes.push(`참고: 디스크립터 선언값 ${fmt(p.declaredHz, p.declaredHz % 1 ? 1 : 0)} Hz (${p.speed}-speed, bInterval ${p.binterval}${p.hb > 1 ? `, 고대역 ${p.hb}×` : ""}). 실제 값이 아닙니다.`);
    const note = card.querySelector(".poll-note");
    note.dataset.poll = "note";
    note.textContent = notes.join(" ");
    box.appendChild(card);
  }

  // 실 폴링레이트: 1e6 / (√12 · σ) from this series' valid latencies. The card leads with three numbers (평균, 표준편차,
  // 실 폴링레이트); the formula line stays visible, the p1–p99 cross-check, the caveat and the full table sit behind
  // an expander (its open state survives the re-render on every result line).
  const EFF_NOTE = "지연 표준편차로 추정한 값이며, 스위치 디바운스·센서 프레임 등 다른 흔들림이 섞이면 실제보다 낮게 나옴. 시작 엣지가 리포트 주기에 맞물리면(모션 싱크 등) 높게 나오므로, 호스트 폴링레이트의 1.3배(표본이 적으면 더 큰 배수)를 넘으면 경고합니다.";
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

  // what the cards / table were last built from: STATUS lines re-render every heartbeat, but the cards only change
  // with the data, so they keep their DOM (keyboard focus on an expander, text selection) in between
  const built = { stats: null, table: null };
  const sameBuild = (k, v) => {
    const prev = built[k];
    built[k] = v;
    return !!prev && Object.keys(v).every((x) => prev[x] === v[x]);
  };

  // end-to-end card: the split of the end-to-end latency on the same rows, sensor side (slide start -> MOTION = wake)
  // + MCU·USB side (MOTION -> report = the MOTION-based latency): two tiles and a detail line
  function e2eBreakdown(sr, s, st) {
    const box = document.createElement("div");
    box.className = "e2e-breakdown";
    const b = X.sensorBreakdown(s);
    const d = S.summarize(sr.diff);
    const tiles = document.createElement("div");
    tiles.className = "keynums";
    tiles.append(
      keyTile("센서 쪽 (슬라이드 → MOTION)", d.count ? `${fmt(d.mean, 1)} µs` : "—", "", { "data-key": "diff" }),
      keyTile("MCU·USB 쪽 (MOTION → 리포트)", b.mcuUsb.count ? `${fmt(b.mcuUsb.mean, 1)} µs` : "—", "", { "data-key": "mcu" }),
    );
    const dd = document.createElement("div");
    dd.className = "eff-detail";
    dd.dataset.e2e = "detail";
    const neg = sr.diff.filter((x) => x < 0).length;
    const amb = s.samples.filter((x) => x.slide === "ambiguous").length;
    dd.textContent = st.count
      ? `분해 (두 값이 다 있는 ${b.e2e.count}회): 종단 평균 ${fmt(b.e2e.mean, 1)} µs ≈ 센서 쪽 (슬라이드 시작 → MOTION: 센서 깨어남·프레임, 모션 싱크 대기) ${fmt(b.sensor.mean, 1)} µs + MCU·USB 쪽 (MOTION → 리포트) ${fmt(b.mcuUsb.mean, 1)} µs · 센서 쪽 표준편차 ${fmt(d.std, 1)} µs · 중앙값 ${fmt(d.median, 1)} µs${neg ? ` · 경고: ${neg}회는 MOTION이 슬라이드 시작보다 먼저 왔습니다(접점·센서 확인)` : ""}${amb ? ` · 접점 신호가 불확실한 ${amb}행(홈 미확인, 출발 전 튐, 놓친 엣지)은 종단 값 없이 MOTION 기준만 씁니다` : ""}`
      : X.slideStatus(s).kind === "ambiguous"
      ? `슬라이드 시작 접점 신호가 ${amb}행 모두 불확실합니다(홈 미확인, 출발 전 튐, 놓친 엣지): 종단 값이 없어 대표값은 MOTION 기준(센서 감지 이후 지연)으로 표시합니다. 지그 홈 스톱 접점과 J21 배선을 확인하세요 (hardware/README.md 3.8).`
      : "슬라이드 시작 접점 신호가 없습니다: 보드 v1.1 J21(슬라이드 시작)에 지그 홈 스톱 접점을 연결하세요 (hardware/README.md 3.8). 대표값은 종단 지연 대신 MOTION 기준(센서 감지 이후 지연)으로 표시합니다.";
    if (neg) dd.dataset.warn = "true";
    dd.dataset.slide = X.slideStatus(s).kind;
    box.append(tiles, dd);
    return box;
  }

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
      if (sr.headline) card.dataset.headline = sr.headline;
      const excluded = sr.total - st.count;
      card.innerHTML = `<h3><i></i><span class="t"></span></h3><div class="basis"></div>`;
      card.querySelector(".t").textContent = sr.label;
      card.querySelector(".basis").textContent = placeholder ? "측정하면 여기에 평균·표준편차·실 폴링레이트가 나옵니다." : `기준: ${sr.basis}`;
      const keys = document.createElement("div");
      keys.className = "keynums";
      // AB / ABX: the headline pools A + B (same as stats.<s> / <s>_mean_us in the exports); the 실 폴링레이트 line is B only
      const pooled = !placeholder && sr.eff && !!sr.effValues && X.isAb(s);
      const pl = pooled ? " (A+B 전체)" : "";
      keys.append(keyTile(`평균${pl}`, st.count ? `${fmt(st.mean, 1)} µs` : "—", "", { "data-key": "mean" }), keyTile(sr.key === "e2e" ? `종단 지연 산포 (표준편차, 폴링레이트 아님)${pl}` : `표준편차${pl}`, st.count > 1 ? `${fmt(st.std, 1)} µs` : "—", "", { "data-key": "std" }));
      const more = moreBox(`stats-${sr.key}`, "상세 통계 (최소·중앙값·p95·p99·최대)");
      if (sr.eff) {
        // wireless DUT: no host / advertised bound, so no phase-lock warning against it either
        const bound = placeholder || s.wireless ? null : PR.hostPollHz(s.dut || {}, (s.settings || {}).dutPoll || (s.dut || {}).poll || "");
        const e = S.effectivePolling(sr.effValues || sr.values, undefined, { maxHz: bound });
        const few = e.count < S.EFF_MIN_COUNT;
        const eff = document.createElement("div");
        eff.className = "eff";
        eff.dataset.eff = "block";
        keys.appendChild(keyTile(sr.effSrc ? `실 폴링레이트 (${sr.effSrc})` : "실 폴링레이트", placeholder ? "—" : e.ok ? `${fmt(e.hz, 1)} Hz${e.over ? " (위상 고정 의심)" : ""}` : few ? "표본 부족" : "—", "eff-key", { "data-eff": "hz", class: "v eff-hz" }));
        eff.appendChild(keys);
        const detail = document.createElement("div");
        detail.className = "eff-detail";
        detail.dataset.eff = "detail";
        detail.textContent = placeholder
          ? `실 폴링레이트 = 1e6 / (√12·σ), 유효 표본 ${S.EFF_MIN_COUNT}개 이상일 때 계산합니다.`
          : e.ok
            ? `${pooled ? `B 블록 ${e.count}개: ` : ""}평균 ${fmt(e.meanUs, 1)} µs · 표준편차 ${fmt(e.stdUs, 1)} µs → T_eff = √12·σ = ${fmt(e.tEffUs, 1)} µs`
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
        note.textContent = [EFF_NOTE, ...effNotes(s)].join(" ");
        const caveat = placeholder ? [] : effNotes(s);
        if (e.ok && e.over) {
          // the host never polls faster than e.maxHz, so U(0, T) cannot give this σ: the onset is timed to the reports
          const w = document.createElement("div");
          w.className = "eff-range";
          w.dataset.eff = "over";
          w.dataset.warn = "true";
          w.textContent = `경고: ${fmt(e.hz, 0)} Hz는 호스트 폴링레이트 ${fmt(e.maxHz, e.maxHz % 1 ? 1 : 0)} Hz의 ${fmt(e.overFactor, 2)}배(표본 ${e.count}개 기준 max(1.3, 1 + 4/√n))를 넘습니다. 보드는 그보다 자주 폴링하지 않으므로, 지연이 리포트 주기에 고르게 퍼지지 않았다는 뜻입니다(시작 엣지가 리포트에 맞물림: 모션 싱크·프레임 싱크, 리포트 틱에 맞춰 센서를 읽는 펌웨어 등). 이 값은 폴링레이트로 쓰지 마세요 (docs/firmware-behavior-notes.md).`;
          eff.insertBefore(w, detail.nextSibling);
        }
        if (caveat.length) {
          const c = document.createElement("div");
          c.className = "eff-range";
          c.dataset.eff = "stim";
          c.textContent = caveat.join(" ");
          eff.insertBefore(c, detail.nextSibling);
        }
        if (sr.headline === "motion_after_detect" && !placeholder) {
          // no J21 rows: the MOTION-based value stands in for the headline, and says it is not end-to-end
          const hn = document.createElement("div");
          hn.className = "eff-range";
          hn.dataset.headline = "note";
          hn.textContent = "종단 지연이 아닙니다: 센서가 움직임을 감지한(MOTION) 뒤부터 첫 리포트까지만 잽니다. 판이 움직이기 시작한 순간부터 MOTION까지(센서 깨어남·모션 싱크 대기)는 빠져 있어 종단 지연보다 짧게 나옵니다. 종단 지연(대표값)은 보드 v1.1 J21 슬라이드 시작 접점과 펌웨어 0.11.8 이상에서 나옵니다.";
          eff.insertBefore(hn, detail);
        }
        eff.appendChild(more);
        more.append(range, note);
        card.appendChild(eff);
        if (sr.diff) card.insertBefore(e2eBreakdown(sr, s, st), eff.nextSibling);
      } else if (sr.diff) {
        card.append(keys, e2eBreakdown(sr, s, st), more);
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
    const maxC = hist.counts.reduce((m, v) => (v > m ? v : m), 0);
    const bw = pw / hist.counts.length;
    // y: nice count ticks with light gridlines
    const yStep = S.niceStep(Math.max(1, maxC / 4));
    const yMax = Math.max(yStep, Math.ceil(maxC / yStep) * yStep);
    const y = (c) => pad.t + ph - (c / yMax) * ph;
    g.textAlign = "right";
    g.textBaseline = "middle";
    for (let c = 0, k = 0; c <= yMax + 1e-9 && k < 64; c += yStep, k++) {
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
    // sensor rows: the end-to-end column (the headline, 0.11.8 + J21) next to the MOTION-based latency
    const slide = sensor && hasSlideData(s);
    const cols = sensor ? ["#", ...(slide ? ["종단 지연 (µs)"] : []), "MOTION → 리포트 (µs)", "플래그", "구동 → MOTION (µs)", "전체 (µs)", "구동 기준"] : ["#", "구분", "지연 (µs)", "플래그", "온셋", "명령 → 온셋 (µs)", "전체 (µs)"];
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
        ? [x.index, ...(slide ? [x.flag || x.e2eUs === null || x.e2eUs === undefined ? "—" : fmt(x.e2eUs, 1)] : []), x.flag ? "—" : fmt(x.latencyUs, 0), flag, fmt(x.motionUs, 3), fmt(x.totalUs, 3), x.drive === "sense" ? "SW 엣지" : x.drive === "cmd" ? "명령" : x.drive]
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
  // mode: click | sensor (latency runs, remembered) | motion (the supplementary 모션 플롯 tab; app.mode stays)
  function setMode(mode) {
    app.view = mode === "motion" ? "motion" : "latency";
    if (mode !== "motion") app.mode = mode;
    const shown = app.view === "motion" ? "motion" : app.mode;
    for (const [id, m] of [["tabClick", "click"], ["tabSensor", "sensor"], ["tabMotion", "motion"]]) {
      $(id).setAttribute("aria-selected", String(shown === m));
      $(id).tabIndex = shown === m ? 0 : -1; // roving tabindex: arrow keys move between the tabs
    }
    $("clickForm").hidden = shown !== "click";
    $("sensorForm").hidden = shown !== "sensor";
    $("motionForm").hidden = shown !== "motion";
    $("stimBox").hidden = shown === "motion";
    $("measureBox").hidden = shown === "motion";
    if (shown === "motion") renderMotion();
    renderEstimates();
    if (!app.session) {
      renderTable(null);
      renderStats(null);
    }
  }

  // ------------------------------------------------------------ measurement mode, wireless, 기기 설정
  // Continuous use (Protocol.CONTINUOUS): choosing it fills the short preset timings and a 10 % random spread, and
  // keeps the rest-then-press values to put back when the user returns to "rest" (the headline mode).
  const TIMING_IDS = ["clickInterval", "clickHold", "solInterval", "solDuration", "stimSpread"];
  function applyMeasureMode() {
    const cont = $("measureMode").value === "continuous";
    if (cont) {
      app.restTiming = Object.fromEntries(TIMING_IDS.map((id) => [id, $(id).value]));
      const C = P.CONTINUOUS;
      $("clickInterval").value = String(C.click.intervalMs);
      $("clickHold").value = String(C.click.holdMs);
      $("solInterval").value = String(C.sensor.intervalMs);
      $("solDuration").value = String(C.sensor.durationMs);
      $("stimSpread").value = String(C.spreadPct);
    } else {
      const back = app.restTiming || DEFAULTS;
      for (const id of TIMING_IDS) if (back[id] !== undefined) setFieldValue(id, back[id]);
      app.restTiming = null;
    }
    saveSettings();
    renderMeasure();
    renderEstimates();
  }
  function renderMeasure() {
    const C = P.CONTINUOUS;
    const cont = $("measureMode").value === "continuous";
    // firmware before 0.11.8 sends no gap_us: warned here as soon as it is chosen (or the board connects), refused at start
    const fwError = cont ? P.continuousFwError(app.board.fw) : "";
    $("measureHint").dataset.warn = String(!!fwError);
    $("measureHint").textContent = fwError ? `${fwError} ` : "";
    $("measureHint").textContent +=
      cont
        ? `연속 사용: 입력 사이 쉬는 시간을 모두 ${C.maxGapMs} ms 미만으로 두어(분석된 펌웨어의 가장 짧은 무활동 문턱 약 50 ms, docs/firmware-behavior-notes.md F5) 기기가 깨어 있는 동안의 지연을 잽니다. 클릭 ${C.click.intervalMs}/${C.click.holdMs} ms, 센서 ${C.sensor.intervalMs}/${C.sensor.durationMs} ms, 무작위 ±${C.spreadPct} %로 채웁니다. 결과는 대표값(휴지 후 입력)과 따로 보고하고, 처음 ${C.warmup}회는 예열로 뺍니다. 횟수는 그대로 1010회입니다.`
        : "휴지 후 입력: 자극 사이에 기기를 잠깐 쉬게 한 뒤 첫 입력의 지연입니다. 결과의 대표값입니다.";
  }
  // ------------------------------------------------------------ 기기 정보 (DUTINFO, firmware 0.11.9+, lib/devinfo.js)
  // Each field: filled from the DUT's descriptors (data-source="auto") unless the user typed in it for this device
  // (data-source="user"). Another device (VID:PID) replaces every field; a detach clears the automatic ones.
  const DEV_IDS = { manufacturer: "devManufacturer", product: "devProduct", vidPid: "devVidPid", bcdDevice: "devBcdDevice", declaredPoll: "devDeclaredPoll", speed: "devSpeed" };
  function devInfoReset(keepUser) {
    app.devInfo = DI.collector();
    app.devSummary = null;
    for (const id of Object.values(DEV_IDS)) {
      const el = $(id);
      if (keepUser && el.dataset.source === "user") continue;
      el.value = "";
      el.dataset.source = "";
    }
    if (!keepUser) app.devKey = "";
    $("devInfoNote").textContent = "보드에 DUT가 연결되면 채워집니다 (펌웨어 0.11.9 이상). 보드는 열거 때 이미 읽은 디스크립터만 보내며 기기에 추가 요청을 하지 않습니다.";
  }
  function devInfoApply() {
    const s = DI.summary(app.devInfo, app.dut, PR.declaredHzOf);
    if (!s) return;
    const vals = DI.fieldValues(s);
    const other = app.devKey !== s.vidPid;
    for (const [k, id] of Object.entries(DEV_IDS)) {
      const el = $(id);
      if (el.dataset.source === "user" && !other) continue;
      el.value = vals[k] || "";
      el.dataset.source = vals[k] ? "auto" : "";
    }
    app.devKey = s.vidPid;
    app.devSummary = s;
    if (s.wireless.guess && !app.wirelessTouched && !$("dutWireless").checked) {
      $("dutWireless").checked = true;
      saveSettings();
    }
    const parts = [];
    for (const x of s.interfaces) parts.push(`인터페이스 ${x.if}: ${x.text || "해석할 항목 없음"} (리포트 디스크립터 ${x.len} B)`);
    if (s.serialPresent) parts.push("시리얼 번호 있음 (값은 표시하거나 내보내지 않음)");
    if (s.wireless.guess) parts.push(`무선 수신기로 추정 (${s.wireless.why})`);
    if (s.manufacturerIndex) parts.push("제조사 문자열은 Windows처럼 읽지 않습니다: 직접 입력하세요");
    if (!s.complete) parts.push(`${s.problems.filter((x) => x !== "pending").map((x) => DI.PROBLEM_TEXT[x] || x).join(" · ") || DI.PROBLEM_TEXT.pending}: ‘기기 정보 다시 받기’를 누르세요`);
    $("devInfoNote").textContent = parts.join(" · ");
  }
  function devInfoFields() {
    const out = {};
    for (const [k, id] of Object.entries(DEV_IDS)) out[k] = $(id).value.trim();
    return out;
  }
  function devInfoForSession() {
    const f = devInfoFields();
    const src = {};
    for (const [k, id] of Object.entries(DEV_IDS)) src[k] = $(id).dataset.source || "";
    if (!app.devSummary && !Object.values(f).some(Boolean)) return null;
    return DI.forSession(app.devSummary, f, src, app.devInfo);
  }
  function devInfoReload() {
    if (app.link !== "connected" || app.phase !== "idle" || app.dut.state !== "configured" || !P.hasDevInfo(app.board.fw)) {
      $("devInfoNote").textContent = !P.hasDevInfo(app.board.fw) && app.board.fw ? "이 펌웨어는 기기 정보를 보내지 않습니다 (0.11.9부터)." : "보드가 연결되고 DUT가 준비된 상태에서, 측정하지 않을 때 받을 수 있습니다.";
      return;
    }
    app.devInfo = DI.collector();
    send("DUTINFO").catch(() => {});
  }

  function wirelessPrefill() {
    if (app.wirelessTouched) return;
    const t = $("deviceSettings").value;
    if (WIRELESS_RE.test(t)) $("dutWireless").checked = true;
    else if (WIRED_RE.test(t)) $("dutWireless").checked = false;
    else return;
    saveSettings();
  }
  // the 기기 설정 field in the format of docs/review-standard-settings.md (approved 2026-12-31: only a prefill, nothing enforced)
  function fillDeviceSettings() {
    const el = $("deviceSettings");
    if (el.value.trim()) {
      alert("settings", "info", "기기 설정에 이미 내용이 있어 바꾸지 않았습니다. 비운 뒤 누르면 표준 설정 형식으로 채웁니다.");
      setTimeout(() => alert("settings", "", ""), 4000);
      return;
    }
    el.value = $("dutWireless").checked ? STANDARD_SETTINGS.wireless : STANDARD_SETTINGS.wired;
    el.dispatchEvent(new Event("change"));
    el.focus();
  }
  // docs/review-standard-settings.md 3 (owner-approved 2026-12-31): fixed order, "?" where the reviewer fills in the
  // device's value. Every polling value and connection is its own run: 폴링 = this run's value, 최대 = the device's
  // highest (the run where they match, on the best connection, is the reference); DPI fixed at 1600.
  const STANDARD_SETTINGS = {
    wired: "연결 유선, 펌웨어 ?, 폴링 ? Hz(최대 ? Hz), DPI 1600, 모션 싱크 끔, LOD 낮음(? mm), 디바운스 최소(? ms), 성능 모드 ?, 경기 모드 ?",
    wireless: "연결 2.4G 동글, 펌웨어 ?(동글 ?), 폴링 ? Hz(최대 ? Hz), DPI 1600, 모션 싱크 끔, LOD 낮음(? mm), 디바운스 최소(? ms), 성능 모드 ?, 경기 모드 ?, 무선 모드 ?",
  };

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
    app.restTiming = null;
    syncControls();
    renderMeasure();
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
    $("tabMotion").addEventListener("click", () => {
      setMode("motion");
      syncControls();
    });
    $("setupCard").querySelector('[role="tablist"]').addEventListener("keydown", (ev) => {
      const tabs = [$("tabClick"), $("tabSensor"), $("tabMotion")];
      const i = tabs.indexOf(document.activeElement);
      if (i < 0) return;
      const k = tabs.length;
      const next = { ArrowRight: (i + 1) % k, ArrowLeft: (i + k - 1) % k, Home: 0, End: k - 1 }[ev.key];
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
    for (const id of ["clickInterval", "clickCount", "clickHold", "solInterval", "solCount", "solDuration", "stimSpread", "stimBlock", "stimSeed"]) $(id).addEventListener("input", renderEstimates);
    $("stimMode").addEventListener("change", syncControls);
    $("closerMode").addEventListener("change", applyCloserMode);
    document.addEventListener("visibilitychange", onVisibility);
    $("useMock").addEventListener("change", syncControls);
    $("stimUseRec").addEventListener("click", () => {
      const rec = abRecommendation(Number($("stimBlock").value));
      if (!rec.usable) return;
      const id = app.mode === "sensor" ? "solCount" : "clickCount";
      $(id).value = String(Math.min(P.LIMITS.click.maxCount, rec.count));
      saveSettings();
      renderEstimates();
    });
    $("resetSettings").addEventListener("click", resetSettings);
    $("connectBtn").addEventListener("click", connect);
    $("disconnectBtn").addEventListener("click", disconnect);
    $("startBtn").addEventListener("click", start);
    $("pollBtn").addEventListener("click", pollStart);
    $("motionBtn").addEventListener("click", motionStart);
    $("motionCsv").addEventListener("click", motionExport);
    $("motionImport").addEventListener("change", motionImport);
    $("stopBtn").addEventListener("click", stop);
    $("exportCsv").addEventListener("click", () => exportSession("csv"));
    $("exportJson").addEventListener("click", () => exportSession("json"));
    $("dbSave").addEventListener("click", () => {
      U.upload(app.session).catch((e) => alert("db", "info", e.message));
    });
    try {
      const name = localStorage.getItem("itlubs-bench.deviceName");
      if (name) $("deviceName").value = name;
      const dset = localStorage.getItem("itlubs-bench.deviceSettings");
      if (dset) $("deviceSettings").value = dset;
    } catch (_) { /* storage blocked */ }
    $("deviceSettings").addEventListener("change", () => {
      try { localStorage.setItem("itlubs-bench.deviceSettings", $("deviceSettings").value.trim()); } catch (_) { /* storage blocked */ }
    });
    // wireless: the user marks it; until they touch the box, the 기기 설정 text prefills it
    $("dutWireless").addEventListener("change", () => (app.wirelessTouched = true));
    $("deviceSettings").addEventListener("input", wirelessPrefill);
    $("deviceSettingsFill").addEventListener("click", fillDeviceSettings);
    $("measureMode").addEventListener("change", applyMeasureMode);
    for (const id of Object.values(DEV_IDS)) $(id).addEventListener("input", () => ($(id).dataset.source = "user"));
    $("devInfoReload").addEventListener("click", devInfoReload);
    renderMeasure();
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
        if (app.view === "motion") drawMotion();
      });
    });
    // theme toggle (lib/theme.js) or a system theme change: the canvases read the CSS colours when they draw
    // (series colours are taken when the cards are built, so rebuild them the way a histogram series click does)
    window.addEventListener("benchtheme", () => {
      built.stats = null;
      renderStats(app.session);
      if (app.view === "motion") drawMotion();
    });
    setMode(savedMode);
    renderEstimates();
    setPhase("idle");
  }

  app.render = render; // the e2e max-size test renders an injected 200,000-row session
  window.benchApp = app; // for the e2e test and the console
  init();
})();
