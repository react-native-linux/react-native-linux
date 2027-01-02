import { useState } from "react";
import { Modal, Pressable, ScrollView, StyleSheet, useWindowDimensions, View } from "react-native";

import { IconButton } from "../../../components/ui/IconButton";
import { ListChoiceRow } from "../../../components/ui/ListChoiceRow";
import { ListSection } from "../../../components/ui/ListSection";
import { NativeStackScreenOptions } from "../../../native/StackHeader";
import { getConnectionAwareBrandHeaderOptions } from "./brand-header-options";
import { workspaceListFilterIcon, type WorkspaceListHeaderProps } from "./WorkspaceListHeader.types";

export function WorkspaceListHeader({ sidebar, filter, onOpenSettings, onOpenEnvironments }: WorkspaceListHeaderProps) {
  const [open, setOpen] = useState(false);
  const { width } = useWindowDimensions();
  // The compact stack renders WorkspaceRootTitle outside its workspace tabs provider, where useWorkspaceTabs() returns null (#906).
  if (!sidebar) {
    return (
      <NativeStackScreenOptions
        optionsVersion={width}
        options={{ ...getConnectionAwareBrandHeaderOptions({ headerWidth: width, onOpenEnvironments }), headerShown: true }}
      />
    );
  }
  const close = () => setOpen(false);

  return (
    <>
      <NativeStackScreenOptions
        optionsVersion={[filter.customized, sidebar.width]}
        options={{
          ...getConnectionAwareBrandHeaderOptions({
            headerWidth: sidebar.width,
            trailingItemCount: 2,
            onOpenEnvironments,
          }),
          headerRight: () => (
            <View className="flex-row">
              <IconButton
                accessibilityLabel="Filter threads"
                icon={workspaceListFilterIcon(filter.customized)}
                selected={filter.customized}
                onPress={() => setOpen(true)}
              />
              {onOpenSettings && (
                <IconButton accessibilityLabel="Open settings" icon="gearshape" onPress={onOpenSettings} />
              )}
            </View>
          ),
        }}
      />
      <Modal transparent visible={open} onRequestClose={close}>
        <Pressable accessible={false} style={StyleSheet.absoluteFill} onPress={close} />
        <ScrollView
          // The app's chords stay out of the screen behind the menu.
          onKeyDown={(event) => event.stopPropagation()}
          className="rounded-2xl border border-border bg-screen"
          contentContainerClassName="gap-3 p-3"
          style={{ marginTop: 64, marginLeft: 8, width: sidebar.width - 16, flexGrow: 0 }}
        >
          {filter.items.map((group) => "items" in group && (
            <ListSection key={group.id} title={group.title}>
              {group.items.map((item) => "onPress" in item && (
                <ListChoiceRow
                  key={item.id}
                  label={item.title}
                  selected={Boolean(item.selected)}
                  onPress={() => {
                    close();
                    item.onPress();
                  }}
                />
              ))}
            </ListSection>
          ))}
        </ScrollView>
      </Modal>
    </>
  );
}
