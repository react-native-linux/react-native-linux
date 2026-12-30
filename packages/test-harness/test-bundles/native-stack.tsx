import { NavigationContainer, useIsFocused } from "@react-navigation/native";
import { createNativeStackNavigator } from "@react-navigation/native-stack";
import { AppRegistry, Pressable, Text, View, useWindowDimensions } from "react-native";
import { useRef } from "react";

const Stack = createNativeStackNavigator<{ Threads: undefined; Settings: undefined }>();

function Title() {
  const title = useRef<View>(null);
  const { width } = useWindowDimensions();
  return (
    <View
      ref={title}
      collapsable={false}
      onLayout={() => title.current?.measureInWindow((left) => console.log(`stack: title ${left} at ${width}`))}
    >
      <Text>Threads</Text>
    </View>
  );
}

function Threads() {
  const row = useRef<View>(null);
  if (!useIsFocused()) return null;
  return (
    <View
      ref={row}
      collapsable={false}
      style={{ marginHorizontal: 4, height: 48 }}
      onLayout={() => row.current?.measureInWindow((left, top, width) => console.log(`stack: row ${left},${top} width ${width}`))}
    >
      <Text>Review calendar</Text>
    </View>
  );
}

function Settings() {
  return <Text onLayout={() => console.log("stack: settings laid out")}>Preferences</Text>;
}

function App() {
  return (
    <NavigationContainer onStateChange={(state) => console.log(`stack: depth ${state?.routes.length}`)}>
      {/* The default Android medium family is unregistered on Linux (#910). */}
      <Stack.Navigator screenOptions={{ headerTitleStyle: { fontFamily: "sans-serif" } }}>
        <Stack.Screen
          name="Threads"
          component={Threads}
          options={({ navigation }) => ({
            headerTitle: Title,
            headerRight: () => (
              <Pressable
                accessibilityRole="button"
                accessibilityLabel="Open settings"
                onPress={() => navigation.push("Settings")}
                style={{ width: 96, height: 48, justifyContent: "center" }}
              >
                <Text>Settings</Text>
              </Pressable>
            ),
          })}
        />
        <Stack.Screen name="Settings" component={Settings} />
      </Stack.Navigator>
    </NavigationContainer>
  );
}

AppRegistry.registerComponent("Stack", () => App);
AppRegistry.runApplication("Stack", { rootTag: 1 });
