import { afterEach, describe, expect, it, vi } from "vitest";
import { declaredFonts, embedExpoAppAssets, expoRouterTransformOptions, requireFunction } from "./expo-app-assets.ts";
import {
  existsSync,
  mkdirSync,
  mkdtempSync,
  readFileSync,
  readdirSync,
  rmSync,
  symlinkSync,
  writeFileSync,
} from "node:fs";
import path from "node:path";
import { spawnSync } from "node:child_process";
import { tmpdir } from "node:os";

const expoModules = path.resolve(import.meta.dirname, "..", "..", "expo", "node_modules");
const FIRST_PROJECT = 0;
const FAILURE_EXIT_STATUS = 1;
const projects: string[] = [];
const fontsAppJson = JSON.stringify({
  expo: {
    name: "probe",
    plugins: [
      "expo-asset",
      [
        "expo-font",
        {
          android: {
            fonts: [
              "./android-only.ttf",
              { fontDefinitions: [{ path: "./android.ttf", weight: 400 }], fontFamily: "A" },
            ],
          },
          fonts: ["./fonts/Shared.ttf"],
          ios: { fonts: ["./fonts/family"] },
        },
      ],
    ],
    scheme: "probe",
    slug: "probe",
  },
});

const makeProject = (appJson: string | null): string => {
  const projectRoot = mkdtempSync(path.join(tmpdir(), "rnl-expo-app-assets-"));

  projects.push(projectRoot);
  writeFileSync(path.join(projectRoot, "package.json"), '{"name":"probe","version":"1.0.0"}');

  if (appJson !== null) {
    symlinkSync(expoModules, path.join(projectRoot, "node_modules"));
    writeFileSync(path.join(projectRoot, "app.json"), appJson);
  }

  return projectRoot;
};

const writeFont = (filePath: string): void => {
  mkdirSync(path.dirname(filePath), { recursive: true });
  writeFileSync(filePath, path.basename(filePath));
};

afterEach(() => {
  for (const projectRoot of projects.splice(FIRST_PROJECT)) {
    rmSync(projectRoot, { force: true, recursive: true });
  }
});

const runCommand = async (directory: string, args: readonly string[]): Promise<void> => {
  const previousDirectory = process.cwd();
  const previousArguments = process.argv;

  process.chdir(directory);
  process.argv = [process.execPath, "rnl-expo-assets", ...args];
  try {
    vi.resetModules();
    await import("./expo-assets-command.ts");
  } finally {
    process.argv = previousArguments;
    process.chdir(previousDirectory);
  }
};

const routerProject = (): string => {
  const projectRoot = makeProject(null);
  writeFileSync(path.join(projectRoot, "package.json"), '{"name":"probe","dependencies":{"expo-router":"*"}}');
  return projectRoot;
};

const configuredProject = (usesRouter: boolean, reactCompiler: boolean): string => {
  const projectRoot = usesRouter ? routerProject() : makeProject(null);
  const plugins = usesRouter ? [["expo-router", { root: "routes" }]] : [];
  const appJson = { expo: { experiments: { reactCompiler }, plugins } };
  const modules = path.resolve(import.meta.dirname, "../../test-harness/node_modules");
  symlinkSync(modules, path.join(projectRoot, "node_modules"));
  mkdirSync(path.join(projectRoot, "src/app"), { recursive: true });
  writeFileSync(path.join(projectRoot, "app.json"), JSON.stringify(appJson));
  return projectRoot;
};

