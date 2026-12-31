import { describe, expect, it } from "vitest";
import { existsSync, readFileSync } from "node:fs";
import { linuxPackageOverlayIndex, resolveLinuxPackageOverlayForResolvedFile } from "./package-overlays.ts";
import { createRequire } from "node:module";
import path from "node:path";

const expoPolyfill = (fileName: string): string =>
  path.join(
    "/app",
    "node_modules",
    ".pnpm",
    "expo-modules-core@58.0.30",
    "node_modules",
    "expo-modules-core",
    "build",
    "polyfill",
    fileName,
  );

const keyboardControllerSource = (fileName: string): string =>
  path.join(
    "/app",
    "node_modules",
    ".pnpm",
    "react-native-keyboard-controller@1.23.0_patch_hash=1c7c80317ef0",
    "node_modules",
    "react-native-keyboard-controller",
    "src",
    fileName,
  );

const menuViewSource = (...segments: readonly string[]): string =>
  path.join("/app", "node_modules", "@react-native-menu", "menu", ...segments);

describe("resolveLinuxPackageOverlayForResolvedFile", () => {
  it("takes this platform's polyfill for expo-modules-core's, which installs globalThis.expo", () => {
    expect(resolveLinuxPackageOverlayForResolvedFile(expoPolyfill("index.js"), "linux")).toBe(
      linuxPackageOverlayIndex["expo-modules-core/build/polyfill/index"],
    );
  });

  it("takes this platform's bindings for react-native-keyboard-controller's native ones, which report no keyboard", () => {
    expect(resolveLinuxPackageOverlayForResolvedFile(keyboardControllerSource("bindings.native.ts"), "linux")).toBe(
      linuxPackageOverlayIndex["react-native-keyboard-controller/src/bindings.native"],
    );
  });

  it("takes this platform's MenuView on linux", () => {
    const resolvedPath = menuViewSource("src", "UIMenuView.tsx");

    expect(resolveLinuxPackageOverlayForResolvedFile(resolvedPath, "linux")).toBe(
      linuxPackageOverlayIndex["@react-native-menu/menu/src/UIMenuView"],
    );
    expect(resolveLinuxPackageOverlayForResolvedFile(resolvedPath, "ios")).toBeNull();
  });

  it.each(Object.entries(linuxPackageOverlayIndex))("names an overlay for %s that exists", (_subpath, overlayPath) => {
    expect(existsSync(overlayPath)).toBe(true);
  });

  it.each([
    [expoPolyfill("index.js"), "android"],
    [expoPolyfill("index.js"), null],
    [expoPolyfill("CoreModule.js"), "linux"],
    [keyboardControllerSource("bindings.native.ts"), "android"],
    [keyboardControllerSource("module.ts"), "linux"],
    ["/app/src/polyfill/index.js", "linux"],
  ])("leaves %s alone on %s", (filePath, platform) => {
    expect(resolveLinuxPackageOverlayForResolvedFile(filePath, platform)).toBeNull();
  });
});

describe("React Navigation native stack", () => {
  const harness = createRequire(new URL("../../test-harness/package.json", import.meta.url));
  const root = path.dirname(harness.resolve("@react-navigation/native-stack/package.json"));

  it.each([
    ["src", "tsx"],
    ["lib/module", "js"],
  ])("selects the installed %s navigator's JavaScript view", (directory, extension) => {
    const navigator = path.join(root, directory, "navigators", `createNativeStackNavigator.${extension}`);
    expect(readFileSync(navigator, "utf8")).toContain("../views/NativeStackView");
    const view = path.join(root, directory, "views", "NativeStackView");
    const native = `${view}.native.${extension}`;
    const sibling = `${view}.${extension}`;
    expect(resolveLinuxPackageOverlayForResolvedFile(native, "linux")).toBe(sibling);
    expect(resolveLinuxPackageOverlayForResolvedFile(native, "ios")).toBeNull();
    for (const file of [native, sibling]) {
      expect(readFileSync(file, "utf8")).toContain("export function NativeStackView");
    }
  });

  it("uses the JavaScript stack of Expo Router only on Linux", () => {
    const view = "/app/node_modules/expo-router/build/react-navigation/native-stack/views/NativeStackView";
    const native = `${view}.native.js`;

    expect(resolveLinuxPackageOverlayForResolvedFile(native, "linux")).toBe(`${view}.js`);
    expect(resolveLinuxPackageOverlayForResolvedFile(native, "android")).toBeNull();
  });

  it.each([
    "@react-navigation/native-stack-extra/views/NativeStackView.native.js",
    "@react-navigation/native-stack/views/CustomNativeStackView.native.tsx",
    "@react-navigation/native-stack/views/NativeStackView.js",
    "expo-router/build/other/native-stack/views/NativeStackView.native.js",
    "expo-router-extra/build/react-navigation/native-stack/views/NativeStackView.native.js",
  ])("leaves %s alone", (file) => {
    expect(resolveLinuxPackageOverlayForResolvedFile(`/app/node_modules/${file}`, "linux")).toBeNull();
  });
});
