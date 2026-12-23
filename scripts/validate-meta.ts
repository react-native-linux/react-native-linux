import { fileURLToPath } from "node:url";
import path from "node:path";
import { readdirSync } from "node:fs";
import { spawnSync } from "node:child_process";

type CheckOutcome = "failed" | "passed" | "skipped";

interface CheckResult {
  readonly outcome: CheckOutcome;
  readonly toolName: string;
}

interface MetaCheck {
  readonly binaryName: string;
  readonly buildArguments: (shellScriptPaths: readonly string[]) => readonly string[] | null;
  readonly toolName: string;
}

const NO_SHELL_SCRIPTS_FOUND_LENGTH = 0;
const SUCCESSFUL_EXIT_STATUS = 0;
const FAILURE_EXIT_STATUS = 1;

/*
 * The build and third_party trees hold generated and vendored sources — FetchContent dependencies and the
 * vendored React Native — whose shell scripts are not ours to lint and which exist only once something has
 * been built, so without them `bun run validate` passes on a fresh checkout and fails on a working one.
 */
const excludedDirectoryNames = new Set(["node_modules", ".git", "coverage", "build", "third_party"]);
/** Vendored upstream trees (`bun run upstream`): their shell scripts are upstream's, as `_typos.toml` already treats them. */
const vendoredUpstreamPattern = /^packages\/[^/]+\/upstream$/u;

const findShellScriptPaths = (directoryPath: string, rootPath: string): string[] => {
  const shellScriptPaths: string[] = [];

  for (const directoryEntry of readdirSync(directoryPath, { withFileTypes: true })) {
    const entryPath = path.join(directoryPath, directoryEntry.name);
    const isExcludedDirectory =
      directoryEntry.isDirectory() &&
      (excludedDirectoryNames.has(directoryEntry.name) ||
        vendoredUpstreamPattern.test(path.relative(rootPath, entryPath)));

    if (directoryEntry.isDirectory() && !isExcludedDirectory) {
      shellScriptPaths.push(...findShellScriptPaths(entryPath, rootPath));
    } else if (directoryEntry.isFile() && path.extname(directoryEntry.name) === ".sh") {
      shellScriptPaths.push(entryPath);
    }
  }

  return shellScriptPaths;
};

const isBinaryOnPath = (binaryName: string): boolean => {
  const versionCheck = spawnSync(binaryName, ["--version"], { stdio: "ignore" });

  return !versionCheck.error && versionCheck.status === SUCCESSFUL_EXIT_STATUS;
};

const buildSkippedResult = (toolName: string, reason: string): CheckResult => {
  process.stdout.write(`skipping ${toolName}: ${reason}\n`);
  return { outcome: "skipped", toolName };
};

const runMetaCheck = (
  metaCheck: MetaCheck,
  shellScriptPaths: readonly string[],
  repositoryRootPath: string,
): CheckResult => {
  if (!isBinaryOnPath(metaCheck.binaryName)) {
    return buildSkippedResult(metaCheck.toolName, `"${metaCheck.binaryName}" was not found on PATH`);
  }

  const checkArguments = metaCheck.buildArguments(shellScriptPaths);
  if (checkArguments === null) {
    return buildSkippedResult(metaCheck.toolName, "no shell scripts found");
  }

  process.stdout.write(`running ${metaCheck.toolName}\n`);
  const checkRun = spawnSync(metaCheck.binaryName, [...checkArguments], {
    cwd: repositoryRootPath,
    stdio: "inherit",
  });

  return { outcome: checkRun.status === SUCCESSFUL_EXIT_STATUS ? "passed" : "failed", toolName: metaCheck.toolName };
};

const metaChecks: readonly MetaCheck[] = [
  {
    binaryName: "actionlint",
    buildArguments: () => [],
    toolName: "actionlint",
  },
  {
    binaryName: "shellcheck",
    buildArguments: (shellScriptPaths) =>
      shellScriptPaths.length > NO_SHELL_SCRIPTS_FOUND_LENGTH ? shellScriptPaths : null,
    toolName: "shellcheck",
  },
  {
    binaryName: "shfmt",
    buildArguments: (shellScriptPaths) =>
      shellScriptPaths.length > NO_SHELL_SCRIPTS_FOUND_LENGTH ? ["-d", ...shellScriptPaths] : null,
    toolName: "shfmt",
  },
  {
    binaryName: "typos",
    buildArguments: () => ["."],
    toolName: "typos",
  },
  {
    binaryName: "gitleaks",
    /**
     * Scans HEAD's history only. Without --log-opts gitleaks runs `git log --all`, and CI's full-depth checkout
     * fetches every branch, so one unmerged branch's finding would fail every other branch's run.
     */
    buildArguments: () => ["detect", "--source", ".", "--no-banner", "--redact", "--log-opts=--full-history HEAD"],
    toolName: "gitleaks",
  },
];

const repositoryRootPath = fileURLToPath(new URL("..", import.meta.url));
const shellScriptPaths = findShellScriptPaths(repositoryRootPath, repositoryRootPath);
const checkResults = metaChecks.map((metaCheck) => runMetaCheck(metaCheck, shellScriptPaths, repositoryRootPath));

for (const checkResult of checkResults) {
  process.stdout.write(`${checkResult.toolName}: ${checkResult.outcome}\n`);
}

const hasFailedCheck = checkResults.some((checkResult) => checkResult.outcome === "failed");
process.exitCode = hasFailedCheck ? FAILURE_EXIT_STATUS : SUCCESSFUL_EXIT_STATUS;
