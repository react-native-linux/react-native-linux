import { attachTrace, startCompositor, stopCompositor, windowBinaryPath } from "./e2e-processes.ts";
import { existsSync, mkdirSync, mkdtempSync, realpathSync, rmSync, writeFileSync } from "node:fs";
import { findExecutable, findLavapipeIcd } from "./window-golden.ts";
import { findStartupErrors, waitForMainScreen } from "./e2e/t3code-startup.ts";
import { buildGame } from "./suuudokuuu-app.ts";
import { hasPresentedFirstFrame } from "./e2e/window-readiness.ts";
import path from "node:path";
import { stdout } from "node:process";
import { tmpdir } from "node:os";
import { waitUntil } from "./e2e/discovery.ts";

const root = path.resolve(import.meta.dirname, "..");
const artifacts = path.join(root, "build", "e2e", "suuudokuuu");
const bundle = path.join(artifacts, "index.linux.bundle.js");
const exitTimeoutMs = 60_000;
const success = 0;

const compositorPath = findExecutable("cage");
const lavapipeIcdPath = findLavapipeIcd();
if (compositorPath === null || lavapipeIcdPath === null || !existsSync(windowBinaryPath)) {
  throw new Error("Suuudokuuu requires Cage, lavapipe and build/dev/bin/rnl_window");
}

const scratchRoot = realpathSync(tmpdir());
const scratch = mkdtempSync(path.join(scratchRoot, "rnl-suuudokuuu-"));
try {
  rmSync(artifacts, { force: true, recursive: true });
  mkdirSync(artifacts, { recursive: true });
  buildGame(scratch, bundle);
  const trace = { isClosed: false, text: "" };
  const window = startCompositor({
    bundle,
    frameLogPath: path.join(artifacts, "frames.jsonl"),
    rig: { compositorPath, lavapipeIcdPath },
    runtimeDirectory: scratch,
    scenario: {
      automation: true,
      env: { LANG: "en_US.UTF-8" },
      fastRefresh: null,
      frames: 1,
      injectProtocolError: false,
      name: "suuudokuuu",
      outputRefreshHz: null,
      steadyAcrossReloads: false,
      windowFlags: ["--assets", path.join(artifacts, "assets")],
    },
    screenshotPath: path.join(artifacts, "screenshot.png"),
  });

  try {
    attachTrace(window, trace);
    const home = await waitForMainScreen(
      { buttonName: "Start puzzle", isClosed: () => trace.isClosed, read: () => trace.text },
      Date.now(),
    );
    window.stdin?.end();
    const closed = await waitUntil(() => trace.isClosed, exitTimeoutMs);
    const [error] = findStartupErrors(trace.text);
    if (
      typeof error === "string" ||
      !closed ||
      window.exitCode !== success ||
      !hasPresentedFirstFrame(trace.text) ||
      home.mainScreenMs === null
    ) {
      throw new Error(`${error ?? "Suuudokuuu did not reach home and exit cleanly"} (see ${artifacts}/trace.log)`);
    }
    stdout.write("Suuudokuuu showed the Start puzzle button\n");
  } finally {
    await stopCompositor(window);
    writeFileSync(path.join(artifacts, "trace.log"), trace.text);
  }
} finally {
  rmSync(scratch, { force: true, recursive: true });
}
