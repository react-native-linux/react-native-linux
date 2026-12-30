import { BlurView } from "expo-blur";
import { ScrollView, Text, View } from "react-native";
import { useEffect, useRef } from "react";
import { registerRootComponent } from "expo";

const App = (): React.JSX.Element => {
  const list = useRef<ScrollView>(null);
  const reported = useRef(false);
  useEffect(() => {
    let frame = 0;
    let request = 0;
    const scroll = (): void => {
      frame += 1;
      list.current?.scrollTo({ animated: false, y: (frame * 3) % 1440 });
      request = requestAnimationFrame(scroll);
    };
    request = requestAnimationFrame(scroll);
    console.log("blur: scrolling");
    return () => cancelAnimationFrame(request);
  }, []);

  return (
    <View style={{ flex: 1 }}>
      <ScrollView ref={list} style={{ flex: 1 }} onScroll={({ nativeEvent }) => {
        if (!reported.current && nativeEvent.contentOffset.y >= 720) {
          reported.current = true;
          console.log("blur: scrolled 720 pixels");
        }
      }}>
        {Array.from({ length: 60 }, (_, index) => (
          <View key={index} style={{ height: 48, backgroundColor: index % 2 === 0 ? "#2166aa" : "#f8b457" }} />
        ))}
      </ScrollView>
      <BlurView intensity={80} tint="dark" pointerEvents="none"
        style={{ position: "absolute", bottom: 0, width: "100%", height: 80, alignItems: "center", justifyContent: "center" }}>
        <Text style={{ color: "white", fontSize: 20 }}>Play       Progress       Settings</Text>
      </BlurView>
    </View>
  );
};

registerRootComponent(App);
