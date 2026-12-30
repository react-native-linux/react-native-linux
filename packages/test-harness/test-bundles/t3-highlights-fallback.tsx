import { AppRegistry, Text } from "react-native";
import { NitroModules } from "react-native-nitro-modules";
import { useEffect } from "react";

const HIGHLIGHTS = "T3Highlights";
const available = NitroModules.hasHybridObject(HIGHLIGHTS);

const report = (line: string): void => {
  console.log(`t3-highlights-fallback: ${line}`);
};

const Lookup = (): React.JSX.Element | null => {
  useEffect(() => {
    report(`hasHybridObject ${HIGHLIGHTS} ${String(available)}`);
    try {
      NitroModules.createHybridObject(HIGHLIGHTS);
    } catch (error) {
      report(`createHybridObject threw: ${error instanceof Error ? error.message : String(error)}`);
    }
  }, []);

  return available ? null : (
    <Text style={{ color: "#f8fafc", fontSize: 24, padding: 24 }}>const answer = 42;</Text>
  );
};

AppRegistry.registerComponent("T3HighlightsFallback", () => Lookup);
AppRegistry.runApplication("T3HighlightsFallback", { initialProps: {}, rootTag: 1 });
