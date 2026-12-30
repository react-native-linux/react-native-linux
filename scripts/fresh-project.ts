import { argv, execPath, stdout } from "node:process";
import {
  copyFileSync,
  existsSync,
  mkdirSync,
  mkdtempSync,
  readFileSync,
  renameSync,
  rmSync,
  writeFileSync,
} from "node:fs";
import { execFileSync, spawn } from "node:child_process";
import { findExecutable, findLavapipeIcd } from "./window-golden.ts";
import { runUnderCompositor, withSessionBus } from "./headless-compositor.ts";
import type { ChildProcessWithoutNullStreams } from "node:child_process";
import { hasPresentedFirstFrame } from "./e2e/window-readiness.ts";
import { once } from "node:events";
import path from "node:path";
import { tmpdir } from "node:os";
import { waitUntil } from "./e2e/wait-until.ts";

const COMMUNITY_CLI = "@react-native-community/cli@20.2.0";
const APPLICATION_NAME = "FreshApp";
const OTHER_APPLICATION_NAME = "OtherApp";
const SUCCESSFUL_EXIT_STATUS = 0;
const FRAME_COUNT = "120";
const RENDER_TIMEOUT_MS = 120_000;
const UPDATE_FLAG = "--update";
const COMMAND_ARGUMENTS_START = 2;
const ACTIVATION_URL = "fresh://open";
const LAUNCH_SCRIPT = "launch:linux";
const TEXT_INPUT_TRACE = "fresh TextInput: ";

const repositoryRoot = path.resolve(import.meta.dirname, "..");
const buildArgument = argv.slice(COMMAND_ARGUMENTS_START).find((argument) => argument !== UPDATE_FLAG);
const buildDirectory = path.resolve(buildArgument ?? path.join(repositoryRoot, "build", "release"));
const packDirectory = path.join(repositoryRoot, "build", "pack");
const outputDirectory = path.join(repositoryRoot, "build", "fresh-project");
const renderedPath = path.join(outputDirectory, "fresh-project.png");
const goldenPath = path.join(repositoryRoot, "packages", "core", "goldens", "fresh-project.png");

const run = (command: string, commandArguments: readonly string[], cwd: string): void => {
  execFileSync(command, commandArguments, { cwd, stdio: "inherit" });
};

const requireRig = (): { readonly compositorPath: string; readonly lavapipeIcdPath: string } => {
  const compositorPath = findExecutable("weston");
  const lavapipeIcdPath = findLavapipeIcd();

  if (compositorPath === null || lavapipeIcdPath === null) {
    throw new Error(
      "the fresh-project smoke test needs weston and the lavapipe ICD; install weston and mesa-vulkan-drivers",
    );
  }

  return { compositorPath, lavapipeIcdPath };
};

const scratchDirectory = mkdtempSync(path.join(tmpdir(), "rnl-fresh-app-"));

const scaffold = (name: string): string => {
  const directory = path.join(scratchDirectory, name);
  run(
    "npx",
    [
      "--yes",
      COMMUNITY_CLI,
      "init",
      name,
      "--template",
      new URL("../packages/template", import.meta.url).href,
      "--skip-install",
      "--skip-git-init",
    ],
    scratchDirectory,
  );
  run(
    "pnpm",
    [
      "add",
      "-D",
      path.join(packDirectory, "react-native-linux-cli-0.0.0.tgz"),
      path.join(packDirectory, "react-native-linux-core-0.0.0.tgz"),
    ],
    directory,
  );
  return directory;
};

const image = path.join(repositoryRoot, "packages", "core", "assets", "rnl-test-image.png");

const textInputFixture = `import { useLayoutEffect, useRef, useState } from "react";
import { TextInput } from "react-native";

const TextInputFixture = () => {
  const input = useRef<TextInput>(null);
  const [text, setText] = useState("");
  useLayoutEffect(() => {
    if (text === "a") input.current?.clear();
    if (text === "b") input.current?.blur();
  }, [text]);
  return (
    <TextInput
      style={{ position: "absolute", top: 24, left: 24, width: 180, height: 36, backgroundColor: "white" }}
      ref={input} onLayout={() => input.current?.focus()}
      onFocus={() => console.log("${TEXT_INPUT_TRACE}focus")}
      onChangeText={(text) => { console.log("${TEXT_INPUT_TRACE}changed " + text); setText(text); }}
      onBlur={() => console.log("${TEXT_INPUT_TRACE}blur")}
    />
  );
};`;

