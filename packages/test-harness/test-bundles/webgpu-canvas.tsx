import { StrictMode, useEffect, useRef, useState } from "react";
import { AppRegistry, StyleSheet, TurboModuleRegistry, View, type TurboModule } from "react-native";
import { Canvas, type CanvasRef, type RNCanvasContext } from "react-native-webgpu";
import { reportFramePacing } from "./webgpu-pacing.ts";

interface DevSettingsSpec extends TurboModule {
  readonly reload: () => void;
}

interface Painting {
  readonly format: GPUTextureFormat;
  readonly alphaMode: GPUCanvasAlphaMode;
  readonly clear: GPUColorDict;
  readonly triangle: string;
}

type OpaqueStage = "oversized" | "compact" | "zero" | "full" | "hidden";

const BURST_LENGTH = 8;
const PENDING_COPY_BYTES = 64 * 1024 * 1024;

const translucent: Painting = {
  format: "bgra8unorm",
  alphaMode: "premultiplied",
  clear: { r: 102 / 255, g: 0, b: 0, a: 102 / 255 },
  triangle: "vec4f(0.0, 204.0 / 255.0, 102.0 / 255.0, 1.0)",
};

const opaque: Painting = {
  format: "rgba8unorm",
  alphaMode: "opaque",
  clear: { r: 0, g: 100 / 255, b: 200 / 255, a: 0 },
  triangle: "vec4f(250.0 / 255.0, 50.0 / 255.0, 0.0, 1.0)",
};

const opaqueBgra: Painting = { ...opaque, format: "bgra8unorm" };
const staleClear: GPUColorDict = { r: 1, g: 0, b: 1, a: 1 };

const report = (line: string): void => console.log(`webgpu-canvas: ${line}`);

const shader = (color: string): string => `
  @vertex fn vertex(@builtin(vertex_index) index: u32) -> @builtin(position) vec4f {
    var corners = array<vec2f, 3>(vec2f(-0.75, -0.6), vec2f(0.25, -0.6), vec2f(-0.75, 0.7));
    return vec4f(corners[index], 0.0, 1.0);
  }
  @fragment fn fragment() -> @location(0) vec4f {
    return ${color};
  }
`;

const contextOf = (canvas: CanvasRef | null): RNCanvasContext => {
  const context = canvas?.getContext("webgpu") ?? null;

  if (context === null) {
    throw new Error("no webgpu context");
  }

  return context;
};

const prepare = (device: GPUDevice, context: RNCanvasContext, painting: Painting): GPURenderPipeline => {
  const { format, alphaMode } = painting;
  context.configure({ device, format, alphaMode });
  const module = device.createShaderModule({ code: shader(painting.triangle) });

  return device.createRenderPipeline({
    layout: "auto",
    vertex: { module },
    fragment: { module, targets: [{ format }] },
  });
};

const paint = (
  device: GPUDevice,
  context: RNCanvasContext,
  pipeline: GPURenderPipeline,
  clear: GPUColorDict,
  frameCount: number,
): void => {
  for (let frame = 1; frame <= frameCount; frame += 1) {
    const isLast = frame === frameCount;
    const encoder = device.createCommandEncoder();
    const pass = encoder.beginRenderPass({
      colorAttachments: [
        {
          view: context.getCurrentTexture().createView(),
          clearValue: isLast ? clear : staleClear,
          loadOp: "clear",
          storeOp: "store",
        },
      ],
    });

    if (isLast) {
      pass.setPipeline(pipeline);
      pass.draw(3);
    }

    pass.end();
    device.queue.submit([encoder.finish()]);
    context.present();
  }
};

const expectMessage = (error: unknown, message: string): void => {
  if (!(error instanceof Error || error instanceof GPUError) || !error.message.includes(message)) {
    throw new Error(`expected rejection "${message}", got ${String(error)}`);
  }
};

const expectThrow = (message: string, attempt: () => void): void => {
  try {
    attempt();
  } catch (error: unknown) {
    expectMessage(error, message);
    return;
  }

  throw new Error(`expected rejection "${message}"`);
};

