import { useState } from "react";
import { AppRegistry, Pressable } from "react-native";
import { isRNRuntime, isUIRuntime, scheduleOnRN, scheduleOnUI } from "react-native-worklets";

const capturedBase = 40;
const uiTimerDelayMs = 250;

const report = (uiRuntimeResult: string): void => {
  console.log(`worklets: ${uiRuntimeResult}, reported on the RN runtime ${String(isRNRuntime())}`);
};

const startUITimer = (): void => {
  scheduleOnUI((delayMs: number) => {
    "worklet";
    const start = performance.now();
    setTimeout(() => {
      scheduleOnRN(report, `UI timer fired ${String(performance.now() - start >= delayMs)}`);
    }, delayMs);
  }, uiTimerDelayMs);
};

// The press changes the color, so the window presents a frame that ends the idle span the scenario measures.
const WorkletsApp = (): React.JSX.Element => {
  const [isPressed, setIsPressed] = useState(false);
  const handlePress = (): void => {
    setIsPressed(true);
    startUITimer();
  };

  return <Pressable onPress={handlePress} style={{ backgroundColor: isPressed ? "#98c379" : "#0f172a", flex: 1 }} />;
};

AppRegistry.registerComponent("Worklets", () => WorkletsApp);
AppRegistry.runApplication("Worklets", { initialProps: {}, rootTag: 1 });

console.log("worklets: started");
scheduleOnUI((offset: number) => {
  "worklet";
  scheduleOnRN(report, `UI runtime ${String(isUIRuntime())} computed ${String(capturedBase + offset)}`);
}, 2);
