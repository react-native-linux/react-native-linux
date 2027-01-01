import { describe, expect, it } from "vitest";
import { discoverLinuxAutolinking } from "./linux-autolinking.ts";
import { generateAutolinkingCMake } from "./autolinking-cmake.ts";

const autolink = (name: string, root: string, optedOutDependencyNames: ReadonlySet<string>): string => {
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

describe.each([
  ["react-native-audio-api", "RNL_AUDIO_API_ROOT"],
  ["react-native-webgpu", "RNL_WEBGPU_ROOT"],
])("%s Linux autolinking", (name, variable) => {
  const root = `/node_modules/${name}`;

  it("passes the package root to core without configuring Android", () => {
    const cmake = autolink(name, root, new Set());

    expect(cmake).toContain(`set(${variable} "${root}")`);
    expect(cmake).not.toContain("add_subdirectory");
  });

  it("leaves the library out when the application opts out", () => {
    expect(autolink(name, root, new Set([name]))).not.toContain(variable);
  });
});
