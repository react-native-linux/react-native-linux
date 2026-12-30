import { coreDirectory, resolveLinuxPackageOverlayForResolvedFile } from "./package-overlays.ts";
import { packageAliases, resolveLinuxPackageAlias } from "./package-aliases.ts";
import { createRequire } from "node:module";
import { readFileSync } from "node:fs";
import path from "node:path";

const reactNativeModulePrefix = "react-native/";
const linuxPlatform = "linux";

const coreLinuxUtilitiesDirectory = path.join(coreDirectory, "src-linux", "Libraries", "Utilities");

const coreLinuxNativeComponentDirectory = path.join(coreLinuxUtilitiesDirectory, "..", "NativeComponent");

/**
 * The Linux TextInput host has no upstream file to replace, so its virtual TextInput module requires it by name.
 */
const linuxOnlyOverlayIndex: Readonly<Record<string, string>> = {
  "Libraries/Components/TextInput/LinuxTextInputNativeComponent": path.join(
    coreLinuxUtilitiesDirectory,
    "..",
    "Components",
    "TextInput",
    "LinuxTextInputNativeComponent.linux.ts",
  ),
};

const linuxOverlayIndex: Readonly<Record<string, string>> = {
  ...linuxOnlyOverlayIndex,
  "Libraries/Alert/Alert": path.join(coreLinuxUtilitiesDirectory, "..", "Alert", "Alert.linux.ts"),
  "Libraries/Alert/RCTAlertManager": path.join(coreLinuxUtilitiesDirectory, "..", "Alert", "RCTAlertManager.linux.ts"),
  "Libraries/Components/AccessibilityInfo/NativeAccessibilityManager": path.join(
    coreLinuxUtilitiesDirectory,
    "..",
    "Components",
    "AccessibilityInfo",
    "NativeAccessibilityManager.linux.ts",
  ),
  "Libraries/NativeComponent/BaseViewConfig": path.join(coreLinuxNativeComponentDirectory, "BaseViewConfig.linux.ts"),
  "Libraries/ReactNative/AppContainer": path.join(
    coreLinuxUtilitiesDirectory,
    "..",
    "ReactNative",
    "AppContainer.linux.tsx",
  ),
  "Libraries/StyleSheet/PlatformColorValueTypes": path.join(
    coreLinuxUtilitiesDirectory,
    "..",
    "StyleSheet",
    "PlatformColorValueTypes.linux.ts",
  ),
  "Libraries/StyleSheet/processColor": path.join(
    coreLinuxUtilitiesDirectory,
    "..",
    "StyleSheet",
    "processColor.linux.ts",
  ),
  "Libraries/Utilities/Platform": path.join(coreLinuxUtilitiesDirectory, "Platform.linux.ts"),
  "Libraries/Utilities/PlatformTypes": path.join(coreLinuxUtilitiesDirectory, "PlatformTypes.ts"),
};

const resolveLinuxOverlay = (
  moduleName: string,
  platform: string | null,
  overlayIndex: Readonly<Record<string, string>>,
): string | null => {
  if (platform !== linuxPlatform || !moduleName.startsWith(reactNativeModulePrefix)) {
    return null;
  }

  const upstreamSubpath = moduleName.slice(reactNativeModulePrefix.length);

  return overlayIndex[upstreamSubpath] ?? null;
};

/**
 * The name-rewriting head of the chain: the `react-native` subpaths of `linuxOnlyOverlayIndex` first, then the overlay
 * packages of issue #180. Returns null when neither applies, which leaves the module name to the package-name
 * redirect and the extension chain below.
 */
const resolveLinuxModuleName = (
  moduleName: string,
  platform: string | null,
  isPackageResolvable: (packageName: string) => boolean,
): string | null =>
  resolveLinuxOverlay(moduleName, platform, linuxOnlyOverlayIndex) ??
  resolveLinuxPackageAlias({ aliases: packageAliases, isPackageResolvable, moduleName, platform });

/**
 * The upstream files that exist only as `.android`/`.ios` pairs behind a base file re-exporting its own
 * platform-specific self, which a `linux` resolution would otherwise resolve back to the base and import as
 * `undefined` (#22). Until one of them needs behaviour of its own and gets an entry in `linuxOverlayIndex`, a linux
 * bundle takes the upstream variant named here.
 */
