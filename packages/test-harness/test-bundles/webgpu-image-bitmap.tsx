import { useEffect, useRef } from "react";
import { AppRegistry, StyleSheet, View } from "react-native";
import { Canvas, type CanvasRef } from "react-native-webgpu";

const FORMAT: GPUTextureFormat = "rgba8unorm";

/** packages/core/assets/rnl-test-lossless.webp: 64x48, four coloured quadrants, a light border and a dark centre. */
const OPAQUE_WEBP = Uint8Array.from([
  0x52, 0x49, 0x46, 0x46, 0x68, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50, 0x56, 0x50, 0x38, 0x4c,
  0x5c, 0x00, 0x00, 0x00, 0x2f, 0x3f, 0xc0, 0x0b, 0x00, 0x2f, 0x40, 0x16, 0x60, 0x22, 0x31, 0x82,
  0x59, 0xe7, 0x10, 0x5e, 0x6f, 0x1e, 0x64, 0xd9, 0x48, 0x2e, 0x27, 0x71, 0x14, 0xe7, 0xef, 0xf1,
  0xeb, 0x2f, 0x64, 0xd2, 0x36, 0x50, 0x29, 0x95, 0x3b, 0x7f, 0xf3, 0x32, 0x76, 0xcd, 0x7f, 0x6c,
  0x2b, 0x4a, 0x85, 0xf1, 0xd0, 0x1f, 0x54, 0x43, 0x92, 0xec, 0x9c, 0xc2, 0x2a, 0xac, 0xc2, 0x29,
  0x9c, 0xc2, 0xf9, 0xc3, 0xbc, 0x9c, 0xc3, 0x57, 0x44, 0xff, 0x27, 0x40, 0xc6, 0xf7, 0x52, 0x2d,
  0xfd, 0x2e, 0x00, 0x60, 0x39, 0xcc, 0x0f, 0x2c, 0x7f, 0x39, 0xa4, 0x95, 0xfe, 0x10, 0xc3, 0x03,
]);

/** packages/core/assets/rnl-test-alpha.webp: 4x2, with a transparent orange pixel in the first row. */
const ALPHA_WEBP = Uint8Array.from([
  0x52, 0x49, 0x46, 0x46, 0x40, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50, 0x56, 0x50, 0x38, 0x4c,
  0x34, 0x00, 0x00, 0x00, 0x2f, 0x03, 0x40, 0x00, 0x10, 0x05, 0x41, 0xb6, 0xcd, 0x20, 0x86, 0x78,
  0x88, 0xdb, 0x4f, 0x83, 0x4c, 0xc0, 0x62, 0xeb, 0x2a, 0x89, 0xd0, 0x5e, 0x64, 0x02, 0x16, 0xdb,
  0xab, 0x7f, 0x10, 0x49, 0x54, 0x42, 0x90, 0x6d, 0xb3, 0x9b, 0x1d, 0x6d, 0xe6, 0x0b, 0x4e, 0xa9,
  0xf0, 0xbf, 0xc5, 0xa5, 0x65, 0x06, 0x03, 0x00,
]);
const ALPHA_WIDTH = 4;
const STRAIGHT_ROW = "255,0,0,255,0,255,0,128,0,0,255,64,250,120,40,0";
const PREMULTIPLIED_ROW = "255,0,0,255,0,128,0,128,0,0,64,64,0,0,0,0";

const SHADER = `
  @group(0) @binding(0) var picture: texture_2d<f32>;
  @vertex fn vertex(@builtin(vertex_index) index: u32) -> @builtin(position) vec4f {
    return vec4f(f32(index & 1u) * 4.0 - 1.0, f32(index >> 1u) * 4.0 - 1.0, 0.0, 1.0);
  }
  @fragment fn fragment(@builtin(position) position: vec4f) -> @location(0) vec4f {
    return textureLoad(picture, vec2i(position.xy / 2.0), 0);
  }
`;

const report = (line: string): void => console.log(`webgpu-image-bitmap: ${line}`);

