import { readFileSync, readdirSync, realpathSync } from "node:fs";
import { TypeScriptParser } from "@react-native/codegen/lib/parsers/typescript/parser.js";
import assert from "node:assert/strict";
import path from "node:path";
import { readCodegenConfig } from "@react-native-linux/cli/autolinking-cmake.ts";
import { readNitroMethods } from "../../packages/cli/src/nitro-autolinking.ts";
import { readSpecModules } from "../codegen-core/read-spec-modules.ts";

const EMPTY = 0;
const NEXT_CHARACTER = 1;
const typeScriptParser = new TypeScriptParser();
const sqliteOwners = ["OPSQLiteProxy", "_InternalDB", "PreparedStatement"];
// The Effect adapter uses @op-engineering/op-sqlite as its native implementation.
const javascriptWrappers = new Set(["@effect/sql-sqlite-react-native"]);
// Existing native works rows are tracked in #913 until their contract lists land.
const pendingContracts = [
  "expo-crypto",
  "expo-device",
  "expo-font",
  "expo-notifications",
  "expo-secure-store",
  "expo-sharing",
  "gt-react-native",
  "react-native-safe-area-context",
];

const isRecord = (value: unknown): value is Record<string, unknown> =>
  typeof value === "object" && value !== null && !Array.isArray(value);
const field = (value: unknown, key: string): unknown => (isRecord(value) ? value[key] : null);
const elements = (value: unknown): readonly unknown[] => (Array.isArray(value) ? value : []);
const nonemptyText = (value: unknown): value is string => typeof value === "string" && value.trim() !== "";
const names = (owner: string, category: string, members: readonly { readonly name: string }[]): string[] =>
  members.map(({ name }) => `${owner}.${category}.${name}`);

