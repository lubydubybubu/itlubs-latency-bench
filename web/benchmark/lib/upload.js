/* Site DB upload adapter: DISABLED.
 *
 * The itlubs-web API (POST /api/admin/benchmarks, owned by the itlubs-web repository) has no fields for
 * itlubs-bench H743 results yet (README "H743 results and the site DB"). Until it does, this adapter
 * never makes a network request: enabled is false, upload() always rejects, and it has no fetch / XHR /
 * sendBeacon call at all. buildPayload() only shows the shape a future upload would need, so the
 * site team and a later change can start from it.
 *
 * To connect it later: add the fields on the site side, implement upload() here (and only here), flip
 * enabled, and extend test/upload.test.mjs. window.BenchUpload in the browser, module.exports under node. */
(function (root, factory) {
  const api = factory();
  if (typeof module === "object" && module.exports) module.exports = api;
  else root.BenchUpload = api;
})(typeof self !== "undefined" ? self : this, function () {
  "use strict";

  const enabled = false;
  const reason = "사이트 DB 저장은 아직 연결되지 않았습니다. itlubs-web API에 H743 결과 필드가 없어 CSV/JSON으로만 저장합니다.";

  // Proposed payload (README table). Pure: no I/O.
  function buildPayload(session) {
    const s = session.settings || {};
    const d = session.dut || {};
    return {
      measurementDevice: "itlubs-bench H743",
      boardFirmware: (session.board || {}).fw || "",
      capture: "board-host",
      deviceName: session.deviceName || "",
      dut: { vid: d.vid || "", pid: d.pid || "", speed: d.speed || "", bInterval: d.binterval ?? null, periodUs: d.periodUs ?? null },
      mode: s.mode || "",
      intervalMs: s.intervalMs ?? null,
      durationMs: s.mode === "sensor" ? s.durationMs ?? null : s.holdMs ?? null,
      count: s.count ?? null,
      click: s.mode === "sensor" ? null : { target: s.target, wiring: s.wiring, onset: s.onset },
      samples: (session.samples || []).map((x) => ({
        index: x.index,
        edge: x.edge || "",
        target: x.target || "",
        latencyUs: x.flag === 0 ? x.latencyUs : null,
        onsetUs: x.onsetUs ?? null,
        motionUs: x.motionUs ?? null,
        totalUs: x.totalUs ?? null,
        onset: x.onset || "",
        basis: x.basis || "",
        flag: x.flag,
      })),
    };
  }

  async function upload(_session) {
    throw new Error(reason);
  }

  return { enabled, reason, buildPayload, upload };
});
