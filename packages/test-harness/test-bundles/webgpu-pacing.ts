import type { RNCanvasContext } from "react-native-webgpu";

const code = `
  @vertex fn vertex(@builtin(vertex_index) index: u32) -> @builtin(position) vec4f {
    return vec4f(f32(index & 1u) * 4.0 - 1.0, f32(index >> 1u) * 4.0 - 1.0, 0.0, 1.0);
  }
  @fragment fn fragment(@builtin(position) position: vec4f) -> @location(0) vec4f {
    var value = position.x;
    for (var i = 0u; i < 8192u; i++) {
      value = fract(value * 1.61 + position.y);
    }
    return vec4f(value, 0.0, 0.0, 1.0);
  }
`;

export const checkFramePacing = async (device: GPUDevice, context: RNCanvasContext): Promise<void> => {
  const module = device.createShaderModule({ code });
  const pipeline = device.createRenderPipeline({
    layout: "auto",
    vertex: { module },
    fragment: { module, targets: [{ format: "rgba8unorm" }] },
  });
  const software = device.adapterInfo.isFallbackAdapter;
  let pending = 0;
  let peak = 0;
  const submit = (instances = 0): void => {
    const encoder = device.createCommandEncoder();
    const pass = encoder.beginRenderPass({
      colorAttachments: [{ view: context.getCurrentTexture().createView(), loadOp: "clear", storeOp: "store" }],
    });
    if (instances > 0) {
      pass.setPipeline(pipeline);
      pass.draw(3, instances);
    }
    pass.end();
    device.queue.submit([encoder.finish()]);
    pending += 1;
    peak = Math.max(peak, pending);
    context.present();
  };
  const complete = async (count: number): Promise<void> => {
    await device.queue.onSubmittedWorkDone();
    pending -= count;
  };

  await new Promise<number>((resolve) => requestAnimationFrame(resolve));
  // Observe both submissions together. Dawn's fence waiter can block the second submit (docs/cpp-toolchain.md).
  submit(software ? 1 : 384);
  submit();
  const pair = complete(2);
  const timer = new Promise<number>((resolve) => setTimeout(() => resolve(pending), 0));
  await new Promise<number>((resolve) => requestAnimationFrame(resolve));
  submit();
  const [pendingAtTimer] = await Promise.all([timer, pair, complete(1)]);
  const result = `pacing peak ${String(peak)}, pending at timer ${String(pendingAtTimer)}`;
  // Lavapipe can finish the work synchronously inside submit.
  if (peak > 2 || (!software && pendingAtTimer !== 2)) {
    throw new Error(result);
  }
  console.log(result);
};