const linuxUpstreamVariantIndex: Readonly<Record<string, "android" | "ios">> = {
  // The Accessibility manager's focus call; Android's goes through UIManager commands this platform does not serve.
  "Libraries/Components/AccessibilityInfo/legacySendAccessibilityEvent": "ios",
  // A stub that warns; Android's needs the Android drawer view.
  "Libraries/Components/DrawerAndroid/DrawerLayoutAndroid": "ios",
  // The only variant upstream ships; it needs AndroidProgressBar, and only when rendered.
  "Libraries/Components/ProgressBarAndroid/ProgressBarAndroid": "android",
  // A stub that warns; Android's needs NativeToastAndroid.
  "Libraries/Components/ToastAndroid/ToastAndroid": "ios",
  // Android's image source handling: `loadingIndicatorSource` and `resizeMethod`, which this renderer reads.
  "Libraries/Image/Image": "android",
  // NativeNetworkingAndroid is the spec of the C++ Networking module this platform registers (#79).
  "Libraries/Network/RCTNetworking": "android",
  // The only variant upstream ships.
  "Libraries/Settings/Settings": "ios",
  // Android's emits `hardwareBackPress`, which an unconsumed Escape raises (#788).
  // Its `exitApp` does nothing without a `DeviceEventManager` module, as in react-native-windows, which ships it too.
  "Libraries/Utilities/BackHandler": "android",
  // No base file at all, only the pair, and a development bundle requires it. Android's reads an optional module.
  // The iOS one reaches NativeSettingsManager through getEnforcing, which throws on a platform that does not serve it.
  "src/private/devsupport/rndevtools/ReactDevToolsSettingsManager": "android",
};

const NOT_FOUND = -1;
const PATH_START = 0;
const reactNativePackageSegment = `${path.sep}react-native${path.sep}`;
const nodeModulesSegment = `${path.sep}node_modules${path.sep}`;
const screensPackageSegment = `${nodeModulesSegment}react-native-screens${path.sep}`;
const sourceFileExtensionPattern = /\.(?:js|jsx|ts|tsx)$/u;
const textInputPath = /[/\\]react-native[/\\]Libraries[/\\]Components[/\\]TextInput[/\\]TextInput(?:State)?\.js$/u;

type VirtualResolution = { readonly source: string; readonly type: "virtualModule"; readonly virtualPath: string };

const resolveTextInputModule = (filePath: string, context: object): VirtualResolution => {
  // Metro 0.87.3 introduced virtual modules and this resolver context property.
  if (!("unstable_resolveExportsFromPackageRoot" in context)) {
    throw new Error("Start the app via the React Native Linux command, which requires Metro 0.87.3 or later.");
  }

  const source = readFileSync(filePath, "utf8");
  const platformBranches = source.split("Platform.OS === 'android')");
  const androidHost = "require('./AndroidTextInputNativeComponent').default";
  const linuxHost = "require('react-native/Libraries/Components/TextInput/LinuxTextInputNativeComponent').default";
  const fileName = path.basename(filePath);
  const expectedPlatformChecks = 2;
  const expectedHosts = fileName === "TextInputState.js" ? 0 : 1;
  if (
    platformBranches.length - 1 !== expectedPlatformChecks ||
    source.split(androidHost).length - 1 !== expectedHosts
  ) {
    const { version }: { readonly version: string } = createRequire(filePath)("../../../package.json");
    throw new Error(`Unexpected ${fileName} source in React Native ${version} (Linux supports 0.88.1 and 0.88.2).`);
  }

  const transformed = platformBranches.join("Platform.OS === 'linux')").replace(androidHost, linuxHost);
  return { source: transformed, type: "virtualModule", virtualPath: filePath.replace(/\.js$/u, ".linux.js") };
};

/**
 * #22: React Native's own modules reach an overridden file relatively — `Libraries/Utilities/Platform.js` is
 * `import Platform from './Platform'`, written for a resolver that picks `Platform.<platform>.js` — so rewriting
 * the specifier an application imports is not enough. The overlay replaces the upstream file whatever specifier
 * resolved to it.
 */
const resolveLinuxOverlayForResolvedFile = (filePath: string, platform: string | null): string | null => {
  if (platform !== linuxPlatform || !filePath.includes(reactNativePackageSegment)) {
    return null;
  }

  const segmentIndex = filePath.lastIndexOf(reactNativePackageSegment);

  const upstreamSubpath = filePath
    .slice(segmentIndex + reactNativePackageSegment.length)
    .replace(sourceFileExtensionPattern, "");
  const upstreamVariant = linuxUpstreamVariantIndex[upstreamSubpath] ?? null;

  return (
    linuxOverlayIndex[upstreamSubpath] ??
    (upstreamVariant === null ? null : filePath.replace(sourceFileExtensionPattern, `.${upstreamVariant}$&`))
  );
};

interface SourceFileResolution {
  readonly filePath: string;
  readonly type: "sourceFile";
}

interface LinuxResolutionContext<Context, Resolution> {
  readonly originModulePath?: string;
  readonly resolveRequest: (
    context: Context,
    moduleName: string,
    platform: string | null,
  ) => Resolution | SourceFileResolution;
}

/**
 * An upstream pair with no base file cannot resolve at all for `linux`, so the substitution above never sees it: a
 * relative specifier from inside `react-native` that names one is retried as its variant, `<specifier>.<variant>`.
 * Screens ships several such pairs (#904). Use its Android files only within the same package.
 */
