import type { AutolinkedLibrary } from "./linux-autolinking-types.ts";
import path from "node:path";

type NitroLibrary = Extract<AutolinkedLibrary, { readonly rule: "nitro-hybrids" }>;

const nitroTargetLines = ({ hybrids, packageName, root }: NitroLibrary): readonly string[] => {
  const [first] = hybrids;
  const target = `rnl_nitro_${first.name}`;
  const shared = path.join(root, "nitrogen/generated/shared/c++");
  const implementations = path.join(root, "cpp");

  return [
    "",
    `# ${packageName}: nitro-hybrids`,
    `file(GLOB ${target}_SOURCES CONFIGURE_DEPENDS "${shared}/*.cpp" "${implementations}/*.cpp")`,
    `add_library(${target} OBJECT \${${target}_SOURCES})`,
    `target_include_directories(${target} PUBLIC "${shared}" "${implementations}")`,
    `target_link_libraries(${target} PUBLIC NitroModules jsi)`,
    `list(APPEND RNL_AUTOLINKED_TARGETS ${target})`,
  ];
};

const nitroRegistration = (
  libraries: readonly AutolinkedLibrary[],
): { readonly constructors: readonly string[]; readonly headers: ReadonlySet<string> } => {
  const headers = new Set<string>();
  const constructors: string[] = [];

  for (const library of libraries) {
    if (library.rule === "nitro-hybrids") {
      headers.add("#include <NitroModules/HybridObjectRegistry.hpp>");
      for (const { className, header, name } of library.hybrids) {
        headers.add(`#include "${path.join(library.root, "cpp", header)}"`);
        constructors.push(
          `    ::margelo::nitro::HybridObjectRegistry::registerHybridObjectConstructor("${name}", [] {`,
          `        return std::make_shared<::${className}>();`,
          "    });",
        );
      }
    }
  }

  return { constructors, headers };
};

export { nitroRegistration, nitroTargetLines };
