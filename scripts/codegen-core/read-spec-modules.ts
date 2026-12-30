import { FlowParser } from "@react-native/codegen/lib/parsers/flow/parser.js";
import type { SchemaType } from "@react-native/codegen/lib/CodegenSchema.js";
import { TypeScriptParser } from "@react-native/codegen/lib/parsers/typescript/parser.js";
import { buildCoreSchema, collectSpecFilePaths } from "./generate-core-artifacts.ts";
import { readFileSync, readdirSync } from "node:fs";

const flowParser = new FlowParser();
const typeScriptParser = new TypeScriptParser();

const readSpecModules = (specDirectory: string): SchemaType["modules"] => {
  const specPaths = collectSpecFilePaths(specDirectory, {
    listDirectory: (directoryPath) =>
      readdirSync(directoryPath, { withFileTypes: true }).map((entry) => ({
        isDirectory: entry.isDirectory(),
        name: entry.name,
      })),
    readFile: (filePath) => readFileSync(filePath, "utf8"),
  });

  return buildCoreSchema(specPaths, {
    parseSpecFile: (specPath) => (specPath.endsWith(".js") ? flowParser : typeScriptParser).parseFile(specPath),
  }).modules;
};

export { readSpecModules };
