import {
  CHECKOUT_INSTALL_ARGUMENTS,
  OVERLAY_DIRECTORY_NAME,
  T3CODE_REVISION,
  buildPairingLink,
  describeForeignCheckout,
  gradeMainScreenRun,
  installVariants,
  readPairingUrl,
  tailLines,
} from "./e2e/t3code.ts";
import { MAIN_SCREEN_BUTTON_NAME, formatSeconds } from "./e2e/t3code-startup.ts";
import { argv, env, execPath, stderr, stdout } from "node:process";
import { closeSync, existsSync, mkdirSync, mkdtempSync, openSync, readFileSync, rmSync } from "node:fs";
import { driveSidebar, exerciseSidebar } from "./t3code-header.ts";
import { embedExpoAppAssets, installOverlays } from "./t3code-app.ts";
import { execFile, spawn, spawnSync } from "node:child_process";
import { exerciseCodeFence, exerciseThreads } from "./t3code-threads.ts";
import { findExecutable, findLavapipeIcd } from "./window-golden.ts";
import { injectorBinaryPath, windowBinaryPath } from "./e2e-processes.ts";
import type { Rig } from "./fixture-window.ts";
import type { WindowRun } from "./e2e/t3code.ts";
import { exerciseActions } from "./t3code-actions.ts";
import { exerciseComposer } from "./t3code-composer.ts";
import { exerciseReview } from "./t3code-review.ts";
import { gradeScreenshot } from "./e2e/grade.ts";
import { isRecord } from "./e2e/fields.ts";
import path from "node:path";
import { promisify } from "node:util";
import { runFixtureWindow } from "./fixture-window.ts";
import { seedThreads } from "./e2e/t3code-threads.ts";
import { tmpdir } from "node:os";
import { waitUntil } from "./e2e/discovery.ts";
import { withSessionBus } from "./headless-compositor.ts";

const SUCCESSFUL_EXIT_STATUS = 0;
const FAILURE_EXIT_STATUS = 1;
const UNAVAILABLE_EXIT_STATUS = 2;
const CHECKOUT_ARGUMENT_INDEX = 2;
const EMPTY_LENGTH = 0;
const SCENARIO_NAME = "t3code-main-screen";
const SERVER_TIMEOUT_MS = 60_000;
const SERVER_STOP_GRACE_MS = 5000;
/** Nothing listens there. A server with a dev URL offers `devReplay`, which answers with recorded turns. */
const UNUSED_DEV_URL = "http://127.0.0.1:1/";
/** The `ts` block of the replayed answer, its header and both buttons included, as T3 Code draws it on Linux. */
const CODE_FENCE_SCREENSHOT = {
  crop: { height: 112, left: 400, top: 256, width: 861 },
  golden: "t3code-code-fence.png",
  maxDifferentPixels: 0,
};

const repositoryRoot = path.resolve(import.meta.dirname, "..");
const artifactsDirectory = path.join(repositoryRoot, "build", "e2e", SCENARIO_NAME);
const fixtureDirectory = path.join(repositoryRoot, "build", "t3code");
const bundlePath = path.join(fixtureDirectory, "index.linux.bundle.js");
const overlayDirectory = path.join(fixtureDirectory, OVERLAY_DIRECTORY_NAME);
/** The modules whose variants import nothing but T3 Code's own files from apps/mobile/src (#707). */
const variantsDirectories = ["t3-expo-ui", "t3-composer-editor", "t3-review-diff"].map((name) =>
  path.join(repositoryRoot, "packages", "test-harness", "modules", name, "src"),
);
const checkout = path.resolve(argv[CHECKOUT_ARGUMENT_INDEX] ?? env["T3CODE_ROOT"] ?? "");
const mobileRoot = path.join(checkout, "apps", "mobile");
const serverEntry = path.join(checkout, "apps", "server", "src", "bin.ts");
const serverLogPath = path.join(artifactsDirectory, "server.log");
const screenshotPath = path.join(artifactsDirectory, "screenshot.png");
const codeFencePath = path.join(artifactsDirectory, "threads-code-fence.png");
const goldensDirectory = path.join(repositoryRoot, "packages", "test-harness", "e2e", "goldens");

const t3Environment = { ...env, NO_COLOR: "1", T3CODE_DISABLE_AUTO_UPDATE: "true", T3CODE_TELEMETRY_ENABLED: "false" };

interface Server {
  readonly child: ReturnType<typeof spawn>;
  readonly state: { hasEnded: boolean };
}

