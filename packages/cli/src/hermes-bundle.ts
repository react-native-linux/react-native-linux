import { copyFileSync, mkdirSync, renameSync, rmSync } from "node:fs";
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

const findCompiler = (reactNative: string, host: string): string | null => {
  const directory = compilerDirectories[host] ?? null;

  return directory === null
    ? null
    : path.join(packageDirectory("hermes-compiler", reactNative), "hermesc", directory, "hermesc");
};

interface Compilation {
  readonly compiler: string | null;
  readonly reactNative: string;
  readonly bundlePath: string;
  readonly outputPath: string;
  readonly sourceMapPath: string;
}

const compile = ({
  compiler,
  reactNative,
  bundlePath,
  outputPath,
  sourceMapPath,
}: Compilation & { readonly compiler: string }): void => {
  const compilerSourceMapPath = `${outputPath}.map`;

  run(compiler, [
    "-emit-binary",
    "-O",
    "-max-diagnostic-width=80",
    "-output-source-map",
    "-out",
    outputPath,
    bundlePath,
  ]);
  run(process.execPath, [
    path.join(reactNative, "scripts", "compose-source-maps.js"),
    `${bundlePath}.map`,
    compilerSourceMapPath,
    "-o",
    sourceMapPath,
  ]);
  rmSync(compilerSourceMapPath);
};

const keepJavaScript = (host: string, { bundlePath, outputPath, sourceMapPath }: Compilation): void => {
  process.stderr.write(`hermes-compiler ships no hermesc for ${host}: the bundle stays JavaScript.\n`);
  copyFileSync(bundlePath, outputPath);
  copyFileSync(`${bundlePath}.map`, sourceMapPath);
};

/**
 * Compiles the bundle as React Native's release builds do, with the `hermesc` of the app's own React Native, and writes
 * the source map for what it wrote beside `bundlePath`. The output appears only when it is complete.
 */
const writeHermesBundle = ({
  bundlePath,
  outputPath,
  projectRoot,
  host = `${process.platform}-${process.arch}`,
}: HermesBundle): void => {
  const reactNative = packageDirectory("react-native", projectRoot);
  const compiler = findCompiler(reactNative, host);
  const scratch = path.join(path.dirname(bundlePath), path.basename(outputPath));
  const compilation = {
    bundlePath,
    compiler,
    outputPath: `${scratch}.tmp`,
    reactNative,
    sourceMapPath: `${scratch}.map`,
  };

  rmSync(outputPath, { force: true });
  mkdirSync(path.dirname(outputPath), { recursive: true });
  if (compiler === null) {
    keepJavaScript(host, compilation);
  } else {
    compile({ ...compilation, compiler });
  }
  renameSync(compilation.outputPath, outputPath);
};

export { writeHermesBundle };
