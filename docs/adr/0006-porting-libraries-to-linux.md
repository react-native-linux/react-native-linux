# ADR-0006 — Port libraries at the smallest Linux integration point

**Accepted on 2026-12-30.** This decision amends §2 and the port order of
[ADR-0002](0002-cpp-first-compatibility-layer-and-fork-and-overlay-packages.md).
Its C++ compatibility layer, the Expo integration in
[ADR-0004](0004-expo-javascript-runs-unmodified-over-the-native-module-seam.md), and the Linux platform identity
in [ADR-0001](0001-gpu-first-out-of-tree-react-native-platform-for-linux.md) still apply.

## Decision

Keep the published package unmodified by default. In order, use the first option that meets the library's
contract for the app.

1. **Use the package as is.** Run a test through its public API if its JavaScript already works.
2. **Compile its portable C++.** Build from the installed package and add a thin Linux adapter for
   registration or platform services when needed.
3. **Select its own JavaScript fallback.** Use a Linux-only resolver rule if the package ships a fallback
   that supplies the needed behavior in React Native on Linux.
4. **Implement the missing native half.** Supply the package's existing TurboModule or Fabric contract.
   For Expo, use ADR-0004.
5. **Supply an honest stand-in.** For a capability the desktop lacks, return the package's documented
   absence value or error. Document any difference and avoid reporting a successful action that did not occur.
6. **Patch or fork.** Record the concrete blocker and when the patch or fork can be removed.
7. **Decline.** Record why and name the substitute the app can use.

Compile new library-specific native code only when an application links that library. Expo's React Native
config can omit Expo modules, so build their factories into the registry as specified in ADR-0004.
The existing core builds of Worklets, Reanimated, `gt-react-native` and the SVG painter predate this rule. Native libraries
need both a complete contract list and a real-package test to earn `works`. CI compares the declared native
surface of pinned packages with the [coverage inventory](../library-coverage.json) and fails on unclassified
members. The [View list](../prop-coverage.md) covers inherited `ViewProps`. Eight earlier `works` rows are exempt
until their lists are added under [#913](https://github.com/react-native-linux/react-native-linux/issues/913).
A `shimmed` row uses a tested stand-in, so its proof covers the claimed behavior without a native contract list.
The [port guide](../ecosystem/linux-support-contract.md) explains the proof and orders open work by what T3 Code needs.

## Evidence

- [SVG #167](https://github.com/react-native-linux/react-native-linux/issues/167) uses the published JavaScript
  and shared Fabric descriptors. The app's generated `react_codegen_rnsvg` target enables the Linux adapter,
  which draws the supported shapes through Skia. See the [build](../../packages/core/CMakeLists.txt)
  and [shapes scenario](../../packages/test-harness/e2e/svg-shapes.json).
- [The merged op-sqlite port #905](https://github.com/react-native-linux/react-native-linux/pull/905) builds
  the installed package's C++ against system SQLite with a compatibility header and a TurboModule that installs
  its JSI proxy. The app enables this build by linking the package.
  [Nitro #152](https://github.com/react-native-linux/react-native-linux/issues/152) builds the 0.37.2 runtime
  from the installed package's C++ when an app links it. [Nitro autolinking #153](https://github.com/react-native-linux/react-native-linux/issues/153)
  registers T3 Code's unmodified `T3Highlights` hybrid from `nitro.json`. Each library keeps its shared Nitrogen
  and `cpp/` include paths private, with the implementation header in `cpp/`. Autolinking skips `.c` files
  and vendored source trees. Apps using `T3Highlights` must link the lexer separately, as the
  [harness does](../../packages/test-harness/modules/t3-highlights/linux/CMakeLists.txt).
- [Native-stack header #891](https://github.com/react-native-linux/react-native-linux/issues/891) proposes resolving
  React Navigation's `NativeStackView.native` to the published generic sibling on Linux, using its own
  JavaScript view and header.
  Main verifies a layout-only Screens header descriptor and
  [safe-area-aware JavaScript chrome](../../packages/test-harness/e2e/screen-chrome.json).
- [Expo Sharing #744](https://github.com/react-native-linux/react-native-linux/issues/744) uses upstream JavaScript
  over a C++ module that passes a file to the desktop share chooser through the OpenURI portal.
  [Keyboard Controller #279](https://github.com/react-native-linux/react-native-linux/issues/279) uses a Linux
  [bindings overlay](../../packages/cli/src/package-overlays.ts) that reports zero soft-keyboard height and emits
  no soft-keyboard events. Other package code runs as shipped.

## Existing exceptions

- [Gesture Handler](../../packages/gesture-handler/README.md) vendors and patches upstream to run its web
  recognition engine with Linux pointer routing in place of DOM services. Remove the overlay once the published
  package provides that integration. The README records a removal condition for each patch.
- [Reanimated](../../packages/reanimated/README.md) vendors the shared C++ and JavaScript. Its patches cover
  generic-platform synchronous props, teardown and idle behavior. Drop each patch at the upstream version
  that makes it unnecessary and retire the overlay when the release runs on Linux with the host adapter.
  For Worklets 0.13, the [Linux Metro resolver](../../packages/cli/src/metro-worklets.ts) supplies a virtual
  scheduler that requests UI frames only while work is queued. Worklets 0.14 and later use the upstream
  scheduler. Remove the virtual scheduler when support for 0.13 ends.
- [Enriched Markdown](../../packages/enriched-markdown/README.md) is a replacement package. The mobile
  implementations use platform text views and the web implementation requires WebAssembly and a DOM.
  The Linux package renders through React Native Text and View. Remove its alias and replacement when the
  published package can run its renderer on Linux.

## Rejected alternatives

- **Fork every library with native code.** Each fork brings another release to track and patch queue to replay.
  SVG and Expo Sharing show that keeping the upstream JavaScript is enough when Linux supplies the native contract.
- **Emulate Apple or Android.** An Objective-C runtime or JNI shim leaves the source code's framework dependencies
  unsatisfied and brings in another paint model.
- **Route the platform through React Native Web.** Linux bundles keep their platform identity. A particular
  library's fallback can be reused where its dependencies and behavior fit.
- **Wait for a common upstream module contract.** Contribute small Linux hooks upstream as ports prove them.
  Existing build and registration paths can already serve libraries one at a time.

See the [ecosystem survey](../research/ecosystem-compatibility.md#6-rejected-alternatives-with-reasons).
