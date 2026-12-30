import Metro from "metro";
import { expoRouterTransformOptions } from "@react-native-linux/cli/expo-app-assets.ts";
import { mkdirSync } from "node:fs";
import { writeBundleAssets } from "@react-native-linux/cli/bundle-assets.ts";

mkdirSync("build", { recursive: true });
const config = await Metro.loadConfig();
const { assets = [] } = await Metro.runBuild(config, {
  assets: true,
  customTransformOptions: expoRouterTransformOptions(config.projectRoot),
  entry: "index.tsx",
  out: "build/index.linux.bundle.js",
  platform: "linux",
});

writeBundleAssets(assets, "build");
