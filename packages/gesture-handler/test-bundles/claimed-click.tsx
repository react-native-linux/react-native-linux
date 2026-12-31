import { AppRegistry, Pressable, StyleSheet, Switch, View } from "react-native";
import { Gesture, GestureDetector, GestureHandlerRootView } from "react-native-gesture-handler";
import { useEffect, useState } from "react";

const minimumDurationMilliseconds = 500;
let toggles = 0;
let clicks = 0;
let presses = 0;

const styles = StyleSheet.create({
  board: { height: 120, left: 0, position: "absolute", top: 60, width: 500 },
  row: { backgroundColor: "#3b82f6", height: 80, left: 100, position: "absolute", top: 220, width: 300 },
  rowButton: { height: 80, width: 300 },
  root: { flex: 1 },
  taps: { backgroundColor: "#f97316", height: 80, left: 100, position: "absolute", top: 340, width: 300 },
  switch: { height: 40, left: 100, position: "absolute", top: 40, width: 80 },
  tile: { backgroundColor: "#22c55e", height: 80, left: 260, position: "absolute", top: 20, width: 160 },
});

const pan = Gesture.Pan()
  .runOnJS(true)
  .onStart(() => {
    console.log("claimed: pan start");
  });

const longPress = Gesture.LongPress()
  .runOnJS(true)
  .minDuration(minimumDurationMilliseconds)
  .onEnd((_event, success) => {
    console.log(`claimed: long press end success=${String(success)}`);
  });

const tapTwice = Gesture.Tap().numberOfTaps(2).runOnJS(true);

// Exclusive holds the single tap back until the double tap fails; its claim must not outlive its own contact.
const tapOnce = Gesture.Tap()
  .runOnJS(true)
  .onStart(() => {
    console.log("claimed: single tap");
  });

const taps = Gesture.Exclusive(tapTwice, tapOnce);

const onValueChange = (value: boolean): void => {
  toggles += 1;
  console.log(`claimed: toggle ${toggles} value=${String(value)}`);
};

const onClick = (): void => {
  clicks += 1;
  console.log(`claimed: click ${clicks}`);
};

const onPress = (): void => {
  presses += 1;
  console.log(`claimed: press ${presses}`);
};

const onPressOut = (): void => {
  console.log("claimed: press out");
};

const ClaimedClickApp = (): React.JSX.Element => {
  const [value, setValue] = useState(false);
  useEffect(() => {
    console.log("claimed: committed");
  }, []);

  return (
    <GestureHandlerRootView style={styles.root}>
      <GestureDetector gesture={pan}>
        <View style={styles.board}>
          <Switch
            onValueChange={(next) => {
              onValueChange(next);
              setValue(next);
            }}
            style={styles.switch}
            value={value}
          />
          <View onClick={onClick} style={styles.tile} />
        </View>
      </GestureDetector>
      <GestureDetector gesture={longPress}>
        <View style={styles.row}>
          <Pressable onPress={onPress} onPressOut={onPressOut} style={styles.rowButton} />
        </View>
      </GestureDetector>
      <GestureDetector gesture={taps}>
        <View style={styles.taps} />
      </GestureDetector>
    </GestureHandlerRootView>
  );
};

AppRegistry.registerComponent("ClaimedClick", () => ClaimedClickApp);
AppRegistry.runApplication("ClaimedClick", { initialProps: {}, rootTag: 1 });
