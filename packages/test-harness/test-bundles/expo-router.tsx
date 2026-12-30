import { AppRegistry, Pressable, Text } from "react-native";
import { ExpoRoot, Stack, Tabs, router, useFocusEffect } from "expo-router";
import { screensEnabled } from "react-native-screens";
import { useCallback } from "react";

function InboxTitle() {
  return <Text role="heading" style={{ fontSize: 18 }} onLayout={() => console.log("router: header")}>Inbox</Text>;
}

function RootLayout() {
  return (
    <Stack screenOptions={{ headerTitleStyle: { fontFamily: "sans-serif" } }}>
      <Stack.Screen name="(tabs)" options={{ headerTitle: InboxTitle }} />
      <Stack.Screen name="details" options={{ title: "Details" }} />
    </Stack>
  );
}

function TabLayout() {
  return (
    <Tabs
      screenOptions={{
        headerShown: false,
        tabBarIconStyle: { display: "none" },
        tabBarLabelStyle: { fontFamily: "sans-serif" },
      }}
    >
      <Tabs.Screen name="index" options={{ title: "Messages" }} />
      <Tabs.Screen name="saved" options={{ title: "Saved" }} />
    </Tabs>
  );
}

function Messages() {
  useFocusEffect(useCallback(() => console.log("router: messages"), []));
  return (
    <Pressable role="button" onPress={() => router.push("/details")} style={{ padding: 16 }}>
      <Text style={{ color: "#1262c0" }}>Open details</Text>
    </Pressable>
  );
}

const routes = new Map([
  ["./_layout.tsx", RootLayout],
  ["./(tabs)/_layout.tsx", TabLayout],
  ["./(tabs)/index.tsx", Messages],
  ["./(tabs)/saved.tsx", () => <Text style={{ padding: 16 }} onLayout={() => console.log("router: saved")}>Saved messages</Text>],
  ["./details.tsx", () => <Text style={{ padding: 16 }} onLayout={() => console.log("router: details")}>Message details</Text>],
]);

const context = Object.assign((key: string) => ({ default: routes.get(key) }), {
  keys: () => [...routes.keys()],
  resolve: (key: string) => key,
  id: "routes",
});

console.log(`router: native screens ${screensEnabled()}`);
AppRegistry.registerComponent("Router", () => () => <ExpoRoot context={context} />);
AppRegistry.runApplication("Router", { rootTag: 1 });
