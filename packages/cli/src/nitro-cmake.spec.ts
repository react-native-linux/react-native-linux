import { existsSync, readFileSync } from "node:fs";
import { expect, it } from "vitest";
import { generateAutolinkingCMake, generateAutolinkingRegistration } from "./autolinking-cmake.ts";
import { discoverLinuxAutolinking } from "./linux-autolinking.ts";
import path from "node:path";

const root = path.resolve(import.meta.dirname, "../../test-harness/modules/hybrid-math");
const shared = `${root}/nitrogen/generated/shared/c++`;
const runtime = { name: "react-native-nitro-modules", platforms: {}, root: "/app/nitro" };

it("builds the shared and implementation sources and registers only Math from the hybrid fixture", () => {
  const libraries = discoverLinuxAutolinking({
    applicationConfigPath: "/app/react-native.config.js",
    dependencies: [{ name: "hybrid-math", platforms: {}, root }, runtime],
    listSourceFiles: () => [],
    optedOutDependencyNames: new Set(),
    readFile: (file) => (existsSync(file) ? readFileSync(file, "utf8") : null),
  }).filter((verdict) => verdict.kind === "linked");

  const cmake = generateAutolinkingCMake(libraries, [], "/app/build");
  const registration = generateAutolinkingRegistration(libraries, []);

  expect(cmake).toContain(`set(RNL_NITRO_ROOT "${runtime.root}")`);
  expect(cmake).toContain(
    [
      `file(GLOB rnl_nitro_Math_SOURCES CONFIGURE_DEPENDS "${shared}/*.cpp" "${root}/cpp/*.cpp")`,
      `add_library(rnl_nitro_Math OBJECT \${rnl_nitro_Math_SOURCES})`,
      `target_include_directories(rnl_nitro_Math PUBLIC "${shared}" "${root}/cpp")`,
      "target_link_libraries(rnl_nitro_Math PUBLIC NitroModules jsi)",
      "list(APPEND RNL_AUTOLINKED_TARGETS rnl_nitro_Math)",
    ].join("\n"),
  );
  expect(registration).toContain("#include <NitroModules/HybridObjectRegistry.hpp>");
  expect(registration).toContain(`#include "${root}/cpp/HybridMath.hpp"`);
  expect(registration).toContain(
    [
      "const bool autolinkedModulesRegistered = [] {",
      '    ::margelo::nitro::HybridObjectRegistry::registerHybridObjectConstructor("Math", [] {',
      "        return std::make_shared<::margelo::nitro::math::HybridMath>();",
      "    });",
      "    return true;",
    ].join("\n"),
  );
  expect(cmake).not.toContain("Camera");
  expect(registration).not.toContain("Camera");
});

it("shares one target within each package and resolves like-named headers from their own packages", () => {
  const all = { implementationClassName: "HybridCounter", language: "c++" };
  const rounds = { all: { implementationClassName: "HybridRounds", language: "c++" } };
  const libraries = discoverLinuxAutolinking({
    applicationConfigPath: "/app/react-native.config.js",
    dependencies: [
      runtime,
      { name: "steps", platforms: {}, root: "/app/steps" },
      { name: "laps", platforms: {}, root: "/app/laps" },
    ],
    listSourceFiles: () => [],
    optedOutDependencyNames: new Set(),
    readFile: (file) =>
      file === "/app/steps/nitro.json"
        ? JSON.stringify({ autolinking: { Steps: { all } }, cxxNamespace: ["steps"] })
        : JSON.stringify({ autolinking: { Laps: { all }, Rounds: rounds }, cxxNamespace: ["laps"] }),
  }).filter((verdict) => verdict.kind === "linked");

  const cmake = generateAutolinkingCMake(libraries, [], "/app/build");
  const registration = generateAutolinkingRegistration(libraries, []);

  expect(cmake).toContain("add_library(rnl_nitro_Laps OBJECT");
  expect(cmake).toContain("add_library(rnl_nitro_Steps OBJECT");
  expect(cmake).not.toContain("rnl_nitro_Rounds");
  expect(registration).toContain('#include "/app/laps/cpp/HybridCounter.hpp"');
  expect(registration).toContain('#include "/app/steps/cpp/HybridCounter.hpp"');
  expect(registration).toContain('registerHybridObjectConstructor("Rounds"');
});
