import { existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { createHash } from "node:crypto";
import { execFileSync } from "node:child_process";
import path from "node:path";

const scriptDirectory = import.meta.dirname;
const repositoryRoot = path.resolve(scriptDirectory, "..");
const lockFilePath = path.join(scriptDirectory, "vendor.lock.json");
const vendorDirectory = path.join(repositoryRoot, "third_party", "react-native");
const stampFilePath = path.join(vendorDirectory, ".vendor-stamp.json");
const patchFilePaths = ["react-native-pointer-capture.patch", "react-native-animated-commit.patch"].map((name) =>
  path.join(scriptDirectory, name),
);
const hermesVersionFileRelativePath = "packages/react-native/sdks/hermes-engine/version.properties";
const hermesVersionKey = "HERMES_VERSION_NAME=";
const jsonIndentation = 2;

interface VendorLock {
  repository: string;
  sparsePaths: string[];
  tag: string;
}

const isRecord = (value: unknown): value is Record<string, unknown> =>
  typeof value === "object" && value !== null && !Array.isArray(value);

const isStringArray = (value: unknown): value is string[] =>
  Array.isArray(value) && value.every((entry) => typeof entry === "string");

const parseVendorLock = (source: string, origin: string): VendorLock => {
  const parsed: unknown = JSON.parse(source);

  if (!isRecord(parsed)) {
    throw new Error(`${origin} must contain a JSON object`);
  }

  const { repository, sparsePaths, tag } = parsed;

  if (typeof repository !== "string" || typeof tag !== "string" || !isStringArray(sparsePaths)) {
    throw new Error(`${origin} must declare string "repository", string "tag" and string[] "sparsePaths"`);
  }

  return { repository, sparsePaths, tag };
};

const report = (message: string): void => {
  process.stdout.write(`${message}\n`);
};

const runGit = (args: readonly string[], workingDirectory: string): void => {
  execFileSync("git", args, { cwd: workingDirectory, stdio: "inherit" });
};

const createStamp = (lock: VendorLock): string => {
  const patchHash = createHash("sha256");

  for (const patchFilePath of patchFilePaths) {
    patchHash.update(readFileSync(patchFilePath));
  }

  const patch = patchHash.digest("hex");

  return `${JSON.stringify({ ...lock, patch }, null, jsonIndentation)}\n`;
};

const matchesStamp = (lock: VendorLock): boolean =>
  existsSync(stampFilePath) && readFileSync(stampFilePath, "utf8") === createStamp(lock);

const readHermesVersion = (): string => {
  const versionFilePath = path.join(vendorDirectory, hermesVersionFileRelativePath);
  const line = readFileSync(versionFilePath, "utf8")
    .split("\n")
    .find((entry) => entry.startsWith(hermesVersionKey));

  if (typeof line !== "string") {
    throw new TypeError(`${versionFilePath} does not declare ${hermesVersionKey}`);
  }

  return line.slice(hermesVersionKey.length).trim();
};

const vendor = (lock: VendorLock): void => {
  rmSync(vendorDirectory, { force: true, recursive: true });
  mkdirSync(path.dirname(vendorDirectory), { recursive: true });

  report(`Cloning ${lock.repository} at ${lock.tag} into third_party/react-native`);
  runGit(
    ["clone", "--filter=blob:none", "--sparse", "--depth", "1", "--branch", lock.tag, lock.repository, vendorDirectory],
    repositoryRoot,
  );
  runGit(["sparse-checkout", "set", "--cone", ...lock.sparsePaths], vendorDirectory);
  runGit(["apply", ...patchFilePaths], vendorDirectory);

  writeFileSync(stampFilePath, createStamp(lock));

  for (const sparsePath of lock.sparsePaths) {
    report(`  vendored ${sparsePath}`);
  }
};

const main = (): void => {
  const lock = parseVendorLock(readFileSync(lockFilePath, "utf8"), lockFilePath);

  if (matchesStamp(lock)) {
    report(`third_party/react-native is already vendored at ${lock.tag}; nothing to do`);
  } else {
    vendor(lock);
  }

  report(`React Native tag: ${lock.tag}`);
  report(`Hermes version:   ${readHermesVersion()}`);
};

main();
