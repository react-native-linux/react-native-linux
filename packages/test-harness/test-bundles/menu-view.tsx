import { useRef, useState } from "react";
import { AppRegistry, Pressable, ScrollView, StyleSheet, Text, View } from "react-native";
import type { LayoutChangeEvent, NativeScrollEvent, NativeSyntheticEvent } from "react-native";
import { MenuView } from "@react-native-menu/menu";
import type { MenuAction } from "@react-native-menu/menu";

const report = (message: string): void => {
  console.log(`menu-view: ${message}`);
};

const buildActions = (pinned: boolean): MenuAction[] => [
  {
    attributes: { keepsMenuPresented: true },
    id: "pin",
    state: pinned ? "on" : "off",
    subtitle: "Keep at top of list",
    title: "Pin thread",
  },
  { id: "notify", state: "mixed", title: "Notifications" },
  { attributes: { disabled: true }, id: "locked", title: "Archive (read-only)" },
  {
    id: "export",
    subactions: [
      { id: "export-md", title: "Markdown (.md)" },
      { id: "export-json", title: "JSON (.json)" },
    ],
    title: "Export",
  },
  {
    displayInline: true,
    id: "danger-group",
    subactions: [{ attributes: { destructive: true }, id: "delete", image: "trash", title: "Delete thread" }],
    title: "",
  },
];

const rows = Array.from({ length: 16 }, (_, index) => index + 1);

type PillProps = Readonly<{ label: string; onLongPress?: () => void; onPress?: () => void }>;

const Pill = ({ label, onLongPress, onPress }: PillProps): React.JSX.Element => (
  <Pressable
    accessibilityLabel={label}
    accessibilityRole="button"
    onLongPress={onLongPress}
    onPress={onPress}
    style={styles.lightButton}
  >
    <Text style={styles.lightButtonText}>{label}</Text>
  </Pressable>
);

const styles = StyleSheet.create({
  darkButton: { backgroundColor: "#21262d", borderColor: "#30363d", borderRadius: 8, borderWidth: 1, height: 36, justifyContent: "center", paddingHorizontal: 14, width: 140 },
  darkButtonText: { color: "#f0f3f6", fontSize: 14, fontWeight: "600", textAlign: "center" },
  darkPane: { backgroundColor: "#0d1117", height: 720, width: 640 },
  disabledButton: { opacity: 0.5 },
  lightButton: { backgroundColor: "#ffffff", borderColor: "#d0d7de", borderRadius: 8, borderWidth: 1, height: 36, justifyContent: "center", paddingHorizontal: 14, width: 140 },
  lightButtonText: { color: "#1f2328", fontSize: 14, fontWeight: "600", textAlign: "center" },
  lightPane: { backgroundColor: "#f6f8fa", height: 720, width: 640 },
  list: { height: 656, width: 640 },
  root: { flex: 1, flexDirection: "row" },
  row: { alignItems: "center", borderBottomColor: "#d8dee4", borderBottomWidth: 1, flexDirection: "row", height: 72, justifyContent: "space-between", paddingHorizontal: 24 },
  rowButton: { backgroundColor: "#ffffff", borderColor: "#d0d7de", borderRadius: 8, borderWidth: 1, height: 36, justifyContent: "center", paddingHorizontal: 12, width: 120 },
  rowLabel: { color: "#1f2328", fontSize: 14 },
  rowTrigger: { flex: 1, height: 72, justifyContent: "center" },
  slot: { left: 290, position: "absolute", top: 18, width: 140 },
  topBar: { alignItems: "center", flexDirection: "row", gap: 16, height: 64, paddingHorizontal: 40 },
});

