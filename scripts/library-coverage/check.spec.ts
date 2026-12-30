import { afterEach, beforeEach, describe, expect, it } from "vitest";
import { checkLibraryCoverage, pendingContracts } from "./check.ts";
import { mkdirSync, mkdtempSync, rmSync, symlinkSync, writeFileSync } from "node:fs";
import path from "node:path";
import { tmpdir } from "node:os";


const LIBRARY = "fixture-native";
const VERSION = "1.0.0";
const PROOF = "proof.spec.ts";
const PROOF_CONTENTS =
  "FixtureView OtherView NativeFixture OPSQLiteProxy _InternalDB PreparedStatement OPSQLite visible title onChanged focus read onChange open close execute install";
const CODEGEN_CONFIG = { jsSrcsDir: "src", name: "FixtureNativeSpec", type: "all" };
const componentSpec = (name: string, properties: string): string =>
  `interface NativeProps extends ViewProps { ${properties} }
export default codegenNativeComponent<NativeProps>("${name}");`;
const interactiveComponentSpec = (properties: string): string => `
interface NativeProps extends ViewProps { ${properties} onChanged?: DirectEventHandler<Readonly<{ value: string }>>; }
interface NativeCommands { readonly focus: (viewRef: React.ElementRef<HostComponent<NativeProps>>) => void; }
export const Commands = codegenNativeCommands<NativeCommands>({ supportedCommands: ["focus"] });
export default codegenNativeComponent<NativeProps>("FixtureView");`;
const moduleSpec = (members: string): string => `
export interface Spec extends TurboModule { ${members} readonly onChange: EventEmitter<string>; }
export default TurboModuleRegistry.getEnforcing<Spec>("NativeFixture");`;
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
  const scratch = mkdtempSync(path.join(tmpdir(), "rnl-library-coverage-"));
  repositoryRoot = path.join(scratch, "repo");
  mkdirSync(repositoryRoot);
});
afterEach(() => {
  rmSync(path.dirname(repositoryRoot), { force: true, recursive: true });
});
const writeCodegenFixture = (): void => {
  writePackage(LIBRARY, "package.json", JSON.stringify({ codegenConfig: CODEGEN_CONFIG, version: VERSION }));
  writePackage(LIBRARY, "src/FixtureViewNativeComponent.ts", interactiveComponentSpec("visible?: boolean;"));
  writePackage(LIBRARY, "src/OtherViewNativeComponent.ts", componentSpec("OtherView", "title?: string;"));
  writePackage(LIBRARY, "src/NativeFixture.ts", moduleSpec("read(): string;"));
  write(PROOF, PROOF_CONTENTS);
};

const implemented = (owner: string, ...members: string[]): Record<string, unknown> => ({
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
const pendingRows = pendingContracts.map((packageName) => ({ packageName, state: "works" }));
const problems = (inventory: unknown): string =>
  checkLibraryCoverage(repositoryRoot, inventory, pendingRows).problems.join("\n");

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

  it("discovers specs at the package root when jsSrcsDir is empty", () => {
    writePackage(
      LIBRARY,
      "package.json",
      JSON.stringify({ codegenConfig: { ...CODEGEN_CONFIG, jsSrcsDir: "" }, version: VERSION }),
    );
    writePackage(LIBRARY, "NativeRoot.ts", moduleSpec("readRoot(): string;"));
    expect(problems({ [LIBRARY]: contract([]) })).toContain("NativeFixture.method.readRoot");
  });
  it("reports exact stale and missing names in one failure", () => {
    write(PROOF, "unrelated");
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
    const result = checkLibraryCoverage(repositoryRoot, inventory, [...pendingRows, ...matrix]);
    for (const name of [
      "first-uncovered-native",
      "second-uncovered-native",
      "ExtraView.component",
      "older-native: installed version differs from contract version 1.0.0",
    ]) {
      expect(result.problems.join("\n")).toContain(name);
    }
  });

  it("requires a proof reference to whole member and component names", () => {
    write(PROOF, 'export const NotFixtureView = "visibleAgain OtherView title onChanged focus read onChange";');
    expect(problems(fixtureInventory)).toContain("FixtureView.component");
    expect(problems(fixtureInventory)).toContain("FixtureView.prop.visible");
  });

  it("rejects missing evidence and proof paths outside the test sources", () => {
    rmSync(path.join(repositoryRoot, PROOF));
    expect(problems(fixtureInventory)).toContain(PROOF);
    write(PROOF, PROOF_CONTENTS);
    write("unrelated.ts", PROOF_CONTENTS);
    symlinkSync("unrelated.ts", path.join(repositoryRoot, "wrong-target.spec.ts"));
    write("../external.spec.ts", PROOF_CONTENTS);
    symlinkSync("../external.spec.ts", path.join(repositoryRoot, "outside.spec.ts"));
    for (const test of ["unrelated.ts", "wrong-target.spec.ts", "outside.spec.ts", path.join(repositoryRoot, PROOF)]) {
      const inventory = { [LIBRARY]: contract(fixtureEntries.map((entry) => ({ ...entry, test }))) };
      expect(problems(inventory)).toContain(`${test}: expected a repository test path`);
    }
  });
});

