import { assert, expect, it } from "vitest";
import Metro from "metro";
import { getDefaultConfig } from "@react-native/metro-config";
import { linuxResolverConfig } from "@react-native-linux/cli/linux-resolver-config.ts";
import path from "node:path";

const projectRoot = path.join(import.meta.dirname, "..");

it("bundles both public imports and resolves Expo Router's navigator to its JS view on Linux", async () => {
  const config = Metro.mergeConfig(getDefaultConfig(projectRoot), {
    maxWorkers: 2,
    resolver: linuxResolverConfig(projectRoot),
    watchFolders: [path.resolve(projectRoot, "../..")],
  });
  const graph = await Metro.buildGraph(config, { entries: ["test-bundles/expo-router.tsx"], platform: "linux" });
  const screens = [...graph.dependencies.keys()].filter((file) => file.endsWith("/react-native-screens/src/index.tsx"));
  const navigator = [...graph.dependencies.values()].find((module) =>
    module.path.endsWith("/expo-router/build/react-navigation/native-stack/navigators/createNativeStackNavigator.js"),
  );

  expect(screens).toHaveLength(1);
  assert.isDefined(navigator);
  expect([...navigator.dependencies.values()]).toContainEqual(
    expect.objectContaining({ absolutePath: path.resolve(navigator.path, "../../views/NativeStackView.js") }),
  );
}, 30_000);
