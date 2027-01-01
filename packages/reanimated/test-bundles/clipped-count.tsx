// A `useFrameCallback` that commits a text scrolled out of view: each commit mounts and damages nothing, so no turn
// early in the refresh may tick the callback again for it (#1005). Ninety calls take at least 1400ms of a 60 Hz output.
import { AppRegistry, ScrollView, StyleSheet, Text, View } from "react-native";
import { useFrameCallback, useSharedValue } from "react-native-reanimated";
import { useEffect, useState } from "react";
import { scheduleOnRN } from "react-native-worklets";

const reportInterval = 30;
const lastReportedCall = 120;
const shortestNinetyCallsMilliseconds = 1400;

const styles = StyleSheet.create({
  count: { color: "#f8fafc" },
  root: { backgroundColor: "#0f172a", flex: 1 },
  scroller: { backgroundColor: "#1e293b", flexGrow: 0, height: 200 },
  spacer: { height: 400 },
});

const report = (message: string): void => {
  console.log(`reanimated-clipped-count: ${message}`);
};

const ClippedCountApp = (): React.JSX.Element => {
  const [shownCalls, setShownCalls] = useState(0);
  const calls = useSharedValue(0);
  const firstReportTimestamp = useSharedValue(0);

  useFrameCallback(({ timestamp }) => {
    "worklet";

    const call = calls.get() + 1;
    calls.set(call);
    scheduleOnRN(setShownCalls, call);

    if (call === reportInterval) {
      firstReportTimestamp.set(timestamp);
    }

    if (call === lastReportedCall && timestamp - firstReportTimestamp.get() < shortestNinetyCallsMilliseconds) {
      scheduleOnRN(report, "outran the display");
    }

    if (call % reportInterval === 0 && call <= lastReportedCall) {
      scheduleOnRN(report, `call ${String(call)}`);
    }
  });

  useEffect(() => {
    report("started");
  }, []);

  return (
    <View style={styles.root}>
      <ScrollView style={styles.scroller}>
        <View style={styles.spacer} />
        <Text style={styles.count}>{shownCalls}</Text>
      </ScrollView>
    </View>
  );
};

AppRegistry.registerComponent("ClippedCount", () => ClippedCountApp);
AppRegistry.runApplication("ClippedCount", { initialProps: {}, rootTag: 1 });
