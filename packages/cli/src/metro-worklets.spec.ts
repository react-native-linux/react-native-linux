import { createLinuxResolveRequest, withLinuxWorklets } from "./metro-config.ts";
import { describe, expect, it, onTestFinished } from "vitest";
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { createRequire } from "node:module";
import { hash } from "node:crypto";
import path from "node:path";
import { tmpdir } from "node:os";

const scheduler = "src/runLoop/uiRuntime/requestAnimationFrame.ts";
const generated = ".worklets/14229324454719.js";
const manifest = createRequire(import.meta.url).resolve("react-native-worklets/package.json");
const stockScheduler = readFileSync(path.join(path.dirname(manifest), scheduler), "utf8");
const generatedSource = "export default function worklet() {}";
const resolve = createLinuxResolveRequest(() => false);

const workletsFile = (name: string, version: string, source: string): string => {
  const project = mkdtempSync(path.join(tmpdir(), "rnl-worklets-"));
  onTestFinished(() => rmSync(project, { force: true, recursive: true }));
  const directory = path.join(project, "node_modules", "react-native-worklets");
  const filePath = path.join(directory, name);
  mkdirSync(path.dirname(filePath), { recursive: true });
  writeFileSync(path.join(directory, "package.json"), JSON.stringify({ version }));
  writeFileSync(filePath, source);
  return filePath;
};

const resolveFile = (filePath: string, platform: string): unknown => {
  const context = {
    resolveRequest: (): { filePath: string; type: "sourceFile" } => ({ filePath, type: "sourceFile" }),
    unstable_resolveExportsFromPackageRoot: false,
  };
  return resolve(context, filePath, platform);
};

describe("withLinuxWorklets", () => {
  it("adapts a generated file returned directly by the Bundle Mode resolver only on Linux", () => {
    const filePath = workletsFile(generated, "0.13.1", generatedSource);
    const file = { filePath, type: "sourceFile" } as const;
    const bundleMode = withLinuxWorklets(() => file);
    expect(bundleMode({}, generated, "linux")).toStrictEqual({
      source: generatedSource,
      type: "virtualModule",
      virtualPath: filePath,
    });
    expect(bundleMode({}, generated, "android")).toBe(file);
    expect(bundleMode({}, generated, "ios")).toBe(file);
  });

  it("preserves unrelated files and virtual modules from Bundle Mode", () => {
    const file = { filePath: "/app/index.js", type: "sourceFile" } as const;
    const virtual = { source: "", type: "virtualModule", virtualPath: "/app/module.js" } as const;
    expect(withLinuxWorklets(() => file)({}, "./index", "linux")).toBe(file);
    expect(withLinuxWorklets(() => virtual)({}, "./module", "linux")).toBe(virtual);
  });
});

describe("createLinuxResolveRequest for Worklets", () => {
  it.each(["0.13.1", "0.14.0"])("keeps the generated module ID and source on %s", (version) => {
    const filePath = workletsFile(generated, version, generatedSource);
    expect(resolveFile(filePath, "linux")).toStrictEqual({
      source: generatedSource,
      type: "virtualModule",
      virtualPath: filePath,
    });
  });

  it("adapts the stock 0.13 scheduler for demand-driven frames", () => {
    expect(hash("sha256", stockScheduler)).toBe("49e13cb578698ef14875c629924579c2f5022a702c1cbdbab582e38475fb47ae");
    const filePath = workletsFile(scheduler, "0.13.1", stockScheduler);
    expect(resolveFile(filePath, "linux")).toStrictEqual({
      source: expect.stringContaining("globalThis.queueMicrotask ="),
      type: "virtualModule",
      virtualPath: filePath,
    });
  });

  it("rejects unexpected scheduler source", () => {
    const filePath = workletsFile(scheduler, "0.13.1", "export function setupRequestAnimationFrame() {}");
    expect(() => resolveFile(filePath, "linux")).toThrow();
  });

  it.each([
    [generated, "0.15.0", "linux"],
    [scheduler, "0.14.0", "linux"],
    [".worklets/helper.js", "0.13.1", "linux"],
    [generated, "0.13.1", "android"],
    [generated, "0.13.1", "ios"],
    [scheduler, "0.13.1", "android"],
    [scheduler, "0.13.1", "ios"],
  ])("leaves %s on %s unchanged for %s", (name, version, platform) => {
    const filePath = workletsFile(name, version, generatedSource);
    expect(resolveFile(filePath, platform)).toStrictEqual({ filePath, type: "sourceFile" });
  });
});
