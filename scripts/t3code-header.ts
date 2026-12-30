import { findAutomationSocketPath, requestAutomation } from "./e2e/automation.ts";
import { strict as assert } from "node:assert";
import { checkSidebar } from "./e2e/t3code-header.ts";
import { setTimeout as delay } from "node:timers/promises";
import { execFileSync } from "node:child_process";
import { isRecord } from "./e2e/fields.ts";
import path from "node:path";
import { startInjector } from "./e2e-processes.ts";

const TIMEOUT_MS = 15_000;
const POLL_MS = 100;
const DEFAULT_WIDTH = 380;
const NARROW_WIDTH = 280;

const key = (name: string): string[] => [`key ${name} press`, `key ${name} release`];

type Node = Record<string, unknown>;
type Injector = ReturnType<typeof startInjector>;
interface Session {
  readonly input: Injector;
  readonly socket: string;
  readonly artifacts: string;
}

const read = async ({ socket }: Session, command: string, file?: string): Promise<Node> => {
  const request = typeof file === "string" ? { command, path: file } : { command };
  const { result, failure } = await requestAutomation(socket, request, TIMEOUT_MS);
  assert.ok(result, String(failure));
  return result;
};

const waitFor = async (session: Session, label: string, condition: (nodes: Node[]) => boolean): Promise<void> => {
  const deadline = Date.now() + TIMEOUT_MS;
  while (Date.now() < deadline) {
    const { nodes } = await read(session, "DumpAccessibilityTree");
    assert.ok(Array.isArray(nodes));
    if (condition(nodes.filter((node) => isRecord(node)))) {
      return;
    }
    await delay(POLL_MS);
  }
  throw new Error(`Timed out waiting for ${label}`);
};

const menuOpen = (nodes: Node[]): boolean =>
  nodes.some(({ name, role }) => name === "All environments" && role === "radio");
const settingsOpen = (nodes: Node[]): boolean =>
  nodes.some(({ name, role }) => name === "Settings" && role === "heading");
const checkLayout = async (session: Session, width: number): Promise<void> => {
  await waitFor(
    session,
    "sidebar controls",
    (nodes) =>
      nodes.some(({ name, role }) => name === "T3 Code, Threads" && role === "heading") &&
      nodes.some(({ name, role }) => name === "Filter threads" && role === "button") &&
      nodes.some(({ name, role }) => name === "Open settings" && role === "button"),
  );
  for (const deadline = Date.now() + TIMEOUT_MS; ;) {
    const { roots } = await read(session, "DumpVisualTree");
    try {
      checkSidebar(roots, width);
      break;
    } catch (error) {
      if (Date.now() > deadline) {
        throw error;
      }
      await delay(POLL_MS);
    }
  }
};

const checkFilter = async (session: Session): Promise<void> => {
  const { input } = session;
  input.send(["click 311 32"]);
  await waitFor(session, "filter menu", menuOpen);
  await read(session, "TakeScreenshot", path.join(session.artifacts, "filter.png"));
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
  input.send(key("Escape"));
  await waitFor(session, "filter dismissal", (nodes) => !menuOpen(nodes));
};

const checkSettings = async (session: Session, steps: string[], capture: string): Promise<void> => {
  session.input.send(steps);
  await waitFor(
    session,
    `Settings via ${steps.join(" ")}`,
    (nodes) => settingsOpen(nodes) && nodes.some(({ name, role }) => name === "General" && role === "button"),
  );
  await read(session, "TakeScreenshot", path.join(session.artifacts, capture));
  session.input.send(key("Escape"));
  await waitFor(session, "return to workspace", (nodes) => !settingsOpen(nodes));
};

const resize = async (session: Session, modeWidth: string, sidebarWidth: number): Promise<void> => {
  for (const mode of [["--off"], ["--on", "--custom-mode", `${modeWidth}x720@60Hz`]]) {
    execFileSync("wlr-randr", ["--output", "HEADLESS-1", ...mode], { env: session.input.environment });
  }
  await checkLayout(session, sidebarWidth);
};

const exerciseSidebar = async (session: Session, screenshot: string): Promise<void> => {
  await checkLayout(session, DEFAULT_WIDTH);
  await read(session, "TakeScreenshot", screenshot);
  await checkSettings(session, ["click 355 32"], "pointer-settings.png");
  await checkFilter(session);
  await resize(session, "800", NARROW_WIDTH);
  await read(session, "TakeScreenshot", path.join(session.artifacts, "sidebar-280.png"));
  await checkSettings(session, [...key("Tab"), ...key("Return")], "keyboard-settings.png");
  await resize(session, "1280", DEFAULT_WIDTH);
  await checkSettings(session, ["click 355 32"], "restored-settings.png");
};

const driveHeader = async (
  trace: string,
  screenshot: string,
  display: { runtimeDirectory: string; wayland: string },
): Promise<void> => {
  const socket = findAutomationSocketPath(trace);
  assert.ok(socket !== null, "Missing T3 automation socket");
  const input = startInjector(display.runtimeDirectory, display.wayland);
  const session = { artifacts: path.dirname(screenshot), input, socket };
  try {
    await exerciseSidebar(session, screenshot);
  } finally {
    const { failure } = await input.finish();
    assert.equal(failure, null);
  }
};

export { driveHeader };
