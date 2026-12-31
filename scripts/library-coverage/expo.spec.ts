import { afterEach, expect, it } from "vitest";
import { checkLibraryCoverage, pendingContracts } from "./check.ts";
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import path from "node:path";
import { tmpdir } from "node:os";

const packages = pendingContracts.map((packageName) => ({ packageName, state: "works" }));
const root = mkdtempSync(path.join(tmpdir(), "rnl-expo-contract-"));
const directory = path.join(root, "packages/expo/node_modules/expo-fixture");
const problems = (types: string): string => {
  mkdirSync(directory, { recursive: true });
  writeFileSync(path.join(directory, "package.json"), JSON.stringify({ types: "index.d.ts", version: "1" }));
  writeFileSync(path.join(directory, "index.d.ts"), types);
  writeFileSync(
    path.join(directory, "Localization.types.d.ts"),
    "export type Locale = string; export declare enum Weekday { Sunday }",
  );
  return checkLibraryCoverage(root, { "expo-fixture": { entries: [], version: "1" } }, packages).problems.join(" ");
};

afterEach(() => {
  rmSync(root, { force: true, recursive: true });
});

it("checks runtime exports, including the enums in Localization.types", () => {
  const missing = problems(`import { type Event, stop } from "./events";
    export * from "./Localization.types";
    export declare function open(): void;
    export declare const read: () => Event;
    export { type Event, stop as close };
    export type { Unused } from "./events";`);
  expect(missing).toBe(
    "expo-fixture: missing classifications for expo-fixture.export.Weekday, expo-fixture.export.close, expo-fixture.export.open, expo-fixture.export.read",
  );
});

it("checks the runtime exports of a package whose types module is plain ./types", () => {
  mkdirSync(directory, { recursive: true });
  writeFileSync(path.join(directory, "types.d.ts"), "export type Options = string; export declare enum Mode { one }");
  expect(problems('export * from "./types";')).toBe(
    "expo-fixture: missing classifications for expo-fixture.export.Mode",
  );
});

it.each([
  ["export * from '../Other.types';", "export * from ../Other.types"],
  ["export * from './unknown';", "export * from ./unknown"],
  ["export declare class View {}", "ClassDeclaration"],
  ["export default controller;", "ExportDefaultDeclaration"],
  ["export declare namespace Flags {}", "TSModuleDeclaration"],
])("rejects unrecognized Expo exports in %s", (source, form) => {
  const error = problems(source);
  expect(error).toContain("expo-fixture:");
  expect(error).toContain(form);
});
