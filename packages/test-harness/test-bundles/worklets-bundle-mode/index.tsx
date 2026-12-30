import { AppRegistry, Pressable, TurboModuleRegistry } from "react-native";
import { createWorkletRuntime, getRuntimeKind, runOnRuntimeAsync, runOnUIAsync } from "react-native-worklets";
import type { TurboModule } from "react-native";
import { reportRuntime } from "./report-runtime.ts";

interface DevSettings extends TurboModule {
  readonly reload: () => void;
}

const reload = (): void => TurboModuleRegistry.getEnforcing<DevSettings>("DevSettings").reload();
const App = (): React.JSX.Element => <Pressable onPress={reload} style={{ flex: 1 }} />;

AppRegistry.registerComponent("BundleMode", () => App);
AppRegistry.runApplication("BundleMode", { initialProps: {}, rootTag: 1 });

const worker = createWorkletRuntime({ name: "bundle-worker" });

const checkRuntimes = async (): Promise<void> => {
  const uiResult = await runOnUIAsync(() => {
    "worklet";
    return reportRuntime();
  });
  const workerResult = await runOnRuntimeAsync(worker, () => {
    "worklet";
    console.log("bundle mode: worker log");
    return reportRuntime();
  });
  console.log(`bundle mode: UI ${uiResult}, worker ${workerResult}, RN ${String(getRuntimeKind())}`);
};

void checkRuntimes();
