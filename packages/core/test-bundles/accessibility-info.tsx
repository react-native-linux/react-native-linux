import { AccessibilityInfo, AppRegistry, DeviceEventEmitter, View } from "react-native";
import { useEffect } from "react";

const report = (message: string): void => {
  console.log(`accessibility-info: ${message}`);
};

const verifyAccessibilityInfo = async (): Promise<void> => {
  const settings = await Promise.all([
    AccessibilityInfo.isScreenReaderEnabled(),
    AccessibilityInfo.isBoldTextEnabled(),
    AccessibilityInfo.isGrayscaleEnabled(),
    AccessibilityInfo.isInvertColorsEnabled(),
    AccessibilityInfo.isReduceMotionEnabled(),
    AccessibilityInfo.isReduceTransparencyEnabled(),
    AccessibilityInfo.isHighTextContrastEnabled(),
    AccessibilityInfo.isDarkerSystemColorsEnabled(),
    AccessibilityInfo.prefersCrossFadeTransitions(),
  ]);
  const timeout = await AccessibilityInfo.getRecommendedTimeoutMillis(1234);

  if (settings.some((enabled) => enabled !== false) || timeout !== 1234) {
    throw new Error("AccessibilityInfo returned unexpected values");
  }

  const subscription = AccessibilityInfo.addEventListener("screenReaderChanged", (enabled) => {
    report(`screen reader event ${String(enabled)}`);
  });
  DeviceEventEmitter.emit("screenReaderChanged", true);
  subscription.remove();
  DeviceEventEmitter.emit("screenReaderChanged", false);
  AccessibilityInfo.announceForAccessibility("accessibility-info announcement");
  AccessibilityInfo.announceForAccessibilityWithOptions("accessibility-info announcement", { queue: true });
  AccessibilityInfo.setAccessibilityFocus(1);
  report("verified");
};

const AccessibilityInfoApp = (): React.JSX.Element => {
  useEffect(() => {
    void verifyAccessibilityInfo();
  }, []);

  return <View style={{ flex: 1 }} />;
};

AppRegistry.registerComponent("AccessibilityInfoApp", () => AccessibilityInfoApp);
AppRegistry.runApplication("AccessibilityInfoApp", { initialProps: {}, rootTag: 1 });
