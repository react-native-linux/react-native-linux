import { NavigationContainer } from "@react-navigation/native";
import { createNativeStackNavigator, type NativeStackScreenProps } from "@react-navigation/native-stack";
import { AppRegistry, Text, TextInput } from "react-native";
import { useEffect, useRef } from "react";

type Screens = { Board: undefined; Settings: undefined; More: undefined };

const Stack = createNativeStackNavigator<Screens>();

function Field({ name, onSubmit, keepFocus }: { name: string; onSubmit: () => void; keepFocus?: boolean }) {
  const field = useRef<TextInput>(null);
  useEffect(() => field.current?.focus(), []);
  return (
    <TextInput
      ref={field}
      submitBehavior="submit"
      style={{ height: 48, margin: 8 }}
      onFocus={() => console.log(`stack: ${name} focus`)}
      onBlur={() => (keepFocus === true ? field.current?.focus() : undefined)}
      onKeyPress={(event) => console.log(`stack: ${name} key ${event.nativeEvent.key}`)}
      onSubmitEditing={onSubmit}
    />
  );
}

/** The board takes focus back from its own `onBlur`, as Suuudokuuu's hidden field does. */
function Board({ navigation }: NativeStackScreenProps<Screens, "Board">) {
  return <Field name="board" keepFocus onSubmit={() => navigation.push("Settings")} />;
}

function Settings({ navigation }: NativeStackScreenProps<Screens, "Settings">) {
  return <Field name="settings" onSubmit={() => navigation.push("More")} />;
}

function More() {
  return <Text onLayout={() => console.log("stack: more laid out")}>More</Text>;
}

function App() {
  return (
    <NavigationContainer>
      {/* The default Android medium family is unregistered on Linux (#910). */}
      <Stack.Navigator screenOptions={{ headerTitleStyle: { fontFamily: "sans-serif" } }}>
        <Stack.Screen name="Board" component={Board} />
        <Stack.Screen name="Settings" component={Settings} />
        <Stack.Screen name="More" component={More} />
      </Stack.Navigator>
    </NavigationContainer>
  );
}

AppRegistry.registerComponent("StackFocus", () => App);
AppRegistry.runApplication("StackFocus", { rootTag: 1 });