const baselessVariantSpecifier = (
  moduleName: string,
  originModulePath: string | null,
  platform: string | null,
): string | null => {
  if (platform !== linuxPlatform || originModulePath === null || !moduleName.startsWith(".")) {
    return null;
  }

  const target = path.resolve(path.dirname(originModulePath), moduleName);
  const packageStart = originModulePath.lastIndexOf(nodeModulesSegment);

  if (
    originModulePath.startsWith(screensPackageSegment, packageStart) &&
    target.startsWith(originModulePath.slice(PATH_START, packageStart + screensPackageSegment.length)) &&
    target.lastIndexOf(nodeModulesSegment) === packageStart
  ) {
    return `${moduleName}.android`;
  }

  const segmentIndex = target.lastIndexOf(reactNativePackageSegment);
  const variant =
    segmentIndex === NOT_FOUND
      ? null
      : (linuxUpstreamVariantIndex[target.slice(segmentIndex + reactNativePackageSegment.length)] ?? null);

  return variant === null ? null : `${moduleName}.${variant}`;
};

const resolveWithBaselessVariant = <Resolution>(
  resolve: (specifier: string) => Resolution,
  specifier: string,
  variantSpecifier: string | null,
): Resolution => {
  try {
    return resolve(specifier);
  } catch (error) {
    if (variantSpecifier === null) {
      throw error;
    }

    try {
      return resolve(variantSpecifier);
    } catch {
      throw error;
    }
  }
};

/**
 * The Metro `resolveRequest` of a linux bundle: the specifier rewrites of `resolveLinuxModuleName` first, Metro's
 * own resolution — whose `linux`, `native`, default extension chain is `resolvePlatformCandidates` — next, and the
 * overlay substitution of `resolveLinuxOverlayForResolvedFile`, or else the package overlay of
 * `resolveLinuxPackageOverlayForResolvedFile`, on whatever file that produced. React Navigation's JavaScript
 * header comes from a sibling of NativeStackView.native (filenames checked in package-overlays.spec.ts).
 * Other overlays live in `@react-native-linux/core`, sometimes outside the application's watch folders.
 * Resolve package imports from the replaced file so overlays share the application's dependencies.
 * Relative imports stay with the overlay.
 */
const createLinuxResolveRequest = (isPackageResolvable: (packageName: string) => boolean) => {
  const replacedFileByOverlay = new Map<string, string>();
  const takeOverlay = (resolvedFile: string, platform: string | null): string | null => {
    const overlayPath =
      resolveLinuxOverlayForResolvedFile(resolvedFile, platform) ??
      resolveLinuxPackageOverlayForResolvedFile(resolvedFile, platform);

    if (overlayPath !== null) {
      replacedFileByOverlay.set(overlayPath, resolvedFile);
    }

    return overlayPath;
  };

  return <Context, Resolution>(
    context: Context & LinuxResolutionContext<Context, Resolution>,
    moduleName: string,
    platform: string | null,
  ): Resolution | SourceFileResolution | VirtualResolution => {
    const replacedFile = moduleName.startsWith(".")
      ? null
      : (replacedFileByOverlay.get(context.originModulePath ?? "") ?? null);
    const originContext = replacedFile === null ? context : { ...context, originModulePath: replacedFile };
    const resolution = resolveWithBaselessVariant(
      (specifier) => context.resolveRequest(originContext, specifier, platform),
      resolveLinuxModuleName(moduleName, platform, isPackageResolvable) ?? moduleName,
      baselessVariantSpecifier(moduleName, context.originModulePath ?? null, platform),
    );
    const resolvedFile =
      typeof resolution === "object" &&
      resolution !== null &&
      "filePath" in resolution &&
      typeof resolution.filePath === "string"
        ? resolution.filePath
        : null;
    if (platform === linuxPlatform && resolvedFile !== null && textInputPath.test(resolvedFile)) {
      return resolveTextInputModule(resolvedFile, context);
    }
    const overlayPath = resolvedFile === null ? null : takeOverlay(resolvedFile, platform);

    return overlayPath === null ? resolution : { filePath: overlayPath, type: "sourceFile" };
  };
};

const nativePlatformExtension = "native";

const buildPlatformExtensionCandidates = (
  moduleName: string,
  platform: string,
  sourceExtension: string,
): readonly string[] => [
  `${moduleName}.${platform}.${sourceExtension}`,
  `${moduleName}.${nativePlatformExtension}.${sourceExtension}`,
  `${moduleName}.${sourceExtension}`,
];

const resolvePlatformCandidates = (
  moduleName: string,
  platform: string,
  sourceExts: readonly string[],
): readonly string[] =>
  sourceExts.flatMap((sourceExtension) => buildPlatformExtensionCandidates(moduleName, platform, sourceExtension));

const resolveAgainstFilesystem = (
  candidates: readonly string[],
  exists: (candidatePath: string) => boolean,
): string | null => candidates.find((candidatePath) => exists(candidatePath)) ?? null;

export {
  createLinuxResolveRequest,
  linuxOverlayIndex,
  linuxUpstreamVariantIndex,
  resolveAgainstFilesystem,
  resolveLinuxModuleName,
  resolveLinuxOverlay,
  resolveLinuxOverlayForResolvedFile,
  resolvePlatformCandidates,
};
