import { existsSync, mkdirSync, mkdtempSync, realpathSync, rmSync } from "node:fs";
import { findExecutable, findLavapipeIcd } from "./window-golden.ts";
import { buildGame } from "./suuudokuuu-app.ts";
import { gradeWindowRun } from "./e2e/t3code.ts";
import path from "node:path";
import { runFixtureWindow } from "./fixture-window.ts";
import { stdout } from "node:process";
import { tmpdir } from "node:os";
import { windowBinaryPath } from "./e2e-processes.ts";

const buttonName = "Start puzzle";
const root = path.resolve(import.meta.dirname, "..");
const artifacts = path.join(root, "build", "e2e", "suuudokuuu");
const bundle = path.join(artifacts, "index.linux.bundle.js");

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
  const run = await runFixtureWindow({
    bundle,
    buttonName,
    rig: { compositorPath, lavapipeIcdPath },
    scenario: {
      env: { LANG: "en_US.UTF-8" },
      name: "suuudokuuu",
      windowFlags: ["--assets", path.join(artifacts, "assets")],
    },
    screenshotPath: path.join(artifacts, "screenshot.png"),
  });
  const failure = gradeWindowRun(run, "Suuudokuuu", buttonName).join("\n");
  if (failure !== "") {
    throw new Error(`${failure} (see ${artifacts}/trace.log)`);
  }
  stdout.write("Suuudokuuu showed the Start puzzle button\n");
} finally {
  rmSync(scratch, { force: true, recursive: true });
}
