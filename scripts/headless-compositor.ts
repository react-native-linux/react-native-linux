import { env, pid } from "node:process";
import { existsSync, mkdtempSync, rmSync } from "node:fs";
import { setTimeout as delay } from "node:timers/promises";
import path from "node:path";
import { spawn } from "node:child_process";
import { tmpdir } from "node:os";

const SOCKET_TIMEOUT_MS = 15_000;
const SOCKET_POLL_INTERVAL_MS = 50;
const COMPOSITOR_STOP_GRACE_MS = 250;
const WINDOW_WIDTH = "800";
const WINDOW_HEIGHT = "600";

/** Every variable that could point the client at the developer's own session or driver; dropped, not overwritten. */
const overriddenEnvironmentNames = new Set([
  "DBUS_SESSION_BUS_ADDRESS",
  "DISPLAY",
  "WAYLAND_DISPLAY",
  "VK_DRIVER_FILES",
  "VK_ICD_FILENAMES",
]);

/**
 * Mesa keeps lavapipe's compiled shaders under `XDG_CACHE_HOME`, which every run points at a fresh directory, so
 * without a cache that outlives the run each window compiles them again in its first frames after mount (#704).
 */
const mesaShaderCacheDirectory = path.resolve(import.meta.dirname, "..", "build", "mesa-shader-cache");

/**
 * The window raises every fallback interval to at least one 60 Hz frame while a thermal zone runs hot (#335), so a warm
 * runner would grade different frame timings than a cool one. A headless window reads its zones from this directory,
 * which nothing creates, and so stays nominal (#774); exporting `RNL_THERMAL_ROOT` opts a run into real or fake zones.
 */
const nominalThermalRoot = path.resolve(import.meta.dirname, "..", "build", "no-thermal-zones");

const buildEnvironment = (overrides: Record<string, string>): Record<string, string | undefined> => {
  const inherited = Object.fromEntries(
    Object.entries(env).filter(([variableName]) => !overriddenEnvironmentNames.has(variableName)),
  );

  return {
    RNL_THERMAL_ROOT: nominalThermalRoot,
    ...inherited,
    MESA_SHADER_CACHE_DIR: mesaShaderCacheDirectory,
    ...overrides,
  };
};

interface Compositor {
  readonly process: ReturnType<typeof spawn>;
  readonly readLog: () => string;
}

/** No DRM device, seat or display needed, so this runs unattended in CI; `--no-config` ignores a developer's `weston.ini`. */
const startCompositor = (compositorPath: string, runtimeDirectory: string, socketName: string): Compositor => {
  let log = "";
  const compositor = spawn(
    compositorPath,
    [
      "--backend=headless",
      "--no-config",
      `--socket=${socketName}`,
      `--width=${WINDOW_WIDTH}`,
      `--height=${WINDOW_HEIGHT}`,
      "--idle-time=0",
    ],
    { env: buildEnvironment({ XDG_RUNTIME_DIR: runtimeDirectory }), stdio: ["ignore", "pipe", "pipe"] },
  );

  const recordOutput = (chunk: Buffer): void => {
    log += chunk.toString();
  };

  compositor.stdout?.on("data", recordOutput);
  compositor.stderr?.on("data", recordOutput);
  compositor.on("error", (error: Error) => {
    log += error.message;
  });

  return { process: compositor, readLog: () => log };
};

const waitForCompositorSocket = async (compositor: Compositor, socketPath: string): Promise<void> => {
  const deadline = Date.now() + SOCKET_TIMEOUT_MS;

  while (!existsSync(socketPath)) {
    if (compositor.process.exitCode !== null || Date.now() > deadline) {
      throw new Error(`the compositor never created ${socketPath}:\n${compositor.readLog()}`);
    }

    await delay(SOCKET_POLL_INTERVAL_MS);
  }
};

const stopCompositor = async (compositor: Compositor, runtimeDirectory: string): Promise<void> => {
  compositor.process.kill("SIGTERM");
  await delay(COMPOSITOR_STOP_GRACE_MS);
  compositor.process.kill("SIGKILL");
  rmSync(runtimeDirectory, { force: true, recursive: true });
};

/**
 * A headless compositor in a fresh runtime directory for the length of `render`, stopped whatever it did. A
 * failure inside `render` carries the compositor's own output, which is where a client that never mapped explains
 * itself.
 */
const runUnderCompositor = async (
  compositorPath: string,
  lavapipeIcdPath: string,
  render: (clientEnvironment: Record<string, string | undefined>) => void | Promise<void>,
): Promise<void> => {
  const runtimeDirectory = mkdtempSync(path.join(tmpdir(), "rnl-headless-compositor-"));
  const socketName = `rnl-headless-compositor-${String(pid)}`;
  const compositor = startCompositor(compositorPath, runtimeDirectory, socketName);

  try {
    await waitForCompositorSocket(compositor, path.join(runtimeDirectory, socketName));
    await render(
      buildEnvironment({
        VK_ICD_FILENAMES: lavapipeIcdPath,
        WAYLAND_DISPLAY: socketName,
        XDG_CACHE_HOME: path.join(runtimeDirectory, "cache"),
        XDG_DATA_HOME: path.join(runtimeDirectory, "data"),
        XDG_RUNTIME_DIR: runtimeDirectory,
        XDG_STATE_HOME: path.join(runtimeDirectory, "state"),
      }),
    );
  } catch (error) {
    throw new Error(`${error instanceof Error ? error.message : String(error)}\ncompositor:\n${compositor.readLog()}`, {
      cause: error,
    });
  } finally {
    await stopCompositor(compositor, runtimeDirectory);
  }
};

