import { useEffect, useRef, useState } from "react";
import { AppRegistry, BackHandler, Pressable, ScrollView, View } from "react-native";

// #790: a layout-only View claims Tab, Escape and ArrowDown for the control focused inside it. `c` takes the claim
// away without remounting, and every key goes back to the platform.

const claims = [{ code: "Tab" }, { code: "Escape" }, { code: "ArrowDown" }];

const report = (message: string): void => {
  console.log(`key-down-events: ${message}`);
};

const App = (): React.JSX.Element => {
  const [isClaiming, setIsClaiming] = useState(true);
  const claimingRef = useRef(isClaiming);

  useEffect(() => {
    claimingRef.current = isClaiming;
    report(`claiming ${isClaiming}`);
  }, [isClaiming]);

  useEffect(() => {
    const subscription = BackHandler.addEventListener("hardwareBackPress", () => {
      report("back");

      return false;
    });

    return () => {
      subscription.remove();
    };
  }, []);

  return (
    <ScrollView
      contentContainerStyle={{ height: 2000, padding: 40 }}
      onScroll={() => report(`scrolled claiming ${claimingRef.current}`)}
      scrollEventThrottle={16}
    >
      <View keyDownEvents={isClaiming ? claims : []}>
        <Pressable
          onFocus={() => report("focus claimer")}
          onKeyDown={(event) => {
            report(`down ${event.nativeEvent.code}`);

            if (event.nativeEvent.code === "KeyC") {
              setIsClaiming(false);
            }
          }}
          style={{ backgroundColor: "#3b82f6", height: 60, marginBottom: 10 }}
        />
      </View>
      <Pressable onFocus={() => report("focus after")} style={{ backgroundColor: "#22c55e", height: 60 }} />
    </ScrollView>
  );
};

AppRegistry.registerComponent("KeyDownEventsApp", () => App);
AppRegistry.runApplication("KeyDownEventsApp", { initialProps: {}, rootTag: 1 });
