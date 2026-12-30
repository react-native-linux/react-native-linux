import { describeFrameJournal, parseFrameJournalSummary } from "./e2e/frame-log.ts";
import type { ChildProcessWithoutNullStreams } from "node:child_process";
import { hasPresentedFirstFrame } from "./e2e/window-readiness.ts";
import { readFileSync } from "node:fs";
import { stdout } from "node:process";
import { waitUntil } from "./e2e/wait-until.ts";

const MAX_JOURNALLED_FRAMES = 8;
const NO_FRAMES = 0;
const RENDER_TIMEOUT_MS = 120_000;
const TEXT_INPUT_TRACE = "fresh TextInput: ";

interface AppWindow {
  readonly child: ChildProcessWithoutNullStreams;
  readonly closed: Promise<unknown[]>;
  readonly name: string;
  readonly screenshot: string;
  readonly trace: () => string;
}

const waitForTrace = async (application: AppWindow, line: string): Promise<void> => {
  const ready = (): boolean => hasPresentedFirstFrame(application.trace()) && application.trace().includes(line);

  await waitUntil(() => ready() || application.child.exitCode !== null, RENDER_TIMEOUT_MS);
  if (!ready() || application.child.exitCode !== null) {
    throw new Error(`${application.name} did not reach "${line}":\n${application.trace()}`);
  }
  stdout.write(`${application.name} presented a frame, ${line}\n`);
};

const assertTextInputTrace = (application: AppWindow): void => {
  const trace = application.trace();
  const inputEvents = trace.split("\n").filter((line) => line.includes(TEXT_INPUT_TRACE));
  const expectedEvents = ["focus", "changed a", "changed b", "blur"].map((event) => TEXT_INPUT_TRACE + event);
  if (inputEvents.map((line) => line.slice(line.indexOf(TEXT_INPUT_TRACE))).join("\n") !== expectedEvents.join("\n")) {
    throw new Error(`${application.name} did not complete the TextInput interaction:\n${trace}`);
  }
};

const assertWorkletFrames = (name: string, frameLogPath: string): void => {
  const journal = parseFrameJournalSummary(readFileSync(frameLogPath, "utf8"));
  if (journal === null || journal.frames === NO_FRAMES || journal.frames > MAX_JOURNALLED_FRAMES) {
    throw new Error(`${name} did not record 1–${String(MAX_JOURNALLED_FRAMES)} frames: ${JSON.stringify(journal)}`);
  }
  stdout.write(`${name}: ${describeFrameJournal(journal)}\n`);
};

export { type AppWindow, RENDER_TIMEOUT_MS, TEXT_INPUT_TRACE, assertTextInputTrace, assertWorkletFrames, waitForTrace };
