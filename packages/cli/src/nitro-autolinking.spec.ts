import type { AutolinkingDependency, AutolinkingVerdict } from "./linux-autolinking-types.ts";
import { assert, describe, expect, it } from "vitest";
import { discoverLinuxAutolinking } from "./linux-autolinking.ts";
import { generateAutolinkingCMake } from "./autolinking-cmake.ts";

const name = "react-native-nitro-modules";
const root = `/node_modules/${name}`;
const discover = (
  platforms: AutolinkingDependency["platforms"],
  optedOutDependencyNames: ReadonlySet<string> = new Set(),
): readonly AutolinkingVerdict[] =>
  discoverLinuxAutolinking({
    applicationConfigPath: "/app/react-native.config.js",
    dependencies: [{ name, platforms, root }],
    listSourceFiles: () => [],
    optedOutDependencyNames,
    readFile: () => null,
  });

describe("Nitro runtime discovery", () => {
  it("passes the package root to core without including Nitro's Android build", () => {
    const [verdict] = discover({ android: {} });

    assert(verdict?.kind === "linked");
    const cmake = generateAutolinkingCMake([verdict], [], "/app/build/codegen");

    expect(cmake).toContain(`set(RNL_NITRO_ROOT "${root}")`);
    expect(cmake).not.toContain("add_subdirectory");
  });

  it("respects the application's opt-out and an explicit Linux build", () => {
    const platforms = { linux: { sourceDir: "/provider/linux" } };

    expect(discover(platforms)).toMatchObject([{ cmakeListsPath: "/provider/linux/CMakeLists.txt", rule: "explicit" }]);
    expect(discover(platforms, new Set([name]))).toMatchObject([{ kind: "opted-out" }]);
  });
});
