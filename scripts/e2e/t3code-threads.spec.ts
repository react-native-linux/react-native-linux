import { OLDEST_TITLE, TITLES, checkThreads, seedThreads } from "./t3code-threads.ts";
import { afterAll, describe, expect, it } from "vitest";
import { existsSync, mkdtempSync, rmSync } from "node:fs";
import type { ElementBounds } from "./t3code-header.ts";
import path from "node:path";
import { tmpdir } from "node:os";

const WIDTH = 280;
const COMPACT_WIDTH = 500;
const LIST_TOP = 64;
const LIST_BOTTOM = 720;
const ROW_HEIGHT = 84;
const HALF_ROW = 42;
const CONTENT_BOTTOM = LIST_TOP + TITLES.length * ROW_HEIGHT;
const [NEWEST_TITLE = "", SECOND_TITLE = ""] = TITLES.toReversed();

type Edges = Omit<ElementBounds, "component" | "label">;

const element = (label: string, edges: Edges, component = "View"): ElementBounds => ({ component, label, ...edges });

/** The sidebar T3 Code draws, newest thread first, with `changes` made to the elements they name. */
const sidebar = (changes: Readonly<Record<string, Partial<ElementBounds>>> = {}): ElementBounds[] =>
  [
    element("T3 Code, Threads", { bottom: 46, left: 16, right: 139, top: 19 }),
    element("Filter threads", { bottom: 53, left: 195, right: 237, top: 11 }),
    element("Open settings", { bottom: 53, left: 237, right: 279, top: 11 }),
    element("list", { bottom: LIST_BOTTOM, left: 4, right: 275, top: LIST_TOP }, "ScrollView"),
    element("content", { bottom: CONTENT_BOTTOM, left: 4, right: 275, top: LIST_TOP }),
    ...TITLES.toReversed().flatMap((title, index) => {
      const top = LIST_TOP + index * ROW_HEIGHT;

      return [
        element(`${title}, Done`, { bottom: top + ROW_HEIGHT, left: 4, right: 275, top }),
        element(title, { bottom: top + HALF_ROW, left: 43, right: 207, top }),
        element("Done", { bottom: top + HALF_ROW, left: 215, right: 263, top }),
      ];
    }),
  ].map((item) => ({ ...item, ...changes[String(item.label)] }));

describe("checkThreads", () => {
  it("answers the first thread and where to click it and, at the end of the list, the oldest", () => {
    const expected = { first: NEWEST_TITLE, firstY: LIST_TOP + HALF_ROW, oldestY: LIST_BOTTOM - HALF_ROW };
    const compact = sidebar({ list: { right: COMPACT_WIDTH } }).filter(
      ({ label }) => label !== "Filter threads" && label !== "Open settings",
    );

    expect(checkThreads(sidebar(), WIDTH)).toEqual(expected);
    expect(checkThreads(compact, COMPACT_WIDTH)).toEqual(expected);
  });

  it.each([
    ["leaves its row", { [NEWEST_TITLE]: { bottom: 200 } }],
    ["covers its status", { [NEWEST_TITLE]: { right: 220 } }],
    ["not in a list", { list: { component: "View" } }],
    ["under the header", { [`${NEWEST_TITLE}, Done`]: { top: 60 } }],
    ["leaves the list", { list: { left: 5 } }],
    ["leaves the list", { [`${SECOND_TITLE}, Done`]: { right: 276 } }],
    ["fill its column", { list: { left: 6 } }],
    ["fill its column", { list: { right: 274 } }],
    ["needs no scrolling", { list: { bottom: CONTENT_BOTTOM } }],
    ["Expected one", { [`${OLDEST_TITLE}, Done`]: { label: `${OLDEST_TITLE}, Working` } }],
    ["Expected one", { "Open settings": { label: null } }],
  ])("fails when something %s (%#)", (message, changes) => {
    expect(() => checkThreads(sidebar(changes), WIDTH)).toThrow(message);
  });
});

describe("seedThreads", () => {
  const directory = mkdtempSync(path.join(tmpdir(), "rnl-t3code-threads-"));

  afterAll(() => rmSync(directory, { force: true, recursive: true }));

  it("adds two projects inside the server's directory and waits only for the oldest thread's reply", async () => {
    const calls: (readonly string[])[] = [];
    await seedThreads(directory, async (cliArguments) => {
      calls.push(cliArguments);
      await Promise.resolve();
    });
    const projects = ["Alpha", "Beta"].map((name) => path.join(directory, "projects", name));

    expect(projects.every((project) => existsSync(path.join(project, ".git")))).toBe(true);
    expect(calls.every((call) => call.join(" ").includes(`--base-dir ${directory}`))).toBe(true);
    expect(calls.flat().filter((argument) => TITLES.includes(argument))).toEqual(TITLES);
    expect(calls.filter((call) => call.includes("--wait")).map((call) => call.includes(OLDEST_TITLE))).toEqual([true]);
  });
});
