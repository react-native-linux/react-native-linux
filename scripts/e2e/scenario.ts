import {
  isRecord,
  readCoordinate,
  readObject,
  readOptionalBoolean,
  readOptionalString,
  readOptionalStringArray,
  readOptionalStringRecord,
  readPositiveInteger,
  readPositiveNumber,
  readString,
  readStringArray,
} from "./fields.ts";
import type { Crop } from "./screenshot.ts";
import type { FrameBudget } from "./frame-budget.ts";
import path from "node:path";
import { readAccessibilityChanges } from "./accessibility-changes.ts";
import { readFastRefresh } from "./fast-refresh.ts";
import { readFrameBudget } from "./frame-budget.ts";

const DEFAULT_FRAME_COUNT = 600;
const FRAME_LOG_FILE_NAME = "frames.jsonl";
const SCREENSHOT_FILE_NAME = "screenshot.png";
const TRACE_FILE_NAME = "trace.log";
const PARENT_DIRECTORY = "..";

/**
 * `golden` is a file name under `packages/core/e2e/goldens`. A golden that does not exist yet is a skip with a note
 * rather than a failure, because the picture has to be blessed from a CI artifact before it can be compared. `crop`,
 * when set, narrows the captured screenshot to a rectangle before comparing it against the golden, so an unrelated
 * change elsewhere on the page does not invalidate it. The golden is stored already cropped to that same rectangle —
 * addressing the rectangle by a node's `testID` instead needs #216's tree dump and is out of scope here, so the
 * scenario names it directly.
 */
interface ScreenshotComparison {
  readonly crop: Crop | null;
  readonly golden: string;
  readonly maxDifferentPixels: number;
}

/**
 * What the automation channel (#214) proves about a scenario, and the flag that opens it: a scenario without an
 * `automation` block runs a window that never listens. `listErrorsMustBeEmpty` is `verifyNoErrorLogs`, asked of the
 * runtime instead of grepped from the trace. `visualTreeSnapshot` and `accessibilityTreeSnapshot` name files under the
 * package's `e2e/goldens`/`e2e/snapshots` the committed and accessibility trees must match. `markTestPassed` requires
 * the bundle to have called `globalThis.__rnlMarkTestPassed()`. `accessibilityChanges` names the
 * `accessibilityState`/`accessibilityValue` changes (#264) `ListAccessibilityChanges` must have recorded by the time
 * the channel is asked. `rendererRung` is the renderer ladder rung (#368) `DescribeRenderer` must answer.
 */
interface ScenarioAutomation {
  readonly accessibilityChanges: ReturnType<typeof readAccessibilityChanges>;
  readonly accessibilityTreeSnapshot: string | null;
  readonly listErrorsMustBeEmpty: boolean;
  readonly markTestPassed: boolean;
  readonly rendererRung: string | null;
  readonly visualTreeSnapshot: string | null;
}

