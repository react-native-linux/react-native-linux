import { TypeScriptParser } from "@react-native/codegen/lib/parsers/typescript/parser.js";
import path from "node:path";
import { readCodegenConfig } from "@react-native-linux/cli/autolinking-cmake.ts";
import { readFileSync, readdirSync, realpathSync } from "node:fs";
import { readSpecModules } from "../codegen-core/read-spec-modules.ts";

const EMPTY = 0;
const NEXT_CHARACTER = 1;
const typeScriptParser = new TypeScriptParser();
const sqlitePackage = "@op-engineering/op-sqlite";
const sqliteOwners = ["OPSQLiteProxy", "_InternalDB", "PreparedStatement"];
// The Effect adapter uses @op-engineering/op-sqlite as its native implementation.
const javascriptWrappers = new Set(["@effect/sql-sqlite-react-native"]);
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
  const modules = readSpecModules(path.join(packageRoot, config.jsSourceDirectory));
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
  sqliteOwners.flatMap((owner) => {
    const declaration = elements(field(ast, "body"))
      .map((statement) => field(statement, "declaration"))
      .find((candidate) => field(field(candidate, "id"), "name") === owner);
    const members = elements(field(field(declaration, "typeAnnotation"), "members"));
    if (members.length === EMPTY) {
      throw new TypeError(`${owner}: expected a nonempty object type alias`);
    }
    return members.map((member) => {
      const key = field(member, "key");
      const name = field(key, "name");
      if (field(key, "type") !== "Identifier" || field(member, "computed") !== false || typeof name !== "string") {
        throw new TypeError(`${owner}: expected a plain named member`);
      }
      return `${owner}.method.${name}`;
    });
  });

const sqliteDirectCalls = (sourceDirectory: string): string[] =>
  readdirSync(sourceDirectory, { withFileTypes: true })
    .filter((entry) => entry.isFile() && entry.name.endsWith(".ts") && !entry.name.endsWith(".web.ts"))
    .flatMap(({ name }) => {
      const source = readFileSync(path.join(sourceDirectory, name), "utf8");
      return Array.from(
        source.matchAll(/\bNativeModules\.OPSQLite(?:\?\.|\.)([$A-Z_a-z][$\w]*)/gu),
        ([, member]) => `OPSQLite.method.${member}`,
      );
    });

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
  if (state === "deviating" && nonemptyText(reason) && isIssue(issue)) {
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
  const calls = sqliteDirectCalls(path.join(packageRoot, "src"));
  return new Set([...codegenMembers, ...sqliteTypeMembers(types), ...calls]);
};

const checkNames = (declared: Set<string>, classified: readonly string[]): void => {
  if (declared.size === EMPTY) {
    throw new Error("no native contract members found");
  }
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

const isTestPath = (file: string): boolean =>
  /(?:^|\/)(?:tests|test-bundles|e2e)\//u.test(file) || file.endsWith(".spec.ts");

const checkProof = (root: string, proof: string, { owners, members }: ContractEntry): void => {
  const relative = path.relative(realpathSync(root), realpathSync(path.resolve(root, proof)));
  if (
    path.isAbsolute(proof) ||
    relative.startsWith("../") ||
    path.isAbsolute(relative) ||
    !isTestPath(proof) ||
    !isTestPath(relative)
  ) {
    throw new Error(`${proof}: expected a repository test path`);
  }
  const tokens = new Set(readFileSync(path.join(root, relative), "utf8").match(/[$\w]+/gu));
  const missing = owners.flatMap((owner) =>
    members
      .filter(
        (member) =>
          !tokens.has(member === "component" ? owner : member.slice(member.lastIndexOf(".") + NEXT_CHARACTER)),
      )
      .map((member) => `${owner}.${member}`),
  );
  if (missing.length > EMPTY) {
    throw new Error(`${proof} lacks proof identifiers for ${missing.join(", ")}`);
  }
};

interface ContractEntry {
  readonly owners: readonly string[];
  readonly members: readonly string[];
  readonly state: CoverageState;
  readonly proof: string | null;
}

const readEntry = (entry: unknown): ContractEntry => {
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
  return { members, owners, proof: state === "implemented" ? String(field(entry, "test")) : null, state };
};

const qualifiedNames = ({ owners, members }: ContractEntry): string[] =>
  owners.flatMap((owner) => members.map((member) => `${owner}.${member}`));

const proveEntries = (root: string, entries: readonly ContractEntry[]): Record<CoverageState, number> => {
  const counts = { deviating: 0, implemented: 0, "not-implemented": 0 };
  for (const entry of entries) {
    if (entry.proof !== null) {
      checkProof(root, entry.proof, entry);
    }
    counts[entry.state] += entry.owners.length * entry.members.length;
  }
  return counts;
};

const checkPackage = (root: string, packageName: string, contract: unknown): string => {
  const version = field(contract, "version");
  const entries = field(contract, "entries");
  if (!nonemptyText(version) || !Array.isArray(entries)) {
    throw new TypeError("expected a version and contract entries");
  }
  const declared = declaredNames(root, packageName, version);
  const classifications = entries.map((entry: unknown) => readEntry(entry));
  checkNames(
    declared,
    classifications.flatMap((entry) => qualifiedNames(entry)),
  );
  const counts = proveEntries(root, classifications);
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
        !javascriptWrappers.has(packageName) &&
        !pendingContracts.has(packageName) &&
        !Object.hasOwn(contracts, packageName),
    )
    .map(({ packageName }) => `${packageName}: works requires a native contract list`);
  for (const packageName of pendingContracts) {
    if (
      Object.hasOwn(contracts, packageName) ||
      !matrix.some((row) => row.packageName === packageName && row.state === "works")
    ) {
      problems.push(`${packageName}: stale native contract exemption`);
    }
  }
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
