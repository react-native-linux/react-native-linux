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

### Application identity

The `launch:linux` script in `package.json` passes a development `--app-id` based on the project name, such as
`org.example.MyApp`, and `--title` set from the display name `init` substitutes (`--title` passed later overrides it).
The ID identifies the Wayland surface, routes repeat launches and selects the data directory.
Before shipping, replace it with a permanent reverse-DNS ID you control, such as `com.yourcompany.MyApp`.
Use the same ID in the package manifest. Keep `--module` aligned with the registration key in `index.tsx`.
Choose distinct IDs for projects with the same name or names like `App$One` and `App_One` that share a D-Bus name.

Older templates used `react-native-linux` for every app. To retain access to that data, keep the old launch
command or pass `--app-id 'react-native-linux'` in the one app that should keep using it.
Changing the ID selects a new directory under `$XDG_DATA_HOME` (default `~/.local/share`) and a new keyring
identity. No shared data is copied automatically.

### Bundling

`pnpm bundle:linux` writes `build/index.linux.bundle.js` and the images referenced by `require()` under
`build/assets`. It then runs [`rnl-expo-assets`](../cli/README.md#an-expo-apps-config-and-fonts-696) for Expo
config and fonts. Keep `build/assets/app.config` and `build/assets/fonts/` free for that step.
Run `pnpm pack` after bundling to ship the bundle and its assets together.

The bundle is Hermes bytecode, compiled by the `hermesc` of the app's own React Native. Where `hermes-compiler` ships
no `hermesc` (Linux on arm64), the bundle stays JavaScript and the step says so. An app made from an older template
adopts this by building its bundle as [`bundle-linux.mts`](template/bundle-linux.mts) does, with `writeHermesBundle`.

The source map is `sourcemaps/index.linux.bundle.js.map`, which is not packed. Keep it with the release, and resolve a
stack trace from a user with:

```sh
npx metro-symbolicate sourcemaps/index.linux.bundle.js.map < crash.txt
```

For Expo Router, import `expo-router/entry` in `index.tsx`, use `babel-preset-expo` and merge the Linux resolver into
`expo/metro-config`’s `getDefaultConfig(__dirname)`. Run `pnpm bundle:linux` and launch with `--module main`.
Expo picks `src/app` before `app`. To use another folder, set the `expo-router` plugin’s `root` option in your app config.

Worklets work out of the box: `react-native-worklets` is a dependency, at the version core compiles its native
runtime from, and its Babel plugin runs last in `.babelrc`, as worklets requires. A function with the `'worklet'`
directive runs on the UI runtime through `scheduleOnUI`; the harness's `worklets-round-trip` e2e scenario proves it
with this same Babel configuration.

From the repository root, `bun run test:fresh-project` runs two scaffolded apps under Weston with lavapipe
on a private session bus. It requires `dbus-daemon` and a window built with libsystemd. It checks both surface
IDs, AsyncStorage after restart, URL forwarding and a [packed image](../core/goldens/fresh-project.png). CI uses
`bun run test:fresh-project build/dev` and runs the [golden comparison](../core/goldens/fresh-project.spec.ts) separately.
The `--update` flag replaces the golden. Review the image before committing it.
