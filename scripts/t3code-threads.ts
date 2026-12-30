import { COMPACT_WIDTH, bounds } from "./e2e/t3code-header.ts";
import { DEFAULT_WIDTH, NARROW_WIDTH, read, resize, retry } from "./t3code-header.ts";
import { OLDEST_TITLE, checkThreads } from "./e2e/t3code-threads.ts";
import type { ElementBounds } from "./e2e/t3code-header.ts";
import type { Session } from "./t3code-header.ts";
import { strict as assert } from "node:assert";
import { setTimeout as delay } from "node:timers/promises";
import path from "node:path";

const REPLY = "first fixture turn complete";
/** Long enough for the threads started last to finish their replayed turns. */
const TIMEOUT_MS = 60_000;
/** Longer than a layout or a wheel scroll takes to come to rest. */
const SETTLE_MS = 1000;

/** Waits until the window stops changing and passes `check`, then captures it. */
const checkWindow = async <Result>(
  session: Session,
  name: string,
  check: (elements: readonly ElementBounds[]) => Result,
): Promise<Result> => {
  const result = await retry(async () => {
    const { roots } = await read(session, "DumpVisualTree");
    await delay(SETTLE_MS);
    const later = await read(session, "DumpVisualTree");
    assert.deepEqual(later["roots"], roots, "The window is still changing");

    return check(bounds(roots));
  }, TIMEOUT_MS);
  await read(session, "TakeScreenshot", path.join(session.artifacts, `threads-${name}.png`));

  return result;
};

const checkWidth = (session: Session, windowWidth: string, width: number): Promise<ReturnType<typeof checkThreads>> => {
  resize(session, windowWidth);

  return checkWindow(session, windowWidth, (elements) => checkThreads(elements, width));
};

/** Scrolls the sidebar past its end in one direction, then opens the thread drawn at `height`. */
const openThread = (session: Session, direction: string, [title, height]: [string, number]): Promise<void> => {
  const point = `150 ${String(height)}`;
  session.input.send([`move ${point}`, `wheel ${direction} 100`, `sleep ${String(SETTLE_MS)}`, `click ${point}`]);

  return checkWindow(session, `opened-${direction}`, (elements) => {
    const detail = new Set(elements.filter(({ left }) => left > DEFAULT_WIDTH).map(({ label }) => label));
    assert.ok(detail.has(title) && detail.has(REPLY), `"${title}" is not open`);
  });
};

const exerciseThreads = async (session: Session): Promise<void> => {
  await checkWidth(session, "1280", DEFAULT_WIDTH);
  await checkWidth(session, "800", NARROW_WIDTH);
  await checkWidth(session, "500", COMPACT_WIDTH);
  const { first, firstY, oldestY } = await checkWidth(session, "1280", DEFAULT_WIDTH);
  await openThread(session, "down", [OLDEST_TITLE, oldestY]);
  await openThread(session, "up", [first, firstY]);
};

export { exerciseThreads };