interface Scenario {
  /** Lets a scenario that knowingly logs an error, such as a negative control, skip the #233 error gate. */
  readonly allowErrors: boolean;
  readonly automation: ScenarioAutomation | null;
  /** A file name under `packages/core/test-bundles`. */
  readonly bundle: string;
  /** Trace substrings the run has to produce, in this order. */
  readonly expect: readonly string[];
  /**
   * #696: `bundle` is served as a `dev=true` bundle by Metro, as a `fastRefresh` scenario's is, with no edit; the
   * window reads the package's assets from `--assets`.
   */
  readonly devServer: boolean;
  /** #647: variables set in the window's environment, such as a `LANG` the bundle's locale follows. */
  readonly env: Readonly<Record<string, string>>;
  /** A negative control: the scenario passes only if grading it produces at least one failure. */
  readonly expectFailure: boolean;
  /** `rnl_inject`'s exit status 1 is accepted once the trace also carries this substring; `null` never accepts it. */
  readonly expectsExitAfter: string | null;
  /**
   * #81: when set, `bundle` is an entry under `packages/test-harness` served as a `dev=true` bundle by a watching
   * Metro, and the driver makes this edit once the window is ready. See `FastRefreshEdit`.
   */
  readonly fastRefresh: ReturnType<typeof readFastRefresh>;
  /**
   * #806: the scenario mounts a library the test harness installs, so `rnl_window` has to be configured with the
   * harness's autolinking (`scripts/autolink-harness.ts`); e2e.ts refuses to run it on a window that was not.
   */
  readonly harnessAutolinking: boolean;
  /** How long `rnl_window` runs before it captures its screenshot and exits. */
  readonly frames: number;
  readonly frameBudget: FrameBudget | null;
  /**
   * The e2e half of #345: requires the run's frame log to carry a journal record naming the presented frame that
   * answered the injected input. `false` — the default — asks nothing, so only scenarios whose point is the
   * input-to-frame trace pay for it.
   */
  readonly inputTrace: boolean;
  /** Passes `--inject-protocol-error` (#331): proves a real dispatch failure is reported structured, not grepped. */
  readonly injectProtocolError: boolean;
  /**
   * #703: requires the run's frame log to carry a span of at least this many milliseconds between two consecutive
   * `wp_presentation` frames, which is how a scenario says an idle visible window stops presenting. `null` asks nothing.
   */
  readonly minIdleGapMs: number | null;
  /** #711: how many times the idle window may go to sleep, so a loop that polls for work fails. `null` asks nothing. */
  readonly maxIdleWaits: number | null;
  readonly name: string;
  /**
   * #274: a private session bus at `$XDG_RUNTIME_DIR/bus`, where the window's sd-bus looks, with
   * `rnl_fake_notifications` owning `org.freedesktop.Notifications` and clicking every notification it shows. Its
   * lines join the trace after the window's, as one block. See `withFakeService` in scripts/headless-compositor.ts.
   */
  readonly notificationDaemon: boolean;
  /** #650: as `notificationDaemon`, with `rnl_fake_portal` owning `org.freedesktop.portal.Desktop` instead. */
  readonly filePortal: boolean;
  /** #770: requires the frame log's fallback interval to grow while the window is suspended and shrink after it. */
  readonly occludedFallback: boolean;
  /**
   * #20: the headless output's refresh rate in Hz, set before the window connects; `null` keeps cage's 60 Hz. See
   * `resolveCompositorChild` in drive.ts.
   */
  readonly outputRefreshHz: number | null;
  /** The trace line that means the bundle has committed and input can start. */
  readonly ready: string;
  /** Trace substrings the run must never produce, checked regardless of `allowErrors`/`expectFailure`. */
  readonly reject: readonly string[];
  readonly screenshot: ScreenshotComparison | null;
  /** `rnl_inject` script lines. */
  readonly steps: readonly string[];
  /**
   * #76: runs the window under `WAYLAND_DEBUG=client` and requires every `[rnl-teardown]` line a reload prints to
   * find the same retained GPU resources and the same live Wayland objects. See `describeReloadCounterFailures`.
   */
  readonly steadyAcrossReloads: boolean;
  /** Extra `rnl_window` flags. `resolveWindowFlags` in drive.ts turns omission, `[]` and a list into three cases. */
  readonly windowFlags: readonly string[] | undefined;
}

interface ArtifactPaths {
  readonly directory: string;
  readonly frameLogPath: string;
  readonly screenshotPath: string;
  readonly tracePath: string;
}

const readFrameCount = (record: Record<string, unknown>, sourceName: string): number => {
  if (!("frames" in record)) {
    return DEFAULT_FRAME_COUNT;
  }

  return readPositiveInteger(record["frames"], "frames", sourceName);
};

const readCrop = (comparison: Record<string, unknown>, sourceName: string): Crop | null => {
  if (!("crop" in comparison)) {
    return null;
  }

  const crop = readObject(comparison["crop"], "screenshot.crop", sourceName);

  return {
    height: readPositiveInteger(crop["height"], "screenshot.crop.height", sourceName),
    left: readCoordinate(crop["left"], "screenshot.crop.left", sourceName),
    top: readCoordinate(crop["top"], "screenshot.crop.top", sourceName),
    width: readPositiveInteger(crop["width"], "screenshot.crop.width", sourceName),
  };
};

const readScreenshotComparison = (record: Record<string, unknown>, sourceName: string): ScreenshotComparison | null => {
  if (!("screenshot" in record)) {
    return null;
  }

  const comparison = readObject(record["screenshot"], "screenshot", sourceName);

  return {
    crop: readCrop(comparison, sourceName),
    golden: readString(comparison["golden"], "screenshot.golden", sourceName),
    maxDifferentPixels: readPositiveInteger(
      comparison["maxDifferentPixels"],
      "screenshot.maxDifferentPixels",
      sourceName,
    ),
  };
};

/**
 * A file name under the package's `e2e/goldens`, and only that: an absolute path or a `..` segment would let a
 * scenario read and report a file from anywhere on the machine. Both tree snapshots are read through here, so
 * both are held to it.
 */
const readSnapshotName = (automation: Record<string, unknown>, field: string, sourceName: string): string | null => {
  if (!(field in automation)) {
    return null;
  }

  const name = readString(automation[field], `automation.${field}`, sourceName);

  if (path.isAbsolute(name) || name.split(path.sep).includes(PARENT_DIRECTORY)) {
    throw new Error(`${sourceName}: "automation.${field}" must be a relative path inside the goldens directory`);
  }

  return name;
};

