# Port a library to Linux

Start with the library's shared C++ code. Keep platform-specific includes and types behind explicit branches,
and document what another platform must supply. See [ADR-0002](../adr/0002-cpp-first-compatibility-layer-and-fork-and-overlay-packages.md)
for the design and the [overlay guide](package-template.md) if you need to carry patches against an upstream tag.

## What the build supports

- **C++ TurboModules.** The [discovery rules](../../packages/cli/src/linux-autolinking.ts) prefer an explicit
  `platforms.linux` build. An application can opt out with `platforms.linux: null` in its config. For a library
  without Linux settings, discovery can reuse Android's `cxxModuleCMakeListsPath`. It checks for nonportable
  includes such as JNI and Apple frameworks. A successful build and a call from JavaScript still need testing.
- **Fabric components.** Keep shared descriptors, shadow nodes and props in
  `common/cpp/react/renderer/components/<codegenConfig.name>/`. A registered layout-only component with
  `ViewProps` can mount as a View, as in the [safe area scenario](../../packages/test-harness/e2e/safe-area-provider.json).
- **Expo modules.** Check [per-module support and limitations](../../packages/expo/README.md).

## Try a C++ module

After [workspace setup](../../README.md#build-prerequisites), run this from the repository root.
It uses the [C++ library fixture](../../packages/cli/test-fixtures/cpp-library) and the relevant fields
from the community CLI's `react-native config` output. For your own app, pass its config JSON instead.

```sh
mkdir -p build/autolinking
library="$PWD/packages/cli/test-fixtures/cpp-library"
cat > build/autolinking/config.json <<EOF
{
  "root": "$PWD/build/autolink-app",
  "dependencies": {
    "react-native-cpp-library": {
      "root": "$library",
      "platforms": {
        "android": {
          "cxxModuleCMakeListsModuleName": "react-native-cpp-library",
          "cxxModuleCMakeListsPath": "$library/android/CMakeLists.txt",
          "cxxModuleHeaderName": "CppLibraryImpl"
        }
      }
    }
  }
}
EOF
node scripts/autolink.ts build/autolinking/config.json build/autolinking
cmake --preset dev -DRNL_AUTOLINKING_CMAKE="$PWD/build/autolinking/rnl_autolinking.cmake"
cmake --build --preset dev --target hello_react
./build/dev/bin/hello_react packages/core/test-bundles/autolinking.js
```

Look for `linked by the cxx-fallback rule` and `CppLibrary.multiply(3, 4) = 12`.
With [autolinking configured](../cpp-toolchain.md#autolinking-146-147-149), the fixture links `jsi`,
`reactnative` and `react_codegen_CppLibrarySpec`. The last name comes from `codegenConfig.name`.
Build `rnl_window` with the same configuration to use the module in a window. Installing a JavaScript
dependency alone cannot add native code to a packed binary.

## Pending work

| Capability | Status |
| --- | --- |
| Custom component painting | A general extension point is [pending](https://github.com/react-native-linux/react-native-linux/issues/151). |
| Nitro | Discovery classifies `nitro.json`. [Runtime support](https://github.com/react-native-linux/react-native-linux/issues/152) and [native registration](https://github.com/react-native-linux/react-native-linux/issues/153) are pending. |
| Binary compatibility | [Prebuilt core binaries and an ABI contract](https://github.com/react-native-linux/react-native-linux/issues/89) are pending. Build against the pinned sources. |
| Standalone tests | The [external conformance kit](https://github.com/react-native-linux/react-native-linux/issues/157) is pending. Use the [in-tree checks](../../CONTRIBUTING.md#checks). `bun run conformance` runs this repository's goldens and E2E scenarios. |
