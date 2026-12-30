import { checkLibraryCoverage, pendingContracts } from "./check.ts";
import { expect, it } from "vitest";
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import assert from "node:assert/strict";
import path from "node:path";
import { tmpdir } from "node:os";

const UNISTYLES = "react-native-unistyles";
const matrix = pendingContracts.map((packageName) => ({ packageName, state: "works" }));

it("classifies all shared Nitro methods and raw JSI registrations in the pinned Unistyles package", () => {
  const root = path.resolve(import.meta.dirname, "../..");
  const inventory: unknown = JSON.parse(readFileSync(path.join(root, "docs/library-coverage.json"), "utf8"));
  assert.ok(typeof inventory === "object" && inventory !== null && UNISTYLES in inventory);
  expect(checkLibraryCoverage(root, { [UNISTYLES]: inventory[UNISTYLES] }, matrix)).toStrictEqual({
    problems: [],
    summaries: ["react-native-unistyles 3.8.1: 50 implemented, 2 deviating, 9 not-implemented"],
  });
});

it("reports removed and added Nitro methods by owner and ignores unrelated headers", () => {
  const root = mkdtempSync(path.join(tmpdir(), "rnl-nitro-contract-"));
  const library = path.join(root, "packages/test-harness/node_modules", UNISTYLES);
  const directory = path.join(library, "nitrogen/generated/shared/c++");
  const objects = path.join(library, "cxx/hybridObjects");
  const header = path.join(objects, "HybridDisplay.h");
  const entries = [{ issue: "#162", members: ["method.removed"], owners: ["Screen"], state: "not-implemented" }];
  const inventory = { [UNISTYLES]: { entries, version: "1" } };
  try {
    mkdirSync(directory, { recursive: true });
    mkdirSync(objects, { recursive: true });
    writeFileSync(path.join(library, "package.json"), JSON.stringify({ version: "1" }));
    writeFileSync(path.join(directory, "Other.hpp"), "virtual void ignored() = 0;");
    expect(checkLibraryCoverage(root, inventory, matrix).problems).toStrictEqual([
      "react-native-unistyles: no native contract members found",
    ]);
    writeFileSync(path.join(directory, "HybridScreenSpec.hpp"), "virtual void added() = 0;");
    const declaration = "struct HybridDisplay: public HybridScreenSpec {";
    writeFileSync(header, `${declaration}\nprototype.registerRawHybridMethod("resize", 1, &HybridDisplay::scale);`);
    expect(checkLibraryCoverage(root, inventory, matrix).problems).toStrictEqual([
      "react-native-unistyles: stale classification for Screen.method.removed\nmissing classifications for Screen.method.added, Screen.method.resize",
    ]);
    writeFileSync(header, `${declaration}\nprototype.registerRawHybridMethod(name, 1, &HybridDisplay::scale);`);
    expect(checkLibraryCoverage(root, inventory, matrix).problems).toStrictEqual([
      "react-native-unistyles: HybridDisplay.h: unsupported raw Nitro registration",
    ]);
    writeFileSync(header, 'prototype.registerRawHybridMethod("resize", 1, &HybridDisplay::scale);');
    expect(checkLibraryCoverage(root, inventory, matrix).problems).toStrictEqual([
      "react-native-unistyles: HybridDisplay.h: unsupported raw Nitro registration",
    ]);
  } finally {
    rmSync(root, { force: true, recursive: true });
  }
});
