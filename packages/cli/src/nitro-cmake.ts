import type { AutolinkedLibrary } from "./linux-autolinking-types.ts";
import path from "node:path";

type NitroLibrary = Extract<AutolinkedLibrary, { readonly rule: "nitro-hybrids" }>;

const nitroTargetName = ({ hybrids: [first] }: NitroLibrary): string => `rnl_nitro_${first.name}`;

const nitroTargetLines = (library: NitroLibrary): readonly string[] => {
  const { hybrids, root } = library;
  const target = nitroTargetName(library);
  const shared = path.join(root, "nitrogen/generated/shared/c++");
  const implementations = path.join(root, "cpp");
  const source = `"\${CMAKE_CURRENT_BINARY_DIR}/${target}.cpp"`;

  return [
    "",
    `file(GLOB ${target}_SOURCES CONFIGURE_DEPENDS "${shared}/*.cpp" "${implementations}/*.cpp")`,
    `file(GENERATE OUTPUT ${source} CONTENT [=[`,
    "#include <memory>",
    "#include <NitroModules/HybridObjectRegistry.hpp>",
    ...new Set(hybrids.map(({ header }) => `#include <${header}>`)),
    "",
    `void register_${target}() {`,
    ...hybrids.flatMap(({ className, name }) => [
      `    ::margelo::nitro::HybridObjectRegistry::registerHybridObjectConstructor("${name}", [] {`,
      `        return std::make_shared<::${className}>();`,
      "    });",
    ]),
    "}",
    "]=])",
    `add_library(${target} OBJECT \${${target}_SOURCES} ${source})`,
    `target_include_directories(${target} PRIVATE "${implementations}" "${shared}")`,
    `target_link_libraries(${target} PRIVATE NitroModules)`,
    `list(APPEND RNL_AUTOLINKED_TARGETS ${target})`,
  ];
};

export { nitroTargetLines, nitroTargetName };
