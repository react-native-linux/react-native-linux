import type {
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

const isIdentifier = (value: unknown): value is string => typeof value === "string" && /^[A-Za-z_]\w*$/u.test(value);

const readNitroMethods = (contents: string): string[] =>
  [...contents.matchAll(methodPattern)].flatMap(([, ...methods]) => methods);

const describeSpec = (request: AutolinkingRequest, spec: string): string => {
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
  if (!isIdentifier(name)) {
    throw new TypeError(`${packageName}: invalid Nitro hybrid object name ${name}`);
  }
  const all = isRecord(entry) ? entry["all"] : null;

  if (!isRecord(all) || all["language"] !== "c++") {
    return null;
  }

  const { implementationClassName } = all;

  if (
    !isIdentifier(implementationClassName) ||
    !Array.isArray(cxxNamespace) ||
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

const classifyNitro = (
  request: AutolinkingRequest,
  { name: packageName, root }: AutolinkingDependency,
  config: Record<string, unknown> | null,
): AutolinkingVerdict | null => {
  const autolinking = config?.["autolinking"];
  const registrations = isRecord(autolinking) ? autolinking : {};
  const names = Object.keys(registrations);
  const directory = path.join(root, "nitrogen/generated/shared/c++");
  const details: string[] = [];
  const hybrids: NitroHybrid[] = [];

  if (names.length === NO_ENTRIES) {
    names.push(...specNames(request.listSourceFiles(directory)));
    if (config === null && names.length === NO_ENTRIES) {
      return null;
    }
    details.push(config === null ? "missing nitro.json" : "no registrations in nitro.json");
  }

  for (const name of names.toSorted()) {
    const hybrid = readHybrid([name, registrations[name]], config?.["cxxNamespace"], packageName);

    if (hybrid === null) {
      const spec = path.join(directory, `Hybrid${name}Spec.hpp`);

      details.push(`no C++ "all" implementation for ${name}: ${describeSpec(request, spec)}`);
    } else {
      hybrids.push(hybrid);
      details.push(`linked Nitro hybrid ${name}`);
    }
  }

  const message = `${packageName}: ${details.join("; ")}`;
  const [first, ...rest] = hybrids;

  if (first === undefined) {
    return { kind: "nitro", message, packageName };
  }
  const target = { message, moduleHeaderName: null, moduleName: null, packageName, root };

  return { ...target, hybrids: [first, ...rest], kind: "linked", rule: "nitro-hybrids" };
};

const validateNitro = (verdicts: readonly AutolinkingVerdict[]): void => {
  const owners = new Map<string, string>();
  const runtime = verdicts.some((verdict) => verdict.kind === "linked" && verdict.rule === "nitro");

  for (const { hybrids, packageName, root } of verdicts.filter((verdict) => "hybrids" in verdict)) {
    if (/["$;\\\r\n*?[\]]/u.test(root) || /[\r\n]/u.test(packageName)) {
      throw new TypeError(`Unsafe Nitro package path or name for ${packageName}`);
    }
    if (!runtime) {
      throw new Error(`${packageName}: Nitro hybrids require react-native-nitro-modules to be linked`);
    }
    for (const { name } of hybrids) {
      const owner = owners.get(name);

      if (owner !== undefined) {
        throw new Error(`Duplicate Nitro hybrid ${name} in ${owner} and ${packageName}`);
      }
      owners.set(name, packageName);
    }
  }
};

export { classifyNitro, readNitroMethods, validateNitro };