const describeUnavailable = (compositorPath: string | null, lavapipeIcdPath: string | null): readonly string[] => [
  ...(["mobile", "server"].every((app) => existsSync(path.join(checkout, "apps", app, "node_modules")))
    ? []
    : [
        `${checkout} is not an installed T3 Code checkout: clone https://github.com/pingdotgg/t3code at ${T3CODE_REVISION} into ${path.join(fixtureDirectory, "checkout")} and run "corepack pnpm ${CHECKOUT_INSTALL_ARGUMENTS.join(" ")}" in it`,
      ]),
  ...(spawnSync("git", ["-C", checkout, "rev-parse", "HEAD"], { encoding: "utf8" }).stdout.trim() === T3CODE_REVISION
    ? []
    : [`${checkout} is not at ${T3CODE_REVISION}`]),
  ...(existsSync(windowBinaryPath) ? [] : [`${windowBinaryPath} is missing; build the rnl_window target`]),
  ...(existsSync(injectorBinaryPath) ? [] : ["Build rnl_inject for the T3 Code sidebar"]),
  ...(findExecutable("wlr-randr") === null ? ["Install wlr-randr to resize the T3 Code window"] : []),
  ...(compositorPath === null ? ['cage is not on PATH; install the "cage" package'] : []),
  ...(lavapipeIcdPath === null ? ["no lavapipe ICD; install the software Vulkan driver"] : []),
];

const fail = (message: string): void => {
  stderr.write(`e2e ${SCENARIO_NAME}: failed\n${message}\nartifacts: ${artifactsDirectory}\n`);
  process.exitCode = FAILURE_EXIT_STATUS;
};

const buildBundle = (): boolean => {
  const bundler = path.join(repositoryRoot, "packages", "test-harness", "scripts", "flagship-bundle.ts");
  mkdirSync(path.dirname(bundlePath), { recursive: true });
  const startedAt = Date.now();
  const build = spawnSync(execPath, [bundler, mobileRoot, bundlePath, "t3code"], {
    cwd: mobileRoot,
    env: { ...env, NODE_ENV: "development" },
    stdio: "inherit",
  });

  stdout.write(`e2e ${SCENARIO_NAME}: Metro bundled T3 Code in ${formatSeconds(Date.now() - startedAt)}\n`);

  return build.status === SUCCESSFUL_EXIT_STATUS;
};

/**
 * A T3 server of the same checkout with private state, no telemetry and no update check. It picks its own free port,
 * which the pairing URL it prints carries. The parent's copy of the log descriptor closes once the child holds its own.
 */
const startServer = (baseDirectory: string): Server => {
  const log = openSync(serverLogPath, "w");

  try {
    const child = spawn(
      execPath,
      [serverEntry, "serve", "--base-dir", baseDirectory, "--host", "127.0.0.1", "--dev-url", UNUSED_DEV_URL],
      { cwd: checkout, env: t3Environment, stdio: ["ignore", log, log] },
    );
    const state = { hasEnded: false };
    const end = (): void => {
      state.hasEnded = true;
    };

    child.once("exit", end);
    child.once("error", end);

    return { child, state };
  } finally {
    closeSync(log);
  }
};

const runT3 = async (cliArguments: readonly string[]): Promise<string> => {
  const options = { cwd: checkout, env: t3Environment, killSignal: "SIGKILL", timeout: SERVER_TIMEOUT_MS } as const;

  try {
    const { stdout: output } = await promisify(execFile)(execPath, [serverEntry, ...cliArguments], options);

    return output;
  } catch (error) {
    throw isRecord(error) && error["killed"] === true
      ? new Error(`"t3 ${cliArguments.join(" ")}" did not finish within ${String(SERVER_TIMEOUT_MS)} ms`, {
          cause: error,
        })
      : error;
  }
};

const stopServer = async ({ child, state }: Server): Promise<void> => {
  child.kill("SIGTERM");

  if (!(await waitUntil(() => state.hasEnded, SERVER_STOP_GRACE_MS))) {
    child.kill("SIGKILL");

    if (!(await waitUntil(() => state.hasEnded, SERVER_STOP_GRACE_MS))) {
      fail(`the T3 server, process ${String(child.pid)}, did not exit on SIGKILL`);
    }
  }
};

const readServerLog = (): string => readFileSync(serverLogPath, "utf8");

const waitForPairingUrl = async ({ state }: Server): Promise<string | null> => {
  await waitUntil(() => state.hasEnded || readPairingUrl(readServerLog()) !== null, SERVER_TIMEOUT_MS);

  return readPairingUrl(readServerLog());
};

