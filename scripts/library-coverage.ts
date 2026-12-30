import assert from "node:assert/strict";
import { checkLibraryCoverage } from "./library-coverage/check.ts";
import { ecosystemMatrix } from "@react-native-linux/cli/ecosystem-matrix.ts";
import path from "node:path";
import { readFileSync } from "node:fs";

const EMPTY = 0;
const root = path.resolve(import.meta.dirname, "..");
try {
  const inventory: unknown = JSON.parse(readFileSync(path.join(root, "docs/library-coverage.json"), "utf8"));
  const { problems, summaries } = checkLibraryCoverage(root, inventory, ecosystemMatrix);
  assert.ok(problems.length === EMPTY, problems.join("\n"));
  process.stdout.write(`${summaries.join("\n")}\n`);
} catch (error) {
  process.stderr.write(`${error instanceof Error ? error.message : String(error)}\n`);
  process.exitCode = 1;
}
