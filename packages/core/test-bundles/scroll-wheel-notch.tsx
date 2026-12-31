// Issue #1031: a wheel notch travels 40 points and rests after 200 ms, also at `decelerationRate="normal"`, whose fling
// curve takes 2.2 seconds for that distance. Notches in quick succession are one movement.
import { AppRegistry, ScrollView, View } from "react-native";
import { useEffect, useRef } from "react";

const SHORT_MOVEMENT_MS = 1000;

const log = (line: string): void => {
  console.log(`scroll-wheel-notch: ${line}`);
};

const App = (): React.JSX.Element => {
  const startTime = useRef(0);

  useEffect(() => {
    log("committed");
  }, []);

  return (
    <ScrollView
      decelerationRate="normal"
      onMomentumScrollBegin={() => {
        startTime.current = Date.now();
      }}
      onMomentumScrollEnd={({ nativeEvent }) => {
        const speed = Date.now() - startTime.current < SHORT_MOVEMENT_MS ? "short" : "long";

        log(`rests at ${Math.round(nativeEvent.contentOffset.y)}, ${speed}`);
      }}
      style={{ flex: 1 }}
    >
      <View style={{ backgroundColor: "#61afef", height: 3000 }} />
    </ScrollView>
  );
};

AppRegistry.registerComponent("ScrollWheelNotch", () => App);
AppRegistry.runApplication("ScrollWheelNotch", { initialProps: {}, rootTag: 1 });
