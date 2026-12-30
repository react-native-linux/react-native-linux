import { describe, expect, it } from "vitest";
import { discoverLinuxAutolinking } from "./linux-autolinking.ts";
import { generateAutolinkingCMake } from "./autolinking-cmake.ts";

const name = "react-native-webgpu";
const root = "/node_modules/react-native-webgpu";

const autolink = (optedOutDependencyNames: ReadonlySet<string>): string => {
  const verdicts = discoverLinuxAutolinking({
    applicationConfigPath: "/app/react-native.config.js",
    dependencies: [{ name, platforms: {}, root }],
    listSourceFiles: () => [],
    optedOutDependencyNames,
    readFile: () => null,
  });
  const libraries = verdicts.filter((verdict) => verdict.kind === "linked");

  return generateAutolinkingCMake(libraries, [], "/app/build/autolinking/codegen");
};

describe("react-native-webgpu Linux autolinking", () => {
  it("passes the package root to core without configuring Android", () => {
    const cmake = autolink(new Set());

    expect(cmake).toContain(`set(RNL_WEBGPU_ROOT "${root}")`);
    expect(cmake).not.toContain("add_subdirectory");
  });

  it("leaves WebGPU disabled when the application opts out", () => {
    expect(autolink(new Set([name]))).not.toContain("RNL_WEBGPU_ROOT");
  });
});