/**
 * The scenario's own directory under `build/e2e-bundles`, which a Metro build empties first: one path segment, so no
 * name can make that cleanup reach outside it.
 */
const readScenarioName = (value: unknown, sourceName: string): string => {
  const name = readString(value, "name", sourceName);

  if (name === "." || name === PARENT_DIRECTORY || name !== path.basename(name)) {
    throw new Error(`${sourceName}: "name" must be a single path segment`);
  }

  return name;
};

const readAutomation = (record: Record<string, unknown>, sourceName: string): ScenarioAutomation | null => {
  if (!("automation" in record)) {
    return null;
  }

  const automation = readObject(record["automation"], "automation", sourceName);

  return {
    accessibilityChanges: readAccessibilityChanges(automation, sourceName),
    accessibilityTreeSnapshot: readSnapshotName(automation, "accessibilityTreeSnapshot", sourceName),
    listErrorsMustBeEmpty: readOptionalBoolean(automation, "listErrorsMustBeEmpty", sourceName),
    markTestPassed: readOptionalBoolean(automation, "markTestPassed", sourceName),
    rendererRung: readOptionalString(automation, "rendererRung", sourceName),
    visualTreeSnapshot: readSnapshotName(automation, "visualTreeSnapshot", sourceName),
  };
};

const parseScenario = (value: unknown, sourceName: string): Scenario => {
  if (!isRecord(value)) {
    throw new Error(`${sourceName}: a scenario must be a JSON object`);
  }

  return {
    allowErrors: readOptionalBoolean(value, "allowErrors", sourceName),
    automation: readAutomation(value, sourceName),
    bundle: readString(value["bundle"], "bundle", sourceName),
    devServer: readOptionalBoolean(value, "devServer", sourceName),
    env: readOptionalStringRecord(value, "env", sourceName),
    expect: readStringArray(value["expect"], "expect", sourceName),
    expectFailure: readOptionalBoolean(value, "expectFailure", sourceName),
    expectsExitAfter: readOptionalString(value, "expectsExitAfter", sourceName),
    fastRefresh: readFastRefresh(value, sourceName),
    filePortal: readOptionalBoolean(value, "filePortal", sourceName),
    frameBudget: readFrameBudget(value, sourceName),
    frames: readFrameCount(value, sourceName),
    harnessAutolinking: readOptionalBoolean(value, "harnessAutolinking", sourceName),
    injectProtocolError: readOptionalBoolean(value, "injectProtocolError", sourceName),
    inputTrace: readOptionalBoolean(value, "inputTrace", sourceName),
    maxIdleWaits:
      "maxIdleWaits" in value ? readPositiveInteger(value["maxIdleWaits"], "maxIdleWaits", sourceName) : null,
    minIdleGapMs:
      "minIdleGapMs" in value ? readPositiveNumber(value["minIdleGapMs"], "minIdleGapMs", sourceName) : null,
    name: readScenarioName(value["name"], sourceName),
    notificationDaemon: readOptionalBoolean(value, "notificationDaemon", sourceName),
    occludedFallback: readOptionalBoolean(value, "occludedFallback", sourceName),
    outputRefreshHz:
      "outputRefreshHz" in value ? readPositiveInteger(value["outputRefreshHz"], "outputRefreshHz", sourceName) : null,
    ready: readString(value["ready"], "ready", sourceName),
    reject: readOptionalStringArray(value, "reject", sourceName) ?? [],
    screenshot: readScreenshotComparison(value, sourceName),
    steadyAcrossReloads: readOptionalBoolean(value, "steadyAcrossReloads", sourceName),
    steps: readStringArray(value["steps"], "steps", sourceName),
    windowFlags: readOptionalStringArray(value, "windowFlags", sourceName),
  };
};

const formatInjectorScript = (steps: readonly string[]): string => `${steps.join("\n")}\n`;

const resolveArtifactPaths = (artifactsRoot: string, scenarioName: string): ArtifactPaths => {
  const directory = path.join(artifactsRoot, scenarioName);

  return {
    directory,
    frameLogPath: path.join(directory, FRAME_LOG_FILE_NAME),
    screenshotPath: path.join(directory, SCREENSHOT_FILE_NAME),
    tracePath: path.join(directory, TRACE_FILE_NAME),
  };
};

export { describeTraceFailures, resolveExpectedOutcome } from "./trace-grading.ts";
export { describeMissingHarnessAutolinking } from "./harness-autolinking.ts";
export { applyFastRefreshEdit, gradeEditToVisible } from "./fast-refresh.ts";
export { formatInjectorScript, parseScenario, resolveArtifactPaths };
export type { Scenario, ScenarioAutomation };
