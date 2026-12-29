import { useState } from "react";
import { Animated, AppRegistry, Easing, StyleSheet, type RootTag } from "react-native";
import { iconNames, LucideIcon } from "./svg-lucide.tsx";

const iconCount = 100;
const iconSize = 24;
const columns = 10;
const gap = 4;
const travel = 280;
const animationDuration = 2_500;
const styles = StyleSheet.create({
  grid: { backgroundColor: "#172236", flexDirection: "row", flexWrap: "wrap", gap, width: columns * (iconSize + gap) },
});

const LucideGridApp = (): React.JSX.Element => {
  const [highlighted, setHighlighted] = useState(false);
  const [offset] = useState(() => new Animated.Value(0));

  return (
    <Animated.View
      style={[styles.grid, { transform: [{ translateX: offset }] }]}
      onLayout={() => console.log("svg-lucide-grid: ready")}
      onStartShouldSetResponder={() => true}
      onResponderRelease={() => {
        setHighlighted(true);
        Animated.timing(offset, {
          toValue: travel,
          duration: animationDuration,
          easing: Easing.linear,
          useNativeDriver: true,
        }).start(({ finished }) => {
          if (finished) {
            console.log("svg-lucide-grid: animation finished");
          }
        });
      }}
    >
      {Array.from({ length: iconCount }, (_, index) => (
        <LucideIcon
          key={index}
          name={iconNames[index % iconNames.length] ?? "play"}
          size={iconSize}
          color={highlighted ? "#63d7bd" : "#edf4fa"}
        />
      ))}
    </Animated.View>
  );
};

AppRegistry.registerComponent("LucideGrid", () => LucideGridApp);
const createRootTag: (rootTag: number) => RootTag = require("react-native/Libraries/ReactNative/RootTag").createRootTag;
AppRegistry.runApplication("LucideGrid", { initialProps: {}, rootTag: createRootTag(1) });
