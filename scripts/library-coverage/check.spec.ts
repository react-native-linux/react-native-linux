import { afterEach, beforeEach, describe, expect, it } from "vitest";
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { checkLibraryCoverage } from "./check.ts";
import path from "node:path";
import { tmpdir } from "node:os";

const LIBRARY = "fixture-native";
const VERSION = "1.0.0";
const PROOF = "proof.ts";
const PROOF_CONTENTS =
  "FixtureView OtherView NativeFixture OPSQLiteProxy _InternalDB PreparedStatement OPSQLite visible title onChanged focus read onChange open close execute install";
const CODEGEN_CONFIG = { jsSrcsDir: "src", name: "FixtureNativeSpec", type: "all" };

const componentSpec = (name: string, properties: string): string =>
  `interface NativeProps extends ViewProps { ${properties} }
export default codegenNativeComponent<NativeProps>("${name}");`;

const interactiveComponentSpec = (properties: string): string => `
interface NativeProps extends ViewProps {
  ${properties}
  onChanged?: DirectEventHandler<Readonly<{ value: string }>>;
}
interface NativeCommands { readonly focus: (viewRef: React.ElementRef<HostComponent<NativeProps>>) => void; }
export const Commands = codegenNativeCommands<NativeCommands>({ supportedCommands: ["focus"] });
export default codegenNativeComponent<NativeProps>("FixtureView");
`;

const moduleSpec = (members: string): string => `
export interface Spec extends TurboModule { ${members} readonly onChange: EventEmitter<string>; }
export default TurboModuleRegistry.getEnforcing<Spec>("NativeFixture");
`;

let repositoryRoot = "";

const write = (relativePath: string, contents: string): void => {
  const fullPath = path.join(repositoryRoot, relativePath);
  mkdirSync(path.dirname(fullPath), { recursive: true });
  writeFileSync(fullPath, contents);
};

const writePackage = (packageName: string, relativePath: string, contents: string): void => {
  write(path.join("packages/test-harness/node_modules", packageName, relativePath), contents);
};

beforeEach(() => {
  repositoryRoot = mkdtempSync(path.join(tmpdir(), "rnl-library-coverage-"));
});

afterEach(() => {
  rmSync(repositoryRoot, { force: true, recursive: true });
});

const writeCodegenFixture = (): void => {
  writePackage(LIBRARY, "package.json", JSON.stringify({ codegenConfig: CODEGEN_CONFIG, version: VERSION }));
  writePackage(LIBRARY, "src/FixtureViewNativeComponent.ts", interactiveComponentSpec("visible?: boolean;"));
  writePackage(LIBRARY, "src/OtherViewNativeComponent.ts", componentSpec("OtherView", "title?: string;"));
  writePackage(LIBRARY, "src/NativeFixture.ts", moduleSpec("read(): string;"));
  write(PROOF, PROOF_CONTENTS);
};

interface ImplementedEntry {
  members: string[];
  owners: string[];
  state: string;
  test: string;
}
const implemented = (owner: string, ...members: string[]): ImplementedEntry => ({
  members,
  owners: [owner],
  state: "implemented",
  test: PROOF,
});

const contract = (entries: readonly unknown[]): { entries: readonly unknown[]; version: string } => ({
  entries,
  version: VERSION,
});

const fixtureEntries = [
  implemented("FixtureView", "component", "prop.visible", "event.onChanged", "command.focus"),
  implemented("OtherView", "component", "prop.title"),
  implemented("NativeFixture", "method.read", "event.onChange"),
];

const fixtureInventory = { [LIBRARY]: contract(fixtureEntries) };
const problems = (inventory: unknown): string =>
  checkLibraryCoverage(repositoryRoot, inventory, []).problems.join("\n");

