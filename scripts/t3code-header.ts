import { AssertionError, strict as assert } from "node:assert";
import { checkCompact, checkSidebar, isInputReady } from "./e2e/t3code-header.ts";
import { findAutomationSocketPath, requestAutomation } from "./e2e/automation.ts";
import { flattenAccessibilityNodes, isMainScreenButton } from "./e2e/t3code-startup.ts";
import { setTimeout as delay } from "node:timers/promises";
import { execFileSync } from "node:child_process";
import { isRecord } from "./e2e/fields.ts";
import path from "node:path";
import { startInjector } from "./e2e-processes.ts";
import { waitUntil } from "./e2e/discovery.ts";

const TIMEOUT_MS = 15_000;
const POLL_MS = 100;
const DEFAULT_WIDTH = 380;
const NARROW_WIDTH = 280;

const key = (name: string): string[] => [`key ${name} press`, `key ${name} release`];

type Node = Record<string, unknown>;
type Nodes = ReturnType<typeof flattenAccessibilityNodes>;
interface Session {
  readonly input: ReturnType<typeof startInjector>;
  readonly socket: string;
  readonly artifacts: string;
}

const read = async ({ socket }: Session, command: string, file?: string): Promise<Node> => {
  const request = typeof file === "string" ? { command, path: file } : { command };
  const { result, failure } = await requestAutomation(socket, request, TIMEOUT_MS);
  if (result === null) {
    throw new Error(`${command}: ${String(failure)}`);
  }
  return result;
};

const retry = async <Result>(check: () => Promise<Result>, timeoutMs = TIMEOUT_MS): Promise<Result> => {
  const deadline = Date.now() + timeoutMs;
  for (;;) {
    try {
      return await check();
    } catch (error) {
      if (!(error instanceof AssertionError) || Date.now() >= deadline) {
        throw error;
      }
      await delay(POLL_MS);
    }
  }
};

const waitFor = (session: Session, label: string, condition: (nodes: Nodes) => boolean): Promise<void> =>
  retry(async () => {
    const { nodes } = await read(session, "DumpAccessibilityTree");
    assert.ok(condition(flattenAccessibilityNodes(nodes)), label);
  });

const menuOpen = (nodes: Nodes): boolean =>
  nodes.some(({ name, role }) => name === "All environments" && role === "radio");
const settingsOpen = (nodes: Nodes): boolean =>
  nodes.some(({ name, role }) => name === "Settings" && role === "heading");
const hasTitle = (nodes: Nodes): boolean =>
  nodes.some(({ name, role }) => name === "T3 Code, Threads" && role === "heading");
const workspaceOpen = (nodes: Nodes): boolean => hasTitle(nodes) && nodes.some((node) => isMainScreenButton(node));

const checkLayout = async (session: Session, width: number): Promise<void> => {
  await retry(async () => {
    const { roots } = await read(session, "DumpVisualTree");
    checkSidebar(roots, width);
  });
  await waitFor(
    session,
    "sidebar controls and New thread",
    (nodes) =>
      workspaceOpen(nodes) &&
      nodes.some(({ name, role }) => name === "Filter threads" && role === "button") &&
      nodes.some(({ name, role }) => name === "Open settings" && role === "button"),
  );
};

const checkFilterFocus = async (session: Session): Promise<void> => {
  const { input } = session;
  input.send(["click 311 32"]);
  await waitFor(session, "filter menu", menuOpen);
  await read(session, "TakeScreenshot", path.join(session.artifacts, "filter.png"));
  input.send(["click 600 300"]);
  await waitFor(session, "outside click dismisses filter", (nodes) => !menuOpen(nodes));
  input.send(key("space"));
  await waitFor(session, "focus returned to Filter threads", menuOpen);
};

