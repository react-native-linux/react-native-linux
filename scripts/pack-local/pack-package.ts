import {
  copyFileSync,
  existsSync,
  mkdirSync,
  mkdtempSync,
  readFileSync,
  readdirSync,
  rmSync,
  writeFileSync,
} from "node:fs";
import { execFileSync } from "node:child_process";
import path from "node:path";
import { tmpdir } from "node:os";

const publishedManifest = (manifest: string): string => {
  const fields: unknown = JSON.parse(manifest);

  if (typeof fields !== "object" || fields === null || !("publishConfig" in fields)) {
    return manifest;
  }

  const { publishConfig, ...rest } = fields;

  return JSON.stringify(Object.assign(rest, publishConfig));
};

/** Applies `publishConfig` to an unpacked package and adds the repository's license when it has none. */
const completePackage = (unpackedDirectory: string, repositoryLicensePath: string): void => {
  const manifestPath = path.join(unpackedDirectory, "package.json");
  const licensePath = path.join(unpackedDirectory, "LICENSE");

  writeFileSync(manifestPath, publishedManifest(readFileSync(manifestPath, "utf8")));

  if (!existsSync(licensePath)) {
    copyFileSync(repositoryLicensePath, licensePath);
  }
};

/**
 * `bun pm pack` ignores `publishConfig` and leaves the repository's license out of a workspace package, so both are put
 * into the unpacked archive. The package itself is never touched, so an interrupted pack leaves the checkout as it was.
 */
const packPackage = (packageDirectory: string, licensePath: string, destination: string): void => {
  const scratchDirectory = mkdtempSync(path.join(tmpdir(), "rnl-pack-package-"));

  try {
    execFileSync("bun", ["pm", "pack", "--destination", scratchDirectory], { cwd: packageDirectory, stdio: "pipe" });
    mkdirSync(destination, { recursive: true });

    for (const archive of readdirSync(scratchDirectory)) {
      execFileSync("tar", ["-xzf", archive], { cwd: scratchDirectory });
      completePackage(path.join(scratchDirectory, "package"), licensePath);
      execFileSync("tar", ["-czf", path.join(destination, archive), "package"], { cwd: scratchDirectory });
    }
  } finally {
    rmSync(scratchDirectory, { force: true, recursive: true });
  }
};

export { packPackage };
