import { BlurTargetView, BlurView, type BlurTint } from "expo-blur";
import { Pressable, StyleSheet, Text, View } from "react-native";
import { useEffect, useState } from "react";
import { registerRootComponent } from "expo";

const tints: readonly BlurTint[] = [
  "default", "light", "dark", "extraLight", "regular", "prominent",
  "systemUltraThinMaterial", "systemThinMaterial", "systemMaterial", "systemThickMaterial", "systemChromeMaterial",
  "systemUltraThinMaterialLight", "systemThinMaterialLight", "systemMaterialLight", "systemThickMaterialLight", "systemChromeMaterialLight",
  "systemUltraThinMaterialDark", "systemThinMaterialDark", "systemMaterialDark", "systemThickMaterialDark", "systemChromeMaterialDark",
];

const styles = StyleSheet.create({
  sample: { alignItems: "center", borderRadius: 18, height: 84, justifyContent: "center", margin: 8, width: 124 },
  pill: { alignItems: "center", backgroundColor: "rgba(25,31,45,0.72)", borderColor: "#8995ab", borderCurve: "continuous",
    borderRadius: 40, borderWidth: 1, height: 48, justifyContent: "center", maxWidth: 420, overflow: "hidden", width: "100%" },
});

const App = (): React.JSX.Element => {
  const [updated, setUpdated] = useState(false);
  useEffect(() => console.log(updated ? "blur: props updated" : "blur: mounted"), [updated]);
  return (
    <Pressable onPress={() => setUpdated(true)} style={{ width: 420, backgroundColor: "#172134" }}>
      <BlurTargetView style={{ position: "absolute", flexDirection: "row", height: 264 }}>
        {Array.from({ length: 42 }, (_, index) => (
          <View key={index} style={{ width: 10, backgroundColor: index % 2 === 0 ? "#2166aa" : "#f8b457" }} />
        ))}
      </BlurTargetView>
      {(["light", "dark"] as const).map((tint) => (
        <View key={tint} style={{ flexDirection: "row" }}>
          {[0, 50, 100].map((intensity) => (
            <BlurView key={intensity} style={styles.sample}
              intensity={!updated && tint === "light" ? 0 : intensity}
              tint={updated ? tint : "light"}>
              <Text style={{ color: tint === "dark" && intensity > 0 ? "white" : "black", fontSize: 18 }}>{intensity}</Text>
            </BlurView>
          ))}
        </View>
      ))}
      <View style={{ padding: 8 }}>
        <BlurView intensity={80} tint="dark" style={styles.pill}>
          <Text style={{ color: "white" }}>Play       Progress       Settings</Text>
        </BlurView>
      </View>
      <View style={{ backgroundColor: "#808080", flexDirection: "row", flexWrap: "wrap" }}>
        {tints.map((tint) => <BlurView key={tint} tint={tint} intensity={40} style={{ width: 48, height: 48, margin: 6, borderRadius: 8 }} />)}
      </View>
    </Pressable>
  );
};

registerRootComponent(App);
