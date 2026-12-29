# @react-native-linux/template

Complete the [Linux setup and vendoring steps](../../README.md#build-prerequisites) first. Use pnpm in the
generated application (CI uses 11.25.0). Build on the distribution where the app will run. The window
binary links system libraries from that distribution.

From the repository root, build and [pack the CLI and core](../cli/README.md#packing-for-an-application-626).

```sh
cmake --preset release
cmake --build --preset release --target rnl_window
bun run pack:local
```

In a directory outside the checkout, replace `/path/to/react-native-linux` with the absolute checkout path.

```sh
npx @react-native-community/cli@20.2.0 init MyApp --template file:///path/to/react-native-linux/packages/template --skip-install
cd MyApp
pnpm add -D /path/to/react-native-linux/build/pack/react-native-linux-cli-0.0.0.tgz \
  /path/to/react-native-linux/build/pack/react-native-linux-core-0.0.0.tgz
pnpm linux
```

Edit `app.tsx` to change the welcome screen, then rerun `pnpm linux`.
Metro bundles `index.tsx` for Linux and `rnl_window --module` selects the `AppRegistry` key renamed during init.
Without `--module` the binary runs `main`, the key Expo's `registerRootComponent` registers.

`pnpm bundle:linux` writes `build/index.linux.bundle.js` and the images referenced by `require()` under
`build/assets`. It then runs [`rnl-expo-assets`](../cli/README.md#an-expo-apps-config-and-fonts-696) for Expo
config and fonts. Keep `build/assets/app.config` and `build/assets/fonts/` free for that step.
Run `pnpm pack` after bundling to ship the bundle and its assets together.

Worklets work out of the box: `react-native-worklets` is a dependency, at the version core compiles its native
runtime from, and its Babel plugin runs last in `.babelrc`, as worklets requires. A function with the `'worklet'`
directive runs on the UI runtime through `scheduleOnUI`; the harness's `worklets-round-trip` e2e scenario proves it
with this same Babel configuration.

From the repository root, `bun run test:fresh-project` packs the release build, adds a test image to a fresh app,
and renders its [packed bundle](../core/goldens/fresh-project.png) under Weston with lavapipe. CI uses
`bun run test:fresh-project build/dev` and runs the [golden comparison](../core/goldens/fresh-project.spec.ts) separately.
The `--update` flag replaces the golden. Review the image before committing it.
