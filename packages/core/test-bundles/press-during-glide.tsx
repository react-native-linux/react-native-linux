// Issue #1104: a row gets the press that lands on it while its list glides, and the one right after the glide.
import { AppRegistry, Pressable, ScrollView } from "react-native";
import { useEffect, useRef } from "react";

const BUSY_GLIDE = 5;
const BUSY_MS = 700;

const log = (line: string): void => {
  console.log(`press-during-glide: ${line}`);
};

const App = (): React.JSX.Element => {
  const glides = useRef(0);
  const isGliding = useRef(false);
  const presses = useRef(0);

  useEffect(() => {
    log("committed");
  }, []);

  return (
    <ScrollView
      onMomentumScrollBegin={() => {
        glides.current += 1;
        isGliding.current = true;
        log(`glide ${glides.current} begins`);

        // The end of this glide and the click after it wait together, so the click is handled right after the end.
        const busyUntil = performance.now() + (glides.current === BUSY_GLIDE ? BUSY_MS : 0);

        while (performance.now() < busyUntil);
      }}
      onMomentumScrollEnd={() => {
        isGliding.current = false;
        log(`glide ${glides.current} ends`);
      }}
      style={{ width: 400 }}
    >
      <Pressable
        onPress={() => {
          presses.current += 1;
          log(`press ${presses.current}`);
        }}
        onPressIn={() => log(isGliding.current ? "pressIn while gliding" : "pressIn at rest")}
        onPressOut={() => log("pressOut")}
        style={{ backgroundColor: "#61afef", height: 3000 }}
      />
    </ScrollView>
  );
};

AppRegistry.registerComponent("PressDuringGlide", () => App);
AppRegistry.runApplication("PressDuringGlide", { initialProps: {}, rootTag: 1 });
