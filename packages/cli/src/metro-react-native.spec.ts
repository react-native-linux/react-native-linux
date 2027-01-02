import { describe, expect, it, onTestFinished } from "vitest";
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { createLinuxResolveRequest } from "./metro-config.ts";
import path from "node:path";
import { tmpdir } from "node:os";

const upstreamTextInput = path.join(
  "/app",
  "node_modules",
  "react-native",
  "Libraries",
  "Components",
  "TextInput",
  "TextInput.js",
);

const textInputSource = (platform: string, host: string): string => `
if (Platform.OS === '${platform}') { ${host} }
if (Platform.OS === '${platform}') { require('./AndroidTextInputNativeComponent').Commands; }
const autoComplete = Platform.OS === 'android' ? androidValues : iosValues;
`;

const stockTextInputHost = "require('./AndroidTextInputNativeComponent').default";
const linuxTextInputHost =
  "require('react-native/Libraries/Components/TextInput/LinuxTextInputNativeComponent').default";

const keyboardCheck = "if (this._keyboardIsDismissible()) {\n        return true;\n      }";
const scrollViewSource = (glideCheck: string): string => `
    (e) => {
      ${glideCheck}
      ${keyboardCheck}
    };
`;
const stockGlideCheck = "if (this._isAnimating()) {\n        return true;\n      }";

const directoryOf = (fileName: string): string => (fileName === "ScrollView.js" ? "ScrollView" : "TextInput");

const writeModule = (fileName: string, source: string): string => {
  const projectRoot = mkdtempSync(path.join(tmpdir(), "rnl-react-native-resolver-"));
  onTestFinished(() => rmSync(projectRoot, { force: true, recursive: true }));
  const reactNative = path.join(projectRoot, "node_modules", "react-native");
  const filePath = path.join(reactNative, "Libraries", "Components", directoryOf(fileName), fileName);
  mkdirSync(path.dirname(filePath), { recursive: true });
  writeFileSync(path.join(reactNative, "package.json"), '{"version":"0.88.2"}');
  writeFileSync(filePath, source);
  return filePath;
};

const context = (
  filePath: string,
): {
  resolveRequest: () => { filePath: string; type: "sourceFile" };
  unstable_resolveExportsFromPackageRoot: boolean;
} => ({
  resolveRequest: (): { filePath: string; type: "sourceFile" } => ({ filePath, type: "sourceFile" }),
  unstable_resolveExportsFromPackageRoot: false,
});

describe("createLinuxResolveRequest for React Native sources", () => {
  const resolve = createLinuxResolveRequest(() => false);
  it.each([
    ["ScrollView", scrollViewSource(stockGlideCheck), scrollViewSource("")],
    ["TextInput", textInputSource("android", stockTextInputHost), textInputSource("linux", linuxTextInputHost)],
    ["TextInputState", textInputSource("android", ""), textInputSource("linux", "")],
  ])("adapts %s for Linux before Metro transforms it", (name, stockSource, linuxSource) => {
    const filePath = writeModule(`${name}.js`, stockSource);
    expect(resolve(context(filePath), `./${name}`, "linux")).toStrictEqual({
      source: linuxSource,
      type: "virtualModule",
      virtualPath: path.join(path.dirname(filePath), `${name}.linux.js`),
    });
  });

  it.each([
    ["ScrollView.js", scrollViewSource("")],
    ["TextInput.js", textInputSource("ios", stockTextInputHost)],
    ["TextInput.js", textInputSource("android", "")],
    ["TextInputState.js", textInputSource("android", stockTextInputHost)],
  ])("reports unsupported source in %s", (fileName, source) => {
    const filePath = writeModule(fileName, source);
    expect(() => resolve(context(filePath), "./TextInput", "linux")).toThrow(
      `Unexpected ${fileName} source in React Native 0.88.2 (Linux supports 0.88.1 and 0.88.2).`,
    );
  });

  it.each([
    [upstreamTextInput, "android"],
    ["/app/node_modules/other/Libraries/Components/TextInput/TextInput.js", "linux"],
  ])("leaves %s alone on %s", (filePath, platform) => {
    expect(resolve(context(filePath), "./TextInput", platform)).toStrictEqual({ filePath, type: "sourceFile" });
  });

  it("reports the minimum Metro version when the virtual module context is unavailable", () => {
    const filePath = upstreamTextInput;
    const olderContext = { resolveRequest: context(filePath).resolveRequest };
    expect(() => resolve(olderContext, "./TextInput", "linux")).toThrow(
      "Start the app via the React Native Linux command, which requires Metro 0.87.3 or later.",
    );
  });
});
