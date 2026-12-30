import { describe, expect, it, vi } from "vitest";

const { desktopServices } = await import("./index.linux.ts");

describe("the linux globalThis.expo", () => {
  it("is upstream's polyfill, installed", () => {
    expect(Reflect.get(globalThis.expo, "EventEmitter")).toBeTypeOf("function");
  });

  it("answers null, upstream's answer for a view that is not linked", () => {
    expect(globalThis.expo.getViewConfig("T3NativeControls", "FrostedCutout")).toBeNull();
    expect(globalThis.expo.getViewConfig("ExpoBlur", "ExpoBlurView")).toBeNull();
  });

  it("forwards the blur props only when Fabric has the named view", () => {
    const hasComponent = vi.fn().mockReturnValueOnce(false).mockReturnValueOnce(true);
    vi.stubGlobal("__nativeComponentRegistry__hasComponent", hasComponent);
    try {
      expect(globalThis.expo.getViewConfig("ExpoBlur")).toBeNull();
      expect(globalThis.expo.getViewConfig("ExpoBlur", "ExpoBlurView")).toBeNull();
      expect(globalThis.expo.getViewConfig("ExpoBlur", "ExpoBlurView")).toEqual({
        directEventTypes: {},
        validAttributes: { intensity: true, tint: true },
      });
      expect(hasComponent).toHaveBeenCalledWith("ViewManagerAdapter_ExpoBlur_ExpoBlurView");
    } finally {
      vi.unstubAllGlobals();
    }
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
