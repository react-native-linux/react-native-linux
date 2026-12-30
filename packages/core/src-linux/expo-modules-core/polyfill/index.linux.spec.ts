import { describe, expect, it } from "vitest";

const { desktopServices } = await import("./index.linux.ts");

describe("the linux globalThis.expo", () => {
  it("is upstream's polyfill, installed", () => {
    expect(Reflect.get(globalThis.expo, "EventEmitter")).toBeTypeOf("function");
  });

  it("answers null, upstream's answer for a view that is not linked", () => {
    expect(globalThis.expo.getViewConfig("T3NativeControls", "FrostedCutout")).toBeNull();
  });

  it("registers desktop services under the native names", async () => {
    expect(globalThis.expo.modules).toMatchObject(desktopServices);
    expect(desktopServices.ExpoScreenCapture).toBeInstanceOf(globalThis.expo.NativeModule);
    await expect(desktopServices.ExpoScreenCapture.getPermissionsAsync()).resolves.toEqual({
      canAskAgain: false,
      expires: "never",
      granted: false,
      status: "denied",
    });
    await expect(desktopServices.ExpoHaptics.selectionAsync()).resolves.toBeUndefined();
  });
});
