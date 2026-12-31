// Issue #1012: `decelerationRate="fast"` stops a glide sooner than `"normal"`. One wheel notch travels 40 points at either
// rate and ends with half a point left: after about 0.4 seconds at 0.99, and after about 2.2 at 0.998.
import { AppRegistry, ScrollView, View } from "react-native";
import { useEffect, useRef } from "react";

const LONG_GLIDE_MS = 1000;

const log = (line: string): void => {
  console.log(`scroll-deceleration-names: ${line}`);
};

const List = ({ rate }: { readonly rate: "fast" | "normal" }): React.JSX.Element => {
  const startTime = useRef(0);

  return (
    <ScrollView
      decelerationRate={rate}
      onMomentumScrollBegin={() => {
        startTime.current = Date.now();
      }}
      onMomentumScrollEnd={() => log(`${rate} ${Date.now() - startTime.current < LONG_GLIDE_MS ? "short" : "long"}`)}
      style={{ flex: 1 }}
    >
      <View style={{ backgroundColor: rate === "fast" ? "#61afef" : "#98c379", height: 3000 }} />
    </ScrollView>
  );
};

const App = (): React.JSX.Element => {
  useEffect(() => {
    log("committed");
  }, []);

  return (
    <View style={{ flex: 1, flexDirection: "row" }}>
      <List rate="fast" />
      <List rate="normal" />
    </View>
  );
};

AppRegistry.registerComponent("ScrollDecelerationNames", () => App);
AppRegistry.runApplication("ScrollDecelerationNames", { initialProps: {}, rootTag: 1 });
