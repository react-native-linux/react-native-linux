import { createRequire } from "node:module";
import path from "node:path";
import { readFileSync } from "node:fs";

const textInputPath = /[/\\]react-native[/\\]Libraries[/\\]Components[/\\]TextInput[/\\]TextInput(?:State)?\.js$/u;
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

const adaptTextInputSource = (filePath: string, source: string): string => {
  const platformBranches = source.split(androidBranch);
  const fileName = path.basename(filePath);
  const expectedHostSegments = fileName === "TextInputState.js" ? stateHostSegments : inputHostSegments;
  if (platformBranches.length !== expectedBranchSegments || source.split(androidHost).length !== expectedHostSegments) {
    const { version }: { readonly version: string } = createRequire(filePath)("../../../package.json");
    throw new Error(`Unexpected ${fileName} source in React Native ${version} (Linux supports 0.88.1 and 0.88.2).`);
  }
  return platformBranches.join(linuxBranch).replace(androidHost, linuxHost);
};

const resolveTextInputModule = (filePath: string, context: object): VirtualResolution => {
  // Metro 0.87.3 introduced virtual modules and this resolver context property.
  if (!("unstable_resolveExportsFromPackageRoot" in context)) {
    throw new Error("Start the app via the React Native Linux command, which requires Metro 0.87.3 or later.");
  }

  return {
    source: adaptTextInputSource(filePath, readFileSync(filePath, "utf8")),
    type: "virtualModule",
    virtualPath: filePath.replace(/\.js$/u, ".linux.js"),
  };
};

export { type VirtualResolution, resolveTextInputModule, textInputPath };
