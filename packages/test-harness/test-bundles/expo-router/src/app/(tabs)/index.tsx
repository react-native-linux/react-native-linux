import { Pressable, Text } from "react-native";
import { router, useFocusEffect } from "expo-router";
import { useCallback } from "react";

export default function Messages() {
  useFocusEffect(useCallback(() => console.log("router: messages"), []));
  return (
    <Pressable role="button" onPress={() => router.push("/details")} style={{ padding: 16 }}>
      <Text style={{ color: "#1262c0" }}>Open details</Text>
    </Pressable>
  );
}
