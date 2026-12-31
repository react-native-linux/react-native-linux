import Animated, { useAnimatedProps, useAnimatedStyle, useSharedValue } from "react-native-reanimated";
import { AppRegistry, Pressable, StyleSheet, TextInput } from "react-native";

const AnimatedTextInput = Animated.createAnimatedComponent(TextInput);

const before = { colour: "#f87171", label: "#111111" };
const after = { colour: "#4ade80", label: "#00ff00" };

const styles = StyleSheet.create({
  field: { color: "#ffffff", fontSize: 24, height: 48, left: 40, position: "absolute", top: 100, width: 300 },
  panel: { height: 80, left: 40, position: "absolute", top: 160, width: 300 },
  root: { backgroundColor: "#0f172a", flex: 1 },
  text: { fontSize: 24, left: 40, position: "absolute", top: 40 },
});

const CommittedPropsApp = (): React.JSX.Element => {
  const colour = useSharedValue(before.colour);
  const label = useSharedValue(before.label);
  const textStyle = useAnimatedStyle(() => ({ color: colour.get() }));
  const panelStyle = useAnimatedStyle(() => ({ backgroundImage: `linear-gradient(${colour.get()}, #38bdf8)` }));
  const fieldProps = useAnimatedProps(() => ({ defaultValue: label.get(), text: label.get() }));

  return (
    <Pressable
      onPress={() => {
        colour.set(after.colour);
        label.set(after.label);
        console.log("committed-props: changed");
      }}
      style={styles.root}
    >
      <Animated.Text style={[styles.text, textStyle]}>Animated text</Animated.Text>
      <AnimatedTextInput animatedProps={fieldProps} editable={false} style={styles.field} />
      <Animated.View style={[styles.panel, panelStyle]} />
    </Pressable>
  );
};

AppRegistry.registerComponent("CommittedProps", () => CommittedPropsApp);
AppRegistry.runApplication("CommittedProps", { initialProps: {}, rootTag: 1 });
console.log("committed-props: started");