describe("expoRouterTransformOptions", () => {
  it.each([
    { options: {}, reactCompiler: false, usesRouter: false },
    { options: { reactCompiler: "true" }, reactCompiler: true, usesRouter: false },
    { options: { routerRoot: "routes" }, reactCompiler: false, usesRouter: true },
    { options: { reactCompiler: "true", routerRoot: "routes" }, reactCompiler: true, usesRouter: true },
  ])("reads the app config, router $usesRouter, compiler $reactCompiler", ({ options, reactCompiler, usesRouter }) => {
    expect(expoRouterTransformOptions(configuredProject(usesRouter, reactCompiler))).toStrictEqual(options);
  });

  it("does not resolve Expo for a non-Expo app", () => {
    expect(expoRouterTransformOptions(makeProject(null))).toBeUndefined();
  });

  it.each([null, "module.exports = {};", "exports.getRouterDirectoryModuleIdWithManifest = () => null;"])(
    "reports an incompatible Expo CLI when the router module contains %s",
    (source) => {
      const projectRoot = routerProject();
      const expo = path.join(projectRoot, "node_modules/expo");
      const cli = path.join(expo, "node_modules/@expo/cli/build/src/start/server/metro");
      mkdirSync(cli, { recursive: true });
      writeFileSync(path.join(expo, "package.json"), '{"version":"59.0.0"}');
      writeFileSync(path.join(expo, "config.js"), "exports.getConfig = () => ({exp: {}});");
      if (source !== null) {
        writeFileSync(path.join(cli, "router.js"), source);
      }

      expect(() => expoRouterTransformOptions(projectRoot)).toThrow(
        /59\.0\.0.*customTransformOptions\.routerRoot.*Metro\.runBuild.*bundle-linux\.mts/u,
      );
    },
  );
});

describe("rnl-expo-assets", () => {
  it.each([false, true])("embeds config and fonts with explicit paths: %s", async (explicit) => {
    const projectRoot = makeProject('{"expo":{"name":"probe","slug":"probe","scheme":"probe"}}');
    const workingDirectory = explicit ? makeProject(null) : projectRoot;
    const destination = path.join(workingDirectory, explicit ? "custom" : "build/assets");

    writeFont(path.join(projectRoot, "assets", "fonts", "Own.ttf"));
    await runCommand(workingDirectory, explicit ? ["--project-root", projectRoot, "--assets", "custom"] : []);

    const config = readFileSync(path.join(destination, "app.config"), "utf8");
    expect(JSON.parse(config)).toMatchObject({ scheme: "probe" });
    expect(readdirSync(path.join(destination, "fonts"))).toStrictEqual(["Own.ttf"]);
  });

  it("exits non-zero with upstream's error for an invalid config", () => {
    const result = spawnSync(process.execPath, [path.join(import.meta.dirname, "expo-assets-command.ts")], {
      cwd: makeProject('{"expo": '),
      encoding: "utf8",
    });

    expect(result.status).toBe(FAILURE_EXIT_STATUS);
    expect(result.stderr).toContain("JsonFileError: Error parsing JSON");
  });
});

describe("embedExpoAppAssets, the app config and fonts", () => {
  it("writes upstream's app config and copies expo-font's iOS fonts and assets/fonts, from a relative root", async () => {
    const projectRoot = makeProject(fontsAppJson);
    const assetsDirectory = path.join(projectRoot, "build", "assets");

    for (const font of ["fonts/Shared.ttf", "fonts/family/Face-Bold.otf", "fonts/family/LICENSE.txt"]) {
      writeFont(path.join(projectRoot, font));
    }

    for (const font of ["Own.woff2", "README.md"]) {
      writeFont(path.join(projectRoot, "assets", "fonts", font));
    }

    await embedExpoAppAssets(path.relative(process.cwd(), projectRoot), assetsDirectory);

    const appConfig = readFileSync(path.join(assetsDirectory, "app.config"), "utf8");

    expect(JSON.parse(appConfig)).toMatchObject({
      name: "probe",
      scheme: "probe",
    });
    expect(readdirSync(path.join(assetsDirectory, "fonts")).toSorted()).toStrictEqual([
      "Face-Bold.otf",
      "Own.woff2",
      "Shared.ttf",
    ]);
  });

  it("writes the app config and no fonts for an app that declares none, clearing an earlier build's", async () => {
    const projectRoot = makeProject('{"expo":{"name":"probe","slug":"probe"}}');
    const assetsDirectory = path.join(projectRoot, "assets-out");

    writeFont(path.join(assetsDirectory, "fonts", "Stale.ttf"));

    await embedExpoAppAssets(projectRoot, assetsDirectory);

    expect(existsSync(path.join(assetsDirectory, "app.config"))).toBe(true);
    expect(existsSync(path.join(assetsDirectory, "fonts"))).toBe(false);
  });

  it("fails with upstream's message when the app config does not evaluate", async () => {
    const projectRoot = makeProject('{"expo": ');

    await expect(embedExpoAppAssets(projectRoot, path.join(projectRoot, "assets-out"))).rejects.toThrow(
      /expo-constants could not evaluate the app config of .*JsonFileError: Error parsing JSON/su,
    );
  });
});

