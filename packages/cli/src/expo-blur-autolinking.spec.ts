import { describe, expect, it } from "vitest";
import { generateAutolinkingCMake, generateAutolinkingRegistration } from "./autolinking-cmake.ts";
import type { AutolinkingVerdict } from "./linux-autolinking-types.ts";
import { discoverLinuxAutolinking } from "./linux-autolinking.ts";

const name = "expo-blur";
const discover = (optedOutDependencyNames: ReadonlySet<string>): readonly AutolinkingVerdict[] =>
  discoverLinuxAutolinking({
    applicationConfigPath: "/app/react-native.config.js",
    dependencies: [{ name, platforms: {}, root: "/app/node_modules/expo-blur" }],
    listSourceFiles: () => [],
    optedOutDependencyNames,
    readFile: () => '{"platforms":["ios","android"]}',
  });

describe("expo-blur Linux autolinking", () => {
  it("registers just the Fabric descriptor from the adapter header", () => {
    const [library] = discover(new Set());
    if (library?.kind !== "linked") {
      throw new Error("expo-blur was not linked");
    }
    const registration = generateAutolinkingRegistration([library], []);
    expect(registration).toContain("#include <ExpoBlur.h>");
    expect(registration).toContain("concreteComponentDescriptorProvider<ExpoBlurComponentDescriptor>()");
    expect(generateAutolinkingCMake([library], [], "/codegen")).not.toContain("add_subdirectory");
  });

  it("keeps the adapter out of an unlinked build", () => {
    expect(discover(new Set([name]))).toMatchObject([{ kind: "opted-out" }]);
    expect(generateAutolinkingRegistration([], [])).not.toContain("ExpoBlur");
  });
});
