import type {
  AutolinkingDependency,
  CodegenLibrary,
} from "@react-native-linux/cli/linux-autolinking-types.ts";
import {
  discoverLinuxAutolinking,
  parseReactNativeConfig,
  readOptedOutDependencyNames,
} from "@react-native-linux/cli/linux-autolinking.ts";
import { existsSync, mkdirSync, readFileSync, readdirSync, rmSync } from "node:fs";
import {
  generateAutolinkingCMake,
  generateAutolinkingRegistration,
  readCodegenConfig,
  selectSharedComponentDescriptors,
  syncGeneratedTree,
  writeFileIfChanged,
} from "@react-native-linux/cli/autolinking-cmake.ts";
import { FlowParser } from "@react-native/codegen/lib/parsers/flow/parser.js";
import { TypeScriptParser } from "@react-native/codegen/lib/parsers/typescript/parser.js";
import { collectSpecFilePaths } from "./codegen-core/generate-core-artifacts.ts";
import { generate } from "@react-native/codegen/lib/generators/RNCodegen.js";
import path from "node:path";
import { pathToFileURL } from "node:url";

type ReactNativeConfig = ReturnType<typeof parseReactNativeConfig>;
type SpecModules = ReturnType<FlowParser["parseFile"]>["modules"];

interface AutolinkingRun {
  readonly applicationConfigPath: string;
  readonly codegenDirectory: string;
  readonly config: ReactNativeConfig;
  readonly optedOutDependencyNames: ReadonlySet<string>;
}

const COMMAND_ARGUMENTS_START = 2;
const NO_COMPONENTS = 0;
const sourceFilePattern = /\.(?:c|cc|cpp|cxx|h|hpp|m|mm)$/u;
const flowParser = new FlowParser();
const typeScriptParser = new TypeScriptParser();

const readFileOrNull = (filePath: string): string | null =>
  existsSync(filePath) ? readFileSync(filePath, "utf8") : null;

const listSourceFiles = (directoryPath: string): readonly string[] =>
  existsSync(directoryPath)
    ? readdirSync(directoryPath)
        .filter((name) => sourceFilePattern.test(name))
        .map((name) => path.join(directoryPath, name))
    : [];

const importApplicationConfig = async (applicationConfigPath: string): Promise<unknown> => {
  if (!existsSync(applicationConfigPath)) {
    return null;
  }

  const module: unknown = await import(pathToFileURL(applicationConfigPath).href);

  return typeof module === "object" && module !== null && "default" in module ? module.default : null;
};

/** Upstream codegen's discovery: every spec under the library's `jsSrcsDir`, its subdirectories included. */
const readSpecModules = (specDirectory: string): SpecModules => {
  const modules: SpecModules = {};
  const specPaths = collectSpecFilePaths(specDirectory, {
    listDirectory: (directoryPath) =>
      readdirSync(directoryPath, { withFileTypes: true }).map((entry) => ({
        isDirectory: entry.isDirectory(),
        name: entry.name,
      })),
    readFile: (filePath) => readFileSync(filePath, "utf8"),
  });

  for (const specPath of specPaths) {
    const parser = specPath.endsWith(".js") ? flowParser : typeScriptParser;

    Object.assign(modules, parser.parseFile(specPath).modules);
  }

  return modules;
};

type Schema = SpecModules[string];

const generatedComponentDescriptors = (schemas: readonly Schema[]): readonly string[] =>
  schemas.flatMap((schema) =>
    schema.type === "Component"
      ? Object.entries(schema.components).flatMap(([component, shape]) =>
          shape.interfaceOnly === true ? [] : [`${component}ComponentDescriptor`],
        )
      : [],
  );

const generatorsFor = (schemas: readonly Schema[]): ("componentsIOS" | "modulesCxx")[] => [
  ...(schemas.some((schema) => schema.type === "NativeModule") ? (["modulesCxx"] as const) : []),
  ...(schemas.some((schema) => schema.type === "Component") ? (["componentsIOS"] as const) : []),
];

/**
 * #150: the component C++ a library ships for every platform — `RNCSafeAreaViewShadowNode` and its descriptor,
 * react-native-svg's and react-native-screens' — lives in `common/cpp`, the directory their iOS podspecs and
 * Android CMakeLists both compile. The descriptors registered are the ones its react-native.config.js declares (under
 * `linux`, else `android`) that codegen generates or one of that directory's headers defines; header names are not
 * class names, so each header's text decides.
 */