const textureOf = (device: GPUDevice, source: ImageBitmap, premultipliedAlpha: boolean): GPUTexture => {
  const size = [source.width, source.height];
  const texture = device.createTexture({
    format: FORMAT,
    size,
    usage:
      GPUTextureUsage.COPY_DST |
      GPUTextureUsage.COPY_SRC |
      GPUTextureUsage.RENDER_ATTACHMENT |
      GPUTextureUsage.TEXTURE_BINDING,
  });

  device.queue.copyExternalImageToTexture({ source }, { premultipliedAlpha, texture }, size);

  return texture;
};

const firstRow = async (device: GPUDevice, texture: GPUTexture): Promise<string> => {
  const buffer = device.createBuffer({ size: 256, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ });
  const encoder = device.createCommandEncoder();

  encoder.copyTextureToBuffer({ texture }, { buffer, bytesPerRow: 256 }, [texture.width, 1]);
  device.queue.submit([encoder.finish()]);
  await buffer.mapAsync(GPUMapMode.READ);

  return new Uint8Array(buffer.getMappedRange()).slice(0, ALPHA_WIDTH * 4).join();
};

const expectRow = (name: string, actual: string, expected: string): void => {
  if (actual !== expected) {
    throw new Error(`${name} row is ${actual}`);
  }
};

const checkAlpha = async (device: GPUDevice): Promise<void> => {
  const straight = await createImageBitmap(ALPHA_WEBP, { premultiplyAlpha: "none" });
  const premultiplied = await createImageBitmap(ALPHA_WEBP);

  expectRow("straight", await firstRow(device, textureOf(device, straight, false)), STRAIGHT_ROW);
  expectRow("premultiplied", await firstRow(device, textureOf(device, premultiplied, true)), PREMULTIPLIED_ROW);
};

const draw = async (canvas: CanvasRef | null): Promise<void> => {
  const adapter = await navigator.gpu.requestAdapter();
  const context = canvas?.getContext("webgpu") ?? null;

  if (adapter === null || context === null) {
    throw new Error("no adapter or context");
  }

  const device = await adapter.requestDevice();

  await checkAlpha(device);

  const picture = textureOf(device, await createImageBitmap(OPAQUE_WEBP), true);
  const module = device.createShaderModule({ code: SHADER });
  const pipeline = device.createRenderPipeline({
    fragment: { module, targets: [{ format: FORMAT }] },
    layout: "auto",
    vertex: { module },
  });
  const bindGroup = device.createBindGroup({
    entries: [{ binding: 0, resource: picture.createView() }],
    layout: pipeline.getBindGroupLayout(0),
  });

  context.configure({ alphaMode: "opaque", device, format: FORMAT });

  const encoder = device.createCommandEncoder();
  const pass = encoder.beginRenderPass({
    colorAttachments: [{ loadOp: "clear", storeOp: "store", view: context.getCurrentTexture().createView() }],
  });

  pass.setPipeline(pipeline);
  pass.setBindGroup(0, bindGroup);
  pass.draw(3);
  pass.end();
  device.queue.submit([encoder.finish()]);
  context.present();
  await device.queue.onSubmittedWorkDone();
  report("drawn");
};

const WebGPUImageBitmapApp = (): React.JSX.Element => {
  const canvas = useRef<CanvasRef>(null);

  useEffect(() => {
    draw(canvas.current).catch((error: unknown) =>
      report(`FAILED ${error instanceof Error ? error.message : String(error)}`),
    );
  }, []);

  return (
    <View style={styles.page}>
      <Canvas ref={canvas} style={styles.canvas} />
    </View>
  );
};

const styles = StyleSheet.create({
  canvas: { height: 96, left: 20, position: "absolute", top: 20, width: 128 },
  page: { backgroundColor: "#ffffff", flex: 1 },
});

AppRegistry.registerComponent("WebGPUImageBitmap", () => WebGPUImageBitmapApp);
AppRegistry.runApplication("WebGPUImageBitmap", { initialProps: {}, rootTag: 1 });
