import { Stack } from "expo-router";
import { Text } from "react-native";

function InboxTitle() {
  return <Text role="heading" style={{ fontSize: 18 }} onLayout={() => console.log("router: header")}>Inbox</Text>;
}

export default function RootLayout() {
  return (
    <Stack screenOptions={{ headerTitleStyle: { fontFamily: "sans-serif" } }}>
      <Stack.Screen name="(tabs)" options={{ headerTitle: InboxTitle }} />
      <Stack.Screen name="details" options={{ title: "Details" }} />
    </Stack>
  );
}