const expectUnsupported = async (device: GPUDevice, context: RNCanvasContext): Promise<void> => {
  const format = opaque.format;

  expectThrow("requires standard sRGB", () => context.configure({ device, format, colorSpace: "display-p3" }));
  expectThrow("requires standard sRGB", () => context.configure({ device, format, toneMapping: { mode: "extended" } }));
  expectThrow("supports only rgba8unorm and bgra8unorm", () => context.configure({ device, format: "rgba16float" }));

  const adapter = await navigator.gpu.requestAdapter();

  if (adapter === null) {
    throw new Error("no adapter");
  }

  const unsynchronized = await adapter.requestDevice({ implicitDeviceSynchronization: false });
  expectThrow("requires implicitDeviceSynchronization: true", () =>
    context.configure({ device: unsynchronized, format }),
  );

  const bitmapError = await createImageBitmap(new Uint8Array(4)).then(
    () => null,
    (error: unknown) => error,
  );
  expectMessage(bitmapError, "createImageBitmap could not decode");
};

const expectReleased = async (device: GPUDevice, texture: GPUTexture): Promise<void> => {
  const submitClear = async (): Promise<void> => {
    device.pushErrorScope("validation");
    const encoder = device.createCommandEncoder();
    const view = texture.createView();
    encoder.beginRenderPass({ colorAttachments: [{ view, loadOp: "clear", storeOp: "store" }] }).end();
    device.queue.submit([encoder.finish()]);
    expectMessage(await device.popErrorScope(), "Destroyed texture");
  };

  await submitClear();
  texture.destroy();
  await submitClear();
};

const nextFrame = (): Promise<number> => new Promise((resolve) => requestAnimationFrame(resolve));

const afterMount = async (): Promise<void> => {
  await nextFrame();
  await nextFrame();
};

const assertClientSize = (context: RNCanvasContext, width: number, height: number): void => {
  context.getCurrentTexture();
  const { clientWidth, clientHeight } = context.canvas;

  if (clientWidth !== width || clientHeight !== height) {
    throw new Error(`canvas client size is ${String(clientWidth)}x${String(clientHeight)}`);
  }
};

const publishPending = async (device: GPUDevice, contexts: readonly RNCanvasContext[]): Promise<void> => {
  await device.queue.onSubmittedWorkDone();

  for (const context of contexts) {
    context.present();
  }

  await nextFrame();
};

const reloadWithPendingWork = (device: GPUDevice | null): void => {
  if (device === null) {
    report("FAILED no device to reload with");
    return;
  }

  const source = device.createBuffer({ size: PENDING_COPY_BYTES, usage: GPUBufferUsage.COPY_SRC });
  const destination = device.createBuffer({ size: PENDING_COPY_BYTES, usage: GPUBufferUsage.COPY_DST });
  const encoder = device.createCommandEncoder();
  encoder.copyBufferToBuffer(source, 0, destination, 0, PENDING_COPY_BYTES);
  void device.lost.then(({ reason }) => report(`device lost ${reason}`));
  device.queue.submit([encoder.finish()]);
  void device.queue.onSubmittedWorkDone().then(() => report("pending work done"));
  report("reload with device.lost and submitted work pending");
  TurboModuleRegistry.getEnforcing<DevSettingsSpec>("DevSettings").reload();
};

