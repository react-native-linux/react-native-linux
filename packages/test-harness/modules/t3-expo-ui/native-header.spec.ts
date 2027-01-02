import { describe, expect, it, vi } from "vitest";

interface Element {
  readonly type: unknown;
  readonly props: Record<string, unknown>;
}

interface Menu {
  readonly props: {
    readonly actions: unknown;
    readonly children: Element;
    readonly onPressAction: (event: { nativeEvent: { event: string } }) => void;
    readonly title: string;
  };
}

type HeaderSlot = (props: { canGoBack: boolean; onPress: () => void }) => {
  props: { children: readonly (Element | null)[] };
};

const effects: (() => (() => void) | undefined)[] = [];
const setOptions = vi.fn<(options: Record<string, unknown>) => void>();
const keepState = vi.fn<(create: () => unknown) => readonly [unknown]>((create) => [create()]);

vi.mock("react", () => ({
  createContext: <Value>(value: Value): { value: Value } => ({ value }),
  use: <Value>(context: { value: Value }): Value => context.value,
  useLayoutEffect: (effect: () => (() => void) | undefined): void => {
    effects.push(effect);
  },
  useState: (create: () => unknown): readonly [unknown] => keepState(create),
  useSyncExternalStore: <Value>(_subscribe: unknown, read: () => Value): Value => read(),
}));
vi.mock("react-native", () => ({ View: "view" }));
vi.mock("@react-navigation/elements", () => ({ HeaderBackButton: "back" }));
vi.mock("../components/ui/IconButton", () => ({ IconButton: "button" }));
vi.mock("./StackHeader", () => ({
  NativeStackScreenOptions: "options",
  useScreenOptionsWriter: (): typeof setOptions => setOptions,
}));
vi.mock("./v5-workspace-context", () => ({ NativeWorkspaceTabActivityContext: { value: null } }));
vi.mock("./IconButton", () => ({ IconButton: "button" }));
vi.mock("./Menu", () => ({ Menu: "menu" }));
vi.mock("./menuActionItems", () => {
  interface Item {
    readonly id: string;
    readonly items?: readonly Item[];
  }
  const actionsOf = (items: readonly Item[]): object[] =>
    items.map((item) => ({
      id: item.id,
      image: "icon",
      ...(item.items && { subactions: actionsOf(item.items) }),
    }));
  const find = (items: readonly Item[], id: string): Item | undefined =>
    items.flatMap((item) => [item, ...(item.items ?? [])]).find((item) => item.id === id);

  return { findAppBarMenuItem: find, menuActionsFromAppBarItems: actionsOf };
});

const toolbar = await vi.importActual<{
  HeaderBackVisibleContext: { value: boolean };
  NativeHeaderToolbar: ((props: { placement: "left" | "right"; children: string }) => {
    props: { options: { headerLeft: HeaderSlot; headerRight: () => ItemsElement } };
  }) & {
    Button: (props: Record<string, unknown>) => Element;
  };
}>("./src/native/NativeHeaderToolbar.linux.tsx");
const { createNativeHeaderMenu } = await vi.importActual<{
  createNativeHeaderMenu: (menu: Record<string, unknown>) => Menu;
}>("./src/components/ui/nativeHeaderMenu.ios.linux.tsx");

const FIRST = 0;
const LAST = -1;
const renderToolbar = toolbar.NativeHeaderToolbar;
const renderButton = toolbar.NativeHeaderToolbar.Button;

const backButton = (canGoBack: boolean, onPress: () => void): Element | null => {
  const element = renderToolbar({ children: "items", placement: "left" });
  const [button = null] = element.props.options.headerLeft({ canGoBack, onPress }).props.children;

  return button;
};

describe("the Linux header's Back", () => {
  it.each([
    [true, true, "back"],
    [true, false, "none"],
    [false, true, "none"],
  ])("is drawn only with somewhere to go (canGoBack=%s) on a screen that shows it (%s)", (canGoBack, shows, type) => {
    const onPress = vi.fn();
    toolbar.HeaderBackVisibleContext.value = shows;

    const button = backButton(canGoBack, onPress);

    expect(button?.type ?? "none").toBe(type);
    expect(button?.props["onPress"] ?? null).toBe(type === "back" ? onPress : null);
  });

  it.each([
    ["left", "headerLeft"],
    ["right", "headerRight"],
  ] as const)("takes the %s items off the header when they unmount", (placement, option) => {
    setOptions.mockClear();
    renderToolbar({ children: "items", placement });
    effects.at(LAST)?.()?.();

    expect(Object.entries(setOptions.mock.lastCall?.[FIRST] ?? {})).toStrictEqual([[option, globalThis.undefined]]);
  });
});

interface ItemsElement {
  readonly type: (props: Record<string, unknown>) => Element;
  readonly props: { readonly slot: { readonly subscribe: (listener: () => void) => () => void } };
}

const headerRight = (children: string): ItemsElement => {
  const element = renderToolbar({ children, placement: "right" });

  return element.props.options.headerRight();
};

describe("the Linux header's item slot", () => {
  it("shows the latest render's items and tells the header that reads them", () => {
    const items = headerRight("items");
    const listener = vi.fn();
    items.props.slot.subscribe(listener);
    keepState.mockReturnValueOnce([items.props.slot]);
    effects.length = FIRST;

    headerRight("new items");
    effects.at(FIRST)?.();

    expect(items.type(items.props).props["children"]).toBe("new items");
    expect(listener).toHaveBeenCalledOnce();
  });
});

describe("the Linux header's items", () => {
  it("draws a button with its label, selected and disabled state and press", () => {
    const onPress = vi.fn();
    const button = renderButton({
      accessibilityLabel: "Terminal",
      disabled: true,
      icon: "terminal",
      onPress,
      selected: true,
    });

    expect(button.props).toMatchObject({
      accessibilityLabel: "Terminal",
      disabled: true,
      icon: "terminal",
      onPress,
      selected: true,
    });
  });

  it("builds a menu under its status, labels its button and runs a nested action", () => {
    const onPress = vi.fn();
    const menu = createNativeHeaderMenu({
      icon: { ios: "branch" },
      items: [{ id: "more", items: [{ id: "commit", onPress }] }],
      status: "2 changes",
      title: "Git controls",
    });

    expect(menu.props.title).toBe("2 changes");
    expect(menu.props.actions).toStrictEqual([{ id: "more", subactions: [{ id: "commit" }] }]);
    expect(menu.props.children.props).toMatchObject({
      accessibilityLabel: "Git controls",
      icon: "branch",
    });
    menu.props.onPressAction({ nativeEvent: { event: "commit" } });
    expect(onPress).toHaveBeenCalledOnce();
  });
});
