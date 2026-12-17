// End-to-end tests of web/benchmark against the virtual board (no hardware). Run from web/: npx playwright test
import { defineConfig, devices } from "@playwright/test";

export default defineConfig({
  testDir: "benchmark/e2e",
  timeout: 60_000,
  retries: process.env.CI ? 1 : 0,
  reporter: process.env.CI ? [["list"], ["html", { open: "never" }]] : "list",
  use: { ...devices["Desktop Chrome"], viewport: { width: 1180, height: 900 }, acceptDownloads: true, trace: "retain-on-failure" },
  projects: [{ name: "chromium", use: { browserName: "chromium" } }],
});
