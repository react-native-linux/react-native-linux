import { describe, expect, it } from "vitest";
import { checkSidebar } from "./t3code-header.ts";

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
const glyph = { componentName: "RNSVGSvgView", frame: { height: 34, width: 34, [LEFT]: 524, [TOP]: 265 } };
const heading = { frame: { height: 28, width: 157, [LEFT]: 462, [TOP]: 309 }, text: "Select a thread" };
const tree = (...children: readonly unknown[]): unknown[] => [
  { children, frame: { height: 720, width: WINDOW_WIDTH, [LEFT]: 0, [TOP]: 0 } },
];

const detail = { frame: { height: 720, width: 520, [LEFT]: SIDEBAR_WIDTH, [TOP]: 0 } };
const workspace = (...children: readonly unknown[]): unknown[] => tree(...children, detail, glyph, heading);

describe("the paired T3 Code sidebar", () => {
  it("measures nested actions and list content in window coordinates", () => {
    expect(() => checkSidebar(workspace(title, actions, list), SIDEBAR_WIDTH)).not.toThrow();
  });

  it.each([
    [null],
    [[null, {}]],
    [tree(title, actions)],
    [tree(title, actions, list, glyph, heading)],
    [tree(title, actions, list, detail, heading)],
    [tree(title, actions, list, detail, { ...glyph, frame: heading.frame }, heading)],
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
