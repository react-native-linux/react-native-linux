import { harnessMetroConfig, repositoryRoot } from "./metro-config.ts";
import Metro from "metro";
import { createRequire } from "node:module";
import { existsSync } from "node:fs";
import { expoRouterTransformOptions } from "@react-native-linux/cli/expo-app-assets.ts";
import { linuxResolverConfig } from "@react-native-linux/cli/linux-resolver-config.ts";
import path from "node:path";
import { withLinuxWorklets } from "@react-native-linux/cli/metro-config.ts";
import { writeBundleAssets } from "@react-native-linux/cli/bundle-assets.ts";

const COMMAND_ARGUMENTS_START = 2;
const RELEASE_FLAG = "--release";
const commandArguments = process.argv.slice(COMMAND_ARGUMENTS_START);
// The entry defaults to the harness app; an e2e scenario names its own React application entry instead.
const [outputPath = path.join(repositoryRoot, "build", "test-harness", "index.linux.bundle.js"), source = "index.ts"] =
  commandArguments.filter((argument) => argument !== RELEASE_FLAG);

const entry = path.resolve(harnessMetroConfig.projectRoot, source);
const cwd = path.dirname(entry);
const config = existsSync(path.join(cwd, "metro.config.cjs"))
  ? Metro.mergeConfig(await Metro.loadConfig({ cwd }), {
      resolver: linuxResolverConfig(harnessMetroConfig.projectRoot),
    })
  : await Metro.loadConfig({}, harnessMetroConfig);
const customTransformOptions = expoRouterTransformOptions(config.projectRoot);

if (path.basename(cwd) === "worklets-bundle-mode") {
  config.projectRoot = cwd;
  config.cacheStores = [];
  createRequire(import.meta.url)("react-native-worklets/bundleMode").getBundleModeMetroConfig(config);
  if (typeof config.resolver.resolveRequest === "function") {
    config.resolver.resolveRequest = withLinuxWorklets(config.resolver.resolveRequest);
  }
}

const { assets = [] } = await Metro.runBuild(config, {
  assets: true,
  customTransformOptions,
  dev: false,
  entry,
  // #82: `--release` is the production bundle a shipped app runs, minified as `react-native bundle --dev false` is.
  minify: commandArguments.includes(RELEASE_FLAG),
  out: outputPath,
  platform: "linux",
});

writeBundleAssets(assets, path.dirname(outputPath));