const reportRun = (run: WindowRun): void => {
  const mainScreen = gradeMainScreenRun(run, goldensDirectory, screenshotPath);
  const codeFence = gradeScreenshot(CODE_FENCE_SCREENSHOT, goldensDirectory, codeFencePath);
  const failures = [...mainScreen.failures, ...codeFence.failures];
  const notes = [...mainScreen.notes, ...codeFence.notes];
  stdout.write(notes.map((note) => `e2e ${SCENARIO_NAME}: ${note}\n`).join(""));

  if (failures.length === EMPTY_LENGTH) {
    stdout.write(`e2e ${SCENARIO_NAME}: passed; artifacts: ${artifactsDirectory}\n`);
  } else {
    fail(`${failures.join("\n")}\ntrace tail:\n${tailLines(run.trace)}`);
  }
};

const runWithServer = async (server: Server, baseDirectory: string, rig: Rig): Promise<void> => {
  const pairingUrl = await waitForPairingUrl(server);

  if (pairingUrl === null) {
    fail(
      `the T3 server ${server.state.hasEnded ? "ended" : `was not ready within ${String(SERVER_TIMEOUT_MS)} ms`} before it printed a pairing URL\n${serverLogPath}:\n${tailLines(readServerLog())}`,
    );

    return;
  }

  rmSync(screenshotPath, { force: true });
  const link = buildPairingLink(pairingUrl);
  const bus = { DBUS_SESSION_BUS_ADDRESS: `unix:path=${path.join(baseDirectory, "bus")}` };
  reportRun(
    await runFixtureWindow({
      bundle: bundlePath,
      buttonName: MAIN_SCREEN_BUTTON_NAME,
      drive: (read, display) =>
        driveSidebar(read, { ...display, artifacts: artifactsDirectory }, async (session) => {
          await exerciseSidebar(session, screenshotPath);
          await seedThreads(baseDirectory, runT3);
          await exerciseThreads(session);
          await exerciseCodeFence(session, baseDirectory, runT3);
          await exerciseComposer(session);
          await exerciseActions(session);
          await exerciseReview(session, { baseDirectory, environment: { ...env, ...bus }, goldensDirectory, runT3 });
        }),
      rig,
      scenario: { env: bus, name: SCENARIO_NAME, windowFlags: ["--no-decorations", link] },
      screenshotPath: path.join(artifactsDirectory, "restored.png"),
    }),
  );
};

const runAgainstServer = async (rig: Rig): Promise<void> => {
  const baseDirectory = mkdtempSync(path.join(tmpdir(), "rnl-t3code-server-"));

  try {
    const server = startServer(baseDirectory);

    try {
      await withSessionBus(baseDirectory, () => runWithServer(server, baseDirectory, rig));
    } finally {
      await stopServer(server);
    }
  } finally {
    rmSync(baseDirectory, { force: true, recursive: true });
  }
};

const runOnOwnCheckout = async (rig: Rig): Promise<void> => {
  const variantFailure =
    variantsDirectories
      .map((directory) => installVariants(directory, mobileRoot))
      .find((failure) => failure !== null) ?? null;
  const overlayFailure = variantFailure === null ? installOverlays(repositoryRoot, overlayDirectory, checkout) : null;

  if (variantFailure !== null) {
    fail(variantFailure);
  } else if (overlayFailure !== null) {
    fail(`the overlay packages could not be packed and added to T3 Code\n${tailLines(overlayFailure)}`);
  } else if (buildBundle()) {
    await embedExpoAppAssets(mobileRoot, path.join(path.dirname(bundlePath), "assets"));
    await runAgainstServer(rig);
  } else {
    fail("Metro could not bundle T3 Code");
  }
};

const compositorPath = findExecutable("cage");
const lavapipeIcdPath = findLavapipeIcd();
const unavailable = describeUnavailable(compositorPath, lavapipeIcdPath);

if (compositorPath === null || lavapipeIcdPath === null || unavailable.length > EMPTY_LENGTH) {
  stderr.write(unavailable.map((reason) => `${reason}\n`).join(""));
  process.exitCode = UNAVAILABLE_EXIT_STATUS;
} else {
  mkdirSync(artifactsDirectory, { recursive: true });
  mkdirSync(fixtureDirectory, { recursive: true });
  const foreignCheckout = describeForeignCheckout(checkout, fixtureDirectory);
  if (foreignCheckout === null) {
    await runOnOwnCheckout({ compositorPath, lavapipeIcdPath });
  } else {
    fail(foreignCheckout);
  }
}
