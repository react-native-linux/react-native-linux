import { describe, expect, it } from "vitest";
import { flattenMenu, focusItem, itemKeyId, settle } from "./menuModel.ts";
import type { MenuState } from "./menuModel.ts";

const ROOT = 0;
const SUB = 1;
const ONE_LEVEL = 1;
const TWO_LEVELS = 2;
const RECT = { left: 0, maxHeight: 100, top: 0, width: 220 } as const;
const entries = flattenMenu([
  { id: "first", title: "First" },
  { id: "sub", subactions: [{ id: "child", title: "Child" }], title: "Submenu" },
]);
const open: MenuState = {
  activeId: itemKeyId(ROOT, "sub"),
  path: [
    { key: "root", rect: RECT },
    { key: "sub", rect: RECT },
  ],
  view: { height: 600, width: 800 },
};
const inside: MenuState = { ...open, activeId: itemKeyId(SUB, "sub/child") };

describe("focus on a row with an open submenu", () => {
  it("keeps the submenu of the focused row and closes it for another row", () => {
    expect(focusItem(open, ROOT, "sub")).toBe(open);
    const back = focusItem(inside, ROOT, "sub");
    expect(back.activeId).toBe(itemKeyId(ROOT, "sub"));
    expect(back.path).toHaveLength(TWO_LEVELS);
    expect(focusItem(open, ROOT, "first").path).toHaveLength(ONE_LEVEL);
  });
});

describe("settle", () => {
  it("returns the same state while the open rows are still there", () => {
    expect(settle(entries, inside)).toBe(inside);
  });

  it("closes the menu when no item is left", () => {
    expect(settle([], inside)).toBeNull();
    expect(settle(flattenMenu([], "Header"), inside)).toBeNull();
    expect(settle(entries, { ...inside, path: [] })).toBeNull();
  });

  it("closes a submenu whose parent became disabled", () => {
    const locked = flattenMenu([
      { id: "first", title: "First" },
      { attributes: { disabled: true }, id: "sub", subactions: [{ id: "child", title: "Child" }], title: "Submenu" },
    ]);
    const settled = settle(locked, inside);
    expect(settled?.path).toHaveLength(ONE_LEVEL);
    expect(settled?.activeId).toBe(itemKeyId(ROOT, "first"));
  });

  it("moves off a disabled row to the first enabled row of the deepest level", () => {
    const changed = flattenMenu([
      { id: "first", title: "First" },
      {
        id: "sub",
        subactions: [
          { attributes: { disabled: true }, id: "child", title: "Child" },
          { id: "other", title: "Other" },
        ],
        title: "Submenu",
      },
    ]);
    const settled = settle(changed, inside);
    expect(settled?.activeId).toBe(itemKeyId(SUB, "sub/other"));
    expect(settled?.path).toHaveLength(TWO_LEVELS);
  });

  it("leaves no row active when none is enabled, and stays that way", () => {
    const locked = flattenMenu([{ attributes: { disabled: true }, id: "first", title: "First" }]);
    const idle = settle(locked, { ...open, path: [{ key: "root", rect: RECT }] });
    expect(idle?.activeId).toBeNull();
    expect(idle === null ? null : settle(locked, idle)).toBe(idle);
  });
});

describe("menu keys and submenus", () => {
  it("keeps chrome keys apart from item keys and treats an empty id as missing", () => {
    const keys = flattenMenu(
      [
        { id: "title", title: "Named title" },
        { displayInline: true, id: "g", subactions: [{ id: "", title: "Blank" }], title: "Group" },
        { id: "g:h", title: "Lookalike" },
      ],
      "Menu",
    ).map((entry) => entry.key);
    expect(new Set(keys).size).toBe(keys.length);
    expect(keys).toContain("g/0:Blank");
  });

  it("drops a submenu with only hidden entries and keeps an empty one as a plain item", () => {
    const submenus = flattenMenu([
      { id: "ghost", subactions: [{ attributes: { hidden: true }, title: "Hidden" }], title: "Ghost" },
      { id: "plain", subactions: [], title: "Plain" },
    ]);
    expect(submenus).toMatchObject([{ children: [], key: "plain" }]);
  });
});
