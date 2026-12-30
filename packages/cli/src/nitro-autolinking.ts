import type {
  AutolinkedLibrary,
  AutolinkingDependency,
  AutolinkingRequest,
  AutolinkingVerdict,
  NitroHybrid,
} from "./linux-autolinking-types.ts";
import { isRecord } from "./linux-autolinking-types.ts";
import path from "node:path";

const NO_ENTRIES = 0;
const ONE_METHOD = 1;
const methodPattern = /^[ \t]*virtual[ \t]+.+?[ \t]+(?<method>[A-Za-z_]\w*)[ \t]*\(.*\)[ \t]*=[ \t]*0[ \t]*;[ \t]*$/gmu;

const identifierPattern = /^[A-Za-z_]\w*$/u;
const isIdentifier = (value: unknown): value is string => typeof value === "string" && identifierPattern.test(value);

const readNitroMethods = (contents: string): string[] =>
  [...contents.matchAll(methodPattern)].flatMap(([, ...methods]) => methods);

const describeSpec = (request: AutolinkingRequest, directory: string, name: string): string => {
  const spec = path.join(directory, `Hybrid${name}Spec.hpp`);
  const contents = request.readFile(spec);

  if (contents === null) {
    return `missing ${spec}`;
  }
  const count = readNitroMethods(contents).length;

  return `${spec} (${count} pure virtual ${count === ONE_METHOD ? "method" : "methods"})`;
};

const readHybrid = (
  [name, entry]: readonly [string, unknown],
  cxxNamespace: unknown,
  packageName: string,
): NitroHybrid | null => {
  if (!identifierPattern.test(name)) {
    throw new TypeError(`${packageName}: invalid Nitro hybrid object name ${name}`);
  }
  const { all, cpp = null }: Record<string, unknown> = isRecord(entry) ? entry : {};
  const portable = isRecord(all) && all["language"] === "c++";

  if (!portable && cpp === null) {
    return null;
  }

  const implementationClassName = portable ? all["implementationClassName"] : cpp;

  if (
    !isIdentifier(implementationClassName) ||
    !Array.isArray(cxxNamespace) ||
    cxxNamespace.length === NO_ENTRIES ||
    !cxxNamespace.every((part) => isIdentifier(part))
  ) {
    throw new TypeError(`${packageName}: invalid implementationClassName or cxxNamespace for ${name} in nitro.json`);
  }

  return {
    className: ["margelo", "nitro", ...cxxNamespace, implementationClassName].join("::"),
    header: `${implementationClassName}.hpp`,
    name,
  };
};

const specNames = (files: readonly string[]): string[] =>
  files
    .map((file) => path.basename(file))
    .filter((header) => /^Hybrid[A-Za-z_]\w*Spec\.hpp$/u.test(header))
    .map((header) => header.slice("Hybrid".length, -"Spec.hpp".length));

const readRegistrations = (
  request: AutolinkingRequest,
  directory: string,
  config: Record<string, unknown> | null,
): { details: string[]; names: string[]; registrations: Record<string, unknown> } => {
  const autolinking = config?.["autolinking"];
  const registrations = isRecord(autolinking) ? autolinking : {};
  const names = Object.keys(registrations);
  if (names.length > NO_ENTRIES) {
    return { details: [], names, registrations };
  }
  return {
    details: [config === null ? "missing nitro.json" : "no registrations in nitro.json"],
    names: specNames(request.listSourceFiles(directory)),
    registrations,
  };
};

const nitroVerdict = (
  { name: packageName, root }: AutolinkingDependency,
  hybrids: readonly NitroHybrid[],
  details: string[],
): AutolinkingVerdict => {
  const [first = null, ...rest] = hybrids;

  if (first === null) {
    return { kind: "nitro", message: `${packageName}: ${details.join("; ")}`, packageName };
  }

  details.push(...hybrids.map(({ name }) => `linked Nitro hybrid ${name}`));
  const message = `${packageName}: ${details.join("; ")}. If the build fails, set platforms.linux: null to opt out.`;
  const target = { message, moduleHeaderName: null, moduleName: null, packageName, root };

  return { ...target, hybrids: [first, ...rest], kind: "linked", rule: "nitro-hybrids" };
};

const classifyNitro = (
  request: AutolinkingRequest,
  dependency: AutolinkingDependency,
  config: Record<string, unknown> | null,
): AutolinkingVerdict | null => {
  const directory = path.join(dependency.root, "nitrogen/generated/shared/c++");
  const { details, names, registrations } = readRegistrations(request, directory, config);
  if (config === null && names.length === NO_ENTRIES) {
    return null;
  }

  const missingHeaders = new Set<string>();
  const hybrids = names.toSorted().flatMap((name) => {
    const hybrid = readHybrid([name, registrations[name]], config?.["cxxNamespace"], dependency.name);
    if (hybrid === null) {
      details.push(`no C++ "all" implementation for ${name}: ${describeSpec(request, directory, name)}`);
      return [];
    }
    const header = path.join(dependency.root, "cpp", hybrid.header);
    if (request.readFile(header) === null) {
      missingHeaders.add(header);
    }
    return [hybrid];
  });

  if (missingHeaders.size > NO_ENTRIES) {
    details.push(
      `missing ${[...missingHeaders].join(", ")}`,
      ...hybrids.map(({ name }) => `skipped Nitro hybrid ${name}: ${describeSpec(request, directory, name)}`),
      "declare a custom build under platforms.linux",
    );
    return nitroVerdict(dependency, [], details);
  }
  return nitroVerdict(dependency, hybrids, details);
};

const requireRuntime = (linked: readonly AutolinkedLibrary[]): void => {
  const dependent = linked.find(({ rule }) => rule === "unistyles" || rule === "nitro-hybrids") ?? null;

  if (dependent !== null && !linked.some(({ rule }) => rule === "nitro")) {
    throw new Error(`${dependent.packageName}: requires react-native-nitro-modules to be linked`);
  }
};

const validateNitro = (verdicts: readonly AutolinkingVerdict[]): void => {
  const owners = new Map<string, string>();
  const linked = verdicts.filter((verdict) => verdict.kind === "linked");

  requireRuntime(linked);
  for (const { hybrids, packageName } of linked.filter((verdict) => "hybrids" in verdict)) {
    for (const { name } of hybrids) {
      const owner = owners.get(name) ?? null;

      if (owner !== null) {
        throw new Error(`Duplicate Nitro hybrid ${name} in ${owner} and ${packageName}`);
      }
      owners.set(name, packageName);
    }
  }
};

export { classifyNitro, readNitroMethods, validateNitro };
