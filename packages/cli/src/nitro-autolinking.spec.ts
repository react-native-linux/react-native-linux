import type { AutolinkingDependency, AutolinkingVerdict } from "./linux-autolinking-types.ts";
import { assert, describe, expect, it } from "vitest";
import { existsSync, readFileSync, readdirSync } from "node:fs";
import { discoverLinuxAutolinking } from "./linux-autolinking.ts";
import { generateAutolinkingCMake } from "./autolinking-cmake.ts";
import path from "node:path";
import { readNitroMethods } from "./nitro-autolinking.ts";

const name = "react-native-nitro-modules";
const root = `/node_modules/${name}`;
const runtime = { name, platforms: {}, root };
const harness = path.join(import.meta.dirname, "../../test-harness");
const math = { name: "hybrid-math", platforms: {}, root: path.join(harness, "modules/hybrid-math") };
const unistyles = {
  name: "react-native-unistyles",
  platforms: {},
  root: path.join(harness, "node_modules/react-native-unistyles"),
};
const shared = "nitrogen/generated/shared/c++";
const discover = (
  dependencies: readonly AutolinkingDependency[],
  optedOutDependencyNames: ReadonlySet<string> = new Set(),
): readonly AutolinkingVerdict[] =>
  discoverLinuxAutolinking({
    applicationConfigPath: "/app/react-native.config.js",
    dependencies,
    listSourceFiles: (directory) => readdirSync(directory).map((file) => path.join(directory, file)),
    optedOutDependencyNames,
    readFile: (file) => (existsSync(file) ? readFileSync(file, "utf8") : null),
  });

describe("Nitro runtime discovery", () => {
  it("passes the package root to core without including Nitro's Android build", () => {
    const [verdict] = discover([{ ...runtime, platforms: { android: {} } }]);

    assert(verdict?.kind === "linked");
    const cmake = generateAutolinkingCMake([verdict], [], "/app/build/codegen");

    expect(cmake).toContain(`set(RNL_NITRO_ROOT "${root}")`);
    expect(cmake).not.toContain("add_subdirectory");
  });

  it("rejects an explicit runtime even without hybrids unless the application opts out", () => {
    const explicit = { ...runtime, platforms: { linux: { sourceDir: "/provider/linux" } } };

    expect(() => discover([explicit])).toThrow(
      "react-native-nitro-modules: remove the platforms.linux descriptor to use the built-in Nitro rule",
    );
    expect(discover([explicit], new Set([name]))).toMatchObject([{ kind: "opted-out" }]);
  });
});

const manifestVerdicts = (
  manifest: unknown,
  dependency: AutolinkingDependency = math,
  sources: Readonly<Record<string, string>> = {},
): readonly AutolinkingVerdict[] => {
  const files = new Map([
    [path.join(dependency.root, "nitro.json"), JSON.stringify(manifest)],
    [path.join(dependency.root, "cpp/HybridMath.hpp"), ""],
    [path.join(dependency.root, "cpp/Adder.hpp"), ""],
    ...Object.entries(sources),
  ]);

  return discoverLinuxAutolinking({
    applicationConfigPath: "/app/react-native.config.js",
    dependencies: [dependency, runtime],
    listSourceFiles: (directory) => [...files.keys()].filter((file) => path.dirname(file) === directory),
    optedOutDependencyNames: new Set(),
    readFile: (file) => files.get(file) ?? null,
  });
};

const all = { implementationClassName: "HybridMath", language: "c++" };
const optOut = "If the build fails, set platforms.linux: null to opt out.";

