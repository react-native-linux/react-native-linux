import { AppRegistry, ScrollView, StyleSheet, Text, View } from "react-native";
import {
  initialWindowMetrics,
  SafeAreaProvider,
  SafeAreaView,
  useSafeAreaFrame,
  useSafeAreaInsets,
} from "react-native-safe-area-context";

const HEADER_HEIGHT = 64;
const GUTTER = 16;

const styles = StyleSheet.create({
  content: { backgroundColor: "#e5edf5", flex: 1, paddingHorizontal: GUTTER },
  frame: { backgroundColor: "#142d46", flex: 1 },
  header: { alignItems: "center", flexDirection: "row", left: 0, paddingHorizontal: GUTTER, position: "absolute", right: 0, top: 0 },
  panel: { backgroundColor: "#317a80", flex: 1, marginVertical: GUTTER },
  title: { color: "white", fontSize: 24 },
});

if (initialWindowMetrics !== null) {
  const { frame, insets } = initialWindowMetrics;
  console.log(`screen-chrome: initial ${frame.x},${frame.y} ${frame.width}x${frame.height} insets ${insets.top},${insets.right},${insets.bottom},${insets.left}`);
}

const ScreenChrome = (): React.JSX.Element => {
  const { top, bottom } = useSafeAreaInsets();
  const { x, y, width, height } = useSafeAreaFrame();
  const headerHeight = top + HEADER_HEIGHT;

  return (
    <SafeAreaView style={styles.frame}>
      <ScrollView
        contentContainerStyle={{ paddingTop: headerHeight, paddingBottom: bottom + GUTTER }}
        onLayout={() => console.log(`screen-chrome: frame ${x},${y} ${width}x${height} insets ${top},${bottom}`)}
        style={{ width, height }}
      >
        <View style={[styles.content, { height: height - headerHeight - bottom - GUTTER }]}>
          <View style={styles.panel} />
        </View>
      </ScrollView>
      <View style={[styles.header, { height: headerHeight, paddingTop: top }]}>
        <Text style={styles.title}>Suuudokuuu · {width} × {height}</Text>
      </View>
    </SafeAreaView>
  );
};

const ScreenChromeApp = (): React.JSX.Element => (
  <SafeAreaProvider initialMetrics={initialWindowMetrics}>
    <ScreenChrome />
  </SafeAreaProvider>
);

AppRegistry.registerComponent("ScreenChrome", () => ScreenChromeApp);
AppRegistry.runApplication("ScreenChrome", { initialProps: {}, rootTag: 1 });
