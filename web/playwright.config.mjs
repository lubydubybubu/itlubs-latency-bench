// End-to-end tests of web/benchmark against the virtual board (no hardware). Run from web/: npx playwright test
import { defineConfig, devices } from "@playwright/test";

// set once in the runner; workers inherit the env, so they resolve the same directory
process.env.PW_OUTPUT_DIR ||= process.env.CI ? "test-results" : `test-results/run-${process.pid}`;

export default defineConfig({
  testDir: "benchmark/e2e",
  timeout: 60_000,
  retries: process.env.CI ? 1 : 0,
  // per-run output dir: concurrent local runs (e.g. a review rerun while another suite runs) no longer race on the
  // same trace / attachment files; CI keeps the plain test-results/ path. PW_OUTPUT_DIR overrides both.
  outputDir: process.env.PW_OUTPUT_DIR,
  expect: { timeout: process.env.CI ? 5_000 : 10_000 },
  reporter: process.env.CI ? [["list"], ["html", { open: "never" }]] : "list",
  use: { ...devices["Desktop Chrome"], viewport: { width: 1180, height: 900 }, acceptDownloads: true, trace: "retain-on-failure" },
  projects: [{ name: "chromium", use: { browserName: "chromium" } }],
});