describe("library coverage", () => {
  beforeEach(writeCodegenFixture);

  it.each([
    ["src/NativeFixture.ts", moduleSpec("read(): string; write(value: string): void;"), "NativeFixture.method.write"],
    [
      "src/FixtureViewNativeComponent.ts",
      interactiveComponentSpec("visible?: boolean; enabled?: boolean;"),
      "FixtureView.prop.enabled",
    ],
    [
      "src/OtherViewNativeComponent.ts",
      componentSpec("OtherView", "title?: string; visible?: boolean;"),
      "OtherView.prop.visible",
    ],
    ["src/NewViewNativeComponent.ts", componentSpec("NewView", ""), "NewView.component"],
  ])("detects an added entry from %s", (sourcePath, contents, member) => {
    writePackage(LIBRARY, sourcePath, contents);
    expect(problems(fixtureInventory)).toContain(`missing classifications for ${member}`);
  });

  it("reports exact stale and missing names in one failure", () => {
    writePackage(LIBRARY, "src/FixtureViewNativeComponent.ts", interactiveComponentSpec("enabled?: boolean;"));
    expect(problems(fixtureInventory)).toContain(
      "stale classification for FixtureView.prop.visible\nmissing classifications for FixtureView.prop.enabled",
    );
  });
});

describe("library prerequisites", () => {
  beforeEach(writeCodegenFixture);

  it("aggregates two invalid contracts and multiple uncovered works rows", () => {
    const inventory = { ...fixtureInventory, "older-native": contract([]) };
    const matrix = ["first-uncovered-native", "second-uncovered-native"].map((packageName) => ({
      packageName,
      state: "works",
    }));
    writePackage("older-native", "package.json", JSON.stringify({ version: "0.9.0" }));
    writePackage(LIBRARY, "src/ExtraViewNativeComponent.ts", componentSpec("ExtraView", ""));
    const result = checkLibraryCoverage(repositoryRoot, inventory, matrix);
    for (const name of ["first-uncovered-native", "second-uncovered-native", "ExtraView.component", "older-native"]) {
      expect(result.problems.join("\n")).toContain(name);
    }
  });

  it("requires a proof reference to whole member and component names", () => {
    write(PROOF, 'export const NotFixtureView = "visibleAgain OtherView title onChanged focus read onChange";');
    expect(problems(fixtureInventory)).toContain("FixtureView.component");
    expect(problems(fixtureInventory)).toContain("FixtureView.prop.visible");
  });

  it("rejects a mismatched installed version", () => {
    writePackage(LIBRARY, "package.json", JSON.stringify({ codegenConfig: CODEGEN_CONFIG, version: "2.0.0" }));
    expect(problems(fixtureInventory)).toContain("installed version differs from contract version 1.0.0");
  });

  it("rejects missing evidence for an implemented entry", () => {
    rmSync(path.join(repositoryRoot, PROOF));
    expect(problems(fixtureInventory)).toContain(PROOF);
  });
});

describe("library inventory validation", () => {
  beforeEach(writeCodegenFixture);

  it("rejects an invalid inventory", () => {
    expect(problems(null)).toContain("inventory");
    expect(problems([])).toContain("inventory");
  });

  it.each([null, { entries: [] }, { version: VERSION }])("rejects an invalid contract %j", (invalidContract) => {
    expect(problems({ [LIBRARY]: invalidContract })).toContain("expected a version and contract entries");
  });

  it.each([
    null,
    { ...implemented("FixtureView", "component"), owners: [] },
    { ...implemented("FixtureView"), members: null },
    { ...implemented("FixtureView", "component"), test: "" },
    { ...implemented("FixtureView", "component"), state: "unknown" },
    { ...implemented("FixtureView", "component"), state: "deviating" },
    { ...implemented("FixtureView", "component"), issue: "#0", reason: "Untested", state: "deviating" },
    { ...implemented("FixtureView", "component"), issue: 1, state: "not-implemented" },
  ])("rejects an invalid classification or missing proof %j", (entry) => {
    expect(problems({ [LIBRARY]: contract([entry]) })).toContain("invalid contract entry or missing proof");
  });

  it.each([implemented("", "component"), implemented("FixtureView", "")])(
    "rejects empty owner or member names %j",
    (entry) => {
      expect(problems({ [LIBRARY]: contract([entry]) })).toContain("invalid contract entry");
    },
  );
});

