import type { MenuActionInput, MenuEntry, MenuItemEntry, MenuState } from "./menuModel.ts";
import { describe, expect, it } from "vitest";
import {
  flattenMenu,
  focusItem,
  itemKeyId,
  menuLevels,
  openChild,
  openRoot,
  rowA11y,
  stepKey,
  unsupported,
} from "./menuModel.ts";

const FIRST = 0;
const SECOND = 1;
const THIRD = 2;
const FOURTH = 3;
const FIFTH = 4;
const SIXTH = 5;
const SEVENTH = 6;
const IMAGE_COLOR_NUM = 123;
const VIEW_STD = { height: 600, width: 800 } as const;
const VIEW_TINY = { height: 100, width: 120 } as const;
const VIEW_SMALL = { height: 300, width: 400 } as const;
const VIEW_NARROW = { height: 600, width: 260 } as const;
const ANCHOR_STD = { height: 32, left: 40, top: 80, width: 100 } as const;
const ROW_LEFT = { height: 36, left: 40, top: 120, width: 220 } as const;
const EXPECTED_LEFT_ROOT = { left: 40, maxHeight: 476, top: 116, width: 220 } as const;
const EXPECTED_RIGHT_ROOT = { left: 560, maxHeight: 476, top: 116, width: 220 } as const;
const EXPECTED_FLIPPED_ROOT = { bottom: 84, left: 100, maxHeight: 508, width: 220 } as const;
const EXPECTED_TALL_ROOT = { left: 20, maxHeight: 584, top: 8, width: 220 } as const;
const EXPECTED_TINY_WIDTH = 104;
const EXPECTED_MARGIN = 8;
const EXPECTED_SUB_LEFT = 344;
const EXPECTED_SUB_RECT = { left: 256, maxHeight: 476, top: 116 } as const;

const itemOf = (entries: readonly MenuEntry[], index: number): MenuItemEntry => {
  const entry = entries[index];
  if (entry?.kind !== "item") {
    throw new Error(`Expected item at index ${String(index)}`);
  }
  return entry;
};
const requireState = (state: MenuState | null): MenuState => {
  if (state === null) {
    throw new Error("Expected open menu state");
  }
  return state;
};
const sampleEntries = flattenMenu(
  [
    { id: "a", subtitle: "With subtitle", title: "Alpha" },
    { displayInline: true, id: "sec", subactions: [{ id: "b", title: "Beta" }], title: "Section" },
    { id: "sub", subactions: [{ id: "s1", title: "Sub One" }], title: "More" },
  ],
  "Menu",
);
const navEntries = flattenMenu([
  { id: "first", title: "First" },
  { attributes: { disabled: true }, id: "disabled", title: "Disabled" },
  { id: "sub", subactions: [{ id: "child", title: "Child" }], title: "Submenu" },
]);
const navRoot = requireState(
  openRoot(navEntries, { height: 32, left: 20, top: 20, width: 100 }, { right: false, view: VIEW_STD }),
);

describe("flattenMenu", () => {
  it("adds header, hides hidden items, and expands displayInline sections", () => {
    const actions: readonly MenuActionInput[] = [
      { id: "open", title: "Open" },
      { attributes: { hidden: true }, id: "secret", title: "Secret" },
      {
        displayInline: true,
        id: "group",
        subactions: [
          { id: "pin", title: "Pin" },
          { attributes: { hidden: true }, id: "ghost", title: "Ghost" },
        ],
        title: "Thread",
      },
      { displayInline: true, id: "empty", subactions: [], title: "Empty" },
      { displayInline: true, id: "untitled", subactions: [{ title: "Archive" }], title: "" },
    ];
    const entries = flattenMenu(actions, "Actions");
    expect(entries.map((entry) => entry.kind)).toStrictEqual([
      "header",
      "item",
      "divider",
      "header",
      "item",
      "divider",
      "item",
    ]);
    expect(entries[FIRST]).toMatchObject({ kind: "header", title: "Actions" });
    expect(entries[FOURTH]).toMatchObject({ kind: "header", title: "Thread" });
    expect(itemOf(entries, SEVENTH).key).toBe("untitled/0:Archive");
  });

  it("drops leading/trailing dividers and keeps nested submenus", () => {
    const entries = flattenMenu(
      [
        { displayInline: true, id: "first", subactions: [{ id: "one", title: "One" }], title: "" },
        { id: "more", subactions: [{ id: "nested", title: "Nested" }], title: "More" },
        { displayInline: true, id: "last", subactions: [{ id: "two", title: "Two" }], title: "" },
      ],
      "",
    );
    expect(entries.map((entry) => entry.kind)).toStrictEqual(["item", "divider", "item", "divider", "item"]);
    expect(itemOf(entries, THIRD).children.map((entry) => entry.kind)).toStrictEqual(["item"]);
  });
});

