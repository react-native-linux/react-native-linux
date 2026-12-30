import { afterEach, describe, expect, it, vi } from "vitest";
import { mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { createRequire } from "node:module";
import path from "node:path";
import { tmpdir } from "node:os";
import { writeHermesBundle } from "./hermes-bundle.ts";

const repositoryRoot = path.resolve(import.meta.dirname, "..", "..", "..");
const projectRoot = path.join(repositoryRoot, "packages", "test-harness");
const bytecodeMagic = "c61fbc03c103191f";
const magicStart = 0;
const magicBytes = 8;
const directories: string[] = [];

const bundle = (code: string): { readonly bundlePath: string; readonly outputPath: string; readonly map: string } => {
  const directory = mkdtempSync(path.join(tmpdir(), "rnl-hermes-bundle-"));
  const bundlePath = path.join(directory, "packager.js");
  directories.push(directory);
  writeFileSync(bundlePath, code);
  writeFileSync(`${bundlePath}.map`, JSON.stringify({ mappings: "AAAA", names: [], sources: ["app.tsx"], version: 3 }));
  return {
    bundlePath,
    map: path.join(directory, "index.linux.bundle.js.map"),
    outputPath: path.join(directory, "build", "index.linux.bundle.js"),
  };
};

const readText = (filePath: string): string => readFileSync(filePath, "utf8");

const readField = (filePath: string, field: string): unknown => {
  const value: unknown = JSON.parse(readText(filePath));
  return typeof value === "object" && value !== null ? Reflect.get(value, field) : null;
};

afterEach(() => {
  for (const directory of directories.splice(magicStart)) {
    rmSync(directory, { force: true, recursive: true });
  }
});

describe("writeHermesBundle", () => {
  it("writes bytecode with a source map that still names the original source", () => {
    const { bundlePath, map, outputPath } = bundle('print("ready");\n');

    writeHermesBundle({ bundlePath, outputPath, projectRoot });

    expect(readFileSync(outputPath).subarray(magicStart, magicBytes).toString("hex")).toBe(bytecodeMagic);
    expect(JSON.parse(readText(map))).toMatchObject({ sources: ["app.tsx"] });
    expect(readField(map, "x_hermes_function_offsets")).toBeDefined();
    expect(readdirSync(path.dirname(bundlePath))).toStrictEqual([
      "build",
      "index.linux.bundle.js.map",
      "packager.js",
      "packager.js.map",
    ]);
  });

  it("keeps the JavaScript and says why where no compiler ships for the host", () => {
    const { bundlePath, map, outputPath } = bundle('print("ready");\n');
    const warn = vi.spyOn(process.stderr, "write").mockImplementation(() => true);

    writeHermesBundle({ bundlePath, host: "linux-arm64", outputPath, projectRoot });

    expect(readText(outputPath)).toBe(readText(bundlePath));
    expect(readText(map)).toBe(readText(`${bundlePath}.map`));
    expect(warn).toHaveBeenCalledWith(expect.stringContaining("no hermesc for linux-arm64"));
    warn.mockRestore();
  });
});

describe("writeHermesBundle when the compiler fails", () => {
  it("stops the build and leaves no output behind", () => {
    const { bundlePath, outputPath } = bundle('print("ready");\n');

    writeHermesBundle({ bundlePath, outputPath, projectRoot });
    writeFileSync(bundlePath, "function (");

    expect(() => {
      writeHermesBundle({ bundlePath, outputPath, projectRoot });
    }).toThrow("hermesc failed: exit status");
    expect(readdirSync(path.dirname(outputPath))).toStrictEqual([]);
  });

  it("says why hermesc could not start", () => {
    const { bundlePath, outputPath } = bundle('print("ready");\n');
    const emptyProject = path.dirname(bundlePath);

    for (const name of ["react-native", "hermes-compiler"]) {
      mkdirSync(path.join(emptyProject, "node_modules", name), { recursive: true });
      writeFileSync(path.join(emptyProject, "node_modules", name, "package.json"), "{}");
    }

    expect(() => {
      writeHermesBundle({ bundlePath, outputPath, projectRoot: emptyProject });
    }).toThrow("hermesc failed: spawnSync");
  });
});

describe("the hermesc an app compiles with", () => {
  it("is the Hermes release that the vendored React Native tag builds into the window", () => {
    const reactNative = createRequire(path.join(projectRoot, "package.json")).resolve("react-native/package.json");
    const compiler = createRequire(reactNative).resolve("hermes-compiler/package.json");
    const properties = path.join(path.dirname(reactNative), "sdks", "hermes-engine", "version.properties");
    const hermesRelease = /HERMES_VERSION_NAME=(?<version>\S+)/u.exec(readText(properties))?.groups?.["version"];
    const vendoredTag = readField(path.join(repositoryRoot, "scripts", "vendor.lock.json"), "tag");

    expect(vendoredTag).toBe(`v${String(readField(reactNative, "version"))}`);
    expect(readField(compiler, "version")).toBe(hermesRelease);
  });
});
