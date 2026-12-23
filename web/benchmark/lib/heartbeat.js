/* Keeps the board's host heartbeat alive (firmware 0.11.5: a run or closure stops with ERR;cmd=FAILSAFE;reason=heartbeat
 * after hb_ms, default 10 s, without a byte from the host). The page sends STATUS every hb_ms / 3 (2 s at most); this module only decides
 * when to call beat() (everyMs: the page passes a third of the board's hb_ms, 2 s at most):
 *   - a main-thread interval (always), and
 *   - a dedicated worker clock (lib/heartbeat-worker.js) when the browser allows one: hidden tabs throttle
 *     main-thread timers (Chrome: at most once a minute after ~5 minutes hidden), worker timers keep their pace.
 * Pages opened from disk (file://) cannot start a worker in Chrome, and a site whose CSP blocks the worker URL
 * (worker-src, or script-src without it) cannot either; kind then stays "timer" and the page warns when the tab goes to
 * the background during a run (keep the tab visible). beat() is called by both clocks, so it must be idempotent (the page
 * rate-limits STATUS itself).
 * Classic script: window.BenchHeartbeat in the browser, module.exports under node. */
(function (root, factory) {
  const api = factory();
  if (typeof module === "object" && module.exports) module.exports = api;
  else root.BenchHeartbeat = api;
})(typeof self !== "undefined" ? self : this, function () {
  "use strict";

  // env (tests): { setInterval, clearInterval, Worker, workerUrl }
  function start(beat, everyMs, env = {}) {
    const si = env.setInterval || ((f, ms) => setInterval(f, ms));
    const ci = env.clearInterval || ((id) => clearInterval(id));
    const W = "Worker" in env ? env.Worker : typeof Worker !== "undefined" ? Worker : null;
    const hb = { kind: "timer", worker: null, timer: null, ticks: { timer: 0, worker: 0 }, error: "" };
    hb.timer = si(() => {
      hb.ticks.timer++;
      beat("timer");
    }, everyMs);
    const fallBack = (why) => {
      if (hb.worker) {
        try { hb.worker.terminate(); } catch (_) { /* gone */ }
      }
      hb.worker = null;
      hb.kind = "timer";
      hb.error = why;
    };
    if (W) {
      try {
        const w = new W(env.workerUrl || "lib/heartbeat-worker.js");
        hb.worker = w;
        w.onmessage = (ev) => {
          const m = ev.data || {};
          if (m.started) hb.kind = "worker"; // the worker really runs (a file:// page or a CSP-blocked worker never gets here)
          if (m.tick && hb.worker === w) {
            hb.ticks.worker++;
            beat("worker");
          }
        };
        w.onerror = (ev) => {
          if (ev && ev.preventDefault) ev.preventDefault();
          fallBack((ev && ev.message) || "worker error");
        };
        w.postMessage({ every: everyMs });
      } catch (e) {
        fallBack(String((e && e.message) || e));
      }
    } else hb.error = "no Worker";
    hb.stop = () => {
      ci(hb.timer);
      hb.timer = null;
      if (hb.worker) {
        try {
          hb.worker.postMessage({ stop: true });
          hb.worker.terminate();
        } catch (_) { /* gone */ }
      }
      hb.worker = null;
    };
    return hb;
  }

  return { start };
});
