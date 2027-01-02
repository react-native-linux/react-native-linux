import type { NativeStackNavigationOptions } from "@react-navigation/native-stack";
import { useSyncExternalStore } from "react";
import { View } from "react-native";

import { RenderErrorBoundary, RenderFailureView } from "../../components/RenderErrorBoundary";
import { AppText } from "../../components/ui/AppText";
import { PaneContext } from "../../components/ui/Pane";
import { WorkspaceSlotOptionsContext } from "../../native/v5-workspace-context";
import { InspectorCloseContext, useInspectorBarSlot, type InspectorBarStore } from "./inspector-bar-store";
import { useMountedInspectorPanes, type InspectorContent, type InspectorPane } from "./inspector-panes";

// react-native-screens' `Stack`, which upstream draws the panes with, hides no detached screen on Linux and has no
// bar there, so the panes overlap and none can be closed.

function PaneHeader({ store }: { readonly store: InspectorBarStore }) {
  const options: NativeStackNavigationOptions = useSyncExternalStore(store.subscribe, store.getSnapshot) ?? {};
  if (options.headerShown !== true) return null;
  const header = { canGoBack: false };
  return (
    <View className="h-16 flex-row items-center gap-2 px-3">
      {options.headerLeft?.(header)}
      <View className="flex-1">
        <AppText className="text-lg font-t3-bold" numberOfLines={1}>
          {options.title}
        </AppText>
        {options.unstable_headerSubtitle ? (
          <AppText className="text-xs text-foreground-muted" numberOfLines={1}>
            {options.unstable_headerSubtitle}
          </AppText>
        ) : null}
      </View>
      {options.headerRight?.(header)}
    </View>
  );
}

function PaneScreenContent(props: {
  readonly pane: InspectorPane;
  readonly resetKeys: ReadonlyArray<unknown> | undefined;
  readonly onClose: () => void;
}) {
  const { store, slot } = useInspectorBarSlot();
  return (
    <InspectorCloseContext value={props.onClose}>
      <PaneContext value="inspector">
        <PaneHeader store={store} />
        <WorkspaceSlotOptionsContext value={slot}>
          <RenderErrorBoundary
            resetKeys={props.resetKeys}
            renderFallback={(fallback) => (
              <RenderFailureView {...fallback} title="The inspector couldn't be displayed" />
            )}
          >
            {props.pane.render()}
          </RenderErrorBoundary>
        </WorkspaceSlotOptionsContext>
      </PaneContext>
    </InspectorCloseContext>
  );
}

export function InspectorPanes(props: {
  readonly content: InspectorContent | undefined;
  readonly onClose: () => void;
}) {
  return useMountedInspectorPanes(props.content).map((pane) => (
    <View
      key={pane.key}
      className="flex-1 bg-screen"
      style={pane.key === props.content?.active ? undefined : { display: "none" }}
    >
      <PaneScreenContent pane={pane} resetKeys={props.content?.resetKeys} onClose={props.onClose} />
    </View>
  ));
}
