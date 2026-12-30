import { existsSync, readFileSync } from "node:fs";
import { expect, it } from "vitest";
import { generateAutolinkingCMake, generateAutolinkingRegistration } from "./autolinking-cmake.ts";
import { discoverLinuxAutolinking } from "./linux-autolinking.ts";
import path from "node:path";

const root = path.resolve(import.meta.dirname, "../../test-harness/modules/hybrid-math");
const shared = `${root}/nitrogen/generated/shared/c++`;
const runtime = { name: "react-native-nitro-modules", platforms: {}, root: "/app/nitro" };
const binaryDirectory = `\${CMAKE_CURRENT_BINARY_DIR}`;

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
      `file(GENERATE OUTPUT "${binaryDirectory}/rnl_nitro_Math.cpp" CONTENT [=[`,
      "#include <memory>",
      "#include <NitroModules/HybridObjectRegistry.hpp>",
      "#include <HybridMath.hpp>",
      "",
      "void register_rnl_nitro_Math() {",
      '    ::margelo::nitro::HybridObjectRegistry::registerHybridObjectConstructor("Math", [] {',
      "        return std::make_shared<::margelo::nitro::math::HybridMath>();",
      "    });",
      "}",
      "]=])",
      `add_library(rnl_nitro_Math OBJECT \${rnl_nitro_Math_SOURCES} "${binaryDirectory}/rnl_nitro_Math.cpp")`,
      `target_include_directories(rnl_nitro_Math PRIVATE "${root}/cpp" "${shared}")`,
      "target_link_libraries(rnl_nitro_Math PRIVATE NitroModules)",
      "list(APPEND RNL_AUTOLINKED_TARGETS rnl_nitro_Math)",
    ].join("\n"),
  );
  expect(registration).toContain("void register_rnl_nitro_Math();");
  expect(registration).toContain("const bool autolinkedModulesRegistered = [] {\n    register_rnl_nitro_Math();");
  expect(cmake).not.toContain("hybrid-math: nitro-hybrids");
  expect(cmake).not.toContain("Camera");
  expect(registration).not.toContain("Camera");
});

const generateCounters = (): { readonly cmake: string; readonly registration: string } => {
  const all = { implementationClassName: "HybridCounter", language: "c++" };
  const rounds = { all: { implementationClassName: "HybridRounds", language: "c++" } };
  const files: Readonly<Record<string, string>> = {
    "/app/laps/cpp/HybridCounter.hpp": "#include <Configuration.hpp>",
    "/app/laps/cpp/HybridRounds.hpp": "#include <Configuration.hpp>",
    "/app/laps/nitro.json": JSON.stringify({ autolinking: { Laps: { all }, Rounds: rounds }, cxxNamespace: ["laps"] }),
    "/app/laps/nitrogen/generated/shared/c++/Configuration.hpp": "namespace laps { struct Configuration {}; }",
    "/app/steps/cpp/HybridCounter.hpp": "#include <Configuration.hpp>",
    "/app/steps/nitro.json": JSON.stringify({ autolinking: { Steps: { all } }, cxxNamespace: ["steps"] }),
    "/app/steps/nitrogen/generated/shared/c++/Configuration.hpp": "namespace steps { struct Configuration {}; }",
  };
  const libraries = discoverLinuxAutolinking({
    applicationConfigPath: "/app/react-native.config.js",
    dependencies: [
      runtime,
      { name: "steps", platforms: {}, root: "/app/steps" },
      { name: "laps", platforms: {}, root: "/app/laps" },
    ],
    listSourceFiles: () => [],
    optedOutDependencyNames: new Set(),
    readFile: (file) => files[file] ?? null,
  }).filter((verdict) => verdict.kind === "linked");

  return {
    cmake: generateAutolinkingCMake(libraries, [], "/app/build"),
    registration: generateAutolinkingRegistration(libraries, []),
  };
};

it.each(["Laps", "Steps"])("isolates %s's HybridCounter.hpp and Configuration.hpp from the other package", (name) => {
  const { cmake } = generateCounters();
  const target = `rnl_nitro_${name}`;
  const directory = `/app/${name.toLowerCase()}`;
  const source = `"${binaryDirectory}/${target}.cpp"`;

  expect(cmake).toContain(
    [
      `file(GENERATE OUTPUT ${source} CONTENT [=[`,
      "#include <memory>",
      "#include <NitroModules/HybridObjectRegistry.hpp>",
      "#include <HybridCounter.hpp>",
    ].join("\n"),
  );
  expect(cmake).toContain(`add_library(${target} OBJECT \${${target}_SOURCES} ${source})`);
  expect(cmake).toContain(`void register_${target}() {`);
  expect(cmake).toContain(`std::make_shared<::margelo::nitro::${name.toLowerCase()}::HybridCounter>()`);
  expect(cmake).toContain(
    `target_include_directories(${target} PRIVATE "${directory}/cpp" "${directory}/nitrogen/generated/shared/c++")`,
  );
  expect(cmake).toContain(`target_link_libraries(${target} PRIVATE NitroModules)`);
});

it("registers both packages without exposing their headers or adding a target per hybrid", () => {
  const { cmake, registration } = generateCounters();

  for (const name of ["Laps", "Steps"]) {
    const target = `rnl_nitro_${name}`;

    expect(registration).toContain(`void register_${target}();`);
    expect(registration).toContain(`    register_${target}();`);
  }
  expect(cmake).not.toContain("rnl_nitro_Rounds");
  expect(cmake).toContain('registerHybridObjectConstructor("Rounds"');
  expect(cmake).not.toContain("add_library(NitroModules");
  expect(registration).not.toContain("Hybrid");
  expect(registration).not.toContain("Configuration.hpp");
});
