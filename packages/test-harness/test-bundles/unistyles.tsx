import { memo, useEffect, useRef, useState } from "react";
import { AppRegistry, type LayoutRectangle, Pressable, Text, View } from "react-native";
import { StyleSheet, UnistylesRuntime, useUnistyles } from "react-native-unistyles";

const themes = {
  light: { background: "#f6f3eb", ink: "#152f32", accent: "#146862" },
  dark: { background: "#102528", ink: "#faf6e9", accent: "#86dfcb" },
};
const breakpoints = { xs: 0, sm: 480, md: 768, lg: 1024, xl: 1280 };
type ThemeNames = typeof themes;
type BreakpointNames = typeof breakpoints;

declare module "react-native-unistyles" {
  interface UnistylesThemes extends ThemeNames {}
  interface UnistylesBreakpoints extends BreakpointNames {}
}

StyleSheet.configure({ themes, breakpoints, settings: { adaptiveThemes: false, initialTheme: () => "light" } });

const styles = StyleSheet.create((theme, rt) => ({
  screen: {
    alignItems: "center",
    backgroundColor: theme.background,
    flex: 1,
    justifyContent: rt.screen.width > 640 ? "center" : "flex-end",
    paddingBottom: rt.screen.height < 700 ? 12 : 0,
  },
  stack: { gap: rt.screen.height < 700 ? 12 : 20, width: 360 },
  puzzle: (height: number) => ({ alignItems: "center", gap: 12, height, justifyContent: "center" }),
  grid: { flexDirection: "row", flexWrap: "wrap", gap: 4, width: 116 },
  cell: { backgroundColor: theme.accent, borderRadius: 6, height: 36, justifyContent: "center", width: 36 },
  digit: { color: theme.background, fontSize: 22, textAlign: "center" },
  title: { color: theme.ink, fontSize: 36, fontWeight: "700" },
  detail: { color: theme.ink, fontSize: 16 },
  button: {
    backgroundColor: theme.accent,
    borderRadius: 16,
    justifyContent: "center",
    variants: { size: { compact: { height: 48 }, wide: { height: 56 } } },
  },
  label: { color: theme.background, fontSize: 18, fontWeight: "600", textAlign: "center" },
}));

const toggleTheme = (): void => {
  if (UnistylesRuntime.themeName === "light") {
    UnistylesRuntime.updateTheme("dark", (current) => ({ ...current, accent: "#ffc873" }));
    UnistylesRuntime.setTheme("dark");
  } else {
    UnistylesRuntime.setTheme("light");
  }
};

const Board = memo(function Board(): React.JSX.Element {
  const renders = useRef(0);
  useEffect(() => {
    renders.current += 1;
    console.log(`unistyles: board render ${renders.current}`);
  });

  return (
    <View style={styles.puzzle(240)}>
      <View style={styles.grid}>
        {[8, 2, 6, 3, 5, 7, 4, 9, 1].map((digit) => (
          <View key={digit} style={styles.cell}>
            <Text style={styles.digit}>{digit}</Text>
          </View>
        ))}
      </View>
      <Text style={styles.title}>Daily puzzle</Text>
      <Text style={styles.detail}>Medium · 36 clues</Text>
    </View>
  );
});

const Puzzle = (): React.JSX.Element => {
  const { theme, rt } = useUnistyles();
  const { screen, breakpoint, themeName } = rt;
  const { accent } = theme;
  const [button, setButton] = useState<LayoutRectangle>();
  styles.useVariants({ size: breakpoint === "xl" ? "wide" : "compact" });

  useEffect(() => {
    if (button) {
      console.log(
        `unistyles: ${themeName} ${accent} ${screen.width}x${screen.height} ${breakpoint} button y=${button.y} h=${button.height}`,
      );
    }
  }, [themeName, accent, screen.width, screen.height, breakpoint, button]);

  return (
    <View style={styles.screen}>
      <View style={styles.stack}>
        <Board />
        <Pressable
          accessibilityRole="button"
          onLayout={({ nativeEvent }) => setButton(nativeEvent.layout)}
          onPress={toggleTheme}
          style={styles.button}
        >
          <Text style={styles.label}>Use {themeName === "light" ? "dark" : "light"} theme</Text>
        </Pressable>
      </View>
    </View>
  );
};

AppRegistry.registerComponent("Puzzle", () => Puzzle);
AppRegistry.runApplication("Puzzle", { initialProps: {}, rootTag: 1 });