describe("Nitro hybrid discovery", () => {
  it("links only Math and describes the platform-only Camera beside it", () => {
    const [verdict] = discover([runtime, math]);
    const spec = path.join(math.root, shared, "HybridCameraSpec.hpp");

    expect(verdict).toStrictEqual({
      hybrids: [{ className: "margelo::nitro::math::HybridMath", header: "HybridMath.hpp", name: "Math" }],
      kind: "linked",
      message: `hybrid-math: no C++ "all" implementation for Camera: ${spec} (1 pure virtual method); linked Nitro hybrid Math. ${optOut}`,
      moduleHeaderName: null,
      moduleName: null,
      packageName: math.name,
      root: math.root,
      rule: "nitro-hybrids",
    });
  });

  it("uses manifest names, sorted independently of the class and nested C++ namespace", () => {
    const autolinking = Object.fromEntries([
      ["Sum", { all }],
      ["Add", { all: { ...all, implementationClassName: "Adder" } }],
    ]);
    const [verdict] = manifestVerdicts({ autolinking, cxxNamespace: ["math", "v2"] });

    expect(verdict).toMatchObject({
      hybrids: [
        { className: "margelo::nitro::math::v2::Adder", header: "Adder.hpp", name: "Add" },
        { className: "margelo::nitro::math::v2::HybridMath", header: "HybridMath.hpp", name: "Sum" },
      ],
      message: `hybrid-math: linked Nitro hybrid Add; linked Nitro hybrid Sum. ${optOut}`,
    });
  });

  it("links a legacy cpp entry alongside a platform-only object with cpp set to null", () => {
    const autolinking = { Add: { cpp: "Adder" }, Camera: { cpp: null, ios: { language: "swift" } } };
    const [verdict] = manifestVerdicts({ autolinking, cxxNamespace: ["math"] });

    expect(verdict).toMatchObject({
      hybrids: [{ className: "margelo::nitro::math::Adder", header: "Adder.hpp", name: "Add" }],
    });
    expect(verdict?.message).toContain('no C++ "all" implementation for Camera');
  });
});

describe("Nitro package eligibility", () => {
  it("skips the entire package when Multiply has a source file but no implementation header", () => {
    const autolinking = { Add: { cpp: "Adder" }, Multiply: { all: { ...all, implementationClassName: "Multiplier" } } };
    const add = path.join(math.root, shared, "HybridAddSpec.hpp");
    const multiply = path.join(math.root, shared, "HybridMultiplySpec.hpp");
    const [verdict] = manifestVerdicts({ autolinking, cxxNamespace: ["math"] }, math, {
      [`${math.root}/cpp/Multiplier.cpp`]: '#include "Multiplier.hpp"',
      [add]: "virtual void reset() = 0;\nvirtual double add(double value) = 0;",
      [multiply]: "virtual double multiply(double left, double right) = 0;",
    });

    expect(verdict).toStrictEqual({
      kind: "nitro",
      message: [
        `hybrid-math: missing ${math.root}/cpp/Multiplier.hpp`,
        `skipped Nitro hybrid Add: ${add} (2 pure virtual methods)`,
        `skipped Nitro hybrid Multiply: ${multiply} (1 pure virtual method)`,
        "declare a custom build under platforms.linux",
      ].join("; "),
      packageName: math.name,
    });
  });

  it("links a library with a guarded Android include and an Apple source alongside its C++", () => {
    const manifest = { autolinking: { Math: { all } }, cxxNamespace: ["math"] };
    const [verdict] = manifestVerdicts(manifest, math, {
      [`${math.root}/cpp/HybridMath.cpp`]: "#ifdef ANDROID\n#include <fbjni/fbjni.h>\n#endif",
      [`${math.root}/cpp/Apple.mm`]: "#import <Foundation/Foundation.h>",
    });

    expect(verdict).toMatchObject({ kind: "linked", rule: "nitro-hybrids" });
  });

  it("keeps explicit builds and app opt-outs ahead of Nitro discovery", () => {
    const explicit = { ...math, platforms: { linux: {} } };

    expect(discover([explicit])).toMatchObject([{ rule: "explicit" }]);
    expect(discover([math], new Set([math.name]))).toMatchObject([{ kind: "opted-out" }]);
  });
});

describe("Unistyles core rule", () => {
  it("passes the pinned Unistyles root to core unless the app opts out", () => {
    const [, verdict] = discover([unistyles, runtime]);

    assert(verdict?.kind === "linked");
    expect(verdict.rule).toBe("unistyles");
    expect(verdict.message).toContain("Linux supports 3.8.1. For incompatible versions, set platforms.linux: null.");
    const cmake = generateAutolinkingCMake([verdict], [], "/app/build/codegen");

    expect(cmake).toContain(`set(RNL_UNISTYLES_ROOT "${unistyles.root}")`);
    expect(cmake).not.toContain("add_subdirectory");
    expect(discover([unistyles], new Set([unistyles.name]))).toMatchObject([{ kind: "opted-out" }]);
  });
});

