import { describe, expect, it, vi } from "vitest";
import NativeAccessibilityManager from "./NativeAccessibilityManager.linux.ts";

const stateQueryNames = [
  "getCurrentBoldTextState",
  "getCurrentDarkerSystemColorsState",
  "getCurrentGrayscaleState",
  "getCurrentInvertColorsState",
  "getCurrentPrefersCrossFadeTransitionsState",
  "getCurrentReduceMotionState",
  "getCurrentReduceTransparencyState",
  "getCurrentVoiceOverState",
] as const;

describe("NativeAccessibilityManager on Linux", () => {
  it.each(stateQueryNames)("reports %s as disabled", (methodName) => {
    const onSuccess = vi.fn<(enabled: boolean) => void>();
    const onError = vi.fn<(error: unknown) => void>();

    NativeAccessibilityManager[methodName](onSuccess, onError);

    expect(onSuccess).toHaveBeenCalledExactlyOnceWith(false);
    expect(onError).not.toHaveBeenCalled();
  });

  it("accepts commands without side effects", () => {
    const reactTag = 42;
    expect(() => NativeAccessibilityManager.announceForAccessibility("Hello")).not.toThrow();
    expect(() =>
      NativeAccessibilityManager.announceForAccessibilityWithOptions("Hello", { priority: "high" }),
    ).not.toThrow();
    expect(() => NativeAccessibilityManager.setAccessibilityContentSizeMultipliers({ large: 1.2 })).not.toThrow();
    expect(() => NativeAccessibilityManager.setAccessibilityFocus(reactTag)).not.toThrow();
  });
});
