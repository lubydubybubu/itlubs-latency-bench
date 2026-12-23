/* Heartbeat clock for the v0.9 measurement page (lib/heartbeat.js starts it as a dedicated worker).
 * Browsers throttle main-thread timers of a hidden tab (Chrome: once a minute after ~5 minutes hidden), which would
 * starve the board's 10 s host heartbeat (firmware 0.11.5, ERR;cmd=FAILSAFE;reason=heartbeat). Timers in a dedicated
 * worker are not throttled that way, so this only ticks: { every: ms } (re)starts the tick, { stop: true } ends it.
 * The page does the sending itself. */
"use strict";
let timer = null;
self.onmessage = (ev) => {
  const m = ev.data || {};
  if (timer !== null) clearInterval(timer);
  timer = null;
  if (m.stop) return;
  const every = Math.max(250, Math.min(5000, Number(m.every) || 1000));
  timer = setInterval(() => self.postMessage({ tick: Date.now() }), every);
  self.postMessage({ started: every });
};
