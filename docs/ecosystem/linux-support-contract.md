# Port a library to Linux

## Contract

Use the smallest integration that fulfills the package's public API under
[ADR-0006](../adr/0006-porting-libraries-to-linux.md). Preserve its upstream names, types and observable
behavior. Record desktop differences using the package's availability and error conventions.

## One-page plan

In the tracking issue, record these details before writing the port.

- The exact version in the flagship and the screen or flow that needs it.
- The upstream entry, the first failure on Linux and the source of the native contract.
- The chosen ADR option, the evidence that earlier options cannot supply the needed behavior and the
  app's linking or resolution path.
- The expected behavior, known gaps, how to test the real package and what would let us remove any patch.

For SVG, the icon flow needs the published components, Fabric descriptors and drawing for the shapes those
icons use. Codegen can supply the descriptors. The renderer must consume their props, and the icon fixture can
prove the pixels while the contract list accounts for the remaining features.
[SVG research](../research/ecosystem-compatibility.md#linux-svg-support-167)

## Build

Compile new library-specific native code only when an application links the library.

- **C++ TurboModules.** The app can opt out with `platforms.linux: null`. Otherwise discovery first honors
  an explicit `platforms.linux` build and can fall back to Android's `cxxModuleCMakeListsPath` for portable
  C++. The fallback screens for obvious nonportable includes, such as JNI and Apple frameworks.
  [Discovery rules](../../packages/cli/src/linux-autolinking.ts)
- **Nitro hybrids.** Link `react-native-nitro-modules` through the built-in runtime rule. Discovery rejects an
  explicit Linux descriptor for the runtime. In `nitro.json`, `autolinking.<name>.all` declares an implementation
  shared by Android and iOS. It does not establish Linux support. For `language: "c++"`, Linux uses `cxxNamespace`
  to qualify `implementationClassName` and expects a public default constructor in `cpp/<implementationClassName>.hpp`.
  Discovery skips the whole library if any implementation header is missing. Objects implemented only in
  Swift or Kotlin do not block C++ registration.
  [The generator](../../packages/cli/src/nitro-cmake.ts) infers the Nitrogen layout and builds only direct
  `*.cpp` files in `nitrogen/generated/shared/c++/` and `cpp/`. Both include paths are private to the library.
  Supply a separate target for `.c` files and vendored sources. For example, apps using `T3Highlights` need an
  explicit [lexer target](../../packages/test-harness/modules/t3-highlights/linux/CMakeLists.txt) alongside
  the hybrid. Missing external headers (`react-native-mmkv` until #154), a platform `#error`
  (`react-native-fast-tflite`), or an Android entry file in `cpp/` can require a Linux descriptor or an app
  opt-out with `platforms.linux: null`.
- **Fabric components.** Keep shared descriptors, shadow nodes and props in
  `common/cpp/react/renderer/components/<codegenConfig.name>/`. Component codegen runs independently of the
  native library verdict. A registered layout-only component with `ViewProps` can mount as a View, as in the
  [safe area scenario](../../packages/test-harness/e2e/safe-area-provider.json).
- **Expo modules.** Use the module's own native names and read the module table for existing support.
  [Expo module table](../../packages/expo/README.md)
- **Unistyles.** Linux supports 3.8.1 with the built-in Nitro runtime. For incompatible versions, opt out with
  `platforms.linux: null`. Resize updates dimensions, breakpoints, orientation and pixel ratio. Color scheme and RTL
  follow live changes. Insets and bars measure zero. Content size is `Default`. IME events, bar controls and root color
  are unsupported. Guard `setImmersiveMode` with `Platform.OS` because the method is undefined on Linux.
  Apps install the published package without this workspace's patch. Its style commits bind a reference to a null
  `ContextContainer`, which is undefined behavior on every platform. It is harmless on Linux with today's
  props, because none of the parsers Linux compiles read the container (#988).
- **Overlays.** Follow the [overlay workflow](upstream-streaming.md#creating-an-overlay) when the ADR calls
  for vendoring and patches.

### Try a C++ module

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

## Coverage

List the complete native contract from the installed package at its pinned version. Include TurboModule
methods and events, and Fabric component props, events and commands. For modules without React Native
codegen specs, use a source in the package that describes the surface or explain why the list is maintained
by hand. Give every entry one classification. Today the [checker](../../scripts/library-coverage/check.ts) reads
Codegen specs, op-sqlite's named JSI types and direct calls, the Nitro runtime's C++ registrations and
HostObject getter, and Unistyles' raw JSI registrations and pure virtual methods in shared Nitro
`Hybrid*Spec.hpp` headers. Extend the checker for other contract types in the same PR.
The [View coverage list](../prop-coverage.md) covers props inherited from `ViewProps`.

| Classification | What to record |
| --- | --- |
| `implemented` | A test that demonstrates the behavior |
| `deviating` | The difference, its reason and a tracking issue, including for untested behavior |
| `not-implemented` | The issue that tracks the gap |

Grouped inventory entries apply every listed member to every listed owner. Run `bun run library-coverage:check`
to compare the [inventory](../library-coverage.json) with the pinned packages.
Each `implemented` entry must name a repository file under `tests/`, `test-bundles/` or `e2e/`, or a `*.spec.ts`
file, containing each member's final identifier or the component name. The check finds the name even in a comment
or a test that expects the opposite behavior. Review verifies the assertion and covers signature-only changes
and undeclared or dynamic bindings.

## Proof

Use the real pinned package through its public API in a Linux bundle. An import shows the package loads.
Exercise the feature to show it acts. For a renderer port, assert the visible result in a golden and exercise
the relevant window flow. For a stateful module, test the lifecycle the app uses, including reload when
applicable. `bun run validate` and the [applicable test layers](../../CONTRIBUTING.md#checks) pass in CI.
The [SVG shapes scenario](../../packages/test-harness/e2e/svg-shapes.json) imports the package, clicks the SVG
root, waits for a nested shape to update and its sibling to disappear, then compares the result with the golden.

## Ledger

Update the [ecosystem matrix](../../packages/cli/src/ecosystem-matrix.ts) with the flagship version and
support state. Link a test for `works` or `shimmed`. Use `shimmed` for a tested stand-in or substitute.
A native package earns `works` with a real-package test and a complete classified contract list. Eight earlier
`works` rows are temporarily exempt while their lists are tracked in [#913](https://github.com/react-native-linux/react-native-linux/issues/913).
A `shimmed` row needs no contract list because its test proves the stand-in's documented behavior.
Link a tracking issue for `in progress`, `blocked` or `declined` and name the substitute for `declined`.
Update the [T3 Code ledger](../research/t3code-linux.md#4-the-ledger) whenever a T3 Code row changes.
The [matrix test](../../packages/cli/src/ecosystem-matrix.spec.ts) checks that the two agree on state and owner.

Order open work by the pinned app's dependency graph.

1. Complete shared unblockers first. The [Nitro 0.37.2 runtime](https://github.com/react-native-linux/react-native-linux/issues/152)
   and [hybrid object registration](https://github.com/react-native-linux/react-native-linux/issues/153)
   now run T3 Code's [tokenization probe](../../packages/test-harness/test-bundles/t3-highlights.js).
2. Finish the paired workspace's
   [navigation header](https://github.com/react-native-linux/react-native-linux/issues/891),
   [SVG icon coverage](https://github.com/react-native-linux/react-native-linux/issues/167) and
   [Expo SQLite path](https://github.com/react-native-linux/react-native-linux/issues/638).
3. Cover secondary T3 Code flows such as
   [attachments](https://github.com/react-native-linux/react-native-linux/issues/650).

Suuudokuuu's [op-sqlite port](https://github.com/react-native-linux/react-native-linux/pull/905) landed independently.
The [Suuudokuuu 2.18.1 replay](../../packages/cli/src/flagship-autolinking.spec.ts) records Unistyles 3.3.0.
The game at `0784f99a5c94` uses 3.8.1. Both releases ship shared specs without `nitro.json`.
See the [T3 Code dependency order and fixture](../research/t3code-linux.md#3-dependency-order) and the
[ecosystem survey](../research/ecosystem-compatibility.md).
