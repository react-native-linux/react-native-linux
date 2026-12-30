import { AppRegistry, Text } from "react-native";
import { type HybridObject, NitroModules } from "react-native-nitro-modules";
import { reloadTitle } from "./reload-title.ts";

interface HybridMath extends HybridObject<{ android: "c++"; ios: "c++" }> {
  add(left: number, right: number): number;
}

const buffer = NitroModules.createNativeArrayBuffer(8);
const math = NitroModules.createHybridObject<HybridMath>("Math");
const hasCamera = NitroModules.hasHybridObject("Camera");
console.log(`nitro: ${reloadTitle} ${buffer.byteLength} bytes Math=${math.add(20, 22)} Camera=${hasCamera}`);

const NitroReloadApp = (): React.JSX.Element => (
  <Text style={{ color: "#f8fafc", fontSize: 24, padding: 24 }}>{reloadTitle}</Text>
);

AppRegistry.registerComponent("NitroReload", () => NitroReloadApp);
AppRegistry.runApplication("NitroReload", { initialProps: {}, rootTag: 1 });
