import { TypeScriptParser } from "@react-native/codegen/lib/parsers/typescript/parser.js";
import { combineSchemasInFileList } from "@react-native/codegen/lib/cli/combine/combine-js-to-schema.js";
import path from "node:path";
import { readCodegenConfig } from "@react-native-linux/cli/autolinking-cmake.ts";
import { readFileSync } from "node:fs";

const EMPTY = 0;
const typeScriptParser = new TypeScriptParser();
const sqlitePackage = "@op-engineering/op-sqlite";
const sqliteOwners = new Set(["OPSQLiteProxy", "_InternalDB", "PreparedStatement"]);
// Existing native works rows are tracked in #913 until their contract lists land.
const pendingContracts = new Set([
  "expo-crypto",
  "expo-device",
  "expo-font",
  "expo-notifications",
  "expo-secure-store",
  "expo-sharing",
  "gt-react-native",
  "react-native-safe-area-context",
]);

const isRecord = (value: unknown): value is Record<string, unknown> =>
  typeof value === "object" && value !== null && !Array.isArray(value);
const field = (value: unknown, key: string): unknown => (isRecord(value) ? value[key] : null);
const elements = (value: unknown): readonly unknown[] => (Array.isArray(value) ? value : []);
const nonemptyText = (value: unknown): value is string => typeof value === "string" && value.trim() !== "";
const names = (owner: string, category: string, members: readonly { readonly name: string }[]): string[] =>
  members.map(({ name }) => `${owner}.${category}.${name}`);

const readCodegenMembers = (packageRoot: string, manifest: string): string[] => {
  const config = readCodegenConfig(manifest);
  if (config === null) {
    return [];
  }
  const { modules } = combineSchemasInFileList([path.join(packageRoot, config.jsSourceDirectory)], "linux");
  return Object.values(modules).flatMap((module) => {
    if (module.type === "NativeModule") {
      return [
        ...names(module.moduleName, "method", module.spec.methods),
        ...names(module.moduleName, "event", module.spec.eventEmitters),
      ];
    }
    return Object.entries(module.components).flatMap(([owner, component]) => [
      `${owner}.component`,
      ...names(owner, "prop", component.props),
      ...names(owner, "event", component.events),
      ...names(owner, "command", component.commands),
    ]);
  });
};

declare module "@react-native/codegen/lib/parsers/typescript/parser.js" {
  interface TypeScriptParser {
    readonly getAst: (contents: string, filename: string) => unknown;
  }
}

const readAst = (file: string): unknown => typeScriptParser.getAst(readFileSync(file, "utf8"), file);

const sqliteTypeMembers = (ast: unknown): string[] =>
  elements(field(ast, "body")).flatMap((statement) => {
    const declaration = field(statement, "declaration");
    const owner = field(field(declaration, "id"), "name");
    if (typeof owner !== "string" || !sqliteOwners.has(owner)) {
      return [];
    }
    return elements(field(field(declaration, "typeAnnotation"), "members")).map((member) => {
      const memberName = field(field(member, "key"), "name");
      if (typeof memberName !== "string") {
        throw new TypeError(`${owner}: expected a named member`);
      }
      return `${owner}.method.${memberName}`;
    });
  });

const sqliteDirectCalls = (node: unknown): string[] => {
  if (typeof node !== "object" || node === null) {
    return [];
  }
  const callee = field(node, "callee");
  const module = field(callee, "object");
  const member = field(field(callee, "property"), "name");
  const isDirectCall =
    field(node, "type") === "CallExpression" &&
    field(callee, "computed") === false &&
    field(field(module, "object"), "name") === "NativeModules" &&
    field(field(module, "property"), "name") === "OPSQLite";
  return [
    ...(isDirectCall && typeof member === "string" ? [`OPSQLite.method.${member}`] : []),
    ...Object.values(node).flatMap((child: unknown) => sqliteDirectCalls(child)),
  ];
};

const isIssue = (value: unknown): boolean => typeof value === "string" && /^#[1-9]\d*$/u.test(value);
type CoverageState = "implemented" | "deviating" | "not-implemented";

const provenState = (entry: unknown): CoverageState | null => {
  if (!isRecord(entry)) {
    return null;
  }
  const { state, test, reason, issue } = entry;
  if (state === "implemented" && nonemptyText(test)) {
    return state;
  }
  if (state === "deviating" && nonemptyText(reason) && (!/\buntested\b/iu.test(reason) || isIssue(issue))) {
    return state;
  }
  return state === "not-implemented" && isIssue(issue) ? state : null;
};

