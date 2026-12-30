import { env, execPath } from "node:process";
import { execFileSync } from "node:child_process";
import { overlayPackageDirectories } from "./e2e/t3code.ts";
import { packPackage } from "./pack-local/pack-package.ts";
import { packageAliases } from "@react-native-linux/cli/package-aliases.ts";
import path from "node:path";
import { readdirSync } from "node:fs";

const revision = "0784f99a5c94a50b52818db68f511dc381edd2d1";
const root = path.resolve(import.meta.dirname, "..");

const packOverlays = (scratch: string): string[] => {
  const overlays = path.join(scratch, "overlays");
  for (const directory of overlayPackageDirectories(packageAliases, root)) {
    packPackage(directory, path.join(root, "LICENSE"), overlays);
  }
  return readdirSync(overlays).map((name) => path.join(overlays, name));
};

const run = (cwd: string, command: string, ...args: string[]): void => {
  execFileSync(command, args, { cwd, stdio: "inherit" });
};

const buildGame = (scratch: string, bundle: string): void => {
  const checkout = path.join(scratch, "checkout");
  const app = path.join(checkout, "apps", "game-app");
  run(scratch, "git", "init", "--quiet", checkout);
  run(checkout, "git", "fetch", "--depth=1", "https://github.com/vitalyiegorov/suuudokuuu.git", revision);
  run(checkout, "git", "checkout", "--detach", revision);
  run(checkout, "bun", "install", "--frozen-lockfile", "--ignore-scripts");

  run(app, "bun", "add", "--ignore-scripts", ...packOverlays(scratch));
  const bundler = path.join(root, "packages", "test-harness", "scripts", "suuudokuuu-bundle.ts");
  execFileSync(execPath, [bundler, app, bundle], {
    cwd: app,
    env: { ...env, NODE_ENV: "development" },
    stdio: "inherit",
  });
};

export { buildGame };
