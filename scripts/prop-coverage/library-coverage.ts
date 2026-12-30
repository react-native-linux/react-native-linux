import { readFileSync, readdirSync, statSync } from "node:fs";
import { FlowParser } from "@react-native/codegen/lib/parsers/flow/parser.js";
import { TypeScriptParser } from "@react-native/codegen/lib/parsers/typescript/parser.js";
import { collectSpecFilePaths } from "#repo/scripts/codegen-core/generate-core-artifacts.js";
import { ecosystemMatrix } from "#repo/packages/cli/src/ecosystem-matrix.js";
import inventory from "#repo/docs/library-coverage.json" with { type: "json" };
import path from "node:path";
import { readCodegenConfig } from "@react-native-linux/cli/autolinking-cmake.ts";

const EMPTY = 0;
const flowParser = new FlowParser();
const typeScriptParser = new TypeScriptParser();
const sqlitePackage = "@op-engineering/op-sqlite";
const sqliteOwners = new Set(["OPSQLiteProxy", "_InternalDB", "PreparedStatement"]);
const javascriptWrapper = "@effect/sql-sqlite-react-native";
const issueNumber = /^#[1-9]\d*$/u;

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
  return collectSpecFilePaths(path.join(packageRoot, config.jsSourceDirectory), {
    listDirectory: (directory) =>
      readdirSync(directory, { withFileTypes: true }).map((entry) => ({
        isDirectory: entry.isDirectory(),
        name: entry.name,
      })),
    readFile: (file) => readFileSync(file, "utf8"),
  }).flatMap((file) => {
    const parser = file.endsWith(".js") ? flowParser : typeScriptParser;
    return Object.values(parser.parseFile(file).modules).flatMap((module) => {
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
  if (Array.isArray(node)) {
    return node.flatMap((child: unknown) => sqliteDirectCalls(child));
  }
  if (!isRecord(node)) {
    return [];
  }
  const { callee } = node;
  const module = field(callee, "object");
  const member = field(field(callee, "property"), "name");
  const isDirectCall =
    node["type"] === "CallExpression" &&
    field(callee, "computed") === false &&
    field(field(module, "object"), "name") === "NativeModules" &&
    field(field(module, "property"), "name") === "OPSQLite";
  return [
    ...(isDirectCall && typeof member === "string" ? [`OPSQLite.method.${member}`] : []),
    ...Object.values(node).flatMap((child) => sqliteDirectCalls(child)),
  ];
};

const isIssue = (value: unknown): boolean => typeof value === "string" && issueNumber.test(value);

type CoverageState = "implemented" | "deviating" | "not-implemented";

const provenState = (repositoryRoot: string, entry: unknown): CoverageState | null => {
  if (!isRecord(entry)) {
    return null;
  }
  const { state, test, reason, issue } = entry;
  if (state === "implemented" && nonemptyText(test)) {
    const proof = statSync(path.join(repositoryRoot, test), { throwIfNoEntry: false });
    return proof?.isFile() === true ? state : null;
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
    throw new Error(`${packageName}: installed version differs from contract version ${version}`);
  }
  const codegenMembers = readCodegenMembers(packageRoot, manifest);
  if (packageName !== sqlitePackage) {
    return new Set(codegenMembers);
  }
  const types = readAst(path.join(packageRoot, "src/types.ts"));
  const functions = readAst(path.join(packageRoot, "src/functions.ts"));
  return new Set([...codegenMembers, ...sqliteTypeMembers(types), ...sqliteDirectCalls(functions)]);
};

const checkNames = (packageName: string, declared: Set<string>, classified: readonly string[]): void => {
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
    throw new Error(`${packageName}: ${problems.join("\n")}`);
  }
};

const classify = (
  root: string,
  packageName: string,
  entries: readonly unknown[],
): { readonly counts: Record<CoverageState, number>; readonly classified: readonly string[] } => {
  const counts = { deviating: 0, implemented: 0, "not-implemented": 0 };
  const classified = entries.flatMap((entry) => {
    const owners = elements(field(entry, "owners"));
    const members = elements(field(entry, "members"));
    const state = provenState(root, entry);
    if (owners.length === EMPTY || members.length === EMPTY || state === null) {
      throw new TypeError(`${packageName}: invalid contract entry or missing proof (${JSON.stringify(entry)})`);
    }
    if (!owners.every((owner) => nonemptyText(owner)) || !members.every((member) => nonemptyText(member))) {
      throw new TypeError(`${packageName}: expected nonempty owner and member names`);
    }
    counts[state] += owners.length * members.length;
    return owners.flatMap((owner) => members.map((member) => `${owner}.${member}`));
  });
  return { classified, counts };
};

const checkPackage = (root: string, packageName: string, contract: unknown): string => {
  const version = field(contract, "version");
  const entries = field(contract, "entries");
  if (!nonemptyText(version) || !Array.isArray(entries)) {
    throw new TypeError(`${packageName}: expected a version and contract entries`);
  }
  const declared = declaredNames(root, packageName, version);
  if (declared.size === EMPTY) {
    throw new Error(`${packageName}: no native contract members found`);
  }
  const { classified, counts } = classify(root, packageName, entries);
  checkNames(packageName, declared, classified);
  return `${packageName} ${version}: ${counts.implemented} implemented, ${counts.deviating} deviating, ${counts["not-implemented"]} not-implemented`;
};

const checkLibraryCoverage = (
  repositoryRoot: string,
  contracts: unknown,
  matrix: readonly { readonly packageName: string; readonly state: string }[],
): string[] => {
  if (!isRecord(contracts)) {
    throw new TypeError("Expected the library coverage inventory to be an object");
  }
  for (const { packageName, state } of matrix) {
    if (
      state === "works" &&
      packageName !== javascriptWrapper &&
      !pendingContracts.has(packageName) &&
      !Object.hasOwn(contracts, packageName)
    ) {
      throw new Error(`${packageName}: works requires a native contract list`);
    }
  }
  return Object.entries(contracts).map(([packageName, contract]) =>
    checkPackage(repositoryRoot, packageName, contract),
  );
};

const runLibraryCoverage = (): void => {
  for (const summary of checkLibraryCoverage(path.resolve(import.meta.dirname, "../.."), inventory, ecosystemMatrix)) {
    process.stdout.write(`${summary}\n`);
  }
};

export { checkLibraryCoverage, runLibraryCoverage };
