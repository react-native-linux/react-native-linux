import type {
  AutolinkingDependency,
  AutolinkingRequest,
  AutolinkingVerdict,
  NativeBuildDescriptor,
} from "./linux-autolinking-types.ts";
import { classifyNitro, validateNitro } from "./nitro-autolinking.ts";
import { coreLibraryRules, documentScanner, isRecord } from "./linux-autolinking-types.ts";
import path from "node:path";

const linuxPlatformName = "linux";
const currentDirectoryVariablePattern = /\$\{CMAKE_CURRENT_(?:LIST|SOURCE)_DIR\}\//gu;
const sourceReferencePattern = /[^\s"()]+\.(?:c|cc|cpp|cxx|h|hpp|m|mm)(?=[\s")]|$)/gu;

const nonPortableIncludes = [
  { include: "<jni.h>", pattern: /^\s*#\s*include\s*<jni\.h>/mu },
  { include: "<fbjni/", pattern: /^\s*#\s*include\s*<fbjni\//mu },
  { include: "#import", pattern: /^\s*#\s*import\b/mu },
  { include: "an Apple framework header", pattern: /^\s*#\s*include\s*<(?:AppKit|Foundation|UIKit)\//mu },
];

const readJsonObject = (request: AutolinkingRequest, filePath: string): Record<string, unknown> | null => {
  const contents = request.readFile(filePath);

  if (contents === null) {
    return null;
  }

  const parsed: unknown = JSON.parse(contents);

  if (!isRecord(parsed)) {
    throw new TypeError(`${filePath} must contain a JSON object`);
  }

  return parsed;
};

interface LinkTarget {
  readonly cmakeListsPath: string;
  readonly descriptor: NativeBuildDescriptor;
  readonly packageName: string;
}

const linked = (
  rule: "cxx-fallback" | "explicit",
  { cmakeListsPath, descriptor, packageName }: LinkTarget,
): AutolinkingVerdict => ({
  cmakeListsPath,
  kind: "linked",
  message: `${packageName}: linked by the ${rule} rule from ${cmakeListsPath}`,
  moduleHeaderName: descriptor.cxxModuleHeaderName ?? null,
  moduleName: descriptor.cxxModuleCMakeListsModuleName ?? null,
  packageName,
  rule,
});

const linkExplicitly = (dependency: AutolinkingDependency, linux: NativeBuildDescriptor): AutolinkingVerdict => {
  const sourceDirectory = linux.sourceDir ?? path.join(dependency.root, linuxPlatformName);
  const cmakeListsPath =
    linux.cxxModuleCMakeListsPath ?? linux.cmakeListsPath ?? path.join(sourceDirectory, "CMakeLists.txt");

  return linked("explicit", { cmakeListsPath, descriptor: linux, packageName: dependency.name });
};

const lacksLinuxPlatform = ({ platforms }: Record<string, unknown>): boolean =>
  !Array.isArray(platforms) || !platforms.includes(linuxPlatformName);

const classifyExpo = (request: AutolinkingRequest, dependency: AutolinkingDependency): AutolinkingVerdict | null => {
  const expoConfigPath = path.join(dependency.root, "expo-module.config.json");
  const expoConfig = readJsonObject(request, expoConfigPath);

  if (expoConfig === null || !lacksLinuxPlatform(expoConfig)) {
    return null;
  }

  return {
    kind: "expo-module",
    message: `${dependency.name}: not linked, ${expoConfigPath} does not list linux; Expo modules are not supported on Linux yet`,
    packageName: dependency.name,
  };
};

const referencedSourceDirectories = (request: AutolinkingRequest, cmakeListsPath: string): readonly string[] => {
  const cmakeListsDirectory = path.dirname(cmakeListsPath);
  const references =
    (request.readFile(cmakeListsPath) ?? "")
      .replaceAll(currentDirectoryVariablePattern, "")
      .match(sourceReferencePattern) ?? [];
  const directories = references.map((reference) => path.dirname(path.resolve(cmakeListsDirectory, reference)));

  return [...new Set(directories)].toSorted();
};

const findNonPortableInclude = (request: AutolinkingRequest, cmakeListsPath: string): string | null => {
  const sourcePaths = referencedSourceDirectories(request, cmakeListsPath).flatMap((directoryPath) =>
    request.listSourceFiles(directoryPath),
  );

  for (const sourcePath of sourcePaths) {
    const contents = request.readFile(sourcePath) ?? "";
    const offending = nonPortableIncludes.find(({ pattern }) => pattern.test(contents)) ?? null;

    if (offending !== null) {
      return `${sourcePath} includes ${offending.include}`;
    }
  }

  return null;
};

const linkByCxxFallback = (request: AutolinkingRequest, target: LinkTarget): AutolinkingVerdict => {
  const offending = findNonPortableInclude(request, target.cmakeListsPath);

  if (offending === null) {
    return linked("cxx-fallback", target);
  }

  return {
    kind: "rejected",
    message: `${target.packageName}: not linked, ${offending}; declare a portable build under platforms.linux in its react-native.config.js`,
    packageName: target.packageName,
  };
};

const classifyByPlatforms = (request: AutolinkingRequest, dependency: AutolinkingDependency): AutolinkingVerdict => {
  const { android = null } = dependency.platforms;
  const cmakeListsPath = android?.cxxModuleCMakeListsPath ?? null;

  if (android === null || cmakeListsPath === null) {
    return {
      kind: "no-native-code",
      message: `${dependency.name}: no native code for Linux; nothing to link`,
      packageName: dependency.name,
    };
  }

  return linkByCxxFallback(request, { cmakeListsPath, descriptor: android, packageName: dependency.name });
};

const classifyBuiltIn = (dependency: AutolinkingDependency): AutolinkingVerdict | null => {
  if (dependency.name === documentScanner.packageName) {
    return documentScanner;
  }

  const rule = coreLibraryRules.get(dependency.name) ?? null;

  if (rule === null) {
    return null;
  }

  let message = `${dependency.name}: Linux C++ core root set to ${dependency.root}`;
  if (rule === "unistyles") {
    message += ". Linux supports 3.8.1. For incompatible versions, set platforms.linux: null.";
  }
  return {
    kind: "linked",
    message,
    moduleHeaderName: null,
    moduleName: null,
    packageName: dependency.name,
    root: dependency.root,
    rule,
  };
};

const classifyByManifest = (request: AutolinkingRequest, dependency: AutolinkingDependency): AutolinkingVerdict => {
  const config = readJsonObject(request, path.join(dependency.root, "nitro.json"));
  const nitro = classifyNitro(request, dependency, config);

  if (nitro !== null && config !== null) {
    return nitro;
  }
  const fallback = classifyExpo(request, dependency) ?? classifyByPlatforms(request, dependency);

  if (nitro === null || fallback.kind === "no-native-code") {
    return nitro ?? fallback;
  }
  return { ...fallback, message: `${fallback.message}; ${nitro.message}` };
};

const classifyDependency = (request: AutolinkingRequest, dependency: AutolinkingDependency): AutolinkingVerdict => {
  if (request.optedOutDependencyNames.has(dependency.name)) {
    return {
      kind: "opted-out",
      message: `${dependency.name}: not linked, opted out by platforms.linux: null in ${request.applicationConfigPath}; remove that entry to link it`,
      packageName: dependency.name,
    };
  }

  const { linux = null } = dependency.platforms;

  if (linux !== null) {
    if (coreLibraryRules.get(dependency.name) === "nitro") {
      throw new Error(`${dependency.name}: remove the platforms.linux descriptor to use the built-in Nitro rule`);
    }
    return linkExplicitly(dependency, linux);
  }

  return classifyBuiltIn(dependency) ?? classifyByManifest(request, dependency);
};

const descriptorKeys = [
  "cmakeListsPath",
  "cxxModuleCMakeListsModuleName",
  "cxxModuleCMakeListsPath",
  "cxxModuleHeaderName",
  "sourceDir",
] as const;

const toDescriptor = (value: unknown): NativeBuildDescriptor | null => {
  if (!isRecord(value)) {
    return null;
  }

  const { componentDescriptors } = value;

  return {
    ...Object.fromEntries(
      descriptorKeys.flatMap((key) => {
        const field = value[key];

        return typeof field === "string" ? [[key, field]] : [];
      }),
    ),
    ...(Array.isArray(componentDescriptors)
      ? {
          componentDescriptors: componentDescriptors.filter(
            (name: unknown): name is string => typeof name === "string",
          ),
        }
      : {}),
  };
};

const toDependency = ([name, value]: readonly [string, unknown]): readonly AutolinkingDependency[] => {
  if (!isRecord(value) || typeof value["root"] !== "string") {
    return [];
  }

  const platforms = isRecord(value["platforms"]) ? value["platforms"] : {};

  return [
    {
      name,
      platforms: { android: toDescriptor(platforms["android"]), linux: toDescriptor(platforms["linux"]) },
      root: value["root"],
    },
  ];
};

/** Read roots and Android and Linux descriptors from `react-native config`, ignoring malformed entries. */
const parseReactNativeConfig = (
  contents: string,
): { readonly dependencies: readonly AutolinkingDependency[]; readonly root: string } => {
  const parsed: unknown = JSON.parse(contents);

  if (!isRecord(parsed) || typeof parsed["root"] !== "string") {
    throw new TypeError("react-native config output must be a JSON object with a string root");
  }

  const dependencies = isRecord(parsed["dependencies"]) ? Object.entries(parsed["dependencies"]) : [];

  return { dependencies: dependencies.flatMap((entry) => toDependency(entry)), root: parsed["root"] };
};

const optsOut = (value: unknown): boolean =>
  isRecord(value) && isRecord(value["platforms"]) && value["platforms"]["linux"] === null;

/** The names an application opts out with `dependencies: { name: { platforms: { linux: null } } }`. */
const readOptedOutDependencyNames = (applicationConfig: unknown): ReadonlySet<string> => {
  const dependencies =
    isRecord(applicationConfig) && isRecord(applicationConfig["dependencies"]) ? applicationConfig["dependencies"] : {};

  return new Set(Object.keys(dependencies).filter((name) => optsOut(dependencies[name])));
};

/** #146: one verdict per dependency (docs/research/ecosystem-compatibility.md §4.1), with opt-out first. */
const discoverLinuxAutolinking = (request: AutolinkingRequest): readonly AutolinkingVerdict[] => {
  const verdicts = request.dependencies
    .toSorted((left, right) => left.name.localeCompare(right.name))
    .map((dependency) => classifyDependency(request, dependency));

  validateNitro(verdicts);
  return verdicts;
};

export { discoverLinuxAutolinking, parseReactNativeConfig, readOptedOutDependencyNames };
