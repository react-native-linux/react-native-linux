import { afterEach, beforeEach, describe, expect, it } from "vitest";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { execFileSync } from "node:child_process";
import { packPackage } from "./pack-package.ts";
import path from "node:path";
import { tmpdir } from "node:os";

let workspace = "";
let packageDirectory = "";

const write = (name: string, content: string): void => {
  writeFileSync(path.join(packageDirectory, name), content);
};

const readPacked = (entry: string): string =>
  execFileSync("tar", ["-xzOf", path.join(workspace, "pack", "fixture-1.0.0.tgz"), `package/${entry}`], {
    encoding: "utf8",
  });

const pack = (): void => {
  packPackage(packageDirectory, path.join(workspace, "LICENSE"), path.join(workspace, "pack"));
};

beforeEach(() => {
  workspace = mkdtempSync(path.join(tmpdir(), "rnl-pack-"));
  packageDirectory = path.join(workspace, "package");
  mkdirSync(packageDirectory);
  writeFileSync(path.join(workspace, "LICENSE"), "repository license");
});

afterEach(() => {
  rmSync(workspace, { force: true, recursive: true });
});

describe("packPackage", () => {
  it("applies publishConfig, ships the repository license and leaves the package as it was", () => {
    const manifest = JSON.stringify({
      exports: "./src.ts",
      name: "fixture",
      publishConfig: { exports: "./dist.js" },
      version: "1.0.0",
    });

    write("package.json", manifest);
    pack();

    expect(JSON.parse(readPacked("package.json"))).toStrictEqual({
      exports: "./dist.js",
      name: "fixture",
      version: "1.0.0",
    });
    expect(readPacked("LICENSE")).toBe("repository license");
    expect(readFileSync(path.join(packageDirectory, "package.json"), "utf8")).toBe(manifest);
    expect(existsSync(path.join(packageDirectory, "LICENSE"))).toBe(false);
  });

  it("keeps a package's own license and a manifest without publishConfig", () => {
    write("package.json", JSON.stringify({ name: "fixture", version: "1.0.0" }));
    write("LICENSE", "own license");
    pack();

    expect(readPacked("LICENSE")).toBe("own license");
    expect(readFileSync(path.join(packageDirectory, "LICENSE"), "utf8")).toBe("own license");
  });
});