describe("Nitro spec diagnostics", () => {
  it("reports all six specs for an unknown package without a Nitro manifest", () => {
    const [verdict] = discover([{ ...unistyles, name: "unregistered-library" }]);

    assert(verdict?.kind === "nitro");
    expect(verdict.message).toContain("missing nitro.json");
    for (const [object, count] of Object.entries({
      NativePlatform: 18,
      UnistylesNavigationBar: 3,
      UnistylesRuntime: 19,
      UnistylesShadowRegistry: 0,
      UnistylesStatusBar: 3,
      UnistylesStyleSheet: 2,
    })) {
      const header = path.join(unistyles.root, shared, `Hybrid${object}Spec.hpp`);

      expect(verdict.message).toContain(`${object}: ${header} (${count} pure virtual methods)`);
    }
  });

  it("distinguishes an empty manifest from a missing manifest", () => {
    const [verdict] = manifestVerdicts({});

    expect(verdict).toMatchObject({ kind: "nitro", message: "hybrid-math: no registrations in nitro.json" });
  });

  it("keeps unavailable objects diagnostic-only and names each missing spec", () => {
    const autolinking = { Broken: false, Camera: { ios: {} }, Other: { all: { language: "swift" } } };
    const [verdict] = manifestVerdicts({ autolinking });

    assert(verdict?.kind === "nitro");
    for (const object of Object.keys(autolinking)) {
      const spec = path.join(math.root, shared, `Hybrid${object}Spec.hpp`);

      expect(verdict.message).toContain(`${object}: missing ${spec}`);
    }
  });
});

it("extracts pure virtual methods in declaration order, including callbacks", () => {
  const declarations = [
    "  virtual void observe(const std::function<void(int, int)>& callback) = 0;",
    "  virtual void inherited();",
    "  void loadHybridMethods() override;",
    "  virtual double add(double left, double right)=0;",
    "  virtual std::function<void()> subscribe() = 0; ",
  ];

  expect(readNitroMethods(declarations.join("\r\n"))).toStrictEqual(["observe", "add", "subscribe"]);
});

describe("Nitro registration validation", () => {
  it("rejects Unistyles when the Nitro runtime is absent or opted out", () => {
    const error = "react-native-unistyles: requires react-native-nitro-modules to be linked";

    expect(() => discover([unistyles])).toThrow(error);
    expect(() => discover([unistyles, runtime], new Set([name]))).toThrow(error);
  });

  it("requires a linked Nitro runtime even when it was explicitly opted out", () => {
    expect(() => discover([math])).toThrow("hybrid-math: requires react-native-nitro-modules");
    expect(() => discover([math, runtime], new Set([name]))).toThrow("react-native-nitro-modules");
  });

  it("rejects duplicate hybrid names across packages before generation", () => {
    expect(() => discover([runtime, math, { ...math, name: "another" }])).toThrow(
      "Duplicate Nitro hybrid Math in another and hybrid-math",
    );
  });

  it("rejects path traversal even when looking up an unavailable spec", () => {
    expect(() => manifestVerdicts({ autolinking: { "../Camera": {} } })).toThrow("invalid Nitro hybrid object name");
  });

  it.each([
    { autolinking: { Math: { all } } },
    { autolinking: { Math: { all } }, cxxNamespace: [] },
    { autolinking: { Math: { all } }, cxxNamespace: ["9math"] },
    { autolinking: { Math: { all } }, cxxNamespace: ["math::other"] },
    { autolinking: { Math: { all } }, cxxNamespace: [null] },
    { autolinking: { Math: { all: { language: "c++" } } }, cxxNamespace: ["math"] },
    { autolinking: { Math: { all: { ...all, implementationClassName: "../Hybrid" } } }, cxxNamespace: ["math"] },
  ])("rejects invalid C++ names in %j", (manifest) => {
    expect(() => manifestVerdicts(manifest)).toThrow("invalid implementationClassName or cxxNamespace");
  });
});
