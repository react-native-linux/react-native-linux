// Issue #984: a press on a <Text> nested in another <Text> reaches the nested one, wherever its glyphs are drawn.
// Each row is a 60-point line of 32-point text, so a step's y names the row it presses.
import { AppRegistry, Image, Pressable, Text, View } from "react-native";
import { useEffect, useState } from "react";

let docsPresses = 0;
let selectablePresses = 0;

const log = (line: string): void => {
  console.log(`nested-text-press: ${line}`);
};

const imageSource = {
  uri: "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAYAAACp8Z5+AAAAI0lEQVR42mN4kFP6H4RnHK4EYwYMgcT17/+D8NMD1WCMIQAAB04uwc/TYjYAAAAASUVORK5CYII=",
};
const link = { color: "#2563eb", textDecorationLine: "underline" } as const;
const row = (top: number) => ({ fontSize: 32, left: 20, lineHeight: 60, position: "absolute", top }) as const;

const PressedLookLink = (): React.JSX.Element => {
  const [isPressed, setIsPressed] = useState(false);

  return (
    <Text
      onPress={() => log("press restyled")}
      onPressIn={() => {
        setIsPressed(true);
        log("pressIn restyled");
      }}
      onPressOut={() => setIsPressed(false)}
      style={[link, isPressed ? { backgroundColor: "#bfdbfe", fontWeight: "bold" } : null]}
    >
      restyled link
    </Text>
  );
};

const App = (): React.JSX.Element => {
  useEffect(() => {
    log("committed");
  }, []);

  return (
    <View style={{ backgroundColor: "white", flex: 1 }}>
      <Text style={row(0)}>
        Read the{" "}
        <Text
          onPress={() => {
            docsPresses += 1;
            log(`press docs ${docsPresses}`);
          }}
          style={link}
        >
          documentation
        </Text>{" "}
        now
      </Text>
      <Text style={[row(60), { width: 300 }]}>
        A{" "}
        <Text onPress={() => log("press wrapped")} style={link}>
          wrapped link goes on
        </Text>
      </Text>
      <Text onPress={() => log("press outer")} style={row(180)}>
        Outer with a <Text style={{ fontWeight: "bold" }}>plain fragment</Text>
      </Text>
      <Pressable onPress={() => log("press pressable")} style={{ height: 60, left: 20, position: "absolute", top: 240 }}>
        <Text style={{ fontSize: 32, lineHeight: 60 }}>
          Button with a{" "}
          <Text disabled onPress={() => log("press disabled")} style={{ fontWeight: "bold" }}>
            disabled link
          </Text>
        </Text>
      </Pressable>
      <Text style={row(300)}>
        <Text onPress={() => log("press image")}>
          <Image source={imageSource} style={{ height: 40, width: 100 }} />
        </Text>
        <Text onPress={() => log("press neighbour")} style={link}>
          neighbour
        </Text>
      </Text>
      <Text style={row(360)}>
        A <PressedLookLink />
      </Text>
      <View pointerEvents="none" style={{ left: 0, position: "absolute", right: 0, top: 420 }}>
        <Text onPress={() => log("press ignored")} style={{ fontSize: 32, lineHeight: 60 }}>
          <Text onPress={() => log("press ignored")}>No pointer events here</Text>
        </Text>
      </View>
      <Text selectable style={row(480)}>
        Select{" "}
        <Text onPress={() => {
            selectablePresses += 1;
            log(`press selectable ${selectablePresses}`);
          }}
          style={link}
        >
          across this link
        </Text>{" "}
        to the end
      </Text>
    </View>
  );
};

AppRegistry.registerComponent("NestedTextPress", () => App);
AppRegistry.runApplication("NestedTextPress", { initialProps: {}, rootTag: 1 });