const sharedComponentSources = (
  { name: packageName, platforms: { android = null, linux = null }, root }: AutolinkingDependency,
  name: string,
  generatedDescriptors: readonly string[],
): CodegenLibrary => {
  const sharedSourceDirectory = path.join(root, "common", "cpp");
  const sharedComponentDirectory = path.join(sharedSourceDirectory, "react", "renderer", "components", name);

  if (!existsSync(sharedComponentDirectory)) {
    return {
      componentDescriptors: generatedDescriptors,
      name,
      sharedDescriptorHeaders: [],
      sharedSourceDirectory: null,
    };
  }

  const headerContents = Object.fromEntries(
    readdirSync(sharedComponentDirectory)
      .filter((fileName) => fileName.endsWith(".h"))
      .map((fileName) => [fileName, readFileSync(path.join(sharedComponentDirectory, fileName), "utf8")]),
  );
  const { descriptors, headers, undefinedDescriptors } = selectSharedComponentDescriptors(
    linux?.componentDescriptors ?? android?.componentDescriptors ?? [],
    generatedDescriptors,
    headerContents,
  );

  for (const descriptor of undefinedDescriptors) {
    process.stdout.write(
      `${packageName}: ${descriptor} skipped: neither codegen nor a header in ${sharedComponentDirectory} defines it\n`,
    );
  }

  return { componentDescriptors: descriptors, name, sharedDescriptorHeaders: headers, sharedSourceDirectory };
};

/**
 * #149: `componentsIOS` is upstream's generator for the shared C++ props, shadow nodes, event emitters, states and
 * descriptors (core's own components use it too); a component that is not `interfaceOnly` gets a descriptor.
 */
const generateCodegen = (dependency: AutolinkingDependency, codegenDirectory: string): CodegenLibrary | null => {
  const packageJson = readFileOrNull(path.join(dependency.root, "package.json"));
  const codegenConfig = packageJson === null ? null : readCodegenConfig(packageJson);

  if (codegenConfig === null) {
    return null;
  }

  const { jsSourceDirectory, name } = codegenConfig;
  const modules = readSpecModules(path.join(dependency.root, jsSourceDirectory));
  const schemas = Object.values(modules);

  generate(
    {
      assumeNonnull: false,
      libraryName: name,
      outputDirectory: path.join(codegenDirectory, name),
      packageName: name,
      schema: { modules },
    },
    { generators: generatorsFor(schemas) },
  );

  return sharedComponentSources(dependency, name, generatedComponentDescriptors(schemas));
};

const autolinkingVerdicts = (run: AutolinkingRun) => {
  const verdicts = discoverLinuxAutolinking({
    applicationConfigPath: run.applicationConfigPath,
    dependencies: run.config.dependencies,
    listSourceFiles,
    optedOutDependencyNames: run.optedOutDependencyNames,
    readFile: readFileOrNull,
  });

  for (const verdict of verdicts) {
    process.stdout.write(`${verdict.message}\n`);
  }

  return verdicts;
};

const codegenLibraries = (run: AutolinkingRun): readonly CodegenLibrary[] =>
  run.config.dependencies.flatMap((dependency) => {
    const codegen = run.optedOutDependencyNames.has(dependency.name)
      ? null
      : generateCodegen(dependency, run.codegenDirectory);

    if (codegen !== null && codegen.componentDescriptors.length > NO_COMPONENTS) {
      process.stdout.write(
        `${dependency.name}: component descriptors registered: ${codegen.componentDescriptors.join(", ")}\n`,
      );
    }

    return codegen === null ? [] : [codegen];
  });

const [configPath = null, outputDirectory = null] = process.argv.slice(COMMAND_ARGUMENTS_START);

if (configPath === null || outputDirectory === null) {
  throw new Error("Usage: node scripts/autolink.ts <react-native config JSON> <output directory>");
}

const config = parseReactNativeConfig(readFileSync(configPath, "utf8"));
const applicationConfigPath = path.join(config.root, "react-native.config.js");
const codegenDirectory = path.resolve(outputDirectory, "codegen");
const optedOutDependencyNames = readOptedOutDependencyNames(await importApplicationConfig(applicationConfigPath));

/*
 * Codegen writes every file it generates on every run, so it writes into a staging directory and only what changed
 * reaches the tree CMake reads: an unrelated edit leaves every output's mtime alone (#147).
 */
const stagingDirectory = path.resolve(outputDirectory, ".codegen-staging");

rmSync(stagingDirectory, { force: true, recursive: true });
mkdirSync(stagingDirectory, { recursive: true });

const run = { applicationConfigPath, codegenDirectory: stagingDirectory, config, optedOutDependencyNames };
const verdicts = autolinkingVerdicts(run);
const libraries = verdicts.filter((verdict) => verdict.kind === "linked");
const codegen = codegenLibraries(run);
const sqliteRoot = verdicts.find((verdict) => verdict.kind === "op-sqlite")?.root ?? null;

syncGeneratedTree(stagingDirectory, codegenDirectory);
rmSync(stagingDirectory, { force: true, recursive: true });
writeFileIfChanged(
  path.resolve(outputDirectory, "rnl_autolinking.cmake"),
  generateAutolinkingCMake(libraries, codegen, codegenDirectory, sqliteRoot),
);
writeFileIfChanged(
  path.resolve(outputDirectory, "rnl_autolinking.cpp"),
  generateAutolinkingRegistration(libraries, codegen),
);
