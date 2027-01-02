import type { ComponentRef, Dispatch, PropsWithChildren, ReactNode, RefObject, SetStateAction } from "react";
import { Dimensions, Modal, Pressable, ScrollView, StyleSheet, Text, View, useColorScheme } from "react-native";
import { Fragment, cloneElement, isValidElement, useEffect, useRef, useState } from "react";
import type { MenuActionInput, MenuEntry, MenuItemEntry, MenuState, Rect, ResolvedLevel } from "./menuModel.ts";
import {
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
} from "./menuModel.ts";
import type { ViewProps } from "react-native";
import { dispatchCommand } from "react-native/Libraries/ReactNative/RendererProxy";

type NodeView = ComponentRef<typeof View>;
type MenuProps = PropsWithChildren<
  Pick<ViewProps, "accessibilityLabel" | "accessibilityRole" | "accessible" | "hitSlop" | "style" | "testID">
> &
  Partial<Record<"isAnchoredToRight" | "shouldOpenOnLongPress", boolean>> &
  Partial<Record<"onCloseMenu" | "onOpenMenu", () => void>> &
  Partial<Record<"themeVariant" | "title", string>> &
  Readonly<{
    actions: readonly MenuActionInput[];
    onPressAction?: (event: { readonly nativeEvent: { readonly event: string } }) => void;
  }>;
// Reuses AlertModal's palette, radii and type sizes.
const dark = { bg: "#2b2f36", dim: "#b1bac4", hover: "#3d434c", line: "#4b525c", red: "#ff7b72", text: "#f0f3f6" };
const light = { bg: "#ffffff", dim: "#57606a", hover: "#eef1f4", line: "#d0d7de", red: "#cf222e", text: "#1f2328" };
type Palette = typeof dark | typeof light;
const GLYPH = { mixed: "–", on: "✓" } as const;
const ROOT = 0;
const NEXT = 1;
const SHADOW = "0px 8px 24px rgba(0, 0, 0, 0.25)";
const warned = new Set<string>();
const styles = StyleSheet.create({
  disabled: { opacity: 0.5 },
  divider: { height: 1, marginHorizontal: 8, marginVertical: 4 },
  header: { fontSize: 12, fontWeight: "600", paddingHorizontal: 12, paddingVertical: 6 },
  item: { alignItems: "center", borderRadius: 6, flexDirection: "row", gap: 8, marginHorizontal: 4, padding: 8 },
  panel: { borderRadius: 12, borderWidth: 1, boxShadow: SHADOW, overflow: "hidden", position: "absolute" },
  panelContent: { paddingVertical: 4 },
  subtitle: { fontSize: 12, lineHeight: 16 },
  textColumn: { flex: 1, gap: 2 },
  title: { fontSize: 14, lineHeight: 20 },
  trailing: { fontSize: 14, fontWeight: "600" },
});
const focusRow = (node: NodeView | null): void => {
  if (node !== null) {
    dispatchCommand(node, "focus", { focusVisible: false });
  }
};
const measure = (target: number | NodeView | null, onRect: (rect: Rect) => void): void => {
  if (typeof target === "object") {
    target?.measureInWindow((...[left, top, width, height]: readonly [number, number, number, number]) =>
      onRect({ height, left, top, width }),
    );
  }
};
const warnOnce = (actions: readonly MenuActionInput[]): void => {
  const fresh = unsupported(actions).filter((item) => !warned.has(item));
  if (fresh.length > ROOT) {
    for (const item of fresh) {
      warned.add(item);
    }
    // oxlint-disable-next-line eslint/no-console -- #646 requires reporting unsupported menu props by name.
    console.warn(`@react-native-menu/menu on Linux does not support: ${fresh.join(", ")}`);
  }
};
const paletteOf = (variant: string | undefined, scheme: ReturnType<typeof useColorScheme>): Palette =>
  variant === "dark" || (variant !== "light" && scheme === "dark") ? dark : light;
