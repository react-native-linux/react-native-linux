import Metro from "metro";
import { expoRouterTransformOptions } from "@react-native-linux/cli/expo-app-assets.ts";
import { mkdirSync } from "node:fs";
import { writeBundleAssets } from "@react-native-linux/cli/bundle-assets.ts";
import { writeHermesBundle } from "@react-native-linux/cli/hermes-bundle.ts";

const bundlePath = "sourcemaps/index.linux.packager.js";

mkdirSync("sourcemaps", { recursive: true });
const config = await Metro.loadConfig();
const { assets = [] } = await Metro.runBuild(config, {
  assets: true,
  customTransformOptions: expoRouterTransformOptions(config.projectRoot),
  entry: "index.tsx",
  out: bundlePath,
  platform: "linux",
  sourceMap: true,
  sourceMapOut: `${bundlePath}.map`,
  sourceMapUrl: "index.linux.bundle.js.map",
});

writeHermesBundle({ bundlePath, outputPath: "build/index.linux.bundle.js", projectRoot: config.projectRoot });

writeBundleAssets(assets, "build");
