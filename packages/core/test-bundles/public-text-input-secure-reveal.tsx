import { AppRegistry, TextInput, View } from "react-native";
import { useState } from "react";

const trace = (message: string): void => console.log(`public-text-input-secure-reveal: ${message}`);

const TextInputSecureRevealApp = (): React.JSX.Element => {
  const [secure, setSecure] = useState(true);

  return (
    <View onLayout={() => trace("committed")} style={{ flex: 1, padding: 20 }}>
      <TextInput
        onChange={({ nativeEvent: { eventCount, text } }) => {
          trace(`change ${eventCount} ${JSON.stringify(text)}`);
          if (eventCount === 1 && text === "p") {
            setSecure(false);
          }
        }}
        onFocus={() => trace("focused")}
        onSelectionChange={({ nativeEvent: { selection } }) => {
          if (!secure && selection.start === 0 && selection.end === 0) {
            trace("selection reset after reveal");
          }
        }}
        secureTextEntry={secure}
        style={{ height: 48, width: 240 }}
        value=""
      />
    </View>
  );
};

AppRegistry.registerComponent("PublicTextInputSecureReveal", () => TextInputSecureRevealApp);
AppRegistry.runApplication("PublicTextInputSecureReveal", { initialProps: {}, rootTag: 1 });
