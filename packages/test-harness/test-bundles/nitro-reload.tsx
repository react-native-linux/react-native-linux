import { AppRegistry, Text } from "react-native";
import { NitroModules } from "react-native-nitro-modules";
import { reloadTitle } from "./reload-title.ts";

const buffer = NitroModules.createNativeArrayBuffer(8);
console.log(`nitro: ${reloadTitle} ${buffer.byteLength} bytes`);

const NitroReloadApp = (): React.JSX.Element => <Text>{reloadTitle}</Text>;

AppRegistry.registerComponent("NitroReload", () => NitroReloadApp);
AppRegistry.runApplication("NitroReload", { initialProps: {}, rootTag: 1 });
