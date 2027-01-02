import { createRequire } from "node:module";
import path from "node:path";
import { readFileSync } from "node:fs";

const adaptedPath =
  /[/\\]react-native[/\\]Libraries[/\\]Components[/\\](?:ScrollView[/\\]ScrollView|TextInput[/\\]TextInput(?:State)?)\.js$/u;
// On Linux a press does not stop a glide, so the row under the pointer gets it and not the list.
const glideCheck = "if (this._isAnimating()) {\n        return true;\n      }";
const glideCheckSegments = 2;
const androidBranch = "Platform.OS === 'android')";
const linuxBranch = "Platform.OS === 'linux')";
const androidHost = "require('./AndroidTextInputNativeComponent').default";
const linuxHost = "require('react-native/Libraries/Components/TextInput/LinuxTextInputNativeComponent').default";
const expectedBranchSegments = 3;
const inputHostSegments = 2;
const stateHostSegments = 1;

interface VirtualResolution {
  readonly source: string;
  readonly type: "virtualModule";
  readonly virtualPath: string;
}

const adaptScrollViewSource = (source: string): string | null =>
  source.split(glideCheck).length === glideCheckSegments ? source.replace(glideCheck, "") : null;

const adaptTextInputSource = (fileName: string, source: string): string | null => {
  const platformBranches = source.split(androidBranch);
  const expectedHostSegments = fileName === "TextInputState.js" ? stateHostSegments : inputHostSegments;

  return platformBranches.length === expectedBranchSegments && source.split(androidHost).length === expectedHostSegments
    ? platformBranches.join(linuxBranch).replace(androidHost, linuxHost)
    : null;
};

const adaptSource = (filePath: string): string => {
  const fileName = path.basename(filePath);
  const source = readFileSync(filePath, "utf8");
  const adapted = fileName === "ScrollView.js" ? adaptScrollViewSource(source) : adaptTextInputSource(fileName, source);
  if (adapted === null) {
    const { version }: { readonly version: string } = createRequire(filePath)("../../../package.json");
    throw new Error(`Unexpected ${fileName} source in React Native ${version} (Linux supports 0.88.1 and 0.88.2).`);
  }
  return adapted;
};

const resolveReactNativeModule = (filePath: string, context: object): VirtualResolution => {
  // Metro 0.87.3 introduced virtual modules and this resolver context property.
  if (!("unstable_resolveExportsFromPackageRoot" in context)) {
    throw new Error("Start the app via the React Native Linux command, which requires Metro 0.87.3 or later.");
  }

  return {
    source: adaptSource(filePath),
    type: "virtualModule",
    virtualPath: filePath.replace(/\.js$/u, ".linux.js"),
  };
};

export { type VirtualResolution, adaptedPath, resolveReactNativeModule };