describe("complete library contracts", () => {
  beforeEach(writeCodegenFixture);

  it("rejects classifications that overlap", () => {
    const overlap = contract([...fixtureEntries, implemented("FixtureView", "component")]);
    expect(problems({ [LIBRARY]: overlap })).toContain("duplicate classification for FixtureView.component");
  });

  it("requires a real native contract even when the inventory entries are empty", () => {
    writePackage(LIBRARY, "package.json", JSON.stringify({ version: VERSION }));
    expect(problems({ [LIBRARY]: contract([]) })).toContain("no native contract members found");
  });

  it("accepts grouped entries and each classification with valid proof", () => {
    const entries = [
      { members: ["component"], owners: ["FixtureView", "OtherView"], state: "implemented", test: PROOF },
      implemented("FixtureView", "prop.visible", "event.onChanged", "command.focus"),
      { members: ["prop.title"], owners: ["OtherView"], reason: "Window size is fixed", state: "deviating" },
      { issue: "#1", members: ["method.read"], owners: ["NativeFixture"], reason: "Untested", state: "deviating" },
      { issue: "#2", members: ["event.onChange"], owners: ["NativeFixture"], state: "not-implemented" },
    ];
    expect(
      checkLibraryCoverage(repositoryRoot, { [LIBRARY]: contract(entries) }, [
        { packageName: LIBRARY, state: "works" },
        { packageName: "expo-font", state: "works" },
        { packageName: "@effect/sql-sqlite-react-native", state: "works" },
        { packageName: "unported", state: "in progress" },
      ]),
    ).toStrictEqual({
      problems: [],
      summaries: [`${LIBRARY} ${VERSION}: 5 implemented, 2 deviating, 1 not-implemented`],
    });
  });
});

describe("Flow specs", () => {
  beforeEach(writeCodegenFixture);

  it("reads Flow specs as well as TypeScript specs", () => {
    writePackage(
      LIBRARY,
      "src/NativeFixtureFlow.js",
      `
export interface Spec extends TurboModule { +read: () => string; }
export default (TurboModuleRegistry.getEnforcing<Spec>("NativeFixtureFlow"): Spec);
`,
    );
    const entries = [...fixtureEntries, implemented("NativeFixtureFlow", "method.read")];
    expect(checkLibraryCoverage(repositoryRoot, { [LIBRARY]: contract(entries) }, [])).toStrictEqual({
      problems: [],
      summaries: [`${LIBRARY} ${VERSION}: 9 implemented, 0 deviating, 0 not-implemented`],
    });
  });
});

const SQLITE = "@op-engineering/op-sqlite";

const writeSqliteFixture = (types: string): void => {
  writePackage(SQLITE, "package.json", JSON.stringify({ version: VERSION }));
  writePackage(SQLITE, "src/types.ts", types);
  writePackage(
    SQLITE,
    "src/functions.ts",
    `
export function install() {
  NativeModules.Other.ignore();
  NativeModules.OPSQLite[binding]();
  NativeModules.OPSQLite.install();
}
`,
  );
  write(PROOF, PROOF_CONTENTS);
};

describe("op-sqlite native surface", () => {
  it("includes the named JSI types and direct calls only", () => {
    writeSqliteFixture(`
export const text = "unrelated";
export type Other = { unused(): void };
export type OPSQLiteProxy = { open(): void };
export type _InternalDB = { close(): void };
export type PreparedStatement = { execute(): void };
`);
    const entries = [
      implemented("OPSQLiteProxy", "method.open"),
      implemented("_InternalDB", "method.close"),
      implemented("PreparedStatement", "method.execute"),
      implemented("OPSQLite", "method.install"),
    ];
    expect(checkLibraryCoverage(repositoryRoot, { [SQLITE]: contract(entries) }, [])).toStrictEqual({
      problems: [],
      summaries: [`${SQLITE} ${VERSION}: 4 implemented, 0 deviating, 0 not-implemented`],
    });
  });

  it("rejects a member that has no identifier name", () => {
    writeSqliteFixture('export type PreparedStatement = { "execute"(): void };');

    expect(problems({ [SQLITE]: contract([]) })).toContain("PreparedStatement: expected a named member");
  });
});

it("retains contracts for SVG and op-sqlite in the real inventory", () => {
  const inventoryPath = path.resolve(import.meta.dirname, "../../docs/library-coverage.json");
  const inventory: unknown = JSON.parse(readFileSync(inventoryPath, "utf8"));
  const packageContract = { entries: expect.arrayContaining([expect.any(Object)]), version: expect.any(String) };
  expect(inventory).toMatchObject({ [SQLITE]: packageContract, "react-native-svg": packageContract });
});