const MenuViewApp = (): React.JSX.Element => {
  const [pinned, setPinned] = useState(false);
  const listFrame = useRef<string | null>(null);
  const reportedScroll = useRef(false);
  const tapCount = useRef(0);
  const openCounts = useRef(new Map<string, number>());
  const actions = buildActions(pinned);

  const handleOpen = (source: string): void => {
    const count = (openCounts.current.get(source) ?? 0) + 1;
    openCounts.current.set(source, count);
    report(`open ${source} ${count}`);
  };

  const triggerRow = (source: string, control: React.JSX.Element, longPress: boolean): React.JSX.Element => (
    <>
      <Text style={styles.rowLabel}>{`Thread ${source}`}</Text>
      <View style={styles.slot}>
        <MenuView
          actions={actions}
          onCloseMenu={() => report(`close ${source}`)}
          onOpenMenu={() => handleOpen(source)}
          onPressAction={({ nativeEvent }) => handleAction(source, nativeEvent.event)}
          shouldOpenOnLongPress={longPress}
          themeVariant="light"
        >
          {control}
        </MenuView>
      </View>
    </>
  );

  const triggers = [
    triggerRow("pill", <Pill label="Pill menu" />, false),
    triggerRow(
      "busy",
      <Pressable accessibilityState={{ disabled: true }} style={styles.lightButton}>
        <Text style={styles.lightButtonText}>Busy menu</Text>
      </Pressable>,
      false,
    ),
    triggerRow("hold", <Pill label="Hold menu" />, true),
  ];

  const handleAction = (source: string, event: string): void => {
    report(`action ${source} ${event}`);
    if (event === "pin") {
      setPinned((prev) => {
        const next = !prev;
        report(`pin state=${next ? "on" : "off"}`);
        return next;
      });
    }
  };

  const onListLayout = (event: LayoutChangeEvent): void => {
    const { height, width, x, y } = event.nativeEvent.layout;
    const frame = `${x},${y} ${width}x${height}`;

    if (listFrame.current === null) {
      listFrame.current = frame;
      report(`ready ${frame}`);
    } else if (listFrame.current !== frame) {
      report(`shifted from ${listFrame.current} to ${frame}`);
    }
  };

  const onScroll = (event: NativeSyntheticEvent<NativeScrollEvent>): void => {
    const offsetY = Math.round(event.nativeEvent.contentOffset.y);

    if (!reportedScroll.current && offsetY >= 490) {
      reportedScroll.current = true;
      report(`scrolled y=${offsetY}`);
    }
  };

  const onRowTap = (): void => {
    tapCount.current += 1;
    report(`row tap ${tapCount.current}`);
  };

  return (
    <View style={styles.root}>
      <View style={styles.lightPane}>
        <View style={styles.topBar}>
          <MenuView
            accessibilityLabel="Light menu"
            actions={actions}
            onCloseMenu={() => report("close light")}
            onOpenMenu={() => handleOpen("light")}
            onPressAction={({ nativeEvent }) => handleAction("light", nativeEvent.event)}
            themeVariant="light"
            title="Thread actions"
          >
            <View style={styles.lightButton}>
              <Text style={styles.lightButtonText}>Light Menu</Text>
            </View>
          </MenuView>
          <MenuView
            accessible
            accessibilityLabel="Filter menu"
            accessibilityRole="button"
            actions={actions}
            onCloseMenu={() => report("close filter")}
            onOpenMenu={() => handleOpen("filter")}
            onPressAction={({ nativeEvent }) => handleAction("filter", nativeEvent.event)}
            themeVariant="light"
          >
            <Pressable accessibilityLabel="Filter menu" accessibilityRole="button" style={styles.lightButton}>
              <Text style={styles.lightButtonText}>Filter Menu</Text>
            </Pressable>
          </MenuView>
          <MenuView
            actions={actions}
            onOpenMenu={() => report("open disabled")}
            onPressAction={({ nativeEvent }) => handleAction("disabled", nativeEvent.event)}
            themeVariant="light"
          >
            <Pressable
              accessibilityLabel="Disabled menu"
              accessibilityRole="button"
              accessibilityState={{ disabled: true }}
              disabled
              style={[styles.lightButton, styles.disabledButton]}
            >
              <Text style={styles.lightButtonText}>Disabled</Text>
            </Pressable>
          </MenuView>
        </View>
        <ScrollView onLayout={onListLayout} onScroll={onScroll} scrollEventThrottle={16} style={styles.list}>
          {rows.map((num) => (
            <View key={num} style={styles.row}>
              {num === 16 ? (
                <>
                  <MenuView
                    actions={actions}
                    onCloseMenu={() => report("close long")}
                    onOpenMenu={() => handleOpen("long")}
                    onPressAction={({ nativeEvent }) => handleAction("long", nativeEvent.event)}
                    shouldOpenOnLongPress
                    style={styles.rowTrigger}
                    themeVariant="light"
                  >
                    <Pressable accessibilityLabel="Thread 16 row" accessibilityRole="button" onPress={onRowTap} style={styles.rowTrigger}>
                      <Text style={styles.rowLabel}>Thread 16</Text>
                    </Pressable>
                  </MenuView>
                  <MenuView
                    accessibilityLabel="Row 16 actions"
                    actions={actions}
                    isAnchoredToRight
                    onCloseMenu={() => report("close row")}
                    onOpenMenu={() => handleOpen("row")}
                    onPressAction={({ nativeEvent }) => handleAction("row", nativeEvent.event)}
                    themeVariant="light"
                  >
                    <View style={styles.rowButton}>
                      <Text style={styles.lightButtonText}>Row Actions</Text>
                    </View>
                  </MenuView>
                </>
              ) : (
                (triggers[num - 1] ?? <Text style={styles.rowLabel}>{`Thread ${num}`}</Text>)
              )}
            </View>
          ))}
        </ScrollView>
      </View>
      <View style={styles.darkPane}>
        <View style={styles.topBar}>
          <MenuView
            accessibilityLabel="Dark menu"
            actions={actions}
            onCloseMenu={() => report("close dark")}
            onOpenMenu={() => handleOpen("dark")}
            onPressAction={({ nativeEvent }) => handleAction("dark", nativeEvent.event)}
            themeVariant="dark"
            title="Thread actions"
          >
            <View style={styles.darkButton}>
              <Text style={styles.darkButtonText}>Dark Menu</Text>
            </View>
          </MenuView>
        </View>
      </View>
    </View>
  );
};

AppRegistry.registerComponent("MenuViewTest", () => MenuViewApp);
AppRegistry.runApplication("MenuViewTest", { initialProps: {}, rootTag: 1 });