const readCodegenMembers = (packageRoot: string, manifest: string): string[] => {
  const directory = readCodegenConfig(manifest)?.jsSourceDirectory;
  const modules =
    typeof directory === "string" ? Object.values(readSpecModules(path.join(packageRoot, directory))) : [];
  return modules.flatMap((module) => {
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

const sqliteTypeMembers = (ast: unknown): string[] =>
  sqliteOwners.flatMap((owner) => {
    const declaration = elements(field(ast, "body"))
      .map((statement) => field(statement, "declaration"))
      .find((candidate) => field(field(candidate, "id"), "name") === owner);
    const members = elements(field(field(declaration, "typeAnnotation"), "members"));
    assert.ok(members.length > EMPTY, `${owner}: expected a nonempty object type alias`);
    return members.map((member) => {
      const name = field(field(member, "key"), "name");
      assert.ok(field(member, "computed") === false && typeof name === "string", `${owner}: expected a plain key`);
      return `${owner}.method.${name}`;
    });
  });

const sqliteDirectCalls = (sourceDirectory: string): string[] =>
  readdirSync(sourceDirectory, { recursive: true, withFileTypes: true })
    .filter((entry) => entry.isFile() && /\.tsx?$/u.test(entry.name) && !/\.web\.tsx?$/u.test(entry.name))
    .flatMap(({ name, parentPath }) => {
      const source = readFileSync(path.join(parentPath, name), "utf8");
      const calls = source.matchAll(/\bNativeModules\??\.OPSQLite\??\.(?<member>[$A-Z_a-z][$\w]*)/gu);
      return Array.from(calls, ([, member]) => `OPSQLite.method.${member}`);
    });

const readTypes = (file: string): unknown => typeScriptParser.getAst(readFileSync(file, "utf8"), file);

const expoExportNames = (statement: unknown): unknown[] => {
  const declaration = field(statement, "declaration");
  switch (field(declaration, "type")) {
    case "TSTypeAliasDeclaration": {
      return [];
    }
    case "TSDeclareFunction":
    case "TSEnumDeclaration": {
      return [field(field(declaration, "id"), "name")];
    }
    case "VariableDeclaration": {
      return elements(field(declaration, "declarations")).map((item) => field(field(item, "id"), "name"));
    }
    case null: {
      return field(statement, "exportKind") === "type"
        ? []
        : elements(field(statement, "specifiers"))
            .filter((item) => field(item, "exportKind") !== "type")
            .map((item) => field(field(item, "exported"), "name"));
    }
    default: {
      throw new Error(`unsupported Expo declaration: ${String(field(declaration, "type"))}`);
    }
  }
};

const readExpoMembers = (packageRoot: string, packageName: string, types: unknown): string[] => {
  assert.ok(nonemptyText(types), "expected an Expo declaration entry");
  const file = path.join(packageRoot, types);
  return elements(field(readTypes(file), "body")).flatMap((statement) => {
    const form = field(statement, "type");
    if (form === "ImportDeclaration") {
      return [];
    }
    if (form === "ExportAllDeclaration") {
      const source = field(field(statement, "source"), "value");
      assert.ok(
        nonemptyText(source) && /^\.[/]\w+\.types$/u.test(source) && !file.endsWith(".types.d.ts"),
        `unsupported Expo export * from ${String(source)}`,
      );
      return readExpoMembers(path.dirname(file), packageName, `${source}.d.ts`);
    }
    assert.equal(form, "ExportNamedDeclaration", `unsupported Expo declaration: ${String(form)}`);
    return expoExportNames(statement).map((name) => {
      assert.ok(nonemptyText(name), "expected a named Expo export");
      return `${packageName}.export.${name}`;
    });
  });
};

const readNitroMembers = (directory: string): string[] =>
  readdirSync(directory)
    .filter((file) => /^Hybrid\w+Spec\.hpp$/u.test(file))
    .flatMap((file) => {
      const owner = path.basename(file, "Spec.hpp").slice("Hybrid".length);
      const methods = readNitroMethods(readFileSync(path.join(directory, file), "utf8"));
      return methods.map((method) => `${owner}.method.${method}`);
    });

const readRawNitroMembers = (directory: string): string[] =>
  readdirSync(directory)
    .filter((file) => file.endsWith(".h"))
    .flatMap((file) => {
      const source = readFileSync(path.join(directory, file), "utf8");
      const [, owner] = /\bpublic\s+Hybrid(?<owner>\w+)Spec\b/u.exec(source) ?? [];
      const calls = source.matchAll(/\bregisterRawHybridMethod\s*\(\s*(?:"(?<method>\w+)"\s*,)?/gu);
      return Array.from(calls, ([, method]) => {
        assert.ok(nonemptyText(owner) && nonemptyText(method), `${file}: unsupported raw Nitro registration`);
        return `${owner}.method.${method}`;
      });
    });

const readLibraryMembers = (packageRoot: string, packageName: string): string[] => {
  if (packageName === "@op-engineering/op-sqlite") {
    const file = path.join(packageRoot, "src/types.ts");
    return [...sqliteTypeMembers(readTypes(file)), ...sqliteDirectCalls(path.join(packageRoot, "src"))];
  }
  return packageName === "react-native-unistyles"
    ? [
        ...readNitroMembers(path.join(packageRoot, "nitrogen/generated/shared/c++")),
        ...readRawNitroMembers(path.join(packageRoot, "cxx/hybridObjects")),
      ]
    : [];
};

const declaredNames = (repositoryRoot: string, packageName: string, version: string): Set<string> => {
  const expo = packageName.startsWith("expo-");
  const packageRoot = path.join(
    repositoryRoot,
    expo ? "packages/expo/node_modules" : "packages/test-harness/node_modules",
    packageName,
  );
  const manifest = readFileSync(path.join(packageRoot, "package.json"), "utf8");
  const metadata: unknown = JSON.parse(manifest);
  assert.equal(field(metadata, "version"), version, `installed version differs from contract version ${version}`);
  const members = expo
    ? readExpoMembers(packageRoot, packageName, field(metadata, "types"))
    : readCodegenMembers(packageRoot, manifest);
  return new Set([...members, ...readLibraryMembers(packageRoot, packageName)]);
};

const checkNames = (declared: Set<string>, classified: readonly string[]): void => {
  assert.ok(declared.size > EMPTY, "no native contract members found");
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
  assert.ok(problems.length === EMPTY, problems.join("\n"));
};

const isTestPath = (file: string): boolean =>
  !path.isAbsolute(file) &&
  !file.startsWith("../") &&
  (/(?:^|\/)(?:tests|test-bundles|e2e)\//u.test(file) || file.endsWith(".spec.ts"));

interface Group {
  readonly members: readonly string[];
  readonly owners: readonly string[];
}
const checkProof = (root: string, proof: string, { owners, members }: Group): void => {
  const realProof = realpathSync(path.resolve(root, proof));
  const relative = path.relative(realpathSync(root), realProof);
  assert.ok(isTestPath(proof) && isTestPath(relative), `${proof}: expected a repository test path`);
  const tokens = new Set(readFileSync(realProof, "utf8").match(/[$\w]+/gu));
  const missing = owners.flatMap((owner) =>
    members.flatMap((member) => {
      const identifier = member === "component" ? owner : member.slice(member.indexOf(".") + NEXT_CHARACTER);
      return tokens.has(identifier) ? [] : [`${owner}.${member}`];
    }),
  );
  assert.ok(missing.length === EMPTY, `${proof} lacks proof identifiers for ${missing.join(", ")}`);
};

const isIssue = (value: unknown): boolean => typeof value === "string" && /^#[1-9]\d*$/u.test(value);
const isNames = (value: unknown): value is string[] =>
  Array.isArray(value) && value.length > EMPTY && value.every((name: unknown) => nonemptyText(name));

const summarize = (root: string, declared: Set<string>, entries: readonly unknown[]): string => {
  const counts = { deviating: 0, implemented: 0, "not-implemented": 0 };
  const proofs: (() => void)[] = [];
  const invalid = "invalid contract entry or missing proof";
  const classified = entries.flatMap((entry) => {
    const { owners, members, state, test, reason, issue } = isRecord(entry) ? entry : {};
    assert.ok(isNames(owners) && isNames(members), invalid);
    if (state === "implemented" && nonemptyText(test)) {
      proofs.push(() => checkProof(root, test, { members, owners }));
    } else {
      assert.ok(
        isIssue(issue) && (state === "not-implemented" || (state === "deviating" && nonemptyText(reason))),
        invalid,
      );
    }
    counts[state] += owners.length * members.length;
    return owners.flatMap((owner) => members.map((member) => `${owner}.${member}`));
  });
  checkNames(declared, classified);
  for (const prove of proofs) {
    prove();
  }
  return `${counts.implemented} implemented, ${counts.deviating} deviating, ${counts["not-implemented"]} not-implemented`;
};

const checkPackage = (root: string, packageName: string, contract: unknown): string => {
  const version = field(contract, "version");
  const entries = field(contract, "entries");
  assert.ok(nonemptyText(version) && Array.isArray(entries), "expected a version and contract entries");
  const declared = declaredNames(root, packageName, version);
  return `${packageName} ${version}: ${summarize(root, declared, entries)}`;
};

const checkLibraryCoverage = (
  repositoryRoot: string,
  contracts: unknown,
  matrix: readonly { readonly packageName: string; readonly state: string }[],
): { readonly problems: readonly string[]; readonly summaries: readonly string[] } => {
  if (!isRecord(contracts)) {
    return { problems: ["Expected the library coverage inventory to be an object"], summaries: [] };
  }
  const required = new Set(
    matrix.flatMap(({ packageName, state }) =>
      state === "works" && !javascriptWrappers.has(packageName) && !Object.hasOwn(contracts, packageName)
        ? [packageName]
        : [],
    ),
  );
  const problems = pendingContracts.flatMap((name) =>
    required.delete(name) ? [] : [`${name}: stale native contract exemption`],
  );
  problems.push(...Array.from(required, (name) => `${name}: works requires a native contract list`));
  const summaries = Object.entries(contracts).flatMap(([packageName, contract]) => {
    try {
      return [checkPackage(repositoryRoot, packageName, contract)];
    } catch (error) {
      problems.push(`${packageName}: ${String(error).replace(/^\w*Error(?: \[ERR_ASSERTION\])?: /u, "")}`);
      return [];
    }
  });
  return { problems, summaries };
};

export { checkLibraryCoverage, pendingContracts };
