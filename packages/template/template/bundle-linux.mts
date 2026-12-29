import Metro from "metro";
import { mkdirSync } from "node:fs";
import { writeBundleAssets } from "@react-native-linux/cli/bundle-assets.ts";

mkdirSync("build", { recursive: true });
const { assets = [] } = await Metro.runBuild(await Metro.loadConfig(), {
  assets: true,
  entry: "index.tsx",
  out: "build/index.linux.bundle.js",
  platform: "linux",
});

writeBundleAssets(assets, "build");
