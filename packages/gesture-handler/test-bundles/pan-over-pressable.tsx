// Issue #168: pointer ownership between a gesture and a Pressable. A click on the Pressable is its press, because
// the pan never activates; a drag that activates the pan takes the pointer, so the Pressable reports pressOut and
// no second press, as RNGH cancels the JavaScript responder on Android and iOS.
// The click and the drag's press are held past Pressability's 130 ms minimum press duration
// (DEFAULT_MIN_PRESS_DURATION), counted from the traced pressIn: a shorter press defers pressOut on a timer that a
// loaded JavaScript thread can push past press or pan end, so only a held press logs one order every time (#740).
import { AppRegistry, Pressable, StyleSheet, View } from "react-native";
import { Gesture, GestureDetector, GestureHandlerRootView, PointerType } from "react-native-gesture-handler";
import { useEffect } from "react";

const activeOffsetX = 10;
let presses = 0;
let panBegins = 0;
let panEnds = 0;
let panStarts = 0;

const styles = StyleSheet.create({
  button: { backgroundColor: "#3b82f6", height: 80, width: 200 },
  filled: { backgroundColor: "#fff" },
  icon: { borderColor: "#fff", borderRadius: 24, borderWidth: 3, height: 48, left: 26, top: 16, width: 48 },
  rail: { backgroundColor: "#1e293b", height: 80, left: 100, position: "absolute", top: 100, width: 400 },
  root: { flex: 1 },
});

const log = (line: string): void => {
  console.log(`ownership: ${line}`);
};

const pan = Gesture.Pan()
  .runOnJS(true)
  .activeOffsetX([-activeOffsetX, activeOffsetX])
  .onBegin(() => {
    panBegins += 1;
    log(`pan begin ${panBegins}`);
  })
  .onStart((event) => {
    panStarts += 1;
    log(`pan source touch=${String(event.pointerType === PointerType.TOUCH)} start=${panStarts}`);
    log(`pan start mouse=${String(event.pointerType === PointerType.MOUSE)}`);
  })
  .onEnd((_event, success) => {
    panEnds += 1;
    log(`pan end success=${String(success)} count=${panEnds}`);
  });

const App = (): React.JSX.Element => {
  useEffect(() => {
    log("committed");
  }, []);

  return (
    <GestureHandlerRootView style={styles.root}>
      <GestureDetector gesture={pan}>
        <View
          onPointerCancel={(event) => log(`cancel ${event.nativeEvent.pointerType}`)}
          onPointerDown={(event) => log(`down ${event.nativeEvent.pointerType}`)}
          onPointerUp={(event) => log(`up ${event.nativeEvent.pointerType} x=${event.nativeEvent.clientX}`)}
          style={styles.rail}
        >
          <Pressable
            onPress={() => {
              presses += 1;
              log(`press ${presses}`);
            }}
            onPressIn={() => log("pressIn")}
            onPressOut={() => log("pressOut")}
            style={styles.button}
          >
            {({ pressed }) =>
              pressed ? (
                <View key="filled" onLayout={() => log("filled icon mounted")} style={[styles.icon, styles.filled]} />
              ) : (
                <View key="outline" onPointerDown={() => log("outline icon down")} style={styles.icon} />
              )
            }
          </Pressable>
        </View>
      </GestureDetector>
    </GestureHandlerRootView>
  );
};

AppRegistry.registerComponent("Ownership", () => App);
AppRegistry.runApplication("Ownership", { initialProps: {}, rootTag: 1 });
