// Issue #266: Tab reaches the links inside text, Enter opens them, and a link below the fold is scrolled to by its own
// lines, not by the paragraph around it. The view around them hears each focus and blur.
import { AppRegistry, ScrollView, Text, View } from "react-native";
import { useEffect } from "react";

const log = (line: string): void => {
  console.log(`link-focus: ${line}`);
};

const link = { color: "#2563eb", textDecorationLine: "underline" } as const;
const filler = Array.from({ length: 20 }, (_, index) => `line ${index}\n`).join("");

const App = (): React.JSX.Element => {
  useEffect(() => {
    log("committed");
  }, []);

  return (
    <View onBlur={() => log("blur")} onFocus={() => log("focus")} style={{ backgroundColor: "white", flex: 1 }}>
      <ScrollView
        onScroll={(event) => log(`scroll ${Math.round(event.nativeEvent.contentOffset.y)}`)}
        style={{ flexGrow: 0, height: 200 }}
      >
        <Text style={{ fontSize: 24, lineHeight: 40 }}>
          <Text onPress={() => log("press first")} style={link}>
            first link
          </Text>
          {"\n"}
          <Text disabled onPress={() => log("press disabled")} style={link}>
            disabled link
          </Text>
          {"\n"}
          {filler}
          <Text onPress={() => log("press last")} style={link}>
            last link
          </Text>
          {"\n"}
          {filler}
        </Text>
      </ScrollView>
    </View>
  );
};

AppRegistry.registerComponent("LinkFocus", () => App);
AppRegistry.runApplication("LinkFocus", { initialProps: {}, rootTag: 1 });
