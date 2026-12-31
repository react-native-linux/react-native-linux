import { describe, expect, it } from "vitest";

const { desktopServices } = await import("./index.linux.ts");

describe("the linux globalThis.expo", () => {
  it("is upstream's polyfill, installed", () => {
    expect(Reflect.get(globalThis.expo, "EventEmitter")).toBeTypeOf("function");
  });

  it("answers null, upstream's answer for a view that is not linked", () => {
    expect(globalThis.expo.getViewConfig("T3NativeControls", "FrostedCutout")).toBeNull();
    expect(globalThis.expo.getViewConfig("ExpoBlur")).toBeNull();
    expect(globalThis.expo.getViewConfig("Other", "ExpoBlurView")).toBeNull();
  });

  it("forwards intensity and tint to the built-in Expo blur view", () => {
    expect(globalThis.expo.getViewConfig("ExpoBlur", "ExpoBlurView")).toEqual({
      directEventTypes: {},
      validAttributes: { intensity: true, tint: true },
    });
  });

  it("forwards the ramp to the built-in screen chrome blur view", () => {
    expect(globalThis.expo.getViewConfig("ScreenChrome")).toEqual({
      directEventTypes: {},
      validAttributes: { plateau: true, position: true, radius: true },
    });
  });

  it("reports unavailable image imports without opening a device", async () => {
    const { ExpoImageManipulator, ExponentImagePicker: picker } = desktopServices;
    expect(() => ExpoImageManipulator.manipulate()).toThrow("ImageManipulator.manipulate is not available on Linux");
    const denied = { canAskAgain: false, granted: false, status: "denied" };
    await expect(picker.requestCameraPermissionsAsync()).resolves.toMatchObject(denied);
    await expect(picker.requestMediaLibraryPermissionsAsync()).resolves.toMatchObject(denied);
    const actions = [picker.launchCameraAsync, picker.launchImageLibraryAsync];
    await Promise.all(actions.map((action) => expect(action()).rejects.toMatchObject({ code: "ERR_UNAVAILABLE" })));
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