describe("openRoot placement", () => {
  it("places below anchor with exact maxHeight and supports right-anchored alignment", () => {
    const left = requireState(openRoot(sampleEntries, ANCHOR_STD, { right: false, view: VIEW_STD }));
    const right = requireState(
      openRoot(sampleEntries, { height: 32, left: 700, top: 80, width: 80 }, { right: true, view: VIEW_STD }),
    );
    expect(left.path[FIRST]?.rect).toStrictEqual(EXPECTED_LEFT_ROOT);
    expect(right.path[FIRST]?.rect).toStrictEqual(EXPECTED_RIGHT_ROOT);
    expect(left.activeId).toBe(itemKeyId(FIRST, "a"));
  });

  it("flips upward using bottom and exact free space, and overlaps tall anchors", () => {
    const flipped = requireState(
      openRoot(sampleEntries, { height: 32, left: 100, top: 520, width: 120 }, { right: false, view: VIEW_STD }),
    );
    const tall = requireState(
      openRoot(sampleEntries, { height: 560, left: 20, top: 20, width: 120 }, { right: false, view: VIEW_STD }),
    );
    const tiny = requireState(
      openRoot(sampleEntries, { height: 20, left: 10, top: 10, width: 40 }, { right: false, view: VIEW_TINY }),
    );
    expect(flipped.path[FIRST]?.rect).toStrictEqual(EXPECTED_FLIPPED_ROOT);
    expect(tall.path[FIRST]?.rect).toStrictEqual(EXPECTED_TALL_ROOT);
    expect(tiny.path[FIRST]?.rect.width).toBe(EXPECTED_TINY_WIDTH);
    expect(tiny.path[FIRST]?.rect.left).toBe(EXPECTED_MARGIN);
  });

  it("skips empty or all-hidden menus and handles all-disabled menus", () => {
    const disabled = requireState(
      openRoot(flattenMenu([{ attributes: { disabled: true }, id: "off", title: "Off" }]), ANCHOR_STD, {
        right: false,
        view: VIEW_SMALL,
      }),
    );
    expect(disabled.activeId).toBeNull();
    expect(openRoot(flattenMenu([]), ANCHOR_STD, { right: false, view: VIEW_STD })).toBeNull();
    expect(
      openRoot(flattenMenu([{ attributes: { hidden: true }, id: "h", title: "H" }], "Header"), ANCHOR_STD, {
        right: false,
        view: VIEW_STD,
      }),
    ).toBeNull();
  });
});

describe("openChild placement", () => {
  const subItem = itemOf(sampleEntries, SEVENTH);
  const root = requireState(openRoot(sampleEntries, ANCHOR_STD, { right: false, view: VIEW_STD }));

  it("opens from measured row rect, flips left, and distinguishes hover from keyboard", () => {
    const opened = openChild(root, FIRST, { focusFirst: true, item: subItem, rowRect: ROW_LEFT });
    const hovered = openChild(root, FIRST, { focusFirst: false, item: subItem, rowRect: ROW_LEFT });
    const left = openChild(root, FIRST, {
      focusFirst: true,
      item: subItem,
      rowRect: { height: 36, left: 560, top: 120, width: 220 },
    });
    expect(opened.path[SECOND]?.rect).toMatchObject(EXPECTED_SUB_RECT);
    expect(opened.activeId).toBe(itemKeyId(SECOND, "sub/s1"));
    expect(hovered.activeId).toBe(itemKeyId(FIRST, "sub"));
    expect(left.path[SECOND]?.rect.left).toBe(EXPECTED_SUB_LEFT);
  });

  it("clamps narrow viewports and keeps activeId when submenu has no enabled items", () => {
    const narrowRoot = requireState(openRoot(sampleEntries, ANCHOR_STD, { right: false, view: VIEW_NARROW }));
    const narrowLeft = openChild(narrowRoot, FIRST, { focusFirst: true, item: subItem, rowRect: ROW_LEFT });
    const disabledSub: MenuItemEntry = {
      ...subItem,
      children: flattenMenu([{ attributes: { disabled: true }, id: "x", title: "X" }]),
    };
    expect(narrowLeft.path[SECOND]?.rect.left).toBe(EXPECTED_MARGIN);
    expect(openChild(root, FIRST, { focusFirst: true, item: disabledSub, rowRect: ROW_LEFT }).activeId).toBe(
      root.activeId,
    );
  });
});

describe("menuLevels and focusItem", () => {
  it("resolves live actions and truncates vanished levels", () => {
    const opened = openChild(navRoot, FIRST, { focusFirst: true, item: itemOf(navEntries, THIRD), rowRect: ROW_LEFT });
    const updated = flattenMenu([
      { id: "first", state: "on", title: "First" },
      { id: "sub", subactions: [{ id: "child", title: "Updated" }], title: "Submenu" },
    ]);
    const vanished = flattenMenu([{ id: "first", title: "First" }]);
    expect(menuLevels(navEntries, [])).toStrictEqual([]);
    expect(menuLevels([], opened.path)).toStrictEqual([]);
    expect(menuLevels(updated, opened.path)).toHaveLength(THIRD);
    expect(itemOf(menuLevels(updated, opened.path)[SECOND]?.entries ?? [], FIRST).action.title).toBe("Updated");
    expect(menuLevels(vanished, opened.path)).toHaveLength(SECOND);
  });

  it("focusItem updates activeId, closes deeper levels, and returns unchanged when already synced", () => {
    const opened = openChild(navRoot, FIRST, { focusFirst: false, item: itemOf(navEntries, THIRD), rowRect: ROW_LEFT });
    const focused = focusItem(opened, FIRST, "first");
    expect(focused.activeId).toBe(itemKeyId(FIRST, "first"));
    expect(focused.path).toHaveLength(SECOND);
    expect(focusItem(focused, FIRST, "first")).toBe(focused);
  });
});

