import { copyFileSync, mkdirSync, rmSync } from "node:fs";
import { createRequire } from "node:module";
import { execFileSync } from "node:child_process";
import path from "node:path";

const compilerDirectories: Readonly<Record<string, string>> = {
  "darwin-arm64": "osx-bin",
  "darwin-x64": "osx-bin",
  "linux-x64": "linux64-bin",
};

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

const compile = (directory: string, scratch: string, { bundlePath, projectRoot }: HermesBundle): void => {
  const reactNative = packageDirectory("react-native", projectRoot);
  const compiler = path.join(packageDirectory("hermes-compiler", reactNative), "hermesc", directory, "hermesc");

  execFileSync(
    compiler,
    ["-emit-binary", "-O", "-max-diagnostic-width=80", "-output-source-map", "-out", scratch, bundlePath],
    { stdio: "inherit" },
  );
  execFileSync(
    process.execPath,
    [
      path.join(reactNative, "scripts", "compose-source-maps.js"),
      `${bundlePath}.map`,
      `${scratch}.map`,
      "-o",
      `${scratch}.map`,
    ],
    { stdio: "inherit" },
  );
};

const keepJavaScript = (host: string, scratch: string, { bundlePath }: HermesBundle): void => {
  process.stderr.write(`hermes-compiler ships no hermesc for ${host}: the bundle stays JavaScript.\n`);
  copyFileSync(bundlePath, scratch);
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
  copyFileSync(scratch, outputPath);
  rmSync(scratch);
};

export { writeHermesBundle };