describe("embedExpoAppAssets, where expo-constants comes from", () => {
  it("finds expo-constants through expo's own dependencies, as a pnpm app that lists only expo installs it", async () => {
    const projectRoot = makeProject(null);

    mkdirSync(path.join(projectRoot, "node_modules"));
    symlinkSync(path.join(expoModules, "expo"), path.join(projectRoot, "node_modules", "expo"));
    writeFileSync(path.join(projectRoot, "app.json"), '{"expo":{"name":"probe","slug":"probe"}}');
    writeFont(path.join(projectRoot, "assets", "fonts", "Own.ttf"));

    await embedExpoAppAssets(projectRoot, path.join(projectRoot, "build"));

    expect(existsSync(path.join(projectRoot, "build", "app.config"))).toBe(true);
    expect(readdirSync(path.join(projectRoot, "build", "fonts"))).toStrictEqual(["Own.ttf"]);
  });

  it("writes nothing for a project without expo", async () => {
    const projectRoot = makeProject(null);
    const assetsDirectory = path.join(projectRoot, "assets-out");

    await embedExpoAppAssets(projectRoot, assetsDirectory);

    expect(existsSync(assetsDirectory)).toBe(false);
  });

  it("fails when expo's own expo-constants is missing", async () => {
    const projectRoot = makeProject(null);

    mkdirSync(path.join(projectRoot, "node_modules", "expo"), { recursive: true });
    writeFileSync(path.join(projectRoot, "node_modules", "expo", "package.json"), '{"name":"expo"}');

    await expect(embedExpoAppAssets(projectRoot, path.join(projectRoot, "build"))).rejects.toThrow(
      "has no expo-constants installed",
    );
  });
});

describe("embedExpoAppAssets, the assets directory", () => {
  it("writes a relative assets directory against the working directory, not the project root", async () => {
    const projectRoot = makeProject('{"expo":{"name":"probe","slug":"probe"}}');
    const workingDirectory = makeProject(null);
    const previousDirectory = process.cwd();

    process.chdir(workingDirectory);

    try {
      await embedExpoAppAssets(projectRoot, "out");
    } finally {
      process.chdir(previousDirectory);
    }

    expect(existsSync(path.join(workingDirectory, "out", "app.config"))).toBe(true);
  });

  it("refuses to write into the project's own assets, whose fonts it would wipe", async () => {
    const projectRoot = makeProject('{"expo":{"name":"probe","slug":"probe"}}');
    const ownFont = path.join(projectRoot, "assets", "fonts", "Own.ttf");

    writeFont(ownFont);

    await expect(embedExpoAppAssets(projectRoot, path.join(projectRoot, "assets"))).rejects.toThrow(
      "is the project's own assets directory",
    );
    expect(existsSync(ownFont)).toBe(true);
    expect(existsSync(path.join(projectRoot, "assets", "app.config"))).toBe(false);
  });
});

describe("declaredFonts", () => {
  it.each([
    [null],
    [{}],
    [{ plugins: "expo-font" }],
    [{ plugins: ["expo-font"] }],
    [{ plugins: [["expo-font", ["./a.ttf"]]] }],
    [{ plugins: [["expo-font", { ios: ["./a.ttf"] }]] }],
  ])("finds no font in %j", (appConfig) => {
    expect(declaredFonts(appConfig)).toStrictEqual([]);
  });
});

describe("requireFunction", () => {
  it("refuses a module whose export is not a function", () => {
    const projectRoot = makeProject(null);
    const modulePath = path.join(projectRoot, "number.json");

    writeFileSync(modulePath, "1");

    expect(() => requireFunction(modulePath, "resolveFontPaths")).toThrow(`${modulePath} exports no function`);
    expect(() => requireFunction(path.join(projectRoot, "package.json"), "name")).toThrow("exports no function name");
  });
});
