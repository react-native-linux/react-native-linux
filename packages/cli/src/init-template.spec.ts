import { describe, expect, it } from "vitest";
import { createRequire } from "node:module";
import path from "node:path";
import { readFileSync } from "node:fs";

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

const readBabelPresets = (directory: string): unknown => {
  const config = readJson(path.join(directory, ".babelrc"));

  if (typeof config !== "object" || config === null || !("presets" in config)) {
    throw new TypeError(`${directory}/.babelrc has no presets`);
  }

  return config.presets;
};

const templateConfig: unknown = createRequire(import.meta.url)(path.join(templateRoot, "template.config.js"));
const appDirectory = path.join(templateRoot, "template");
const harnessRoot = path.join(repositoryRoot, "packages", "test-harness");
const appVersions = readDependencyVersions(path.join(appDirectory, "package.json"));

it("shares the harness's Babel presets", () => {
  expect(readBabelPresets(appDirectory)).toStrictEqual(readBabelPresets(harnessRoot));
});

describe("the init template", () => {
  it("names its placeholder and template directory the way the community CLI reads them", () => {
    expect(templateConfig).toStrictEqual({
      placeholderName: "HelloWorld",
      templateDir: "./template",
      titlePlaceholder: "Hello App Display Name",
    });
    expect(readFileSync(path.join(appDirectory, "index.tsx"), "utf8")).toContain('registerComponent("HelloWorld"');
  });

  it("starts the key index.tsx registers through rnl_window, without running it by hand", () => {
    expect(readJson(path.join(appDirectory, "package.json"))).toMatchObject({
      scripts: {
        "launch:linux":
          "rnl_window --fabric build/index.linux.bundle.js --module 'HelloWorld' --app-id 'org.example.HelloWorld' --title \"Hello App Display Name\"",
        linux: "pnpm bundle:linux && pnpm launch:linux",
      },
    });
    expect(readFileSync(path.join(appDirectory, "index.tsx"), "utf8")).not.toContain("runApplication");
  });

  it("pins every dependency the harness app also pins to the harness's own version", () => {
    const harnessVersions = readDependencyVersions(path.join(harnessRoot, "package.json"));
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
    expect(readJson(path.join(harnessRoot, ".babelrc"))).toMatchObject({
      overrides: [{ test: "./test-bundles/unistyles.tsx" }, { plugins: ["react-native-worklets/plugin"] }],
      plugins: ["babel-plugin-transform-flow-enums"],
    });
  });

  it("pins react-native-worklets to the version core compiles the worklets runtime from", () => {
    expect(readJson(path.join(repositoryRoot, "package.json"))).toMatchObject({
      workspaces: { catalog: { "react-native-worklets": appVersions["react-native-worklets"] } },
    });
  });
});