describe("stepKey", () => {
  it("wraps ArrowDown and ArrowUp while skipping disabled items", () => {
    const rootLevels = menuLevels(navEntries, navRoot.path);
    const down = stepKey(rootLevels, navRoot, { key: "ArrowDown", level: FIRST });
    expect(down.activeId).toBe(itemKeyId(FIRST, "sub"));
    expect(stepKey(rootLevels, down, { key: "ArrowDown", level: FIRST }).activeId).toBe(itemKeyId(FIRST, "first"));
    expect(stepKey(rootLevels, navRoot, { key: "ArrowUp", level: FIRST }).activeId).toBe(itemKeyId(FIRST, "sub"));
    expect(stepKey(rootLevels, { ...navRoot, activeId: null }, { key: "ArrowDown", level: FIRST }).activeId).toBe(
      itemKeyId(FIRST, "first"),
    );
    expect(stepKey(rootLevels, { ...navRoot, activeId: null }, { key: "ArrowUp", level: FIRST }).activeId).toBe(
      itemKeyId(FIRST, "sub"),
    );
  });

  it("closes a submenu with ArrowLeft", () => {
    const entered = openChild(navRoot, FIRST, {
      focusFirst: true,
      item: itemOf(navEntries, THIRD),
      rowRect: ROW_LEFT,
    });
    const subLevels = menuLevels(navEntries, entered.path);
    const closed = stepKey(subLevels, entered, { key: "ArrowLeft", level: SECOND });
    expect(entered.activeId).toBe(itemKeyId(SECOND, "sub/child"));
    expect(closed.path).toHaveLength(SECOND);
    expect(closed.activeId).toBe(itemKeyId(FIRST, "sub"));
  });
  it("ignores non-navigable keys, empty levels, and all-disabled panels", () => {
    const disabledEntries = flattenMenu([{ attributes: { disabled: true }, id: "only", title: "Only" }]);
    const disabledRoot = requireState(openRoot(disabledEntries, ANCHOR_STD, { right: false, view: VIEW_SMALL }));
    const rootLevels = menuLevels(navEntries, navRoot.path);
    expect(stepKey(rootLevels, navRoot, { key: "ArrowRight", level: FIRST })).toBe(navRoot);
    expect(stepKey(rootLevels, navRoot, { key: "ArrowLeft", level: FIRST })).toBe(navRoot);
    expect(stepKey(rootLevels, navRoot, { key: "Tab", level: FIRST })).toBe(navRoot);
    expect(stepKey([], navRoot, { key: "ArrowDown", level: FIRST })).toBe(navRoot);
    expect(
      stepKey(menuLevels(disabledEntries, disabledRoot.path), disabledRoot, { key: "ArrowDown", level: FIRST }),
    ).toBe(disabledRoot);
  });
});

describe("rowA11y and unsupported", () => {
  it("maps checked on/off/mixed and expanded state accurately", () => {
    const entries = flattenMenu([
      { title: "Plain" },
      { state: "on", title: "Checked" },
      { state: "off", title: "Unchecked" },
      { state: "mixed", title: "Mixed" },
      { attributes: { disabled: true }, state: "on", title: "Locked" },
      { subactions: [{ title: "Leaf" }], title: "Parent" },
    ]);
    expect(rowA11y(itemOf(entries, FIRST), false)).toStrictEqual({});
    expect(rowA11y(itemOf(entries, SECOND), false)).toStrictEqual({ checked: true });
    expect(rowA11y(itemOf(entries, THIRD), false)).toStrictEqual({ checked: false });
    expect(rowA11y(itemOf(entries, FOURTH), false)).toStrictEqual({ checked: "mixed" });
    expect(rowA11y(itemOf(entries, FIFTH), false)).toStrictEqual({ checked: true });
    expect(rowA11y(itemOf(entries, SIXTH), true)).toStrictEqual({ expanded: true });
    expect(rowA11y(itemOf(entries, SIXTH), false)).toStrictEqual({ expanded: false });
  });

  it("lists unique unsupported props across nested actions purely", () => {
    const actions: readonly MenuActionInput[] = [
      { id: "del", image: "trash", imageColor: IMAGE_COLOR_NUM, title: "Delete" },
      {
        id: "more",
        preferredElementSize: "small",
        subactions: [{ id: "sub", image: "star", title: "Star", titleColor: "#f00" }],
        title: "More",
      },
      { id: "dup", image: "trash", title: "Duplicate" },
      { id: "clean", image: "", imageColor: null, title: "Clean" },
    ];
    expect(unsupported(actions)).toStrictEqual([
      'image "trash"',
      "imageColor",
      "preferredElementSize",
      'image "star"',
      "titleColor",
    ]);
  });
});