const declaredNames = (repositoryRoot: string, packageName: string, version: string): Set<string> => {
  const packageRoot = path.join(repositoryRoot, "packages/test-harness/node_modules", packageName);
  const manifest = readFileSync(path.join(packageRoot, "package.json"), "utf8");
  if (field(JSON.parse(manifest), "version") !== version) {
    throw new Error(`installed version differs from contract version ${version}`);
  }
  const codegenMembers = readCodegenMembers(packageRoot, manifest);
  if (packageName !== sqlitePackage) {
    return new Set(codegenMembers);
  }
  const types = readAst(path.join(packageRoot, "src/types.ts"));
  const functions = readAst(path.join(packageRoot, "src/functions.ts"));
  return new Set([...codegenMembers, ...sqliteTypeMembers(types), ...sqliteDirectCalls(functions)]);
};

const checkNames = (declared: Set<string>, classified: readonly string[]): void => {
  const seen = new Set<string>();
  const problems = classified.flatMap((name) => {
    if (seen.has(name)) {
      return [`duplicate classification for ${name}`];
    }
    seen.add(name);
    return declared.delete(name) ? [] : [`stale classification for ${name}`];
  });
  if (declared.size > EMPTY) {
    problems.push(`missing classifications for ${[...declared].toSorted().join(", ")}`);
  }
  if (problems.length > EMPTY) {
    throw new Error(problems.join("\n"));
  }
};

const checkProof = (root: string, proof: unknown, namesToProve: readonly string[]): void => {
  if (typeof proof !== "string") {
    return;
  }
  const tokens = new Set(readFileSync(path.join(root, proof), "utf8").match(/[$\w]+/gu));
  const missing = namesToProve.filter(
    (qualified) =>
      !tokens.has(qualified.replace(/^.*\.(?:prop|method|event|command)\./u, "").replace(/\.component$/u, "")),
  );
  if (missing.length > EMPTY) {
    throw new Error(`${proof} lacks proof identifiers for ${missing.join(", ")}`);
  }
};

const classify = (
  root: string,
  entries: readonly unknown[],
): { readonly counts: Record<CoverageState, number>; readonly classified: readonly string[] } => {
  const counts = { deviating: 0, implemented: 0, "not-implemented": 0 };
  const classified = entries.flatMap((entry) => {
    const owners = elements(field(entry, "owners"));
    const members = elements(field(entry, "members"));
    const state = provenState(entry);
    if (
      state === null ||
      owners.length === EMPTY ||
      members.length === EMPTY ||
      !owners.every((owner) => nonemptyText(owner)) ||
      !members.every((member) => nonemptyText(member))
    ) {
      throw new TypeError(`invalid contract entry or missing proof (${JSON.stringify(entry)})`);
    }
    counts[state] += owners.length * members.length;
    const qualified = owners.flatMap((owner) => members.map((member) => `${owner}.${member}`));
    checkProof(root, state === "implemented" ? field(entry, "test") : null, qualified);
    return qualified;
  });
  return { classified, counts };
};

const checkPackage = (root: string, packageName: string, contract: unknown): string => {
  const version = field(contract, "version");
  const entries = field(contract, "entries");
  if (!nonemptyText(version) || !Array.isArray(entries)) {
    throw new TypeError("expected a version and contract entries");
  }
  const declared = declaredNames(root, packageName, version);
  if (declared.size === EMPTY) {
    throw new Error("no native contract members found");
  }
  const { classified, counts } = classify(root, entries);
  checkNames(declared, classified);
  return `${packageName} ${version}: ${counts.implemented} implemented, ${counts.deviating} deviating, ${counts["not-implemented"]} not-implemented`;
};

const checkLibraryCoverage = (
  repositoryRoot: string,
  contracts: unknown,
  matrix: readonly { readonly packageName: string; readonly state: string }[],
): { readonly problems: readonly string[]; readonly summaries: readonly string[] } => {
  if (!isRecord(contracts)) {
    return { problems: ["Expected the library coverage inventory to be an object"], summaries: [] };
  }
  const problems = matrix
    .filter(
      ({ packageName, state }) =>
        state === "works" &&
        packageName !== "@effect/sql-sqlite-react-native" &&
        !pendingContracts.has(packageName) &&
        !Object.hasOwn(contracts, packageName),
    )
    .map(({ packageName }) => `${packageName}: works requires a native contract list`);
  const summaries = Object.entries(contracts).flatMap(([packageName, contract]) => {
    try {
      return [checkPackage(repositoryRoot, packageName, contract)];
    } catch (error) {
      problems.push(`${packageName}: ${String(error).replace(/^\w*Error: /u, "")}`);
      return [];
    }
  });
  return { problems, summaries };
};

export { checkLibraryCoverage };
