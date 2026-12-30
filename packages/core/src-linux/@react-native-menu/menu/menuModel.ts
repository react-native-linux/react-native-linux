type MenuActionInput = Partial<Record<"id" | "image" | "preferredElementSize" | "subtitle", string>> &
  Partial<Record<"imageColor" | "titleColor", unknown>> &
  Readonly<{
    attributes?: Partial<Record<"destructive" | "disabled" | "hidden" | "keepsMenuPresented", boolean>>;
    displayInline?: boolean;
    state?: "mixed" | "off" | "on";
    subactions?: readonly MenuActionInput[];
    title: string;
  }>;
type MenuItemEntry = Readonly<{ action: MenuActionInput; children: readonly MenuEntry[]; key: string; kind: "item" }>;
type MenuEntry =
  | MenuItemEntry
  | Readonly<{ key: string; kind: "divider" }>
  | Readonly<{ key: string; kind: "header"; title: string }>;
type Rect = Readonly<Record<"height" | "left" | "top" | "width", number>>;
type Size = Readonly<Record<"height" | "width", number>>;
type PlacedRect = Readonly<Record<"left" | "maxHeight" | "width", number>> &
  Partial<Readonly<Record<"bottom" | "top", number>>>;
type LevelRect = Readonly<{ key: string; rect: PlacedRect }>;
type ResolvedLevel = LevelRect & Readonly<{ entries: readonly MenuEntry[] }>;
type MenuState = Readonly<{ activeId: string | null; path: readonly LevelRect[]; view: Size }>;
type RootOpts = Readonly<{ right: boolean; view: Size }>;
type ChildOpts = Readonly<{ focusFirst: boolean; item: MenuItemEntry; rowRect: Rect }>;
type Move = Readonly<{ level: number; step: number }>;
type KeyPress = Readonly<{ key: string; level: number }>;
type RowA11y = Partial<Readonly<{ checked: boolean | "mixed"; expanded: boolean }>>;
const ZERO = 0;
const ONE = 1;
const TWO = 2;
// Starts divider and header keys, so no action id can collide with them.
const CHROME = "\u0000";
const PX = { chrome: 10, divider: 9, gap: 4, header: 28, item: 36, margin: 8, subtitle: 18, width: 220 } as const;
const UNSUPPORTED = ["image", "imageColor", "preferredElementSize", "titleColor"] as const;
const CHECKED = { mixed: "mixed", off: false, on: true } as const;
const hasText = (value?: string): value is string => typeof value === "string" && value !== "";
const itemKeyId = (level: number, key: string): string => `${String(level)}:${key}`;
const enabledOf = (entries: readonly MenuEntry[]): readonly MenuItemEntry[] =>
  entries.filter(
    (entry): entry is MenuItemEntry => entry.kind === "item" && entry.action.attributes?.disabled !== true,
  );
const firstId = (entries: readonly MenuEntry[], level: number): string | null => {
  const key = enabledOf(entries)[ZERO]?.key;
  return typeof key === "string" ? itemKeyId(level, key) : null;
};
const flattenLevel = (actions: readonly MenuActionInput[], prefix: string): MenuEntry[] => {
  const raw = actions.flatMap((action, index): MenuEntry[] => {
    if (action.attributes?.hidden === true) {
      return [];
    }
    const key = `${prefix}${hasText(action.id) ? action.id : `${String(index)}:${action.title}`}`;
    const subactions = action.subactions ?? [];
    const children = flattenLevel(subactions, `${key}/`);
    if (action.displayInline !== true) {
      return subactions.length > ZERO && children.length === ZERO ? [] : [{ action, children, key, kind: "item" }];
    }
    const chrome = `${CHROME}${key}`;
    const head: MenuEntry[] = hasText(action.title)
      ? [{ key: `${chrome}:h`, kind: "header", title: action.title }]
      : [];
    return children.length === ZERO
      ? []
      : [{ key: `${chrome}:b`, kind: "divider" }, ...head, ...children, { key: `${chrome}:a`, kind: "divider" }];
  });
  return raw.filter(
    (item, index) =>
      item.kind !== "divider" || (index > ZERO && index < raw.length - ONE && raw[index - ONE]?.kind !== "divider"),
  );
};
const flattenMenu = (actions: readonly MenuActionInput[], title?: string): readonly MenuEntry[] => [
  ...(hasText(title) ? [{ key: `${CHROME}title`, kind: "header" as const, title }] : []),
  ...flattenLevel(actions, ""),
];
const entryHeight = (entry: MenuEntry): number =>
  entry.kind === "item" ? PX.item + (hasText(entry.action.subtitle) ? PX.subtitle : ZERO) : PX[entry.kind];
const estimateHeight = (entries: readonly MenuEntry[]): number =>
  entries.reduce<number>((sum, entry) => sum + entryHeight(entry), PX.chrome);
const fitAxis = (desired: number, extent: number, limit: number): number =>
  Math.min(Math.max(desired, PX.margin), Math.max(PX.margin, limit - PX.margin - extent));
