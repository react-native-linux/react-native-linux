import Metro from "metro";
import { expoRouterTransformOptions } from "@react-native-linux/cli/expo-app-assets.ts";
import path from "node:path";
import { withLinuxLayer } from "./t3code-metro-config.ts";
import { writeBundleAssets } from "@react-native-linux/cli/bundle-assets.ts";

/*
 * A flagship's own development bundle for platform linux: `node flagship-bundle.ts <app> <output> <flagship>`. The
 * application's Metro config is loaded from its checkout as `expo start` loads it, then the flagship's fixture runs
 * the result, with the bundle's images beside it as `react-native bundle --assets-dest` writes them (#808). It is a
 * development bundle because T3 Code pairs from a link only when `__DEV__` is set.
 */
const COMMAND_ARGUMENTS_START = 2;
const [app = "", outputPath = "", flagship = ""] = process.argv.slice(COMMAND_ARGUMENTS_START);
const loaded = await Metro.loadConfig({ cwd: app });
// T3 Code takes its desktop profile. Suuudokuuu runs every package as published.
const config = flagship === "t3code" ? withLinuxLayer(loaded, app) : withLinuxLayer(loaded, app, null);

const { assets = [] } = await Metro.runBuild(config, {
  assets: true,
  // Expo picks the Hermes transform profile per platform, and names no profile for one it does not know.
  customTransformOptions: { engine: "hermes", ...expoRouterTransformOptions(app) },
  dev: true,
  entry: path.join(app, "index.ts"),
  minify: false,
  out: outputPath,
  platform: "linux",
  unstable_transformProfile: "hermes-stable",
});

writeBundleAssets(assets, path.dirname(outputPath));
