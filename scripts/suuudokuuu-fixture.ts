import { embedExpoAppAssets, packOverlays } from "./t3code-app.ts";
import { env, execPath, stdout } from "node:process";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, realpathSync, rmSync } from "node:fs";
import { findExecutable, findLavapipeIcd } from "./window-golden.ts";
import { execFileSync } from "node:child_process";
import { gradeWindowRun } from "./e2e/t3code.ts";
import path from "node:path";
import { runFixtureWindow } from "./fixture-window.ts";
import { tmpdir } from "node:os";
import { windowBinaryPath } from "./e2e-processes.ts";

const revision = "0784f99a5c94a50b52818db68f511dc381edd2d1";
const buttonName = "Start puzzle";
const root = path.resolve(import.meta.dirname, "..");
const artifacts = path.join(root, "build", "e2e", "suuudokuuu");
const bundle = path.join(artifacts, "index.linux.bundle.js");

const run = (cwd: string, command: string, ...args: string[]): void => {
  execFileSync(command, args, { cwd, env: { ...env, NODE_ENV: "development" }, stdio: "inherit" });
};

/** The pinned game, fetched into `scratch` with this repository's overlay packages; the app's directory. */
const installGame = (scratch: string): string => {
  const checkout = path.join(scratch, "checkout");
  const app = path.join(checkout, "apps", "game-app");
  run(scratch, "git", "init", "--quiet", checkout);
  run(checkout, "git", "fetch", "--depth=1", "https://github.com/vitalyiegorov/suuudokuuu.git", revision);
  run(checkout, "git", "checkout", "--detach", revision);
  run(checkout, "bun", "install", "--frozen-lockfile", "--ignore-scripts");
  run(app, "bun", "add", "--ignore-scripts", ...packOverlays(root, path.join(scratch, "overlays")));
  return app;
};

const bundleGame = async (app: string): Promise<void> => {
  run(app, execPath, path.join(root, "packages/test-harness/scripts/flagship-bundle.ts"), app, bundle, "suuudokuuu");
  const code = readFileSync(bundle, "utf8");
  if (!code.includes('"./(tabs)/index.tsx":') || !code.includes('"./game.tsx":')) {
    throw new Error("Expo Router did not include the Suuudokuuu home and game routes");
  }
  await embedExpoAppAssets(app, path.join(artifacts, "assets"));
};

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
  await bundleGame(installGame(scratch));
  const windowRun = await runFixtureWindow({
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
  const failure = gradeWindowRun(windowRun, "Suuudokuuu", buttonName).join("\n");
  if (failure !== "") {
    throw new Error(`${failure} (see ${artifacts}/trace.log)`);
  }
  stdout.write("Suuudokuuu showed the Start puzzle button\n");
} finally {
  rmSync(scratch, { force: true, recursive: true });
}
