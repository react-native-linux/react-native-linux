import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { checkLibraryCoverage, runLibraryCoverage } from "./library-coverage.ts";
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import path from "node:path";
import { tmpdir } from "node:os";

const LIBRARY = "fixture-native";
const VERSION = "1.0.0";
const PROOF = "proof.json";
const CODEGEN_CONFIG = { jsSrcsDir: "src", name: "FixtureNativeSpec", type: "all" };

const componentSpec = (name: string, properties: string): string => `
import { codegenNativeComponent } from "react-native";
interface NativeProps extends ViewProps { ${properties} }
export default codegenNativeComponent<NativeProps>("${name}");
`;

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
  write(PROOF, "{}");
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

describe("library coverage", () => {
  beforeEach(writeCodegenFixture);

  it("accepts a pinned fixture with complete evidence", () => {
    expect(
      checkLibraryCoverage(repositoryRoot, fixtureInventory, [{ packageName: LIBRARY, state: "works" }]),
    ).toStrictEqual([`${LIBRARY} ${VERSION}: 8 implemented, 0 deviating, 0 not-implemented`]);
  });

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
    expect(() => checkLibraryCoverage(repositoryRoot, fixtureInventory, [])).toThrow(
      `missing classifications for ${member}`,
    );
  });

  it("reports exact stale and missing names in one failure", () => {
    writePackage(LIBRARY, "src/FixtureViewNativeComponent.ts", interactiveComponentSpec("enabled?: boolean;"));
    expect(() => checkLibraryCoverage(repositoryRoot, fixtureInventory, [])).toThrow(
      `${LIBRARY}: stale classification for FixtureView.prop.visible\nmissing classifications for FixtureView.prop.enabled`,
    );
  });
});

describe("library prerequisites", () => {
  beforeEach(writeCodegenFixture);

  it("rejects a works claim without an inventory", () => {
    expect(() => checkLibraryCoverage(repositoryRoot, {}, [{ packageName: LIBRARY, state: "works" }])).toThrow(LIBRARY);
  });

  it("rejects a mismatched installed version", () => {
    writePackage(LIBRARY, "package.json", JSON.stringify({ codegenConfig: CODEGEN_CONFIG, version: "2.0.0" }));
    expect(() => checkLibraryCoverage(repositoryRoot, fixtureInventory, [])).toThrow(
      "installed version differs from contract version 1.0.0",
    );
  });

  it("rejects missing evidence for an implemented entry", () => {
    rmSync(path.join(repositoryRoot, PROOF));
    expect(() => checkLibraryCoverage(repositoryRoot, fixtureInventory, [])).toThrow(PROOF);
  });
});

describe("library inventory validation", () => {
  beforeEach(writeCodegenFixture);

  it("rejects an invalid inventory", () => {
    expect(() => checkLibraryCoverage(repositoryRoot, null, [])).toThrow("inventory to be an object");
    expect(() => checkLibraryCoverage(repositoryRoot, [], [])).toThrow("inventory to be an object");
  });

  it.each([null, { entries: [] }, { version: VERSION }])("rejects an invalid contract %j", (invalidContract) => {
    expect(() => checkLibraryCoverage(repositoryRoot, { [LIBRARY]: invalidContract }, [])).toThrow(
      "expected a version and contract entries",
    );
  });

  it.each([
    null,
    { ...implemented("FixtureView", "component"), owners: [] },
    { ...implemented("FixtureView"), members: null },
    { ...implemented("FixtureView", "component"), test: "" },
    { ...implemented("FixtureView", "component"), test: "packages" },
    { ...implemented("FixtureView", "component"), state: "unknown" },
    { ...implemented("FixtureView", "component"), state: "deviating" },
    { ...implemented("FixtureView", "component"), issue: "#0", reason: "Untested", state: "deviating" },
    { ...implemented("FixtureView", "component"), issue: 1, state: "not-implemented" },
  ])("rejects an invalid classification or missing proof %j", (entry) => {
    expect(() => checkLibraryCoverage(repositoryRoot, { [LIBRARY]: contract([entry]) }, [])).toThrow(
      "invalid contract entry or missing proof",
    );
  });

  it.each([implemented("", "component"), implemented("FixtureView", "")])(
    "rejects empty owner or member names %j",
    (entry) => {
      expect(() => checkLibraryCoverage(repositoryRoot, { [LIBRARY]: contract([entry]) }, [])).toThrow(
        "expected nonempty owner and member names",
      );
    },
  );
});

describe("complete library contracts", () => {
  beforeEach(writeCodegenFixture);

  it("rejects classifications that overlap", () => {
    const overlap = contract([...fixtureEntries, implemented("FixtureView", "component")]);
    expect(() => checkLibraryCoverage(repositoryRoot, { [LIBRARY]: overlap }, [])).toThrow(
      "duplicate classification for FixtureView.component",
    );
  });

  it("requires a real native contract even when the inventory entries are empty", () => {
    writePackage(LIBRARY, "package.json", JSON.stringify({ version: VERSION }));
    expect(() => checkLibraryCoverage(repositoryRoot, { [LIBRARY]: contract([]) }, [])).toThrow(
      "no native contract members found",
    );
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
    ).toStrictEqual([`${LIBRARY} ${VERSION}: 5 implemented, 2 deviating, 1 not-implemented`]);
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
    expect(checkLibraryCoverage(repositoryRoot, { [LIBRARY]: contract(entries) }, [])).toStrictEqual([
      `${LIBRARY} ${VERSION}: 9 implemented, 0 deviating, 0 not-implemented`,
    ]);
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
  write(PROOF, "{}");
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
    expect(checkLibraryCoverage(repositoryRoot, { [SQLITE]: contract(entries) }, [])).toStrictEqual([
      `${SQLITE} ${VERSION}: 4 implemented, 0 deviating, 0 not-implemented`,
    ]);
  });

  it("rejects a member that has no identifier name", () => {
    writeSqliteFixture('export type PreparedStatement = { "execute"(): void };');

    expect(() => checkLibraryCoverage(repositoryRoot, { [SQLITE]: contract([]) }, [])).toThrow(
      "PreparedStatement: expected a named member",
    );
  });
});

it("checks both real package contracts against the installed harness", () => {
  const writeOutput = vi.spyOn(process.stdout, "write").mockReturnValue(true);
  try {
    runLibraryCoverage();
    expect(writeOutput).toHaveBeenCalledWith(
      expect.stringMatching(/^react-native-svg \S+: \d+ implemented, \d+ deviating, \d+ not-implemented/u),
    );
    expect(writeOutput).toHaveBeenCalledWith(
      expect.stringMatching(/^@op-engineering\/op-sqlite \S+: \d+ implemented, \d+ deviating, \d+ not-implemented/u),
    );
  } finally {
    writeOutput.mockRestore();
  }
});