type Handlers = Partial<Record<"onLongPress" | "onPress", () => void>>;
type Trigger = Readonly<{ content: ReactNode; handlers: Handlers; stop: boolean }>;
const wrapTrigger = (children: ReactNode, longPress: boolean, open: () => void): Trigger => {
  const element = isValidElement<Record<string, unknown>>(children) ? children : null;
  if (element?.props["disabled"] === true) {
    return { content: children, handlers: {}, stop: false };
  }
  const handlers = longPress ? { onLongPress: open } : { onPress: open };
  const owns = element !== null && element.type !== View && element.type !== Fragment;
  // oxlint-disable-next-line react/no-clone-element -- #646: inject the trigger like T3 Menu.android.tsx.
  const content = owns ? cloneElement(element, handlers) : children;
  return { content, handlers, stop: !longPress && !owns };
};
type RowTarget = Readonly<{ item: MenuItemEntry; level: number; node: number | NodeView }>;
type SetMenu = Dispatch<SetStateAction<MenuState | null>>;
interface Overlay {
  readonly activeNode: RefObject<NodeView | null>;
  readonly levels: readonly ResolvedLevel[];
  readonly menu: MenuState | null;
  readonly palette: Palette;
  readonly props: MenuProps;
  readonly setMenu: SetMenu;
}
const updateMenu = (setMenu: SetMenu, transform: (current: MenuState) => MenuState): void =>
  setMenu((current) => (current === null ? null : transform(current)));
const closeMenu = (view: Overlay): void => {
  view.setMenu(null);
  view.props.onCloseMenu?.();
};
const expandRow = (view: Overlay, target: RowTarget, focusFirst: boolean): void =>
  measure(target.node, (rowRect) =>
    updateMenu(view.setMenu, (state) => openChild(state, target.level, { focusFirst, item: target.item, rowRect })),
  );
const pressRow = (view: Overlay, target: RowTarget): void => {
  if (target.item.children.length > ROOT) {
    expandRow(view, target, true);
    return;
  }
  if (target.item.action.attributes?.keepsMenuPresented !== true) {
    closeMenu(view);
  }
  view.props.onPressAction?.({ nativeEvent: { event: target.item.action.id ?? target.item.action.title } });
};
const hoverRow = (view: Overlay, target: RowTarget): void =>
  target.item.children.length > ROOT
    ? expandRow(view, target, false)
    : updateMenu(view.setMenu, (state) => focusItem(state, target.level, target.item.key));
const keyDownRow = (view: Overlay, target: RowTarget, key: string): void => {
  if (key === "ArrowRight" && target.item.children.length > ROOT) {
    expandRow(view, target, true);
    return;
  }
  updateMenu(view.setMenu, (current) => stepKey(view.levels, current, { key, level: target.level }));
};
const renderLabel = ({ action }: MenuItemEntry, { color, dim }: Record<"color" | "dim", string>): React.JSX.Element => (
  <View style={styles.textColumn}>
    <Text numberOfLines={1} style={[styles.title, { color }]}>
      {action.title}
    </Text>
    {hasText(action.subtitle) ? (
      <Text numberOfLines={1} style={[styles.subtitle, { color: dim }]}>
        {action.subtitle}
      </Text>
    ) : null}
  </View>
);
const renderRow = (view: Overlay, level: number, item: MenuItemEntry): React.JSX.Element => {
  const { dim, hover, red, text } = view.palette;
  const { attributes, state, subtitle, title } = item.action;
  const active = view.menu?.activeId === itemKeyId(level, item.key);
  const disabled = attributes?.disabled === true;
  const tone = attributes?.destructive === true ? red : text;
  const color = disabled ? dim : tone;
  const mark = state === "on" || state === "mixed" ? GLYPH[state] : null;
  const glyph = mark ?? (item.children.length > ROOT ? "›" : null);
  return (
    <Pressable
      accessibilityLabel={hasText(subtitle) ? `${title}, ${subtitle}` : title}
      accessibilityRole="menuitem"
      accessibilityState={rowA11y(item, view.levels[level + NEXT]?.key === item.key)}
      disabled={disabled}
      key={item.key}
      onKeyDown={(event) => {
        // A key a row receives ends there: bubbled out of the Modal, a chord would run behind the open menu.
        event.stopPropagation();
        keyDownRow(view, { item, level, node: event.currentTarget }, event.nativeEvent.key);
      }}
      // Tab moves focus natively; its key-up lands on the new row.
      onKeyUp={({ nativeEvent: { key } }) => {
        if (key === "Tab") {
          updateMenu(view.setMenu, (current) => focusItem(current, level, item.key));
        }
      }}
      onPointerEnter={({ currentTarget: node }) => {
        if (!disabled) {
          hoverRow(view, { item, level, node });
        }
      }}
      onPress={({ currentTarget: node }) => pressRow(view, { item, level, node })}
      ref={active ? view.activeNode : null}
      style={[styles.item, active ? { backgroundColor: hover } : null, disabled ? styles.disabled : null]}
    >
      {renderLabel(item, { color, dim })}
      {glyph === null ? null : (
        <Text accessibilityElementsHidden style={[styles.trailing, { color: mark === null ? dim : color }]}>
          {glyph}
        </Text>
      )}
    </Pressable>
  );
};
const renderChrome = (palette: Palette, entry: Exclude<MenuEntry, MenuItemEntry>): React.JSX.Element =>
  entry.kind === "divider" ? (
    <View key={entry.key} style={[styles.divider, { backgroundColor: palette.line }]} />
  ) : (
    <Text key={entry.key} numberOfLines={1} style={[styles.header, { color: palette.dim }]}>
      {entry.title}
    </Text>
  );
