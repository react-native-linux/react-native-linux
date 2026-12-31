// Issue #840: a wheel or a touchpad pan scrolls the deepest view under the pointer that can scroll on its axis. The page
// is a chat reply: a wide code block that only scrolls sideways, an empty editor, a read-only field that overflows,
// and the same field in a row that scrolls sideways.
//
// The fast deceleration ends one glide before the next gesture. Pressing the blue square opens the same content in a
// <Modal>, over the page.
import { AppRegistry, Modal, Pressable, ScrollView, TextInput, View } from "react-native";
import { useEffect, useState } from "react";
import type { NativeScrollEvent, NativeSyntheticEvent } from "react-native";

const BURST_GAP_MS = 400;
const FAST_DECELERATION = 0.99;

let lastLine = "";
let lastName = "";
let lastTime = 0;

const log = (line: string): void => {
  console.log(`scroll-axis-routing: ${line}`);
};

/** Logs which view moved on which axis, once per gesture, and any two views that move at the same time. */
const reportScroll = (name: string) => {
  const last = { x: 0, y: 0 };

  return ({ nativeEvent }: NativeSyntheticEvent<NativeScrollEvent>): void => {
    const { x, y } = nativeEvent.contentOffset;
    const line = `${name}${x === last.x ? "" : " x"}${y === last.y ? "" : " y"}`;
    const isBurst = Date.now() - lastTime < BURST_GAP_MS;

    last.x = x;
    last.y = y;

    if (isBurst && lastName !== name) {
      log("two views moved");
    }

    if (!isBurst || line !== lastLine) {
      log(line);
    }

    lastLine = line;
    lastName = name;
    lastTime = Date.now();
  };
};

const colors = ["#e06c75", "#98c379", "#61afef", "#e5c07b"] as const;
const longText = Array.from({ length: 30 }, (_, index) => `line ${index}`).join("\n");

const Reply = ({ name }: { readonly name: string }): React.JSX.Element => {
  const [reports] = useState(() => ({
    code: reportScroll(`${name} code`),
    field: reportScroll(`${name} field`),
    page: reportScroll(name),
    row: reportScroll(`${name} row`),
  }));

  return (
    <ScrollView decelerationRate={FAST_DECELERATION} onScroll={reports.page} style={{ backgroundColor: "white", flex: 1 }}>
      <ScrollView decelerationRate={FAST_DECELERATION} horizontal onScroll={reports.code} onScrollBeginDrag={() => log(`${name} code drag`)} style={{ flexGrow: 0, height: 160 }}>
        {Array.from({ length: 20 }, (_, index) => (
          <View key={index} style={{ backgroundColor: colors[index % colors.length], height: 160, width: 150 }} />
        ))}
      </ScrollView>
      <TextInput multiline style={{ backgroundColor: "#eeeeee", height: 100 }} />
      <TextInput editable={false} multiline onScroll={reports.field} style={{ height: 100 }} value={longText} />
      <ScrollView decelerationRate={FAST_DECELERATION} horizontal onScroll={reports.row} style={{ flexGrow: 0, height: 100 }}>
        <TextInput editable={false} multiline onScroll={reports.field} style={{ height: 100, width: 200 }} value={longText} />
        <View style={{ width: 2000 }} />
      </ScrollView>
      <View style={{ height: 2000 }} />
    </ScrollView>
  );
};

const App = (): React.JSX.Element => {
  const [isOpen, setIsOpen] = useState(false);

  useEffect(() => {
    log("committed");
  }, []);

  return (
    <View style={{ flex: 1 }}>
      <Reply name="page" />
      <Pressable onPress={() => setIsOpen(true)} style={{ backgroundColor: "#3b82f6", height: 60, left: 500, position: "absolute", top: 300, width: 60 }} />
      <Modal animationType="none" onShow={() => log("show")} transparent visible={isOpen}>
        <Reply name="modal" />
      </Modal>
    </View>
  );
};

AppRegistry.registerComponent("ScrollAxisRouting", () => App);
AppRegistry.runApplication("ScrollAxisRouting", { initialProps: {}, rootTag: 1 });