const checkFilter = async (session: Session): Promise<void> => {
  const { input } = session;
  await checkFilterFocus(session);
  input.send([...key("Tab"), ...key("Return")]);
  await waitFor(
    session,
    "custom filter",
    (nodes) =>
      !menuOpen(nodes) &&
      nodes.some(({ name, state }) => name === "Filter threads" && isRecord(state) && state["selected"] === true),
  );
  input.send(key("space"));
  await waitFor(session, "saved filter", (nodes) =>
    nodes.some(
      ({ name, role, state }) =>
        role === "radio" &&
        name !== "All environments" &&
        name !== "All projects" &&
        isRecord(state) &&
        state["checked"] === "checked",
    ),
  );
  // The app's chords stay out of the screen behind the menu.
  input.send(["key Control_L press", ...key("n"), "key Control_L release", ...key("Escape")]);
  await waitFor(
    session,
    "filter dismissal, with the workspace still behind it",
    (nodes) => !menuOpen(nodes) && workspaceOpen(nodes),
  );
};

const checkSettings = async (session: Session, steps: string[]): Promise<void> => {
  session.input.send(steps);
  await waitFor(
    session,
    `Settings via ${steps.join(" ")}`,
    (nodes) => settingsOpen(nodes) && nodes.some(({ name, role }) => name === "General" && role === "button"),
  );
  session.input.send(key("Escape"));
  await waitFor(session, "return to workspace", (nodes) => !settingsOpen(nodes) && workspaceOpen(nodes));
};

const resize = (session: Session, modeWidth: string): void => {
  for (const mode of [["--off"], ["--on", "--custom-mode", `${modeWidth}x720@60Hz`]]) {
    execFileSync("wlr-randr", ["--output", "HEADLESS-1", ...mode], {
      env: session.input.environment,
      timeout: TIMEOUT_MS,
    });
  }
};

const checkNarrow = async (session: Session): Promise<void> => {
  resize(session, "800");
  await checkLayout(session, NARROW_WIDTH);
  await read(session, "TakeScreenshot", path.join(session.artifacts, "sidebar-280.png"));
  session.input.send(key("space"));
  await waitFor(session, "narrow filter", menuOpen);
  session.input.send(key("Escape"));
  await waitFor(session, "narrow filter dismissal", (nodes) => !menuOpen(nodes) && workspaceOpen(nodes));
  await checkSettings(session, [...key("Tab"), ...key("Return")]);
};

const checkResize = async (session: Session): Promise<void> => {
  await checkNarrow(session);
  resize(session, "500");
  await retry(async () => {
    const { roots } = await read(session, "DumpVisualTree");
    checkCompact(roots);
  });
  await waitFor(
    session,
    "compact title",
    (nodes) => hasTitle(nodes) && !nodes.some(({ name }) => name === "Filter threads" || name === "Open settings"),
  );
  await read(session, "TakeScreenshot", path.join(session.artifacts, "compact.png"));
  resize(session, "1280");
  await checkLayout(session, DEFAULT_WIDTH);
  await checkSettings(session, ["click 355 32"]);
};

const exerciseSidebar = async (session: Session, screenshot: string): Promise<void> => {
  await checkLayout(session, DEFAULT_WIDTH);
  await read(session, "TakeScreenshot", screenshot);
  await checkSettings(session, ["click 355 32"]);
  await checkFilter(session);
  await checkResize(session);
};

const driveSidebar = async (
  readTrace: () => string,
  { artifacts, runtimeDirectory, wayland }: { artifacts: string; runtimeDirectory: string; wayland: string },
  exercise: (session: Session) => Promise<void>,
): Promise<void> => {
  const socket = findAutomationSocketPath(readTrace());
  assert.ok(socket !== null, "Missing T3 automation socket");
  const input = startInjector(runtimeDirectory, wayland);
  let failure: string | null = null;
  try {
    assert.ok(await waitUntil(() => isInputReady(readTrace()), TIMEOUT_MS), "Pointer binding and keyboard focus");
    await exercise({ artifacts, input, socket });
  } finally {
    ({ failure } = await input.finish());
  }
  assert.equal(failure, null);
};

export { DEFAULT_WIDTH, NARROW_WIDTH, driveSidebar, exerciseSidebar, read, resize, retry, waitFor };
export type { Session };
