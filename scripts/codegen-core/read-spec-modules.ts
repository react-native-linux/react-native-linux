import { FlowParser } from "@react-native/codegen/lib/parsers/flow/parser.js";
import { TypeScriptParser } from "@react-native/codegen/lib/parsers/typescript/parser.js";
import { collectSpecFilePaths } from "./generate-core-artifacts.ts";
import { readFileSync, readdirSync } from "node:fs";

type SpecModules = ReturnType<FlowParser["parseFile"]>["modules"];
const flowParser = new FlowParser();
const typeScriptParser = new TypeScriptParser();

/** Upstream codegen's discovery: every spec under the library's `jsSrcsDir`, its subdirectories included. */
const readSpecModules = (specDirectory: string): SpecModules => {
  const modules: SpecModules = {};
  const specPaths = collectSpecFilePaths(specDirectory, {
    listDirectory: (directoryPath) =>
      readdirSync(directoryPath, { withFileTypes: true }).map((entry) => ({
        isDirectory: entry.isDirectory(),
        name: entry.name,
      })),
    readFile: (filePath) => readFileSync(filePath, "utf8"),
  });

  for (const specPath of specPaths) {
    const parser = specPath.endsWith(".js") ? flowParser : typeScriptParser;

    Object.assign(modules, parser.parseFile(specPath).modules);
  }

  return modules;
};

export { readSpecModules };
