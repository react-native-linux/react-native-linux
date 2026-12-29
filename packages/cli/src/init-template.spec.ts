import { describe, expect, it } from "vitest";
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { createRequire } from "node:module";
import { execFileSync } from "node:child_process";
import { execPath } from "node:process";
import path from "node:path";
import { tmpdir } from "node:os";

const repositoryRoot = path.resolve(import.meta.dirname, "..", "..", "..");
const templateRoot = path.join(repositoryRoot, "packages", "template");

const readJson = (filePath: string): unknown => JSON.parse(readFileSync(filePath, "utf8"));

const readDependencyVersions = (filePath: string): Readonly<Record<string, unknown>> => {
  const manifest = readJson(filePath);

  if (typeof manifest !== "object" || manifest === null) {
    throw new TypeError(`${filePath} is not a JSON object`);
  }

  return {
    ...("dependencies" in manifest && typeof manifest.dependencies === "object" ? manifest.dependencies : {}),
    ...("devDependencies" in manifest && typeof manifest.devDependencies === "object" ? manifest.devDependencies : {}),
  };
};

const templateConfig: unknown = createRequire(import.meta.url)(path.join(templateRoot, "template.config.js"));
const appDirectory = path.join(templateRoot, "template");
const appVersions = readDependencyVersions(path.join(appDirectory, "package.json"));

const EXECUTABLE_MODE = 0o755;
const IDENTIFIER_FROM_END = -2;
const MAXIMUM_BUS_NAME_LENGTH = 255;
const applicationIdPattern = /^(?:[A-Za-z][A-Za-z0-9]*\.)+[A-Za-z][A-Za-z0-9]*$/u;

const launchArguments = (name: string): string[] => {
  const directory = mkdtempSync(path.join(tmpdir(), "rnl-launch-"));
  const launcher = readFileSync(path.join(appDirectory, "launch-linux.mts"), "utf8");

  try {
    writeFileSync(
      path.join(directory, "launch-linux.mts"),
      launcher.replaceAll("HelloWorld", () => name),
    );
    writeFileSync(path.join(directory, "rnl_window"), '#!/bin/sh\nprintf "%s\\n" "$@"\n', { mode: EXECUTABLE_MODE });
    return execFileSync(execPath, ["launch-linux.mts", "probe://open"], {
      cwd: directory,
      encoding: "utf8",
      env: { PATH: directory },
    })
      .trim()
      .split("\n");
  } finally {
    rmSync(directory, { force: true, recursive: true });
  }
};

describe("the init template", () => {
  it("names its placeholder and template directory the way the community CLI reads them", () => {
    expect(templateConfig).toStrictEqual({ placeholderName: "HelloWorld", templateDir: "./template" });
    expect(readFileSync(path.join(appDirectory, "index.tsx"), "utf8")).toContain('registerComponent("HelloWorld"');
  });

  it("starts the key index.tsx registers through rnl_window, without running it by hand", () => {
    expect(readJson(path.join(appDirectory, "package.json"))).toMatchObject({
      scripts: {
        linux: "pnpm bundle:linux && node launch-linux.mts",
      },
    });
    expect(readFileSync(path.join(appDirectory, "index.tsx"), "utf8")).not.toContain("runApplication");
  });

  it("keeps module keys intact and assigns distinct stable reverse-DNS IDs", () => {
    const names = [
      "FreshApp",
      "OtherApp",
      "App$One",
      "App_One",
      "AppZDOne",
      "AppZUOne",
      "Z".repeat(MAXIMUM_BUS_NAME_LENGTH),
    ];
    const identifiers = names.map((name) => {
      const flags = launchArguments(name);
      expect(flags).toStrictEqual([
        "--fabric",
        "build/index.linux.bundle.js",
        "--module",
        name,
        "--app-id",
        expect.stringMatching(applicationIdPattern),
        "probe://open",
      ]);
      expect(launchArguments(name)).toStrictEqual(flags);
      const identifier = flags.at(IDENTIFIER_FROM_END);
      expect(`org.reactnativelinux.instance.${identifier}`.length).toBeLessThanOrEqual(MAXIMUM_BUS_NAME_LENGTH);
      return identifier;
    });

    expect(new Set(identifiers).size).toBe(names.length);
  });

  it("pins every dependency the harness app also pins to the harness's own version", () => {
    const harnessVersions = readDependencyVersions(
      path.join(repositoryRoot, "packages", "test-harness", "package.json"),
    );
    const shared = Object.keys(appVersions).filter((name) => Object.hasOwn(harnessVersions, name));

    expect(shared.length).toBe(Object.keys(appVersions).length);

    for (const name of shared) {
      expect({ name, version: appVersions[name] }).toStrictEqual({ name, version: harnessVersions[name] });
    }
  });

  it("runs the worklets Babel plugin last, as react-native-worklets requires, with the harness's own config", () => {
    const babelConfig = readJson(path.join(appDirectory, ".babelrc"));

    expect(babelConfig).toMatchObject({
      plugins: ["babel-plugin-transform-flow-enums", "react-native-worklets/plugin"],
    });
    expect(babelConfig).toStrictEqual(readJson(path.join(repositoryRoot, "packages", "test-harness", ".babelrc")));
  });

  it("pins react-native-worklets to the version core compiles the worklets runtime from", () => {
    expect(readJson(path.join(repositoryRoot, "package.json"))).toMatchObject({
      workspaces: { catalog: { "react-native-worklets": appVersions["react-native-worklets"] } },
    });
  });
});
