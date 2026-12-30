import { Tabs } from "expo-router";

export default function TabLayout() {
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