const WebGPUCanvasScene = (): React.JSX.Element => {
  const translucentCanvas = useRef<CanvasRef>(null);
  const opaqueCanvas = useRef<CanvasRef>(null);
  const opaqueBgraCanvas = useRef<CanvasRef>(null);
  const effectRuns = useRef(0);
  const drawnDevice = useRef<GPUDevice | null>(null);
  const [opaqueStage, setOpaqueStage] = useState<OpaqueStage>("oversized");

  useEffect(() => {
    let isCurrent = true;
    effectRuns.current += 1;
    report(`effect ${String(effectRuns.current)}`);

    const draw = async (): Promise<void> => {
      const adapter = await navigator.gpu.requestAdapter();

      if (adapter === null) {
        throw new Error("no adapter");
      }

      const device = await adapter.requestDevice();

      if (!isCurrent) {
        return;
      }

      device.pushErrorScope("validation");
      const translucentContext = contextOf(translucentCanvas.current);
      paint(device, translucentContext, prepare(device, translucentContext, translucent), translucent.clear, 1);

      const bgraContext = contextOf(opaqueBgraCanvas.current);
      paint(device, bgraContext, prepare(device, bgraContext, opaqueBgra), opaqueBgra.clear, 1);

      const context = RNWebGPU.MakeWebGPUCanvasContext(opaqueCanvas.current?.getContextId() ?? 0, 1, 1);
      await expectUnsupported(device, context);
      const pipeline = prepare(device, context, opaque);
      assertClientSize(context, 0, 0);
      context.present();
      setOpaqueStage("compact");
      await afterMount();
      assertClientSize(context, 120, 80);
      paint(device, context, pipeline, opaque.clear, 1);

      setOpaqueStage("zero");
      await afterMount();
      assertClientSize(context, 0, 0);
      setOpaqueStage("full");
      await afterMount();
      context.canvas.width = 160;
      context.canvas.height = 120;
      assertClientSize(context, 160, 120);
      setOpaqueStage("hidden");
      await afterMount();
      setOpaqueStage("full");
      await afterMount();
      await reportFramePacing(device, context);
      const presented = context.getCurrentTexture();
      paint(device, context, pipeline, opaque.clear, BURST_LENGTH);

      const validationError = await device.popErrorScope();

      if (validationError !== null) {
        throw new Error(validationError.message);
      }

      const contexts = [translucentContext, context, bgraContext];
      await publishPending(device, contexts);
      await publishPending(device, contexts);
      await expectReleased(device, presented);

      if (isCurrent) {
        drawnDevice.current = device;
        report("drawn");
      }
    };

    draw().catch((error: unknown) => report(`FAILED ${error instanceof Error ? error.message : String(error)}`));

    return () => {
      isCurrent = false;
    };
  }, []);

  return (
    <View
      style={styles.page}
      onStartShouldSetResponder={() => true}
      onResponderRelease={() => reloadWithPendingWork(drawnDevice.current)}
    >
      <View style={styles.below} />
      <View style={[styles.frame, styles.translucentFrame]}>
        <Canvas ref={translucentCanvas} style={styles.canvas} />
      </View>
      <View style={styles.above} />
      <View
        style={[
          styles.frame,
          styles.opaqueFrame,
          opaqueStage === "compact" && styles.compact,
          opaqueStage === "zero" && styles.zero,
          opaqueStage === "hidden" && styles.hidden,
        ]}
      >
        <Canvas ref={opaqueCanvas} style={opaqueStage === "oversized" ? styles.oversized : styles.canvas} />
      </View>
      <View style={[styles.frame, styles.opaqueBgraFrame]}>
        <Canvas ref={opaqueBgraCanvas} style={styles.canvas} />
      </View>
    </View>
  );
};

const styles = StyleSheet.create({
  page: { backgroundColor: "#ffffff", flex: 1 },
  below: { backgroundColor: "#0000ff", height: 140, left: 100, position: "absolute", top: 10, width: 40 },
  frame: { borderRadius: 32, height: 120, overflow: "hidden", position: "absolute", top: 20, width: 160 },
  translucentFrame: { left: 20 },
  opaqueFrame: { left: 220, opacity: 0.6 },
  opaqueBgraFrame: { left: 420, opacity: 0.6 },
  canvas: { flex: 1 },
  oversized: { flex: 1, width: 2 ** 31 },
  compact: { height: 80, width: 120 },
  zero: { height: 0, width: 0 },
  hidden: { display: "none" },
  above: { backgroundColor: "#ffcc00", height: 40, left: 150, position: "absolute", top: 110, width: 50 },
});

const WebGPUCanvasApp = (): React.JSX.Element => {
  const [mounted, setMounted] = useState(false);

  useEffect(() => {
    setMounted(true);
  }, []);

  return <StrictMode>{mounted && <WebGPUCanvasScene />}</StrictMode>;
};

AppRegistry.registerComponent("WebGPUCanvas", () => WebGPUCanvasApp);
AppRegistry.runApplication("WebGPUCanvas", { initialProps: {}, rootTag: 1 });
