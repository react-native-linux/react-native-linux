import { copyFileSync, mkdirSync, rmSync } from "node:fs";
import { createRequire } from "node:module";
import path from "node:path";
import { spawnSync } from "node:child_process";

const compilerDirectories: Readonly<Record<string, string>> = {
  "darwin-arm64": "osx-bin",
  "darwin-x64": "osx-bin",
  "linux-x64": "linux64-bin",
};
const SUCCESSFUL_EXIT_STATUS = 0;

interface HermesBundle {
  /** The JavaScript bundle Metro wrote, with its source map beside it as `<bundlePath>.map`. */
  readonly bundlePath: string;
  /** What `rnl_window --fabric` runs: Hermes bytecode, or the JavaScript where no compiler ships for the host. */
  readonly outputPath: string;
  readonly projectRoot: string;
  readonly host?: string;
}

const packageDirectory = (name: string, from: string): string =>
  path.dirname(createRequire(path.join(from, "package.json")).resolve(`${name}/package.json`));

const run = (command: string, commandArguments: readonly string[]): void => {
  const { status, error } = spawnSync(command, commandArguments, { stdio: "inherit" });

  if (status !== SUCCESSFUL_EXIT_STATUS) {
    throw new Error(`${path.basename(command)} failed: ${error?.message ?? `exit status ${String(status)}`}`);
  }
};

const compile = (directory: string, scratch: string, { bundlePath, projectRoot }: HermesBundle): void => {
  const reactNative = packageDirectory("react-native", projectRoot);
  const compiler = path.join(packageDirectory("hermes-compiler", reactNative), "hermesc", directory, "hermesc");

  run(compiler, [
    "-emit-binary",
    "-O",
    "-max-diagnostic-width=80",
    "-output-source-map",
    "-out",
    `${scratch}.tmp`,
    bundlePath,
  ]);
  run(process.execPath, [
    path.join(reactNative, "scripts", "compose-source-maps.js"),
    `${bundlePath}.map`,
    `${scratch}.tmp.map`,
    "-o",
    `${scratch}.map`,
  ]);
  rmSync(`${scratch}.tmp.map`);
};

const keepJavaScript = (host: string, scratch: string, { bundlePath }: HermesBundle): void => {
  process.stderr.write(`hermes-compiler ships no hermesc for ${host}: the bundle stays JavaScript.\n`);
  copyFileSync(bundlePath, `${scratch}.tmp`);
  copyFileSync(`${bundlePath}.map`, `${scratch}.map`);
};

/**
 * Compiles the bundle as React Native's release builds do, with the `hermesc` of the app's own React Native, and writes
 * the source map for what it wrote beside `bundlePath`. A build that fails leaves no output behind.
 */
const writeHermesBundle = (bundle: HermesBundle): void => {
  const { bundlePath, outputPath, host = `${process.platform}-${process.arch}` } = bundle;
  const directory = compilerDirectories[host] ?? null;
  const scratch = path.join(path.dirname(bundlePath), path.basename(outputPath));

  rmSync(outputPath, { force: true });
  mkdirSync(path.dirname(outputPath), { recursive: true });
  if (directory === null) {
    keepJavaScript(host, scratch, bundle);
  } else {
    compile(directory, scratch, bundle);
  }
  // A rename would fail where `sourcemaps/` and `build/` are on different file systems.
  copyFileSync(`${scratch}.tmp`, outputPath);
  rmSync(`${scratch}.tmp`);
};

export { writeHermesBundle };
