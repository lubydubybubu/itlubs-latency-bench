// Light/dark theme for the 측정 page. Loaded in <head> (before the body paints) so a saved choice applies without a
// flash. No saved choice = follow prefers-color-scheme (app.css). The toggle button stores "light" or "dark" in
// localStorage and sets <html data-theme>; app.css keys its colour variables on it. Canvas charts read the CSS
// variables when they draw, so every change fires a "benchtheme" event on window and app.js redraws them.
(function () {
  "use strict";
  var KEY = "itlubs-bench-theme";
  var root = document.documentElement;
  var media = window.matchMedia ? window.matchMedia("(prefers-color-scheme: dark)") : null;

  function saved() {
    try {
      var v = localStorage.getItem(KEY);
      return v === "light" || v === "dark" ? v : "";
    } catch (e) {
      return "";
    }
  }
  function effective() {
    return root.getAttribute("data-theme") || (media && media.matches ? "dark" : "light");
  }
  function notify() {
    var btn = document.getElementById("themeBtn");
    if (btn) {
      var dark = effective() === "dark";
      btn.setAttribute("aria-pressed", String(dark));
      btn.textContent = dark ? "☀ 라이트" : "☾ 다크";
      btn.title = dark ? "라이트 테마로 바꾸기" : "다크 테마로 바꾸기";
    }
    window.dispatchEvent(new Event("benchtheme"));
  }
  function apply() {
    var s = saved();
    if (s) root.setAttribute("data-theme", s);
    else root.removeAttribute("data-theme");
  }
  function toggle() {
    var next = effective() === "dark" ? "light" : "dark";
    try {
      localStorage.setItem(KEY, next);
    } catch (e) {
      /* storage blocked: the choice lasts for this page only */
    }
    root.setAttribute("data-theme", next);
    notify();
  }

  apply();
  if (media && media.addEventListener) media.addEventListener("change", function () { if (!root.hasAttribute("data-theme")) notify(); });
  function wire() {
    var btn = document.getElementById("themeBtn");
    if (btn) btn.addEventListener("click", toggle);
    notify();
  }
  if (document.readyState === "loading") document.addEventListener("DOMContentLoaded", wire);
  else wire();
  window.BenchTheme = { effective: effective, toggle: toggle };
})();
