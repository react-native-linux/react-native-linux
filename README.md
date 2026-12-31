[![russia must lose. Ukraine must win. Donate.](https://vitaliiyehorov.dev/ukraine/banner.svg)](https://savelife.in.ua/en/donate-en/)

# react-native-linux

React Native for desktop Linux. **Pre-alpha · source builds only · x86-64 Linux.**
The platform pins [React Native 0.88.2](package.json) and uses the New Architecture with Hermes and Fabric.
Skia draws the window directly on Wayland.

[Run the sample](#run-the-sample) · [Create an app](packages/template/README.md) ·
[Component coverage](docs/prop-coverage.md#summary) · [Port a library](docs/ecosystem/linux-support-contract.md) ·
[Contribute](CONTRIBUTING.md)

![View sample showing rounded corners, borders, clipping, rotation and overlapping layers](packages/core/goldens/window-view-props.png)

## Build prerequisites

Use a Wayland session on x86-64 Linux with Bun 1.5.0, Node.js 24 (as in [CI](.nvmrc)), CMake 3.28 or newer
and Ninja. Install the [core and window dependencies for your distribution](docs/cpp-toolchain.md#prerequisites).
The [doctor](docs/doctor.md) checks a subset of them.

From the repository root, install the workspace and fetch the pinned sources, Skia and fonts.

```sh
bun install --frozen-lockfile
bun run doctor --core --window
bun run --filter @react-native-linux/core vendor
bun run --filter @react-native-linux/core vendor:skia
bun run --filter @react-native-linux/core vendor:fonts
```

## Run the sample

```sh
cmake --preset dev
cmake --build --preset dev --target rnl_window
./build/dev/bin/rnl_window --fabric packages/core/test-bundles/view-props.js
```

The [fixture](packages/core/test-bundles/view-props.js) creates Fabric views directly. Compare the window
with the image above, then close it to exit. If the target is missing, check CMake's warnings for disabled
[window dependencies](docs/cpp-toolchain.md#building-and-running-rnl_window).

To edit a React app, [start from the template](packages/template/README.md). It bundles with Metro and runs
against [locally packed packages](packages/cli/README.md#packing-for-an-application-626).
Build on the distribution where you plan to run it ([#357](https://github.com/react-native-linux/react-native-linux/issues/357)).

## What works

- Views, gradients, text, images, scrolling and text editing have [rendering fixtures](packages/core/goldens).
  Check [individual props](docs/prop-coverage.md#summary) for deviations and gaps.
- [Input scenarios](packages/core/e2e) exercise pointer and keyboard events. The window supports IME composition
  through `zwp_text_input_v3`. [Keyboard parity](https://github.com/react-native-linux/react-native-linux/issues/39)
  and the [AT-SPI bridge](https://github.com/react-native-linux/react-native-linux/issues/27) remain open.
- See the support notes for [Reanimated](packages/reanimated/README.md),
  [Gesture Handler](packages/gesture-handler/README.md) and [Expo modules](packages/expo/README.md).

## Architecture

This is an out-of-tree platform. Where GTK ports use GTK widgets, this renderer paints a retained Fabric
scene with Skia Ganesh and Vulkan, with a [software fallback](docs/cpp-toolchain.md#window-host).
Shopify's React Native Skia is a drawing library for use inside an app.

[UI worklets run on the frame thread](docs/adr/0003-worklets-ui-runtime-on-the-frame-thread.md).
Wayland frame callbacks throttle drawing and `wp_presentation` measures presentation when available.
Scheduling with `wp_fifo_v1` and `wp_commit_timer_v1` and validation of the 120 Hz target on hardware
are [planned work](https://github.com/react-native-linux/react-native-linux/issues/20).

[Architecture decisions](docs/adr) · [Research](docs/research) ·
[Roadmap](https://github.com/react-native-linux/react-native-linux/issues/1) ·
[Contributing](CONTRIBUTING.md) · [Security](SECURITY.md) · [MIT licence](LICENSE)