const prepareApplication = (name: string): void => {
  const directory = scaffold(name);
  const hasTextInput = name === OTHER_APPLICATION_NAME;
  copyFileSync(image, path.join(directory, "logo.png"));
  renameSync(path.join(directory, "app.tsx"), path.join(directory, "welcome.tsx"));
  writeFileSync(
    path.join(directory, "app.tsx"),
    `import { Image, Linking, TurboModuleRegistry } from "react-native";
import { App as Welcome } from "./welcome.tsx";
${hasTextInput ? textInputFixture : ""}
Linking.addEventListener("url", ({ url }) => console.log("forwarded " + url));
const storage = TurboModuleRegistry.getEnforcing("RNAsyncStorage");
storage.getValues("settings", ["owner"]).then(async ([entry]) => {
  if (entry.value == null) {
    await storage.setValues("settings", [{ key: "owner", value: "${name}" }]);
    console.log("identity: stored ${name}");
  } else {
    console.log("identity: restored " + entry.value);
  }
});
export const App = () => <>
  <Welcome />
  <Image source={require("./logo.png")} style={{ position: "absolute", top: 140, alignSelf: "center", width: 128, height: 96 }} />
  ${hasTextInput ? "<TextInputFixture />" : ""}
</>;`,
  );
  run("pnpm", ["bundle:linux"], directory);
};

const unpackBundle = (name: string): void => {
  const directory = path.join(scratchDirectory, name);
  const archive = path.join(scratchDirectory, `${name}.tgz`);
  run("pnpm", ["pack", "--out", archive], directory);
  run("tar", ["-xzf", archive], directory);
  if (!readFileSync(path.join(directory, "package", "build", "assets", "logo.png")).equals(readFileSync(image))) {
    throw new Error("the packed app did not preserve logo.png");
  }
};

type ClientEnvironment = Record<string, string | undefined>;

interface AppWindow {
  readonly child: ChildProcessWithoutNullStreams;
  readonly closed: Promise<unknown[]>;
  readonly name: string;
  readonly screenshot: string;
  readonly trace: () => string;
}

const launchOptions = (
  name: string,
  environment: ClientEnvironment,
): { cwd: string; env: ClientEnvironment; timeout: number } => {
  const directory = path.join(scratchDirectory, name);
  const binaries = path.join(directory, "node_modules", ".bin");

  return {
    cwd: path.join(directory, "package"),
    env: { ...environment, PATH: `${binaries}:${environment["PATH"] ?? ""}`, WAYLAND_DEBUG: "client" },
    timeout: RENDER_TIMEOUT_MS,
  };
};

const startWindow = (name: string, environment: ClientEnvironment): AppWindow => {
  const screenshot = name === APPLICATION_NAME ? renderedPath : path.join(outputDirectory, "other.png");
  rmSync(screenshot, { force: true });
  const child = spawn(
    "pnpm",
    [
      LAUNCH_SCRIPT,
      "--screenshot",
      screenshot,
      "--frames",
      FRAME_COUNT,
      "--no-decorations",
      "--hold-until-stdin-closes",
      ...(name === OTHER_APPLICATION_NAME ? ["--inject-key-sequence", "ab"] : []),
    ],
    launchOptions(name, environment),
  );
  let trace = "";
  const record = (chunk: Buffer): void => {
    trace += chunk.toString();
  };
  child.stdout.on("data", record);
  child.stderr.on("data", record);
  const closed = once(child, "close");

  return { child, closed, name, screenshot, trace: (): string => trace };
};

