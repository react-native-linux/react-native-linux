import type { AutolinkedLibrary, AutolinkingDependency, AutolinkingVerdict } from "./linux-autolinking-types.ts";
import { describe, expect, it } from "vitest";
import { generateAutolinkingCMake } from "./autolinking-cmake.ts";
import { discoverLinuxAutolinking } from "./linux-autolinking.ts";

const applicationConfigPath = "/app/react-native.config.js";
const packageRoot = "/node_modules/@op-engineering/op-sqlite";
const packageName = "@op-engineering/op-sqlite";
const noOptOuts: ReadonlySet<string> = new Set();
const packageVerdict: AutolinkedLibrary = {
  kind: "linked",
  message: `${packageName}: Linux C++ core root set to ${packageRoot}`,
  moduleHeaderName: null,
  moduleName: null,
  packageName,
  root: packageRoot,
  rule: "op-sqlite",
};

const dependency = (platforms: AutolinkingDependency["platforms"] = {}): AutolinkingDependency => ({
  name: packageName,
  platforms,
  root: packageRoot,
});

const discover = (
  value: AutolinkingDependency,
  optedOutDependencyNames: ReadonlySet<string> = noOptOuts,
): readonly AutolinkingVerdict[] =>
  discoverLinuxAutolinking({
    applicationConfigPath,
    dependencies: [value],
    listSourceFiles: () => [],
    optedOutDependencyNames,
    readFile: () => null,
  });

describe("op-sqlite Linux autolinking", () => {
  it("uses the package root and ignores the Android descriptor", () => {
    expect(
      discover(dependency({ android: { cxxModuleCMakeListsPath: `${packageRoot}/android/CMakeLists.txt` } })),
    ).toStrictEqual([packageVerdict]);
  });

  it("uses an explicit Linux descriptor when present", () => {
    expect(discover(dependency({ linux: { sourceDir: `${packageRoot}/linux` } }))).toMatchObject([
      { cmakeListsPath: `${packageRoot}/linux/CMakeLists.txt`, kind: "linked", rule: "explicit" },
    ]);
  });

  it("honors the application opt-out", () => {
    expect(discover(dependency(), new Set([packageName]))).toStrictEqual([
      {
        kind: "opted-out",
        message: `${packageName}: not linked, opted out by platforms.linux: null in ${applicationConfigPath}; remove that entry to link it`,
        packageName,
      },
    ]);
  });

  it("emits the package root without adding a CMake subdirectory", () => {
    const cmake = generateAutolinkingCMake(
      [packageVerdict],
      [],
      "/app/build/autolinking/codegen",
    );

    expect(cmake).toContain(`set(RNL_OP_SQLITE_ROOT "${packageRoot}")`);
    expect(cmake).not.toContain("add_subdirectory");
  });
});
