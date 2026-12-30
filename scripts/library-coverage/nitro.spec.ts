import { afterAll, beforeAll, describe, expect, it } from "vitest";
import { checkLibraryCoverage, pendingContracts } from "./check.ts";
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import assert from "node:assert/strict";
import path from "node:path";
import { tmpdir } from "node:os";

const NITRO = "react-native-nitro-modules";
const UNISTYLES = "react-native-unistyles";
const matrix = pendingContracts.map((packageName) => ({ packageName, state: "works" }));
const declaration = "struct HybridDisplay: public HybridScreenSpec {";
const entries = [{ issue: "#162", members: ["method.removed"], owners: ["Screen"], state: "not-implemented" }];
const computedRegistrations = [
  "prototype.registerHybridMethod(name, &a);",
  "jsi::PropNameID::compare(runtime, propName, name)",
];

it("classifies every shared method and JSI registration in the pinned Unistyles and Nitro packages", () => {
  const root = path.resolve(import.meta.dirname, "../..");
  const inventory: unknown = JSON.parse(readFileSync(path.join(root, "docs/library-coverage.json"), "utf8"));
  assert.ok(typeof inventory === "object" && inventory !== null && UNISTYLES in inventory && NITRO in inventory);
  const contracts = { [NITRO]: inventory[NITRO], [UNISTYLES]: inventory[UNISTYLES] };
  expect(
    checkLibraryCoverage(root, contracts, [...matrix, { packageName: "nitro-core", state: "works" }]),
  ).toStrictEqual({
    problems: [],
    summaries: [
      "react-native-nitro-modules 0.37.2: 17 implemented, 0 deviating, 0 not-implemented",
      "react-native-unistyles 3.8.1: 50 implemented, 2 deviating, 9 not-implemented",
    ],
  });
});

it("reports a new Nitro runtime member by name and rejects a computed one", () => {
  const root = mkdtempSync(path.join(tmpdir(), "rnl-nitro-runtime-"));
  const library = path.join(root, "packages/test-harness/node_modules", NITRO);
  const source = path.join(library, "cpp/core/entrypoint/HybridProxy.cpp");
  const problems = (registration: string): readonly string[] => {
    writeFileSync(source, registration);
    return checkLibraryCoverage(root, { [NITRO]: { entries: [], version: "1" } }, matrix).problems;
  };

  try {
    mkdirSync(path.dirname(source), { recursive: true });
    writeFileSync(path.join(library, "package.json"), JSON.stringify({ version: "1" }));
    expect(
      problems(
        `prototype.registerHybridGetter("size", &a); prototype.registerRawHybridMethod("open", 1, &b);
         if (jsi::PropNameID::compare(runtime, propName, PropNameIDCache::get(runtime, "close"))) {}`,
      ),
    ).toStrictEqual([
      `${NITRO}: missing classifications for HybridProxy.method.close, HybridProxy.method.open, HybridProxy.method.size`,
    ]);
    expect(computedRegistrations.flatMap((registration) => problems(registration))).toStrictEqual(
      computedRegistrations.map(() => `${NITRO}: entrypoint/HybridProxy.cpp: unsupported Nitro registration`),
    );
  } finally {
    rmSync(root, { force: true, recursive: true });
  }
});

describe("Nitro members of a changed package", () => {
  const root = mkdtempSync(path.join(tmpdir(), "rnl-nitro-contract-"));
  const library = path.join(root, "packages/test-harness/node_modules", UNISTYLES);
  const directory = path.join(library, "nitrogen/generated/shared/c++");
  const header = path.join(library, "cxx/hybridObjects/HybridDisplay.h");
  const problems = (): readonly string[] =>
    checkLibraryCoverage(root, { [UNISTYLES]: { entries, version: "1" } }, matrix).problems;

  beforeAll(() => {
    mkdirSync(directory, { recursive: true });
    mkdirSync(path.dirname(header), { recursive: true });
    writeFileSync(path.join(library, "package.json"), JSON.stringify({ version: "1" }));
    writeFileSync(path.join(directory, "Other.hpp"), "virtual void ignored() = 0;");
  });

  afterAll(() => {
    rmSync(root, { force: true, recursive: true });
  });

  it("ignores unrelated headers, then reports removed and added methods by owner", () => {
    expect(problems()).toStrictEqual(["react-native-unistyles: no native contract members found"]);
    writeFileSync(path.join(directory, "HybridScreenSpec.hpp"), "virtual void added() = 0;");
    writeFileSync(header, `${declaration}\nprototype.registerRawHybridMethod("resize", 1, &HybridDisplay::scale);`);
    expect(problems()).toStrictEqual([
      "react-native-unistyles: stale classification for Screen.method.removed\nmissing classifications for Screen.method.added, Screen.method.resize",
    ]);
  });

  it.each([
    ["a computed name", `${declaration}\nprototype.registerRawHybridMethod(name, 1, &HybridDisplay::scale);`],
    ["no owner", 'prototype.registerRawHybridMethod("resize", 1, &HybridDisplay::scale);'],
  ])("rejects a raw registration with %s", (_reason, source) => {
    writeFileSync(header, source);
    expect(problems()).toStrictEqual(["react-native-unistyles: HybridDisplay.h: unsupported raw Nitro registration"]);
  });
});
