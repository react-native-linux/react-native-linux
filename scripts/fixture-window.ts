import { attachTrace, startCompositor, stopCompositor, waitForSocketName } from "./e2e-processes.ts";
import { describeStartupTimings, waitForMainScreen } from "./e2e/t3code-startup.ts";
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import type { WindowRun } from "./e2e/t3code.ts";
import path from "node:path";
import { stdout } from "node:process";
import { tmpdir } from "node:os";
import { waitUntil } from "./e2e/discovery.ts";

const EXIT_TIMEOUT_MS = 60_000;
type Launch = Parameters<typeof startCompositor>[number];
type Rig = Launch["rig"];

interface Fixture {
  readonly bundle: string;
  readonly rig: Rig;
  readonly scenario: Pick<Launch["scenario"], "env" | "name" | "windowFlags">;
  readonly screenshotPath: string;
  readonly buttonName: string;
  readonly drive?: (read: () => string, display: { runtimeDirectory: string; wayland: string }) => Promise<void>;
}

/** Ending the window's input releases `--hold-until-stdin-closes` so it captures the next frame and exits. */
const driveWindow = async (
  fixture: Fixture & { runtimeDirectory: string },
  compositor: ReturnType<typeof startCompositor>,
  trace: { isClosed: boolean; launchedAt: number; text: string },
): Promise<WindowRun> => {
  const { runtimeDirectory } = fixture;
  const read = (): string => trace.text;
  const wayland = await waitForSocketName(runtimeDirectory);
  const startup =
    wayland === null
      ? { lastNames: [], mainScreenMs: null, runningMainMs: null }
      : await waitForMainScreen(
          { buttonName: fixture.buttonName, isClosed: () => trace.isClosed, read },
          trace.launchedAt,
        );
  stdout.write(`e2e ${fixture.scenario.name}: ${describeStartupTimings(startup)}\n`);
  const failure =
    wayland !== null && startup.mainScreenMs !== null
      ? await fixture.drive?.(read, { runtimeDirectory, wayland }).catch(String)
      : null;
  compositor.stdin?.end();
  const isTraceClosed = wayland !== null && (await waitUntil(() => trace.isClosed, EXIT_TIMEOUT_MS));
  return {
    ...startup,
    ...(typeof failure === "string" ? { driverFailure: failure } : {}),
    exitCode: compositor.exitCode,
    hasSocket: wayland !== null,
    isTraceClosed,
    signal: compositor.signalCode,
    trace: trace.text,
  };
};

const runFixtureWindow = async (fixture: Fixture): Promise<WindowRun> => {
  const runtimeDirectory = mkdtempSync(path.join(tmpdir(), `rnl-${fixture.scenario.name}-`));
  try {
    const trace = { isClosed: false, launchedAt: Date.now(), text: "" };
    const compositor = startCompositor({
      bundle: fixture.bundle,
      frameLogPath: path.join(path.dirname(fixture.screenshotPath), "frames.jsonl"),
      rig: fixture.rig,
      runtimeDirectory,
      scenario: {
        ...fixture.scenario,
        automation: true,
        fastRefresh: null,
        frames: 1,
        injectProtocolError: false,
        outputRefreshHz: null,
        steadyAcrossReloads: false,
      },
      screenshotPath: fixture.screenshotPath,
    });
    attachTrace(compositor, trace);
    try {
      return await driveWindow({ ...fixture, runtimeDirectory }, compositor, trace);
    } finally {
      await stopCompositor(compositor);
      writeFileSync(path.join(path.dirname(fixture.screenshotPath), "trace.log"), trace.text);
    }
  } finally {
    rmSync(runtimeDirectory, { force: true, recursive: true });
  }
};

export { runFixtureWindow };
export type { Rig };
