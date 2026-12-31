import { useEffect, useRef, useState } from "react";
import { AppRegistry, BackHandler, Pressable, ScrollView, View } from "react-native";

// #790: a layout-only View in a non-modal overlay claims Tab, Escape and ArrowDown for the control focused inside
// it. `c` takes the claim away without remounting, and every key goes back to the platform.

const claims = [{ code: "Tab" }, { code: "Escape" }, { code: "ArrowDown" }];

const report = (message: string): void => {
  console.log(`key-down-events: ${message}`);
};

const App = (): React.JSX.Element => {
  const [isClaiming, setIsClaiming] = useState(true);
  const claimingRef = useRef(isClaiming);
  const focusCounts = useRef({ after: 0, claimer: 0 });

  useEffect(() => {
    claimingRef.current = isClaiming;
    report(`claiming ${isClaiming}`);
  }, [isClaiming]);

  useEffect(() => {
    const subscription = BackHandler.addEventListener("hardwareBackPress", () => {
      report(`back claiming ${claimingRef.current}`);

      return false;
    });

    return () => {
      subscription.remove();
    };
  }, []);

  const reportFocus = (name: "after" | "claimer"): void => {
    focusCounts.current[name] += 1;
    report(`focus ${name} ${focusCounts.current[name]}`);
  };

  return (
    <View style={{ flex: 1 }}>
      <View style={{ padding: 40, paddingTop: 300 }}>
        <Pressable onFocus={() => reportFocus("after")} style={{ backgroundColor: "#22c55e", height: 60 }} />
      </View>
      <View
        keyDownEvents={isClaiming ? claims : []}
        style={{ backgroundColor: "#1f2937", height: 200, left: 40, position: "absolute", right: 40, top: 40 }}
      >
        <ScrollView
          contentContainerStyle={{ height: 1000, padding: 20 }}
          onScroll={() => report(`scrolled claiming ${claimingRef.current}`)}
          scrollEventThrottle={16}
        >
          <Pressable
            onFocus={() => reportFocus("claimer")}
            onKeyDown={(event) => {
              report(`down ${event.nativeEvent.code}`);

              if (event.nativeEvent.code === "KeyC") {
                setIsClaiming(false);
              }
            }}
            style={{ backgroundColor: "#3b82f6", height: 60 }}
          />
        </ScrollView>
      </View>
    </View>
  );
};

AppRegistry.registerComponent("KeyDownEventsApp", () => App);
AppRegistry.runApplication("KeyDownEventsApp", { initialProps: {}, rootTag: 1 });
