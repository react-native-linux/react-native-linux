import { copyFileSync, existsSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { execFileSync } from "node:child_process";
import path from "node:path";

const publishedManifest = (manifest: string): string => {
  const fields: unknown = JSON.parse(manifest);

  if (typeof fields !== "object" || fields === null || !("publishConfig" in fields)) {
    return manifest;
  }

  const { publishConfig, ...rest } = fields;

  return JSON.stringify(Object.assign(rest, publishConfig));
};

/** Copies the repository's license beside a package that has none; answers the files to remove again. */
const addLicense = (packageDirectory: string, licensePath: string): readonly string[] => {
  const packageLicensePath = path.join(packageDirectory, "LICENSE");

  if (existsSync(packageLicensePath)) {
    return [];
  }

  copyFileSync(licensePath, packageLicensePath);

  return [packageLicensePath];
};

/**
 * `bun pm pack` ignores `publishConfig` and leaves the repository's license out of a workspace package, so both are put
 * in place for the pack and taken back after it.
 */
const packPackage = (packageDirectory: string, licensePath: string, destination: string): void => {
  const manifestPath = path.join(packageDirectory, "package.json");
  const manifest = readFileSync(manifestPath, "utf8");
  const addedFiles = addLicense(packageDirectory, licensePath);

  try {
    writeFileSync(manifestPath, publishedManifest(manifest));
    execFileSync("bun", ["pm", "pack", "--destination", destination], { cwd: packageDirectory, stdio: "inherit" });
  } finally {
    writeFileSync(manifestPath, manifest);

    for (const addedFile of addedFiles) {
      rmSync(addedFile);
    }
  }
};

export { packPackage };
