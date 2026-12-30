import { COMPACT_WIDTH, checkHeaderBounds, unique } from "./t3code-header.ts";
import type { ElementBounds } from "./t3code-header.ts";
import { strict as assert } from "node:assert";
import { execFileSync } from "node:child_process";
import { mkdirSync } from "node:fs";
import path from "node:path";

const HALF = 0.5;
const FIRST = 0;
/** The sidebar's own margin and its divider. */
const LIST_MARGIN = 5;
const NEXT = 1;
const THREAD_COUNT = 16;

/** Started first, so the list, newest first, ends with it. */
const OLDEST_TITLE = "Offline queue: replay every message that was sent before the environment reconnected";
const TITLES: readonly string[] = Array.from({ length: THREAD_COUNT }, (_thread, index) =>
  index === FIRST
    ? OLDEST_TITLE
    : `Offline queue, part ${String(index)}: keep a long title inside its column at any width`,
);

/** Adds two projects and the threads of `TITLES` to the server on `baseDirectory`, which holds everything it writes. */
const seedThreads = async (
  baseDirectory: string,
  runT3: (cliArguments: readonly string[]) => Promise<void>,
): Promise<void> => {
  const projects = ["Alpha", "Beta"].map((name) => path.join(baseDirectory, "projects", name));

  for (const project of projects) {
    mkdirSync(project, { recursive: true });
    execFileSync("git", ["init", "--quiet", project]);
    await runT3(["project", "add", project, "--base-dir", baseDirectory]);
  }
  for (const [index, title] of TITLES.entries()) {
    const project = String(projects[index % projects.length]);
    const start = ["thread", "start", project, "Continue", "--title", title, "--base-dir", baseDirectory];
    const replay = ["--provider", "devReplay", "--model", "multi-turn"];
    await runT3([...start, ...replay, ...(title === OLDEST_TITLE ? ["--wait"] : [])]);
  }
};

const middle = ({ bottom, top }: ElementBounds): number => (top + bottom) * HALF;

const isInside = (inner: ElementBounds, outer: ElementBounds): boolean =>
  inner.left >= outer.left && inner.right <= outer.right && inner.top >= outer.top && inner.bottom <= outer.bottom;

const checkRow = (elements: readonly ElementBounds[], title: string): ElementBounds => {
  const row = unique(elements, `${title}, Done`);
  const text = unique(elements, title);
  const status = elements.find((element) => element.label === "Done" && isInside(element, row));
  assert.ok(isInside(text, row), `${title} leaves its row`);
  assert.ok(status && text.right <= status.left, `${title} covers its status`);

  return row;
};

/** The scroll view around `row`, as wide as its column, and its content: both precede the row in tree order. */
const findList = (
  elements: readonly ElementBounds[],
  row: ElementBounds,
  width: number,
): readonly [ElementBounds, ElementBounds] => {
  const before = elements.slice(FIRST, elements.indexOf(row));
  const list = before.findLast(({ component }) => component === "ScrollView");
  const content = list && before[before.indexOf(list) + NEXT];
  assert.ok(list && content, "The threads are not in a list");
  assert.ok(list.right <= width && list.right >= width - LIST_MARGIN, "The list does not fill its column");

  return [list, content];
};

/** Where the lowest control of the header ends; the compact one shows only its title. */
const checkControls = (elements: readonly ElementBounds[], width: number): number => {
  const controls = width === COMPACT_WIDTH ? [] : ["Filter threads", "Open settings"];
  const header = ["T3 Code, Threads", ...controls].map((name) => unique(elements, name));
  for (const item of header) {
    checkHeaderBounds(item, width);
  }

  return Math.max(...header.map(({ bottom }) => bottom));
};

/**
 * Checks every seeded row in a sidebar or compact window `width` wide. Answers the first thread and where to click it
 * in the unscrolled list, and where to click the oldest once the list is at its end: the frames ignore the scroll.
 */
const checkThreads = (
  elements: readonly ElementBounds[],
  width: number,
): { first: string; firstY: number; oldestY: number } => {
  const headerBottom = checkControls(elements, width);
  const rows = TITLES.map((title) => checkRow(elements, title));
  const [oldest] = rows;
  const [first] = rows.toSorted((one, other) => one.top - other.top);
  assert.ok(first && oldest);
  const [list, content] = findList(elements, oldest, width);
  assert.ok(first.top >= headerBottom, "The first row is under the header");
  assert.ok(first.left >= list.left && first.right <= list.right, "A row leaves the list");
  assert.ok(oldest.top >= list.bottom, "The oldest thread needs no scrolling");

  return {
    first: String(TITLES[rows.indexOf(first)]),
    firstY: middle(first),
    oldestY: middle(oldest) - (content.bottom - list.bottom),
  };
};

export { OLDEST_TITLE, TITLES, checkThreads, seedThreads };
