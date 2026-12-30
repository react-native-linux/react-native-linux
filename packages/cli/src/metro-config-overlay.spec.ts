import {
  createLinuxResolveRequest,
  linuxOverlayIndex,
  linuxUpstreamVariantIndex,
  resolveLinuxOverlayForResolvedFile,
} from "./metro-config.ts";
import { describe, expect, it, onTestFinished } from "vitest";
import { existsSync, mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { linuxPackageOverlayIndex } from "./package-overlays.ts";
import path from "node:path";
import { tmpdir } from "node:os";

const upstreamFile = (subpath: string): string =>
  path.join("/app", "node_modules", "react-native", "Libraries", ...subpath.split("/"));

const resolveWith = (
  resolution: unknown,
  moduleName: string,
): { readonly requested: string[]; readonly result: unknown } => {
  const requested: string[] = [];
  const context = {
    resolveRequest: (_context: unknown, name: string): unknown => {
      requested.push(name);

      return resolution;
    },
  };

  return { requested, result: createLinuxResolveRequest(() => false)(context, moduleName, "linux") };
};

describe("resolveLinuxOverlayForResolvedFile", () => {
  it("resolves the Linux TextInput host only for the Linux platform", () => {
    const modulePath = upstreamFile("Components/TextInput/LinuxTextInputNativeComponent.js");

    expect(resolveLinuxOverlayForResolvedFile(modulePath, "linux")).toBe(
      linuxOverlayIndex["Libraries/Components/TextInput/LinuxTextInputNativeComponent"],
    );
    expect(resolveLinuxOverlayForResolvedFile(modulePath, "android")).toBeNull();
    expect(resolveLinuxOverlayForResolvedFile(modulePath, "ios")).toBeNull();
  });
  it("replaces an upstream file that has a linux overlay, whatever specifier reached it", () => {
    expect(resolveLinuxOverlayForResolvedFile(upstreamFile("Utilities/Platform.js"), "linux")).toBe(
      linuxOverlayIndex["Libraries/Utilities/Platform"],
    );
  });

  it.each([
    [
      "Components/AccessibilityInfo/NativeAccessibilityManager.js",
      /src-linux[/\\]Libraries[/\\]Components[/\\]AccessibilityInfo[/\\]NativeAccessibilityManager\.linux\.ts$/u,
    ],
    ["Alert/Alert.js", /src-linux[/\\]Libraries[/\\]Alert[/\\]Alert\.linux\.ts$/u],
    ["Alert/RCTAlertManager.js", /src-linux[/\\]Libraries[/\\]Alert[/\\]RCTAlertManager\.linux\.ts$/u],
    ["ReactNative/AppContainer.js", /src-linux[/\\]Libraries[/\\]ReactNative[/\\]AppContainer\.linux\.tsx$/u],
  ])("replaces %s with its Linux overlay", (resolved, overlay) => {
    const overlayPath = resolveLinuxOverlayForResolvedFile(upstreamFile(resolved), "linux") ?? "";

    expect(overlayPath).toMatch(overlay);
    expect(existsSync(overlayPath)).toBe(true);
  });

  it.each([
    ["Network/RCTNetworking.js", "Network/RCTNetworking.android.js"],
    ["Utilities/BackHandler.js", "Utilities/BackHandler.android.js"],
  ])("takes the named upstream variant of %s", (resolved, variant) => {
    expect(resolveLinuxOverlayForResolvedFile(upstreamFile(resolved), "linux")).toBe(upstreamFile(variant));
  });

  it.each([
    [upstreamFile("Components/View/View.js"), "linux"],
    [upstreamFile("Utilities/Platform.js"), "android"],
    ["/app/node_modules/react-native-svg/src/index.js", "linux"],
  ])("leaves %s alone on %s", (filePath, platform) => {
    expect(resolveLinuxOverlayForResolvedFile(filePath, platform)).toBeNull();
  });
});

describe("linuxUpstreamVariantIndex", () => {
  it("covers every self-re-exporting upstream file that has no overlay", () => {
    expect(Object.keys(linuxUpstreamVariantIndex)).toStrictEqual([
      "Libraries/Components/AccessibilityInfo/legacySendAccessibilityEvent",
      "Libraries/Components/DrawerAndroid/DrawerLayoutAndroid",
      "Libraries/Components/ProgressBarAndroid/ProgressBarAndroid",
      "Libraries/Components/ToastAndroid/ToastAndroid",
      "Libraries/Image/Image",
      "Libraries/Network/RCTNetworking",
      "Libraries/Settings/Settings",
      "Libraries/Utilities/BackHandler",
      "src/private/devsupport/rndevtools/ReactDevToolsSettingsManager",
    ]);
  });
});

const expoPolyfill = (fileName: string): string =>
  path.join("/app", "node_modules", "expo-modules-core", "build", "polyfill", fileName);

describe("createLinuxResolveRequest", () => {
  it("resolves a deep import to its upstream file and substitutes the overlay for it", () => {
    const { requested, result } = resolveWith(
      { filePath: upstreamFile("Utilities/Platform.js"), type: "sourceFile" },
      "react-native/Libraries/Utilities/Platform",
    );

    expect(requested).toStrictEqual(["react-native/Libraries/Utilities/Platform"]);
    expect(result).toStrictEqual({ filePath: linuxOverlayIndex["Libraries/Utilities/Platform"], type: "sourceFile" });
  });

  it("substitutes a package overlay for the file that produced", () => {
    const { result } = resolveWith({ filePath: expoPolyfill("index.js"), type: "sourceFile" }, "./polyfill");

    expect(result).toStrictEqual({
      filePath: linuxPackageOverlayIndex["expo-modules-core/build/polyfill/index"],
      type: "sourceFile",
    });
  });

  it.each([
    [{ filePath: upstreamFile("Components/View/View.js"), type: "sourceFile" }],
    [{ type: "empty" }],
    [{ filePath: 1, type: "sourceFile" }],
    [null],
  ])("returns %j unchanged when there is nothing to substitute", (resolution) => {
    expect(resolveWith(resolution, "./View").result).toBe(resolution);
  });
});

const textInputSource = (platform: string, host: string): string => `
if (Platform.OS === '${platform}') { ${host} }
if (Platform.OS === '${platform}') { require('./AndroidTextInputNativeComponent').Commands; }
const autoComplete = Platform.OS === 'android' ? androidValues : iosValues;
`;

const stockTextInputHost = "require('./AndroidTextInputNativeComponent').default";
const linuxTextInputHost =
  "require('react-native/Libraries/Components/TextInput/LinuxTextInputNativeComponent').default";

const writeTextInputModule = (fileName: string, source: string): string => {
  const projectRoot = mkdtempSync(path.join(tmpdir(), "rnl-text-input-resolver-"));
  onTestFinished(() => rmSync(projectRoot, { recursive: true, force: true }));
  const reactNative = path.join(projectRoot, "node_modules", "react-native");
  const filePath = path.join(reactNative, "Libraries", "Components", "TextInput", fileName);
  mkdirSync(path.dirname(filePath), { recursive: true });
  writeFileSync(path.join(reactNative, "package.json"), '{"version":"0.88.2"}');
  writeFileSync(filePath, source);
  return filePath;
};

describe("createLinuxResolveRequest for React Native TextInput", () => {
  const resolve = createLinuxResolveRequest(() => false);
  const context = (filePath: string) => ({
    resolveRequest: () => ({ filePath, type: "sourceFile" }),
    unstable_resolveExportsFromPackageRoot: false,
  });

  it.each([
    ["TextInput", stockTextInputHost, linuxTextInputHost],
    ["TextInputState", "", ""],
  ])("adapts %s for Linux before Metro transforms it", (name, stockHost, linuxHost) => {
    const filePath = writeTextInputModule(`${name}.js`, textInputSource("android", stockHost));
    expect(resolve(context(filePath), `./${name}`, "linux")).toStrictEqual({
      source: textInputSource("linux", linuxHost),
      type: "virtualModule",
      virtualPath: path.join(path.dirname(filePath), `${name}.linux.js`),
    });
  });

  it.each([
    ["TextInput.js", textInputSource("ios", stockTextInputHost)],
    ["TextInput.js", textInputSource("android", "")],
    ["TextInputState.js", textInputSource("android", stockTextInputHost)],
  ])("reports unsupported source in %s", (fileName, source) => {
    const filePath = writeTextInputModule(fileName, source);
    expect(() => resolve(context(filePath), "./TextInput", "linux")).toThrow(
      `Unexpected ${fileName} source in React Native 0.88.2 (Linux supports 0.88.1 and 0.88.2).`,
    );
  });

  it.each([
    [upstreamFile("Components/TextInput/TextInput.js"), "android"],
    ["/app/node_modules/other/Libraries/Components/TextInput/TextInput.js", "linux"],
  ])("leaves %s alone on %s", (filePath, platform) => {
    expect(resolve(context(filePath), "./TextInput", platform)).toStrictEqual({ filePath, type: "sourceFile" });
  });

  it("reports the minimum Metro version when the virtual module context is unavailable", () => {
    const filePath = upstreamFile("Components/TextInput/TextInput.js");
    const olderContext = { resolveRequest: context(filePath).resolveRequest };
    expect(() => resolve(olderContext, "./TextInput", "linux")).toThrow(
      "Start the app via the React Native Linux command, which requires Metro 0.87.3 or later.",
    );
  });
});

/**
 * Resolves each `[originModulePath, specifier]` in turn, Metro answering `upstream.file` for `upstream.specifier` and
 * the specifier itself otherwise, and returns the origin Metro was asked to resolve each one from.
 */
const resolveOrigins = (
  upstream: { readonly file: string; readonly specifier: string },
  requests: readonly (readonly [string, string])[],
): unknown[] => {
  const origins: unknown[] = [];
  const context = {
    resolveRequest: (requestContext: { readonly originModulePath?: string }, name: string): unknown => {
      origins.push(requestContext.originModulePath);

      return { filePath: name === upstream.specifier ? upstream.file : name, type: "sourceFile" };
    },
  };
  const resolveRequest = createLinuxResolveRequest(() => false);

  for (const [originModulePath, specifier] of requests) {
    resolveRequest({ ...context, originModulePath }, specifier, "linux");
  }

  return origins;
};

describe("createLinuxResolveRequest for an overlay's own imports", () => {
  it("resolves a package overlay's own imports from the file it replaced", () => {
    const overlayPath = linuxPackageOverlayIndex["expo-modules-core/build/polyfill/index"] ?? "";
    const origins = resolveOrigins({ file: expoPolyfill("index.js"), specifier: "./polyfill" }, [
      [expoPolyfill("../index.js"), "./polyfill"],
      [overlayPath, "expo-modules-core/src/polyfill/dangerous-internal"],
    ]);

    expect(origins).toStrictEqual([expoPolyfill("../index.js"), expoPolyfill("index.js")]);
  });

  it("resolves a react-native overlay's package imports from the file it replaced and its relative ones from itself", () => {
    const overlayPath = linuxOverlayIndex["Libraries/StyleSheet/processColor"] ?? "";
    const origins = resolveOrigins({ file: upstreamFile("StyleSheet/processColor.js"), specifier: "./processColor" }, [
      [upstreamFile("StyleSheet/StyleSheet.js"), "./processColor"],
      [overlayPath, "@react-native/normalize-colors"],
      [overlayPath, "./PlatformColorValueTypes.linux.ts"],
    ]);

    expect(origins).toStrictEqual([
      upstreamFile("StyleSheet/StyleSheet.js"),
      upstreamFile("StyleSheet/processColor.js"),
      overlayPath,
    ]);
  });

  it("resolves the package imports of an overlay a deep import reached first from the file it replaced", () => {
    const overlayPath = linuxOverlayIndex["Libraries/StyleSheet/processColor"] ?? "";
    const deepImport = "react-native/Libraries/StyleSheet/processColor";
    const origins = resolveOrigins({ file: upstreamFile("StyleSheet/processColor.js"), specifier: deepImport }, [
      ["/app/src/theme.ts", deepImport],
      [overlayPath, "@react-native/normalize-colors"],
    ]);

    expect(origins).toStrictEqual(["/app/src/theme.ts", upstreamFile("StyleSheet/processColor.js")]);
  });
});

const devToolsOrigin = path.join("/app", "node_modules", "react-native", "Libraries", "Core", "setUpReactDevTools.js");
const devToolsSpecifier = "../../src/private/devsupport/rndevtools/ReactDevToolsSettingsManager";

const resolveOnly =
  (existing: string) =>
  (_context: unknown, name: string): unknown => {
    if (name !== existing) {
      throw new Error(`cannot resolve ${name}`);
    }

    return { filePath: name, type: "sourceFile" };
  };

describe("createLinuxResolveRequest for Screens pairs without a base file", () => {
  const screens = "/app/node_modules/react-native-screens/src/index.ts";
  const resolve = createLinuxResolveRequest(() => false);

  it.each(["./TabsHost", "../components/AnotherPair"])("prefers the normal resolution of %s in Screens", (name) => {
    const context = { originModulePath: screens, resolveRequest: resolveOnly(name) };

    expect(resolve(context, name, "linux")).toMatchObject({ filePath: name });
    expect(resolve({ ...context, resolveRequest: resolveOnly(`${name}.android`) }, name, "linux")).toMatchObject({
      filePath: `${name}.android`,
    });
  });

  it.each([
    [screens, "./Missing", "ios"],
    [screens, "../../other/Missing", "linux"],
    [screens, "../node_modules/other/Missing", "linux"],
    [screens, "other", "linux"],
    ["/app/node_modules/react-native-screens-extra/index.ts", "./Missing", "linux"],
    ["/app/node_modules/react-native-screens/node_modules/other/index.ts", "./Missing", "linux"],
    ["/app/src/react-native-screens/index.ts", "./Missing", "linux"],
  ] as const)("does not retry from %s for %s on %s", (originModulePath, name, platform) => {
    const context = { originModulePath, resolveRequest: resolveOnly(`${name}.android`) };

    expect(() => resolve(context, name, platform)).toThrow(`cannot resolve ${name}`);
  });

  it("reports the original missing Screens import when its Android variant is missing too", () => {
    const context = { originModulePath: screens, resolveRequest: resolveOnly("nothing") };

    expect(() => resolve(context, "./Missing", "linux")).toThrow(/^cannot resolve \.\/Missing$/u);
  });
});

describe("createLinuxResolveRequest for an upstream pair with no base file", () => {
  it("retries the specifier as the variant the index names", () => {
    const context = { originModulePath: devToolsOrigin, resolveRequest: resolveOnly(`${devToolsSpecifier}.android`) };

    expect(createLinuxResolveRequest(() => false)(context, devToolsSpecifier, "linux")).toStrictEqual({
      filePath: `${devToolsSpecifier}.android`,
      type: "sourceFile",
    });
  });

  it.each([
    { moduleName: "./NotListed", originModulePath: devToolsOrigin, platform: "linux" },
    { moduleName: devToolsSpecifier, originModulePath: devToolsOrigin, platform: "android" },
    { moduleName: "react-native-svg", originModulePath: devToolsOrigin, platform: "linux" },
    { moduleName: "./ReactDevToolsSettingsManager", originModulePath: "/app/src/App.js", platform: "linux" },
  ])(
    "rethrows the failure for $moduleName from $originModulePath on $platform",
    ({ moduleName, originModulePath, platform }) => {
      const context = { originModulePath, resolveRequest: resolveOnly("nothing") };

      expect(() => createLinuxResolveRequest(() => false)(context, moduleName, platform)).toThrow("cannot resolve");
    },
  );

  it("rethrows when Metro gives no origin", () => {
    const context = { resolveRequest: resolveOnly("nothing") };

    expect(() => createLinuxResolveRequest(() => false)(context, devToolsSpecifier, "linux")).toThrow("cannot resolve");
  });
});
