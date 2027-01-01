import { createLinuxResolveRequest, withLinuxWorklets } from "./metro-config.ts";
import { createRequire, stripTypeScriptTypes } from "node:module";
import { describe, expect, it, onTestFinished, vi } from "vitest";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { paceFrameScheduler, resolveWorkletsModule } from "./metro-worklets.ts";
import { hash } from "node:crypto";
import path from "node:path";
import { runInNewContext } from "node:vm";
import { tmpdir } from "node:os";

const scheduler = "src/runLoop/uiRuntime/requestAnimationFrame.ts";
const worker = "src/runLoop/workletRuntime/requestAnimationFramePolyfill.ts";
const relay = "dist/native/relay.js";
const generated = ".worklets/14229324454719.js";
const manifest = createRequire(import.meta.url).resolve("react-native-worklets/package.json");
const stockScheduler = readFileSync(path.join(path.dirname(manifest), scheduler), "utf8");
const generatedSource = "export default function worklet() {}";
const resolve = createLinuxResolveRequest(() => false);

const workletsFile = (name: string, version: string, source: string): string => {
  const project = mkdtempSync(path.join(tmpdir(), "rnl-worklets-"));
  onTestFinished(() => rmSync(project, { force: true, recursive: true }));
  const directory = path.join(project, "node_modules", name === relay ? "@typegpu/kit" : "react-native-worklets");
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

it.each([
  [worker, "0.13.1"],
  [worker, "0.14.0"],
  [relay, "0.1.0"],
  [relay, "0.2.0"],
])("warns once and keeps unrecognised %s on %s", (name, version) => {
  const filePath = workletsFile(name, version, generatedSource);
  const warn = vi.spyOn(process.stderr, "write").mockImplementation(() => true);
  onTestFinished(() => warn.mockRestore());
  const original = { filePath, type: "sourceFile" };
  expect(resolveFile(filePath, "linux")).toStrictEqual(original);
  expect(resolveFile(filePath, "linux")).toStrictEqual(original);
  expect(warn).toHaveBeenCalledExactlyOnceWith(expect.stringContaining(filePath));
});

const initialTime = 10;
const resumedTime = 20;
const driveFrames = (source: string, action: string): string[] => {
  const frames: ((time: number) => void)[] = [];
  const results: string[] = [];
  const schedule = (frame: (time: number) => void): number => frames.push(frame);
  let pending = true;
  runInNewContext(source, {
    __drainMicrotasks: vi.fn(),
    __nativeRequestAnimationFrame: schedule,
    __rnlWebGPUFramePending: () => pending,
    action,
    performance: { now: () => resumedTime },
    queueMicrotask: vi.fn(),
    requestAnimationFrame: schedule,
    results,
    setTimeout: schedule,
  });
  frames.shift()?.(initialTime);
  results.push("resume");
  pending = false;
  frames.shift()?.(resumedTime);
  return [...results, ...frames.map(() => "still pending")];
};

it.each([worker, scheduler])("defers %s without losing cancellation or ordering", (name) => {
  const stock = readFileSync(path.join(path.dirname(manifest), name), "utf8");
  const filePath = workletsFile(name, "0.13.1", stock);
  const adapted = resolveWorkletsModule(filePath);
  const source = stripTypeScriptTypes((adapted?.source ?? stock).replace("export ", ""));
  const results = driveFrames(
    `${source}
    setupRequestAnimationFrame(16);
    requestAnimationFrame(time => results.push("first " + time));
    const handle = requestAnimationFrame(() => results.push("cancelled"));
    requestAnimationFrame(time => results.push("second " + time));
    cancelAnimationFrame(handle);
    globalThis.requestAnimationFrameFinalizer?.(() => results.push("finalize"));`,
    "resume",
  );
  const before = name === worker ? [] : ["finalize"];
  expect(results).toStrictEqual([...before, "resume", "first 20", "second 20"]);
});

const installedRelay = createRequire(import.meta.url)
  .resolve.paths("@typegpu/kit")
  ?.map((directory) => path.join(directory, "@typegpu/kit", relay))
  .find((file) => existsSync(file));

const relayFrame = (): string => {
  if (typeof installedRelay !== "string") {
    return paceFrameScheduler(
      `function fire(waiting, running, stopped, request, time) {
      const { callback, id } = waiting.value;
      if (!stopped.getDirty() && id === request) callback?.(time);
      running.setDirty(false);
    }`,
      true,
    );
  }
  const source = resolveWorkletsModule(installedRelay)?.source;
  if (typeof source !== "string") {
    throw new TypeError("Unrecognised installed TypeGPU Kit relay");
  }
  return source.slice(source.indexOf("function fire("), source.indexOf("function start("));
};

const relayKind = typeof installedRelay === "string" ? "installed Kit relay" : "relay fragment";
it.each(["resume", "cancel", "replace", "stop"])(`${relayKind} releases the request once after %s`, (action) => {
  const source = `${relayFrame()}
  const value = { callback: time => results.push("frame " + time), id: 1 };
  const running = { setDirty: active => results.push("running " + active) };
  let stopped = false;
  requestAnimationFrame(time => {
    fire({ isHost: true, value }, running, { getDirty: () => stopped }, 1, time);
    if (action === "replace") value.id++;
    if (action === "cancel") value.callback = undefined;
    if (action === "stop") stopped = true;
  });`;
  const results = driveFrames(source, action);
  expect(results).toStrictEqual(
    action === "resume" ? ["resume", "frame 20", "running false"] : ["resume", "running false"],
  );
});
