import { AppRegistry, TextInput, View } from "react-native";
import { useRef, useState } from "react";

const trace = (message: string): void => console.log(`public-text-input-read-only: ${message}`);

const TextInputReadOnlyApp = (): React.JSX.Element => {
  const [editable, setEditable] = useState(true);
  const singleFocusCount = useRef(0);
  const multilineFocusCount = useRef(0);

  return (
    <View onLayout={() => trace("committed")} style={{ backgroundColor: "#ffffff", flex: 1, padding: 20 }}>
      <TextInput
        accessible
        defaultValue="Single"
        onChangeText={(text) => trace(`single changed ${text}`)}
        onFocus={() => trace(`single focus ${++singleFocusCount.current}`)}
        onSelectionChange={({ nativeEvent: { selection } }) =>
          trace(`single selection ${selection.start}..${selection.end}`)
        }
        readOnly
        style={{ height: 48, width: 240 }}
      />
      <TextInput
        accessible
        accessibilityState={{ disabled: true }}
        defaultValue="Disabled"
        onFocus={() => trace("disabled focus")}
        style={{ height: 48, width: 240 }}
      />
      <TextInput
        accessible
        defaultValue="Second single"
        editable={false}
        onChangeText={(text) => trace(`second single changed ${text}`)}
        onFocus={() => trace("second single focus")}
        style={{ height: 48, width: 240 }}
      />
      <TextInput
        accessible
        defaultValue="Second multi"
        multiline
        onChangeText={(text) => trace(`second multiline changed ${text}`)}
        onFocus={() => trace("second multiline focus")}
        readOnly
        style={{ height: 80, width: 240 }}
      />
      <TextInput
        accessible
        defaultValue="Multi"
        editable={editable}
        multiline
        onBlur={() => setEditable(true)}
        onChange={({ nativeEvent: { eventCount, text } }) => {
          trace(`multiline change ${eventCount} ${text}`);
          if (text === "MultiSingleDraft") {
            setEditable(false);
          }
        }}
        onFocus={() => trace(`multiline focus ${++multilineFocusCount.current}`)}
        onSelectionChange={({ nativeEvent: { selection } }) =>
          trace(`multiline selection ${selection.start}..${selection.end}`)
        }
        style={{ height: 80, width: 240 }}
      />
      <TextInput
        accessible
        onChangeText={(text) => trace(`pasted ${text}`)}
        onFocus={() => trace("paste target focus")}
        style={{ height: 48, width: 240 }}
      />
    </View>
  );
};

AppRegistry.registerComponent("PublicTextInputReadOnly", () => TextInputReadOnlyApp);
AppRegistry.runApplication("PublicTextInputReadOnly", { initialProps: {}, rootTag: 1 });
