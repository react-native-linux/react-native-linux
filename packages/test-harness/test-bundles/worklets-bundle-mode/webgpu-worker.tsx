import { useEffect, useRef, useState } from "react";
import { AppRegistry, Pressable, TurboModuleRegistry, type TurboModule } from "react-native";
import { Canvas, type CanvasRef, installWebGPU } from "react-native-webgpu";
import { createWorkletRuntime, scheduleOnRN, scheduleOnRuntime } from "react-native-worklets";
import { keepWorkPending, startScene } from "./webgpu-worker-scene.ts";

interface DevSettings extends TurboModule {
  readonly reload: () => void;
}

const worker = createWorkletRuntime({ name: "webgpu-worker" });
const log = (line: string): void => console.log(`webgpu-worker: ${line}`);

const reload = (line: string): void => {
  log(line);
  TurboModuleRegistry.getEnforcing<DevSettings>("DevSettings").reload();
};

const reloadWithWorkPending = (): void =>
  scheduleOnRuntime(worker, () => {
    "worklet";
    keepWorkPending((line) => scheduleOnRN(reload, line));
  });

const App = (): React.JSX.Element => {
  const canvas = useRef<CanvasRef>(null);
  const [isResized, setResized] = useState(false);

  useEffect(() => {
    const context = canvas.current?.getContext("webgpu");

    if (!context) {
      throw new Error("no webgpu context");
    }

    const onDrawn = (line: string): void => {
      log(line);
      setResized(true);
    };

    scheduleOnRuntime(worker, () => {
      "worklet";
      installWebGPU();
      startScene(context, (line) => scheduleOnRN(onDrawn, line)).catch((error: unknown) =>
        scheduleOnRN(log, `FAILED ${String(error)}`),
      );
    });
  }, []);

  return (
    <Pressable onPress={reloadWithWorkPending} style={{ backgroundColor: "#ffffff", flex: 1 }}>
      <Canvas ref={canvas} style={isResized ? { height: 120, width: 160 } : { height: 80, width: 120 }} />
    </Pressable>
  );
};

AppRegistry.registerComponent("WebGPUWorker", () => App);
AppRegistry.runApplication("WebGPUWorker", { initialProps: {}, rootTag: 1 });
