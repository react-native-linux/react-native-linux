import type { VirtualResolution } from "./metro-text-input.ts";
import { createRequire } from "node:module";
import { hash } from "node:crypto";
import { readFileSync } from "node:fs";

const generatedPath = /[/\\]react-native-worklets[/\\]\.worklets[/\\]\d+\.js$/u;
const schedulerPath = /[/\\]react-native-worklets[/\\]src[/\\]runLoop[/\\]uiRuntime[/\\]requestAnimationFrame\.ts$/u;
const schedulerHashes = new Set([
  "49e13cb578698ef14875c629924579c2f5022a702c1cbdbab582e38475fb47ae",
  "c4e0835710e0969d3bc6d1cb0dd7d417572f96cd46178e0a160648c1e8fb90e5",
]);
const workerPath =
  /[/\\]react-native-worklets[/\\]src[/\\]runLoop[/\\]workletRuntime[/\\]requestAnimationFramePolyfill\.ts$/u;
const relayPath = /[/\\]@typegpu[/\\]kit[/\\]dist[/\\]native[/\\]relay\.js$/u;
const pending = "globalThis.__rnlWebGPUFramePending?.()";

const defer = `if (${pending} && !stopped.getDirty() && waiting.value.id === request && waiting.value.callback) {
    requestAnimationFrame(time => fire(waiting, running, stopped, request, time));
    return;
  }`;
const retry = `if (${pending}) { setTimeout(flushAnimationFrame, timeoutInterval); return; }`;

const paceFrameScheduler = (stock: string, relay: boolean): string =>
  relay
    ? stock.replace("const { callback, id } = waiting.value;", `${defer}\n  $&`)
    : stock.replace("function flushAnimationFrame() {", `$&\n    ${retry}`);

const warnedSchedulers = new Set<string>();
const unrecognisedScheduler = (filePath: string, version: string): null => {
  if (!warnedSchedulers.has(filePath)) {
    warnedSchedulers.add(filePath);
    process.stderr.write(`WebGPU frame pacing disabled for unrecognised scheduler ${filePath} (${version}).\n`);
  }
  return null;
};

const resolveFrameScheduler = (filePath: string): VirtualResolution | null => {
  const relay = relayPath.test(filePath);
  if (!relay && !workerPath.test(filePath)) {
    return null;
  }
  const { version }: { readonly version: string } = createRequire(filePath)(
    relay ? "../../package.json" : "../../../package.json",
  );
  const expected = relay
    ? "f2000018bb3101232f2e4d1fb5ca70c3b1dfde01a3b7e1538d88db7ab43aae9d"
    : "cf45c918567fe895032085c0268c1780f82f9636e4e5dd0253aedce49f7d73b9";
  const stock = readFileSync(filePath, "utf8");
  if (version !== (relay ? "0.1.0" : "0.13.1") || hash("sha256", stock) !== expected) {
    return unrecognisedScheduler(filePath, version);
  }
  return { source: paceFrameScheduler(stock, relay), type: "virtualModule", virtualPath: filePath };
};

// Backport https://github.com/software-mansion/react-native-reanimated/pull/11237 for Worklets 0.13.
const demandDrivenScheduler = (source: string): string => {
  if (!schedulerHashes.has(hash("sha256", source))) {
    throw new Error("Unexpected requestAnimationFrame.ts source in react-native-worklets 0.13.");
  }
  const frameRequest = `let nativeFrameRequested = false;
  function requestNativeFrame() {
    if (nativeFrameRequested) return;
    nativeFrameRequested = true;
    globalThis.__nativeRequestAnimationFrame(nativeFlushQueue);
  }
  function nativeFlushQueue(timestamp: number) {
    nativeFrameRequested = false;
    if (queuedCallbacks.length && ${pending}) {
      requestNativeFrame();
      globalThis.__drainMicrotasks();
      const finalizers = queuedFinalizers;
      queuedFinalizers = [];
      for (const finalizer of finalizers) finalizer();
      return;
    }
    try {
      flushQueue(timestamp);
    } finally {
      if (queuedFinalizers.length > 0) requestNativeFrame();
    }
  }`;
  const start = `const enqueueMicrotask = globalThis.queueMicrotask;
  globalThis.queueMicrotask = (callback: () => void) => {
    enqueueMicrotask(callback);
    requestNativeFrame();
  };
  requestNativeFrame();`;
  return source
    .replace(/function nativeFlushQueue.*?\n {2}\}/su, frameRequest)
    .replace("/* Start the loop */\n  globalThis.__nativeRequestAnimationFrame(nativeFlushQueue);", start)
    .replaceAll(/queued(?:Callbacks|Finalizers)\.push\(callback\);/gu, "$&\n    requestNativeFrame();");
};

const resolveWorkletsModule = (filePath: string): VirtualResolution | null => {
  const generated = generatedPath.test(filePath);
  if (!generated && !schedulerPath.test(filePath)) {
    return resolveFrameScheduler(filePath);
  }
  const manifest = generated ? "../package.json" : "../../../package.json";
  const { version }: { readonly version: string } = createRequire(filePath)(manifest);
  if (!version.startsWith("0.13.") && !(generated && version.startsWith("0.14."))) {
    return null;
  }
  const source = readFileSync(filePath, "utf8");
  return { source: generated ? source : demandDrivenScheduler(source), type: "virtualModule", virtualPath: filePath };
};

interface SourceFileResolution {
  readonly filePath: string;
  readonly type: "sourceFile";
}

type MetroResolution = SourceFileResolution | { readonly type: "assetFiles" | "empty" | "virtualModule" };

const withLinuxWorklets =
  <Context, Resolution extends MetroResolution>(
    resolveRequest: (context: Context, moduleName: string, platform: string | null) => Resolution,
  ) =>
  (context: Context, moduleName: string, platform: string | null): Resolution | VirtualResolution => {
    const result = resolveRequest(context, moduleName, platform);
    return platform === "linux" && result.type === "sourceFile"
      ? (resolveWorkletsModule(result.filePath) ?? result)
      : result;
  };

export { type SourceFileResolution, paceFrameScheduler, resolveWorkletsModule, withLinuxWorklets };