describe("library inventory validation", () => {
  beforeEach(writeCodegenFixture);

  it("rejects classifications that overlap", () => {
    const overlap = contract([...fixtureEntries, implemented("FixtureView", "component")]);
    expect(problems({ [LIBRARY]: overlap })).toContain("duplicate classification for FixtureView.component");
  });
  it("rejects an invalid inventory", () => {
    expect(problems(null)).toContain("inventory");
    expect(problems([])).toContain("inventory");
  });

  it.each([null, { entries: [] }, { version: VERSION }])("rejects an invalid contract %j", (invalidContract) => {
    expect(problems({ [LIBRARY]: invalidContract })).toContain("expected a version and contract entries");
  });

  it.each([
    null,
    implemented("", "component"),
    implemented("FixtureView", ""),
    { ...implemented("FixtureView", "component"), owners: [] },
    { ...implemented("FixtureView"), members: null },
    { ...implemented("FixtureView", "component"), issue: "#3", test: "" },
    { ...implemented("FixtureView", "component"), issue: "#3", state: "unknown" },
    { ...implemented("FixtureView", "component"), issue: "#3", state: "deviating" },
    { ...implemented("FixtureView", "component"), issue: "#3", reason: " ", state: "deviating" },
    { ...implemented("FixtureView", "component"), reason: "Window size is fixed", state: "deviating" },
    { ...implemented("FixtureView", "component"), issue: "#0", reason: "Window size is fixed", state: "deviating" },
    { ...implemented("FixtureView", "component"), issue: 1, state: "not-implemented" },
  ])("rejects an invalid classification or missing proof %j", (entry) => {
    expect(problems({ [LIBRARY]: contract([entry]) })).toContain("invalid contract entry or missing proof");
  });
});

describe("complete library contracts", () => {
  beforeEach(writeCodegenFixture);

  it("rejects stale exemptions", () => {
    const matrix = pendingRows.filter(
      ({ packageName }) => packageName !== "expo-font" && packageName !== "gt-react-native",
    );
    matrix.push({ packageName: "gt-react-native", state: "in progress" });
    expect(checkLibraryCoverage(repositoryRoot, { "expo-device": contract([]) }, matrix).problems).toEqual(
      expect.arrayContaining([
        "expo-device: stale native contract exemption",
        "expo-font: stale native contract exemption",
        "gt-react-native: stale native contract exemption",
      ]),
    );
  });
  it("requires a real native contract even when the inventory entries are empty", () => {
    writePackage(LIBRARY, "package.json", JSON.stringify({ version: VERSION }));
    expect(problems({ [LIBRARY]: contract([]) })).toContain("no native contract members found");
  });

  it("accepts grouped entries and each classification with valid proof", () => {
    const entries = [
      { members: ["component"], owners: ["FixtureView", "OtherView"], state: "implemented", test: PROOF },
      implemented("FixtureView", "prop.visible", "event.onChanged", "command.focus"),
      {
        issue: "#3",
        members: ["prop.title"],
        owners: ["OtherView"],
        reason: "Window size is fixed",
        state: "deviating",
      },
      { issue: "#1", members: ["method.read"], owners: ["NativeFixture"], reason: "Untested", state: "deviating" },
      { issue: "#2", members: ["event.onChange"], owners: ["NativeFixture"], state: "not-implemented" },
    ];
    expect(
      checkLibraryCoverage(repositoryRoot, { [LIBRARY]: contract(entries) }, [
        { packageName: LIBRARY, state: "works" },
        ...pendingRows,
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
    writePackage(LIBRARY, "src/NativeExtra.linux.ts", moduleSpec("skip(): void;"));
    writePackage(LIBRARY, "src/__mocks__/NativeFake.ts", moduleSpec("skip(): void;"));
    writePackage(
      LIBRARY,
      "src/nested/NativeFixtureFlow.js",
      'export interface Spec extends TurboModule { +read: () => string; } export default (TurboModuleRegistry.getEnforcing<Spec>("NativeFixtureFlow"): Spec);',
    );
    const entries = [...fixtureEntries, implemented("NativeFixtureFlow", "method.read")];
    expect(checkLibraryCoverage(repositoryRoot, { [LIBRARY]: contract(entries) }, pendingRows)).toStrictEqual({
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
    "NativeModules.Other.ignore(); NativeModules.OPSQLite[binding](); NativeModules.OPSQLite.install();",
  );
  writePackage(SQLITE, "src/nested/foo.tsx", "NativeModules?.OPSQLite?.setup();");
  writePackage(SQLITE, "src/extra.web.ts", "NativeModules.OPSQLite.webOnly();");
  writePackage(SQLITE, "src/nested/foo.web.tsx", "NativeModules.OPSQLite.webOnly();");
  write(PROOF, `${PROOF_CONTENTS} setup`);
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
      implemented("OPSQLite", "method.install", "method.setup"),
    ];
    expect(checkLibraryCoverage(repositoryRoot, { [SQLITE]: contract(entries) }, pendingRows)).toStrictEqual({
      problems: [],
      summaries: [`${SQLITE} ${VERSION}: 5 implemented, 0 deviating, 0 not-implemented`],
    });
  });

  it.each([
    "",
    "export interface PreparedStatement { execute(): void }",
    "export type PreparedStatement = { execute(): void } & Other",
    "export type PreparedStatement = { [name](): void }",
    "export type PreparedStatement = {}",
  ])("rejects unsupported PreparedStatement declarations %s", (declaration) => {
    writeSqliteFixture(
      `export type OPSQLiteProxy = { open(): void }; export type _InternalDB = { close(): void }; ${declaration}`,
    );
    expect(problems({ [SQLITE]: contract([]) })).toContain("PreparedStatement: expected");
  });
});
