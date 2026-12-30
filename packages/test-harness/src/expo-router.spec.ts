import { assert, expect, it } from "vitest";
import Metro from "metro";
import type { ReadOnlyGraph } from "metro";
import { expoRouterTransformOptions } from "@react-native-linux/cli/expo-app-assets.ts";
import { linuxResolverConfig } from "@react-native-linux/cli/linux-resolver-config.ts";
import path from "node:path";

const harnessRoot = path.dirname(import.meta.dirname);
const projectRoot = path.join(harnessRoot, "test-bundles/expo-router");
const SINGLE_SCREENS_COPY = 1;
const METRO_TIMEOUT_MS = 30_000;

it(
  "bundles the layout, Home and JavaScript stack through expo-router/entry from src/app",
  async () => {
    const config = await Metro.loadConfig({ cwd: projectRoot, maxWorkers: 2 });
    let modules: ReadOnlyGraph["dependencies"] = new Map();
    const { code } = await Metro.runBuild(
      Metro.mergeConfig(config, {
        resolver: linuxResolverConfig(harnessRoot),
        serializer: {
          experimentalSerializerHook: (graph) => {
            modules = graph.dependencies;
          },
        },
      }),
      {
        customTransformOptions: expoRouterTransformOptions(config.projectRoot),
        dev: true,
        entry: path.join(projectRoot, "index.tsx"),
        minify: false,
        platform: "linux",
      },
    );

    expect(
      ["_layout.tsx", "(tabs)/index.tsx"].filter((file) => !modules.has(path.join(projectRoot, "src/app", file))),
    ).toStrictEqual([]);
    expect(code.includes("router: messages")).toBe(true);

    const screens = [...modules.keys()].filter((file) => file.endsWith("/react-native-screens/src/index.tsx"));
    const navigator = [...modules.values()].find((module) =>
      module.path.endsWith("/expo-router/build/react-navigation/native-stack/navigators/createNativeStackNavigator.js"),
    );

    expect(screens).toHaveLength(SINGLE_SCREENS_COPY);
    assert.isDefined(navigator);
    expect([...navigator.dependencies.values()]).toContainEqual(
      expect.objectContaining({ absolutePath: path.resolve(navigator.path, "../../views/NativeStackView.js") }),
    );
  },
  METRO_TIMEOUT_MS,
);