const waitForTrace = async (application: AppWindow, line: string): Promise<void> => {
  const ready = (): boolean => hasPresentedFirstFrame(application.trace()) && application.trace().includes(line);

  await waitUntil(() => ready() || application.child.exitCode !== null, RENDER_TIMEOUT_MS);
  if (!ready() || application.child.exitCode !== null) {
    throw new Error(`${application.name} did not reach "${line}":\n${application.trace()}`);
  }
  stdout.write(`${application.name} presented a frame, ${line}\n`);
};

const finishWindow = async (application: AppWindow): Promise<void> => {
  application.child.stdin.end();
  const [status] = await application.closed;
  const trace = application.trace();
  if (
    status !== SUCCESSFUL_EXIT_STATUS ||
    !existsSync(application.screenshot) ||
    trace.includes("[image] could not read") ||
    !trace.includes(`.set_app_id("org.example.${application.name}")`) ||
    !trace.includes(`.set_title("${application.name}")`)
  ) {
    throw new Error(`${application.name} failed:\n${trace}`);
  }
};

const forwardUrl = async (environment: ClientEnvironment, first: AppWindow): Promise<void> => {
  const unexpected = path.join(outputDirectory, "unexpected.png");
  execFileSync(
    "pnpm",
    [LAUNCH_SCRIPT, ACTIVATION_URL, "--frames", "1", "--screenshot", unexpected],
    launchOptions(APPLICATION_NAME, environment),
  );
  if (existsSync(unexpected)) {
    throw new Error("the second launch created another window");
  }
  await waitForTrace(first, `forwarded ${ACTIVATION_URL}`);
};

const assertTextInputTrace = (trace: string): void => {
  const inputEvents = trace.split("\n").filter((line) => line.includes(TEXT_INPUT_TRACE));
  const expectedEvents = ["focus", "changed a", "changed b", "blur"].map((event) => TEXT_INPUT_TRACE + event);
  if (inputEvents.map((line) => line.slice(line.indexOf(TEXT_INPUT_TRACE))).join("\n") !== expectedEvents.join("\n")) {
    throw new Error(`${OTHER_APPLICATION_NAME} did not complete the TextInput interaction:\n${trace}`);
  }
};

const runSecond = async (environment: ClientEnvironment, first: AppWindow, action: string): Promise<void> => {
  const second = startWindow(OTHER_APPLICATION_NAME, environment);
  try {
    await waitForTrace(second, `identity: ${action} ${OTHER_APPLICATION_NAME}`);
    await waitForTrace(second, `${TEXT_INPUT_TRACE}blur`);
    if (action === "restored") {
      await forwardUrl(environment, first);
    }
  } finally {
    await finishWindow(second);
  }
  assertTextInputTrace(second.trace());
  if (second.trace().includes(ACTIVATION_URL)) {
    throw new Error("the other app received FreshApp's URL");
  }
};

const runPair = async (environment: ClientEnvironment, action: "stored" | "restored"): Promise<void> => {
  const first = startWindow(APPLICATION_NAME, environment);
  try {
    await waitForTrace(first, `identity: ${action} ${APPLICATION_NAME}`);
    await runSecond(environment, first, action);
  } finally {
    await finishWindow(first);
  }
};

try {
  rmSync(outputDirectory, { force: true, recursive: true });
  mkdirSync(outputDirectory, { recursive: true });
  run(execPath, [path.join(repositoryRoot, "scripts", "pack-local.ts"), buildDirectory], repositoryRoot);
  for (const name of [APPLICATION_NAME, OTHER_APPLICATION_NAME]) {
    prepareApplication(name);
    unpackBundle(name);
  }

  const { compositorPath, lavapipeIcdPath } = requireRig();
  await runUnderCompositor(compositorPath, lavapipeIcdPath, (environment) =>
    withSessionBus(scratchDirectory, async (socketPath) => {
      const isolated = { ...environment, DBUS_SESSION_BUS_ADDRESS: `unix:path=${socketPath}`, HOME: scratchDirectory };
      await runPair(isolated, "stored");
      await runPair(isolated, "restored");
    }),
  );
} finally {
  rmSync(scratchDirectory, { force: true, recursive: true });
}

if (argv.includes(UPDATE_FLAG)) {
  copyFileSync(renderedPath, goldenPath);
}
