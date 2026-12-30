import { checkCompact, checkSidebar, isInputReady } from "./t3code-header.ts";
import { describe, expect, it } from "vitest";

const SIDEBAR_WIDTH = 280;
const WINDOW_WIDTH = 800;
const HEADER_HEIGHT = 64;
const LEFT = "x";
const TOP = "y";
const TITLE = "T3 Code, Threads";
const FILTER = "Filter threads";
const SETTINGS = "Open settings";
const title = { accessibilityLabel: TITLE, frame: { height: 27, width: 123, [LEFT]: 16, [TOP]: 19 } };
const filter = { accessibilityLabel: FILTER, frame: { height: 42, width: 42, [LEFT]: 0, [TOP]: 0 } };
const settings = { accessibilityLabel: SETTINGS, frame: { height: 42, width: 42, [LEFT]: 42, [TOP]: 0 } };
const actions = { children: [filter, settings], frame: { height: 42, width: 84, [LEFT]: 195, [TOP]: 11 } };
const row = { frame: { height: 30, width: 200, [LEFT]: 8, [TOP]: 6 }, text: "No threads yet" };
const list = { children: [row], frame: { height: 600, width: 271, [LEFT]: 4, [TOP]: HEADER_HEIGHT } };
const tree = (...children: readonly unknown[]): unknown[] => [
  { children, frame: { height: 720, width: WINDOW_WIDTH, [LEFT]: 0, [TOP]: 0 } },
];

const detail = { frame: { height: 720, width: 520, [LEFT]: SIDEBAR_WIDTH, [TOP]: 0 } };
const workspace = (...children: readonly unknown[]): unknown[] => tree(...children, detail);
const compact = (...children: readonly unknown[]): unknown[] => [
  { children, frame: { height: 720, width: 500, [LEFT]: 0, [TOP]: 0 } },
];

describe("the paired T3 Code sidebar", () => {
  it("requires both pointer binding and keyboard focus", () => {
    const pointer = "[rnl-seat] pointer bound";
    const keyboard = "[rnl-focus] keyboard entered";
    expect(isInputReady(pointer)).toBe(false);
    expect(isInputReady(keyboard)).toBe(false);
    expect(isInputReady(`${keyboard}\n${pointer}`)).toBe(true);
  });

  it("measures nested actions and list content in window coordinates", () => {
    expect(() => checkSidebar(workspace(title, actions, list), SIDEBAR_WIDTH)).not.toThrow();
  });

  it("requires the compact window and a visible title inside its header", () => {
    expect(() => checkCompact(compact(title))).not.toThrow();
    expect(() => checkCompact(tree(title))).toThrow();
    expect(() => checkCompact(compact())).toThrow();
    expect(() => checkCompact(compact({ ...title, frame: { ...title.frame, [TOP]: HEADER_HEIGHT } }))).toThrow();
    expect(() => checkCompact(compact({ ...title, frame: { ...title.frame, [LEFT]: 410 } }))).toThrow();
  });

  it.each([
    [null],
    [[null, {}]],
    [tree(title, actions)],
    [tree(title, actions, list)],
    [workspace(title, title, actions, list)],
    [workspace(title, filter, list)],
    [workspace(title, actions, list, { ...row, frame: { height: 30, width: 200, [LEFT]: 8, [TOP]: 4 } })],
    [workspace({ ...title, frame: { height: 27, width: 123, [LEFT]: 0, [TOP]: 0 } }, actions, list)],
    [workspace({ ...title, frame: { height: 27, width: 200, [LEFT]: 16, [TOP]: 19 } }, actions, list)],
    [workspace(title, { ...actions, frame: { height: 42, width: 84, [LEFT]: 200, [TOP]: 11 } }, list)],
    [workspace(title, actions, { ...list, frame: { height: 600, width: 272, [LEFT]: 3, [TOP]: HEADER_HEIGHT } })],
    [workspace(title, actions, { ...list, children: [] })],
    [
      workspace(title, actions, {
        ...list,
        children: [{ ...row, frame: { height: 40, width: 200, [LEFT]: 8, [TOP]: -20 } }],
      }),
    ],
  ])("rejects a missing, duplicated or overlapping sidebar element (%#)", (nodes) => {
    expect(() => checkSidebar(nodes, SIDEBAR_WIDTH)).toThrow();
  });
});
