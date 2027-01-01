import type { RNCanvasContext } from "react-native-webgpu";
import { getRuntimeKind } from "react-native-worklets";
import { reportFramePacing } from "../webgpu-pacing.ts";

type Report = (line: string) => void;

const BUFFER_BYTES = 64 * 1024 * 1024;

const code = `
  @vertex fn vertex(@builtin(vertex_index) index: u32) -> @builtin(position) vec4f {
    var corners = array<vec2f, 3>(vec2f(-0.75, -0.6), vec2f(0.25, -0.6), vec2f(-0.75, 0.7));
    return vec4f(corners[index], 0.0, 1.0);
  }
  @fragment fn fragment() -> @location(0) vec4f {
    return vec4f(250.0 / 255.0, 50.0 / 255.0, 0.0, 1.0);
  }
`;

let workerDevice: GPUDevice | null = null;

export const startScene = async (context: RNCanvasContext, report: Report): Promise<void> => {
  const adapter = await navigator.gpu.requestAdapter();

  if (adapter === null) {
    throw new Error("no adapter");
  }

  const device = await adapter.requestDevice();
  const format = "rgba8unorm";
  context.configure({ device, format, alphaMode: "opaque" });
  const module = device.createShaderModule({ code });
  const pipeline = device.createRenderPipeline({
    layout: "auto",
    vertex: { module },
    fragment: { module, targets: [{ format }] },
  });
  workerDevice = device;
  const { canvas } = context;
  canvas.width = 160;
  canvas.height = 120;
  await reportFramePacing(device, context);
  let drawnSize = "";

  const drawFrame = (): void => {
    context.getCurrentTexture();
    const { clientWidth, clientHeight } = canvas;
    const size = `${String(clientWidth)}x${String(clientHeight)}`;
    canvas.width = clientWidth;
    canvas.height = clientHeight;
    const encoder = device.createCommandEncoder();
    const pass = encoder.beginRenderPass({
      colorAttachments: [
        {
          view: context.getCurrentTexture().createView(),
          clearValue: { r: 0, g: 100 / 255, b: 200 / 255, a: 1 },
          loadOp: "clear",
          storeOp: "store",
        },
      ],
    });
    pass.setPipeline(pipeline);
    pass.draw(3);
    pass.end();
    device.queue.submit([encoder.finish()]);
    context.present();

    if (size !== drawnSize) {
      drawnSize = size;
      report(`runtime ${String(getRuntimeKind())} drew ${size}`);
    }

    requestAnimationFrame(drawFrame);
  };

  drawFrame();
};

export const keepWorkPending = (report: Report): void => {
  if (workerDevice === null) {
    throw new Error("no device to keep busy");
  }

  const device = workerDevice;
  const source = device.createBuffer({ size: BUFFER_BYTES, usage: GPUBufferUsage.COPY_SRC });
  const destination = device.createBuffer({ size: BUFFER_BYTES, usage: GPUBufferUsage.COPY_DST });

  const copyAgain = (): void => {
    const encoder = device.createCommandEncoder();
    encoder.copyBufferToBuffer(source, 0, destination, 0, BUFFER_BYTES);
    device.queue.submit([encoder.finish()]);
    void device.queue.onSubmittedWorkDone().then(copyAgain);
  };

  copyAgain();
  report("reload with work pending");
};
