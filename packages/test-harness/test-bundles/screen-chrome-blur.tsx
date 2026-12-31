import {
  CollapsibleHeader,
  CollapsibleHeaderBackdrop,
  CollapsibleHeaderSlot,
  CollapsibleHeaderTitleSlot,
  EdgeFade,
  ScreenChromeFrame,
  ScreenChromeHeader,
  ScreenChromeProvider,
  ScreenChromeScrollView,
} from "@rnw-community/react-native-screen-chrome";
import { useEffect, useState } from "react";
import { AccessibilityInfo, AppRegistry, Pressable, StyleSheet, Text, View } from "react-native";
import { SafeAreaProvider, initialWindowMetrics } from "react-native-safe-area-context";

const CONFIG = { intensity: 22, maxBlurIntensity: 22 };
const ROWS = Array.from({ length: 24 }, (_, index) => index);
const STRIPES = Array.from({ length: 64 }, (_, index) => index);
const HEADER_FADE = { opacityInputRange: [0, 40] } as const;

const styles = StyleSheet.create({
  bottom: { bottom: 0, height: 140, left: 0, position: "absolute", right: 0 },
  button: { backgroundColor: "#317a80", borderRadius: 8, padding: 8 },
  buttons: { flexDirection: "row", gap: 8 },
  fill: { flex: 1 },
  label: { backgroundColor: "#ffffff", color: "#111827", fontSize: 20, left: 24, paddingHorizontal: 8, position: "absolute", top: 20 },
  large: { fontSize: 32, fontWeight: "700" },
  row: { flexDirection: "row", height: 64 },
  small: { fontSize: 18, fontWeight: "700" },
  stripe: { width: 20 },
});

const Rows = (): React.JSX.Element => (
  <>
    {ROWS.map((row) => (
      <Pressable key={row} onPress={() => console.log(`screen-chrome-blur: pressed row ${row}`)} style={styles.row}>
        {STRIPES.map((stripe) => (
          <View key={stripe} style={[styles.stripe, { backgroundColor: (row + stripe) % 2 === 0 ? "#2166aa" : "#f8b457" }]} />
        ))}
        <Text style={styles.label}>Row {row}</Text>
      </Pressable>
    ))}
  </>
);

const ScreenChromeBlur = (): React.JSX.Element => {
  const [isDark, setIsDark] = useState(false);
  const [isReducedTransparency, setIsReducedTransparency] = useState(false);
  const color = isDark ? "#ffffff" : "#000000";

  useEffect(() => console.log(`screen-chrome-blur: dark ${isDark} reduced ${isReducedTransparency}`), [isDark, isReducedTransparency]);
  const toggleTransparency = (): void => {
    const reduced = !isReducedTransparency;
    AccessibilityInfo.isReduceTransparencyEnabled = () => Promise.resolve(reduced);
    setIsReducedTransparency(reduced);
  };

  return (
    <ScreenChromeProvider colorScheme={isDark ? "dark" : "light"} config={CONFIG} key={String(isReducedTransparency)}>
      <ScreenChromeFrame style={[styles.fill, { backgroundColor: isDark ? "#111827" : "#f5f5f5" }]}>
        <ScreenChromeScrollView contentInsetTop={72}>
          <Rows />
        </ScreenChromeScrollView>
        <CollapsibleHeaderBackdrop scrollAnimation={HEADER_FADE} />
        <ScreenChromeHeader>
          <CollapsibleHeader>
            <CollapsibleHeaderTitleSlot>
              <Text style={[styles.large, { color }]}>Progress</Text>
              <Text style={[styles.small, { color }]}>Progress</Text>
            </CollapsibleHeaderTitleSlot>
            <CollapsibleHeaderSlot>
              <View style={styles.buttons}>
                <Pressable accessibilityRole="button" onPress={() => setIsDark((dark) => !dark)} style={styles.button}>
                  <Text>Theme</Text>
                </Pressable>
                <Pressable accessibilityRole="button" onPress={toggleTransparency} style={styles.button}>
                  <Text>Glass</Text>
                </Pressable>
              </View>
            </CollapsibleHeaderSlot>
          </CollapsibleHeader>
        </ScreenChromeHeader>
        <EdgeFade position="bottom" style={styles.bottom} />
      </ScreenChromeFrame>
    </ScreenChromeProvider>
  );
};

const ScreenChromeBlurApp = (): React.JSX.Element => (
  <SafeAreaProvider initialMetrics={initialWindowMetrics}>
    <ScreenChromeBlur />
  </SafeAreaProvider>
);

AppRegistry.registerComponent("ScreenChromeBlur", () => ScreenChromeBlurApp);
AppRegistry.runApplication("ScreenChromeBlur", { initialProps: {}, rootTag: 1 });