const fitDim = (size: number, limit: number): number => Math.min(size, Math.max(ZERO, limit - TWO * PX.margin));
const placeRoot = (anchor: Rect, height: number, { right, view }: RootOpts): PlacedRect => {
  const width = fitDim(PX.width, view.width);
  const left = fitAxis(right ? anchor.left + anchor.width - width : anchor.left, width, view.width);
  const below = Math.max(PX.margin, anchor.top + anchor.height + PX.gap);
  const spaceBelow = view.height - PX.margin - below;
  const spaceAbove = anchor.top - PX.gap - PX.margin;
  if (spaceBelow < PX.item + PX.chrome && spaceAbove < PX.item + PX.chrome) {
    return { left, maxHeight: Math.max(ZERO, view.height - TWO * PX.margin), top: PX.margin, width };
  }
  return height > spaceBelow && spaceAbove > spaceBelow
    ? { bottom: view.height - (anchor.top - PX.gap), left, maxHeight: spaceAbove, width }
    : { left, maxHeight: spaceBelow, top: below, width };
};
const openRoot = (entries: readonly MenuEntry[], anchor: Rect, options: RootOpts): MenuState | null => {
  if (!entries.some((entry) => entry.kind === "item")) {
    return null;
  }
  const rect = placeRoot(anchor, estimateHeight(entries), options);
  return { activeId: firstId(entries, ZERO), path: [{ key: "root", rect }], view: options.view };
};
const openChild = (state: MenuState, level: number, { focusFirst, item, rowRect: row }: ChildOpts): MenuState => {
  const { view } = state;
  const width = fitDim(PX.width, view.width);
  const flipLeft = row.left - width + PX.gap;
  const useLeft = row.left + row.width - PX.gap + width > view.width - PX.margin;
  const top = fitAxis(row.top - PX.gap, fitDim(estimateHeight(item.children), view.height), view.height);
  const left = fitAxis(useLeft ? flipLeft : row.left + row.width - PX.gap, width, view.width);
  const rect: PlacedRect = { left, maxHeight: Math.max(ZERO, view.height - PX.margin - top), top, width };
  const activeId = focusFirst ? (firstId(item.children, level + ONE) ?? state.activeId) : itemKeyId(level, item.key);
  const path = [...state.path.slice(ZERO, level + ONE), { key: item.key, rect }];
  return { ...state, activeId, path };
};
const childLevels = (entries: readonly MenuEntry[], [step, ...rest]: MenuState["path"]): readonly ResolvedLevel[] => {
  const match = enabledOf(entries).find((item) => item.key === step?.key && item.children.length > ZERO);
  return typeof step === "object" && typeof match === "object"
    ? [{ entries: match.children, key: step.key, rect: step.rect }, ...childLevels(match.children, rest)]
    : [];
};
const menuLevels = (entries: readonly MenuEntry[], [root, ...steps]: MenuState["path"]): readonly ResolvedLevel[] =>
  typeof root === "object" && entries.some((entry) => entry.kind === "item")
    ? [{ entries, key: root.key, rect: root.rect }, ...childLevels(entries, steps)]
    : [];
const focusItem = (state: MenuState, level: number, key: string): MenuState => {
  const activeId = itemKeyId(level, key);
  const length = level + (state.path[level + ONE]?.key === key ? TWO : ONE);
  return state.activeId === activeId && state.path.length <= length
    ? state
    : { ...state, activeId, path: state.path.slice(ZERO, length) };
};
const settle = (entries: readonly MenuEntry[], state: MenuState): MenuState | null => {
  const levels = menuLevels(entries, state.path);
  const deepest = levels[levels.length - ONE];
  if (typeof deepest !== "object") {
    return null;
  }
  const alive = levels.some((level, index) =>
    enabledOf(level.entries).some((item) => itemKeyId(index, item.key) === state.activeId),
  );
  const activeId = alive ? state.activeId : firstId(deepest.entries, levels.length - ONE);
  return activeId === state.activeId && levels.length === state.path.length
    ? state
    : { ...state, activeId, path: state.path.slice(ZERO, levels.length) };
};
const stepArrow = (entries: readonly MenuEntry[], state: MenuState, { level, step }: Move): MenuState => {
  const enabled = enabledOf(entries);
  const current = enabled.findIndex((item) => itemKeyId(level, item.key) === state.activeId);
  const fallback = step === ONE ? ZERO : enabled.length - ONE;
  const next = enabled[current === -ONE ? fallback : (current + step + enabled.length) % enabled.length];
  if (typeof next !== "object") {
    return state;
  }
  return focusItem(state, level, next.key);
};
const stepKey = (levels: readonly ResolvedLevel[], state: MenuState, { key, level }: KeyPress): MenuState => {
  const panel = levels[level];
  if (typeof panel !== "object") {
    return state;
  }
  if (key === "ArrowDown" || key === "ArrowUp") {
    return stepArrow(panel.entries, state, { level, step: key === "ArrowDown" ? ONE : -ONE });
  }
  return key === "ArrowLeft" && level > ZERO
    ? { ...state, activeId: itemKeyId(level - ONE, panel.key), path: state.path.slice(ZERO, level) }
    : state;
};
const rowA11y = (item: MenuItemEntry, isExpanded: boolean): RowA11y => {
  const { state } = item.action;
  return {
    ...(hasText(state) ? { checked: CHECKED[state] } : {}),
    ...(item.children.length > ZERO ? { expanded: isExpanded } : {}),
  };
};
const unsupported = (actions: readonly MenuActionInput[]): readonly string[] => [
  ...new Set(
    actions.flatMap((action) => [
      ...UNSUPPORTED.filter((name) => (action[name] ?? null) !== null && action[name] !== "").map((name) =>
        name === "image" ? `image "${String(action[name])}"` : name,
      ),
      ...(Array.isArray(action.subactions) ? unsupported(action.subactions) : []),
    ]),
  ),
];
export {
  flattenMenu,
  focusItem,
  hasText,
  itemKeyId,
  menuLevels,
  openChild,
  openRoot,
  rowA11y,
  settle,
  stepKey,
  unsupported,
};
export type { MenuActionInput, MenuEntry, MenuItemEntry, MenuState, Rect, ResolvedLevel };