const renderPanels = (view: Overlay): React.JSX.Element | null =>
  view.levels.length === ROOT ? null : (
    <Modal animationType="none" onRequestClose={() => closeMenu(view)} transparent>
      <Pressable accessible={false} onPress={() => closeMenu(view)} style={StyleSheet.absoluteFill} />
      {view.levels.map((level, index) => (
        <View
          accessibilityRole="menu"
          key={`${String(index)}:${level.key}`}
          // A press on inert chrome drops focus. A frame later a chosen row is gone and keeps the trigger's focus.
          onPointerUp={() => requestAnimationFrame(() => focusRow(view.activeNode.current))}
          style={[styles.panel, level.rect, { backgroundColor: view.palette.bg, borderColor: view.palette.line }]}
        >
          <ScrollView contentContainerStyle={styles.panelContent}>
            {level.entries.map((entry) =>
              entry.kind === "item" ? renderRow(view, index, entry) : renderChrome(view.palette, entry),
            )}
          </ScrollView>
        </View>
      ))}
    </Modal>
  );
// Focus follows the highlight, without a ring.
const useFollowFocus = (activeId: string | null): RefObject<NodeView | null> => {
  const node = useRef<NodeView>(null);
  useEffect(() => {
    if (activeId !== null) {
      focusRow(node.current);
    }
  }, [activeId]);
  return node;
};
const useCloseOnResize = (isOpen: boolean, setMenu: SetMenu): void =>
  useEffect(() => {
    if (!isOpen) {
      return;
    }
    const sub = Dimensions.addEventListener("change", () => updateMenu(setMenu, (state) => ({ ...state, path: [] })));
    return (): void => sub.remove();
  }, [isOpen, setMenu]);
type LiveMenu = Pick<Overlay, "levels" | "menu" | "setMenu">;
const useLiveMenu = ({ actions, onCloseMenu, title }: MenuProps): LiveMenu => {
  const [menu, setMenu] = useState<MenuState | null>(null);
  const entries = menu === null ? [] : flattenMenu(actions, title);
  const settled = menu === null ? null : settle(entries, menu);
  useCloseOnResize(menu !== null, setMenu);
  useEffect(() => {
    if (settled !== menu) {
      // oxlint-disable-next-line react/set-state-in-effect -- #646: closing here also notifies onCloseMenu.
      setMenu(settled);
      if (settled === null) {
        onCloseMenu?.();
      }
    }
  }, [menu, onCloseMenu, settled]);
  return { levels: settled === null ? [] : menuLevels(entries, settled.path), menu: settled, setMenu };
};
const openMenu = (anchor: NodeView | null, props: MenuProps, setMenu: SetMenu): void => {
  warnOnce(props.actions);
  measure(anchor, (rect) => {
    const options = { right: props.isAnchoredToRight === true, view: Dimensions.get("window") };
    const next = openRoot(flattenMenu(props.actions, props.title), rect, options);
    if (next !== null) {
      setMenu(next);
      props.onOpenMenu?.();
    }
  });
};
const UIMenuView = (props: MenuProps): React.JSX.Element => {
  const [anchorNode, setAnchorNode] = useState<NodeView | null>(null);
  const { levels, menu, setMenu } = useLiveMenu(props);
  const activeNode = useFollowFocus(menu?.activeId ?? null);
  const palette = paletteOf(props.themeVariant, useColorScheme());
  const open = (): void => openMenu(anchorNode, props, setMenu);
  const { handlers, content, stop } = wrapTrigger(props.children, props.shouldOpenOnLongPress === true, open);
  const { onLongPress: handleLongPress, onPress: handlePress } = handlers;
  return (
    <>
      <Pressable
        accessibilityLabel={stop ? props.accessibilityLabel : ""}
        accessibilityRole={stop ? (props.accessibilityRole ?? "button") : "none"}
        accessible={stop && props.accessible !== false}
        hitSlop={props.hitSlop}
        onLongPress={handleLongPress}
        onPress={handlePress}
        pointerEvents={stop ? "box-only" : "auto"}
        ref={setAnchorNode}
        style={props.style}
        testID={props.testID}
      >
        {content}
      </Pressable>
      {renderPanels({ activeNode, levels, menu, palette, props, setMenu })}
    </>
  );
};
export default UIMenuView;
