import { HeaderBackButton } from "@react-navigation/elements";
import { createContext, use, useLayoutEffect, useState, useSyncExternalStore, type ReactNode } from "react";
import { View } from "react-native";

import { IconButton } from "../components/ui/IconButton";
import type { NativeHeaderToolbar as IosNativeHeaderToolbar } from "./NativeHeaderToolbar";
import { NativeStackScreenOptions, useScreenOptionsWriter } from "./StackHeader";
import { NativeWorkspaceTabActivityContext } from "./v5-workspace-context";

// The JavaScript stack Linux uses draws `headerLeft` and `headerRight` and none of the native header items.

/** The screen's `headerBackVisible`, which the JavaScript header does not read; the stack navigator provides it. */
export const HeaderBackVisibleContext = createContext(true);

// The header reads the items from here, so a press always runs the latest render's closure.
function createItemsSlot(initial: ReactNode) {
  let items = initial;
  const listeners = new Set<() => void>();

  return {
    get: () => items,
    set: (next: ReactNode) => {
      items = next;
      listeners.forEach((listener) => listener());
    },
    subscribe: (listener: () => void) => {
      listeners.add(listener);
      return () => {
        listeners.delete(listener);
      };
    },
  };
}

function Items({ slot }: { readonly slot: ReturnType<typeof createItemsSlot> }) {
  return <View className="flex-row items-center">{useSyncExternalStore(slot.subscribe, slot.get)}</View>;
}

function NativeHeaderToolbarRoot({ placement, children }: Parameters<typeof IosNativeHeaderToolbar>[0]) {
  const setOptions = useScreenOptionsWriter();
  const showsBack = use(HeaderBackVisibleContext);
  const isTabActive = use(NativeWorkspaceTabActivityContext)?.isActive;
  const [slot] = useState(() => createItemsSlot(children));

  useLayoutEffect(() => slot.set(children), [slot, children]);
  useLayoutEffect(() => {
    if (!setOptions || placement === "bottom") return;
    return () => {
      if (isTabActive && !isTabActive()) return;
      setOptions(placement === "left" ? { headerLeft: undefined } : { headerRight: undefined });
    };
  }, [setOptions, placement, isTabActive]);

  if (placement === "bottom") return null;

  return (
    <NativeStackScreenOptions
      optionsVersion={showsBack}
      options={
        placement === "left"
          ? {
              headerLeft: ({ canGoBack, ...header }) => (
                <View className="flex-row items-center">
                  {showsBack && canGoBack ? <HeaderBackButton {...header} /> : null}
                  <Items slot={slot} />
                </View>
              ),
            }
          : { headerRight: () => <Items slot={slot} /> }
      }
    />
  );
}

function NativeHeaderToolbarButton(
  props: Parameters<typeof IosNativeHeaderToolbar.Button>[0] & { readonly selected?: boolean },
) {
  return (
    <IconButton
      accessibilityLabel={props.accessibilityLabel ?? props.label ?? ""}
      icon={typeof props.icon === "string" ? props.icon : "ellipsis"}
      disabled={props.disabled}
      selected={props.selected}
      variant={props.variant === "prominent" ? "primary" : "standard"}
      onPress={props.onPress}
    />
  );
}

// Header menus come through nativeHeaderMenu, and the only direct `Toolbar.Menu` sits in a bottom toolbar, which
// draws nothing here. Android draws those pull request actions inline; Linux has none yet.
function NativeHeaderToolbarMenu(_props: Parameters<typeof IosNativeHeaderToolbar.Menu>[0]) {
  return null;
}

function NativeHeaderToolbarMenuAction(_props: Parameters<typeof IosNativeHeaderToolbar.MenuAction>[0]) {
  return null;
}

function NativeHeaderToolbarCustom(props: Parameters<typeof IosNativeHeaderToolbar.Custom>[0]) {
  return props.children;
}

function NativeHeaderToolbarLabel(_props: Parameters<typeof IosNativeHeaderToolbar.Label>[0]) {
  return null;
}

function NativeHeaderToolbarSpacer(props: Parameters<typeof IosNativeHeaderToolbar.Spacer>[0]) {
  return <View style={{ width: props.width ?? 8 }} />;
}

function NativeHeaderToolbarSearchBarSlot() {
  return null;
}

export const NativeHeaderToolbar = Object.assign(NativeHeaderToolbarRoot, {
  Button: NativeHeaderToolbarButton,
  Custom: NativeHeaderToolbarCustom,
  Label: NativeHeaderToolbarLabel,
  Menu: Object.assign(NativeHeaderToolbarMenu, {
    Action: NativeHeaderToolbarMenuAction,
  }),
  MenuAction: NativeHeaderToolbarMenuAction,
  SearchBarSlot: NativeHeaderToolbarSearchBarSlot,
  Spacer: NativeHeaderToolbarSpacer,
});
