import { embedExpoAppAssets, expoRouterTransformOptions } from "@react-native-linux/cli/expo-app-assets.ts";
import Metro from "metro";
import path from "node:path";
import { readFileSync } from "node:fs";
import { withLinuxLayer } from "./t3code-metro-config.ts";
import { writeBundleAssets } from "@react-native-linux/cli/bundle-assets.ts";

const commandArgumentsStart = 2;
const [app = "", output = ""] = process.argv.slice(commandArgumentsStart);
const config = withLinuxLayer(await Metro.loadConfig({ cwd: app }), app, null);
config.cacheStores = [];
const { assets = [] } = await Metro.runBuild(config, {
  assets: true,
  customTransformOptions: { engine: "hermes", ...expoRouterTransformOptions(app) },
  dev: true,
  entry: path.join(app, "index.ts"),
  minify: false,
  out: output,
  platform: "linux",
  unstable_transformProfile: "hermes-stable",
});

const bundle = readFileSync(output, "utf8");
if (!bundle.includes('"./(tabs)/index.tsx":') || !bundle.includes('"./game.tsx":')) {
  throw new Error("Expo Router did not include the Suuudokuuu home and game routes");
}
writeBundleAssets(assets, path.dirname(output));
await embedExpoAppAssets(app, path.join(path.dirname(output), "assets"));