const FAKE_SERVICE_TIMEOUT_MS = 10_000;
const NO_SERVICES = 0;

/** A stand-in for a desktop service on a private session bus; it prints `[<tag>] ready` once it owns its name. */
interface FakeService {
  readonly binaryPath: string;
  readonly tag: string;
}

const fakeService = (binaryName: string, tag: string): FakeService => ({
  binaryPath: path.resolve(import.meta.dirname, "..", "build", "dev", "bin", binaryName),
  tag,
});

const fakeNotifications = fakeService("rnl_fake_notifications", "fake-notifications");
const fakePortal = fakeService("rnl_fake_portal", "fake-portal");

/** The scenario fields that ask for a fake service. */
interface FakeServiceChoice {
  readonly filePortal: boolean;
  readonly notificationDaemon: boolean;
}

const fakeServiceOf = ({ filePortal, notificationDaemon }: FakeServiceChoice): FakeService | null => {
  if (notificationDaemon) {
    return fakeNotifications;
  }

  return filePortal ? fakePortal : null;
};

/** Why the fake services `scenarios` ask for cannot run here, empty when they can. */
const fakeServiceProblems = (scenarios: readonly FakeServiceChoice[], dbusDaemonPath: string | null): string[] => {
  const services = [...new Set(scenarios.flatMap((scenario) => fakeServiceOf(scenario) ?? []))];
  const missing = services
    .filter(({ binaryPath }) => !existsSync(binaryPath))
    .map(
      ({ binaryPath }) =>
        `${binaryPath} is missing; build it with "cmake --build build/dev --target ${path.basename(binaryPath)}"`,
    );

  if (services.length !== NO_SERVICES && dbusDaemonPath === null) {
    return [...missing, 'a scenario with a fake desktop service needs dbus-daemon on PATH; install "dbus-daemon"'];
  }

  return missing;
};

/**
 * Resolves once `isReady`, and rejects with the spawn error when `child` cannot start, or with `describeTimeout()` when
 * it is not ready within `FAKE_SERVICE_TIMEOUT_MS`.
 */
const awaitReady = async (
  child: ReturnType<typeof spawn>,
  isReady: () => boolean,
  describeTimeout: () => string,
): Promise<void> => {
  const deadline = Date.now() + FAKE_SERVICE_TIMEOUT_MS;
  const startup: { error?: Error } = {};

  child.once("error", (error) => {
    startup.error = error;
  });

  while (!isReady()) {
    if (startup.error instanceof Error) {
      throw startup.error;
    }

    if (Date.now() >= deadline) {
      throw new Error(describeTimeout());
    }

    await delay(SOCKET_POLL_INTERVAL_MS);
  }
};

const spawnSessionBus = (socketPath: string): ReturnType<typeof spawn> =>
  spawn("dbus-daemon", ["--session", "--nofork", "--nopidfile", `--address=unix:path=${socketPath}`], {
    stdio: "ignore",
  });

const spawnFakeService = (
  { binaryPath }: FakeService,
  environment: NodeJS.ProcessEnv,
  output: { text: string },
): ReturnType<typeof spawn> => {
  const daemon = spawn(binaryPath, [], { env: environment, stdio: ["ignore", "pipe", "pipe"] });
  const record = (chunk: Buffer): void => {
    output.text += chunk.toString();
  };

  daemon.stdout.on("data", record);
  daemon.stderr.on("data", record);

  return daemon;
};

const withSessionBus = async <Result>(
  runtimeDirectory: string,
  body: (socketPath: string) => Promise<Result>,
): Promise<Result> => {
  const socketPath = path.join(runtimeDirectory, "bus");
  const bus = spawnSessionBus(socketPath);

  try {
    await awaitReady(
      bus,
      () => existsSync(socketPath),
      () => `dbus-daemon never created ${socketPath}`,
    );
    return await body(socketPath);
  } finally {
    bus.kill();
  }
};

/**
 * #274: runs `body`, with the fake service `scenario` asks for on a private session bus at `<runtimeDirectory>/bus`,
 * which is where a client's sd-bus looks once `buildEnvironment` has dropped `DBUS_SESSION_BUS_ADDRESS`. Rejects when
 * either process fails to start or is not ready in time. The service's lines join `trace` after `body`, as one block:
 * two processes' pipes have no order between them, so a scenario expects its lines after the window's. Both processes
 * are stopped after `body`.
 */
const withFakeService = <Result>(
  scenario: FakeServiceChoice,
  { runtimeDirectory, trace }: { readonly runtimeDirectory: string; readonly trace: { text: string } },
  body: () => Promise<Result>,
): Promise<Result> => {
  const service = fakeServiceOf(scenario);

  if (service === null) {
    return body();
  }

  return withSessionBus(runtimeDirectory, async (socketPath) => {
    const output = { text: "" };
    const environment = buildEnvironment({
      DBUS_SESSION_BUS_ADDRESS: `unix:path=${socketPath}`,
      XDG_RUNTIME_DIR: runtimeDirectory,
    });
    const daemon = spawnFakeService(service, environment, output);
    const ready = `[${service.tag}] ready`;
    try {
      await awaitReady(
        daemon,
        () => output.text.includes(ready),
        () => `${service.binaryPath} never printed "${ready}"; it printed: ${output.text}`,
      );
      return await body();
    } finally {
      daemon.kill();
      trace.text += output.text;
    }
  });
};

export { buildEnvironment, fakeServiceProblems, runUnderCompositor, withFakeService, withSessionBus };
