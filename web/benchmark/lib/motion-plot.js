/* Canvas plots of the 모션 플롯 tab (lib/motion.js data): report interval vs time, interval histogram, dx/dy vs time,
 * cumulative path. Plain 2D canvas like the latency histogram (no chart library). Long captures (up to 400k
 * reports) are drawn per pixel column: the min and max of every column, so no outlier disappears.
 * window.BenchMotionPlot in the browser, module.exports under node (layout helpers are unit-tested). */
(function (root, factory) {
  const deps = typeof module === "object" && module.exports ? { stats: require("./stats.js") } : { stats: root.BenchStats };
  const api = factory(deps.stats);
  if (typeof module === "object" && module.exports) module.exports = api;
  else root.BenchMotionPlot = api;
})(typeof self !== "undefined" ? self : this, function (Stats) {
  "use strict";

  const PAD = { l: 60, r: 14, t: 14, b: 40 };
  const nf = (v, d) => (Number.isFinite(v) ? v.toLocaleString("ko-KR", { minimumFractionDigits: d, maximumFractionDigits: d }) : "—");

  // nice ticks covering [lo, hi]. Bounded whatever the range: at most MAX_TICKS values, and it stops when the next
  // value does not grow (a huge v, e.g. t = 1e16 s, where v + step == v), or when the range is not finite.
  const MAX_TICKS = 64;
  function ticks(lo, hi, want = 5) {
    if (!Number.isFinite(lo) || !Number.isFinite(hi)) return { step: 1, values: [], digits: 0 };
    if (!(hi > lo)) hi = lo + 1;
    const step = Stats.niceStep((hi - lo) / Math.min(MAX_TICKS, Math.max(1, want)));
    const out = [];
    if (!Number.isFinite(step) || !(step > 0)) return { step: 1, values: out, digits: 0 };
    for (let v = Math.ceil(lo / step - 1e-9) * step; v <= hi + step * 1e-9 && out.length < MAX_TICKS; ) {
      out.push(Math.abs(v) < step * 1e-9 ? 0 : v);
      const nv = v + step;
      if (!(nv > v)) break;
      v = nv;
    }
    return { step, values: out, digits: step < 1 ? Math.min(3, Math.ceil(-Math.log10(step))) : 0 };
  }

  // per pixel column min/max of y over x in [x0, x1] (x sorted ascending); columns without points are null
  function columns(x, y, x0, x1, width) {
    const lo = new Float64Array(width).fill(NaN), hi = new Float64Array(width).fill(NaN);
    const span = x1 - x0 || 1;
    for (let i = 0; i < x.length; i++) {
      const c = Math.min(width - 1, Math.max(0, Math.floor(((x[i] - x0) / span) * width)));
      const v = y[i];
      if (!(lo[c] <= v)) lo[c] = v;
      if (!(hi[c] >= v)) hi[c] = v;
    }
    return { lo, hi };
  }

  function setup(cv) {
    const dpr = (typeof window !== "undefined" && window.devicePixelRatio) || 1;
    const w = cv.clientWidth || 600;
    const h = cv.clientHeight || 220;
    cv.width = Math.round(w * dpr);
    cv.height = Math.round(h * dpr);
    const g = cv.getContext("2d");
    g.setTransform(dpr, 0, 0, dpr, 0, 0);
    g.clearRect(0, 0, w, h);
    g.font = "12px system-ui, sans-serif";
    return { g, w, h, pw: w - PAD.l - PAD.r, ph: h - PAD.t - PAD.b };
  }

  function empty(cv, theme, text) {
    const { g, w, h } = setup(cv);
    g.fillStyle = theme.muted;
    g.textAlign = "center";
    g.fillText(text, w / 2, h / 2);
  }

  // axes with gridlines; returns the value -> pixel maps
  // yDown: y grows downward (the cursor path), else upward
  function axes(c, theme, xr, yr, xLabel, yLabel, yDown = false) {
    const { g, pw, ph } = c;
    const X = (v) => PAD.l + ((v - xr[0]) / (xr[1] - xr[0] || 1)) * pw;
    const Y = yDown ? (v) => PAD.t + ((v - yr[0]) / (yr[1] - yr[0] || 1)) * ph : (v) => PAD.t + ph - ((v - yr[0]) / (yr[1] - yr[0] || 1)) * ph;
    const yt = ticks(yr[0], yr[1], Math.max(2, Math.floor(ph / 45)));
    g.textAlign = "right";
    g.textBaseline = "middle";
    for (const v of yt.values) {
      if (v < yr[0] - 1e-9 || v > yr[1] + 1e-9) continue;
      g.strokeStyle = theme.line;
      g.globalAlpha = v ? 0.6 : 1;
      g.beginPath();
      g.moveTo(PAD.l, Math.round(Y(v)) + 0.5);
      g.lineTo(PAD.l + pw, Math.round(Y(v)) + 0.5);
      g.stroke();
      g.globalAlpha = 1;
      g.fillStyle = theme.muted;
      g.fillText(nf(v, yt.digits), PAD.l - 6, Y(v));
    }
    const xt = ticks(xr[0], xr[1], Math.max(2, Math.floor(pw / 90)));
    g.textAlign = "center";
    g.textBaseline = "alphabetic";
    for (const v of xt.values) if (v >= xr[0] - 1e-9 && v <= xr[1] + 1e-9) g.fillText(nf(v, xt.digits), X(v), PAD.t + ph + 15);
    g.fillText(xLabel, PAD.l + pw / 2, PAD.t + ph + 33);
    g.save();
    g.translate(13, PAD.t + ph / 2);
    g.rotate(-Math.PI / 2);
    g.fillText(yLabel, 0, 0);
    g.restore();
    return { X, Y };
  }

  // series: [{ x, y, color, label }]; opts: { xLabel, yLabel, yMin, yMax, refs: [{ v, label }] }. Values above
  // yMax are drawn on the top edge (with a count in the legend), so a clipped axis never hides an outlier.
  function timeSeries(cv, theme, series, opts = {}) {
    const all = series.filter((s) => s.x.length);
    if (!all.length) return empty(cv, theme, opts.empty || "값이 없습니다.");
    const c = setup(cv);
    const { g, pw } = c;
    let x0 = Infinity, x1 = -Infinity, y0 = Infinity, y1 = -Infinity;
    for (const s of all) {
      x0 = Math.min(x0, s.x[0]);
      x1 = Math.max(x1, s.x[s.x.length - 1]);
      for (const v of s.y) {
        if (v < y0) y0 = v;
        if (v > y1) y1 = v;
      }
    }
    if (opts.yMin !== undefined) y0 = opts.yMin;
    if (opts.yMax !== undefined && opts.yMax < y1) y1 = opts.yMax;
    if (!(y1 > y0)) y1 = y0 + 1;
    const pad = (y1 - y0) * 0.04;
    const yr = [opts.yMin !== undefined ? y0 : y0 - pad, y1 + pad];
    const { Y } = axes(c, theme, [x0, x1 > x0 ? x1 : x0 + 1], yr, opts.xLabel || "", opts.yLabel || "");
    const cols = Math.max(1, Math.floor(pw));
    let clipped = 0;
    for (const s of all) {
      const yc = Array.from(s.y, (v) => {
        if (v > y1) {
          clipped++;
          return y1;
        }
        return v;
      });
      const { lo, hi } = columns(s.x, yc, x0, x1, cols);
      g.strokeStyle = s.color;
      g.fillStyle = s.color;
      g.globalAlpha = all.length > 1 ? 0.8 : 1;
      g.beginPath();
      for (let k = 0; k < cols; k++) {
        if (Number.isNaN(lo[k])) continue;
        const px = PAD.l + k + 0.5;
        const a = Y(lo[k]), b = Y(hi[k]);
        g.moveTo(px, a + 0.75);
        g.lineTo(px, Math.min(a, b) - 0.75);
        if (b !== a) g.lineTo(px, b - 0.75);
      }
      g.lineWidth = 1.5;
      g.stroke();
      g.globalAlpha = 1;
    }
    g.lineWidth = 1;
    for (const r of opts.refs || []) {
      if (!(r.v >= yr[0] && r.v <= yr[1])) continue;
      g.strokeStyle = theme.text;
      g.setLineDash([5, 4]);
      g.beginPath();
      g.moveTo(PAD.l, Math.round(Y(r.v)) + 0.5);
      g.lineTo(PAD.l + pw, Math.round(Y(r.v)) + 0.5);
      g.stroke();
      g.setLineDash([]);
      g.fillStyle = theme.text;
      g.textAlign = "left";
      g.fillText(r.label, PAD.l + 4, Y(r.v) - 4);
    }
    legend(g, theme, PAD.l + pw, all.map((s) => [s.label, s.color]).concat(clipped ? [[`범위 밖 ${clipped}개 (위 가장자리)`, theme.muted]] : []));
  }

  function legend(g, theme, right, items) {
    g.textAlign = "left";
    g.textBaseline = "middle";
    let x = right;
    for (const [label, color] of items.slice().reverse()) {
      const tw = g.measureText(label).width;
      x -= tw + 18;
      g.fillStyle = theme.card;
      g.fillRect(x - 2, PAD.t - 2, tw + 18, 15);
      g.fillStyle = color;
      g.fillRect(x, PAD.t + 2, 10, 6);
      g.fillStyle = theme.text;
      g.fillText(label, x + 14, PAD.t + 5);
      x -= 8;
    }
    g.textBaseline = "alphabetic";
  }

  // hist: { start, width, counts } (lib/stats.js histogram); opts: { color, xLabel, refs: [{ v, label }] }
  function bars(cv, theme, hist, opts = {}) {
    if (!hist || !hist.counts.length) return empty(cv, theme, opts.empty || "값이 없습니다.");
    const c = setup(cv);
    const { g, pw, ph } = c;
    const maxC = hist.counts.reduce((m, v) => (v > m ? v : m), 0);
    const x0 = hist.start, x1 = hist.start + hist.counts.length * hist.width;
    const { X, Y } = axes(c, theme, [x0, x1], [0, maxC * 1.08], opts.xLabel || "", "횟수");
    g.fillStyle = opts.color;
    const bw = pw / hist.counts.length;
    hist.counts.forEach((n, i) => {
      if (!n) return;
      const top = Y(n);
      g.fillRect(PAD.l + i * bw + (bw > 3 ? 0.5 : 0), top, Math.max(1, bw - (bw > 3 ? 1 : 0)), PAD.t + ph - top);
    });
    g.strokeStyle = theme.text;
    g.fillStyle = theme.text;
    g.textAlign = "left";
    let row = 0;
    for (const r of opts.refs || []) {
      if (!(r.v >= x0 && r.v <= x1)) continue;
      const x = Math.round(X(r.v)) + 0.5;
      g.setLineDash(r.dash || [5, 4]);
      g.beginPath();
      g.moveTo(x, PAD.t);
      g.lineTo(x, PAD.t + ph);
      g.stroke();
      g.setLineDash([]);
      g.fillText(r.label, Math.min(x + 4, PAD.l + pw - g.measureText(r.label).width), PAD.t + 12 + 14 * row++);
    }
  }

  // cumulative path: equal scale on both axes, y down (as the cursor moves); opts: { color, startColor }
  function trail(cv, theme, x, y, opts = {}) {
    if (!x.length) return empty(cv, theme, opts.empty || "값이 없습니다.");
    const c = setup(cv);
    const { g, pw, ph } = c;
    let x0 = 0, x1 = 0, y0 = 0, y1 = 0;
    for (let i = 0; i < x.length; i++) {
      if (x[i] < x0) x0 = x[i];
      if (x[i] > x1) x1 = x[i];
      if (y[i] < y0) y0 = y[i];
      if (y[i] > y1) y1 = y[i];
    }
    // one scale for both axes; the box is centred
    const sx = (x1 - x0 || 1) / pw, sy = (y1 - y0 || 1) / ph;
    const s = Math.max(sx, sy) * 1.06;
    const cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
    const xr = [cx - (s * pw) / 2, cx + (s * pw) / 2];
    const yr = [cy - (s * ph) / 2, cy + (s * ph) / 2];
    const { X, Y: Yd } = axes(c, theme, xr, yr, opts.xLabel || "x (counts, 오른쪽 +)", opts.yLabel || "y (counts, 아래 +)", true);
    g.strokeStyle = opts.color;
    g.lineWidth = 1.25;
    g.beginPath();
    const step = Math.max(1, Math.floor(x.length / 20000));
    g.moveTo(X(x[0]), Yd(y[0]));
    for (let i = step; i < x.length; i += step) g.lineTo(X(x[i]), Yd(y[i]));
    g.lineTo(X(x[x.length - 1]), Yd(y[y.length - 1]));
    g.stroke();
    g.lineWidth = 1;
    g.fillStyle = opts.startColor || theme.text;
    g.beginPath();
    g.arc(X(x[0]), Yd(y[0]), 4, 0, Math.PI * 2);
    g.fill();
    g.fillStyle = opts.color;
    g.beginPath();
    g.arc(X(x[x.length - 1]), Yd(y[y.length - 1]), 4, 0, Math.PI * 2);
    g.fill();
    legend(g, theme, PAD.l + pw, [["시작", opts.startColor || theme.text], ["끝", opts.color]]);
  }

  return { PAD, MAX_TICKS, ticks, columns, timeSeries, bars, trail };
});
