# ADR-0007 — Linux supplies its own `HostPlatformViewProps.h`

**Proposed on 2026-12-31.** For [#790](https://github.com/react-native-linux/react-native-linux/issues/790).

## Context

A focused view has to say which keys it handles itself, because the native side cannot wait for JavaScript:
react-native-windows and react-native-macos both declare them in a `keyDownEvents` prop. React Native's extension
point for a platform's own `View` props is `HostPlatformViewProps.h`. The `platform/cxx` one, which Linux compiled
against until now, is only an alias of `BaseViewProps`.

## Decision

`packages/core/src/platform/react/renderer/components/view/HostPlatformViewProps.h` replaces that alias. It derives
from `BaseViewProps` and adds `keyDownEvents`. The vendored tree is not edited: one `include_directories(BEFORE …)`
in `packages/core/CMakeLists.txt` puts the header ahead of `platform/cxx` for every target, autolinked libraries
included. A translation unit that read the other header would lay `ViewProps` out differently, an ODR violation that
corrupts memory silently, so the `view_props_header` CTest fails if any object did.

**The next prop** is added when a change that reads it natively ships in the same pull request with its test. No prop
is declared for later.

## Rejected

- **Our own `View` component descriptor.** Upstream's `ViewShadowNode` is `final`, so it would have to be copied,
  and `TextInput`, `ScrollView` and every library view that derives from `ViewProps` would not get the prop.
- **Reading `Props::rawProps`.** It exists only under `RN_SERIALIZABLE_STATE`, which would make every state type
  serializable and keep a copy of every prop on every node.

## What it costs

- `sizeof(ViewProps)` grows by one empty `std::vector`: from 1368 to 1400 bytes on x86-64 in a Debug build.
- Third-party native code must be built from source against these headers, which autolinking already does.
- When React Native is updated, check:
  - `platform/cxx/.../HostPlatformViewProps.h` is still only the alias. Anything it gains has to be copied here.
  - `ViewProps.h` still includes `<react/renderer/components/view/HostPlatformViewProps.h>` and aliases it.
  - The `BaseViewProps` constructor and `setProp` signatures, and `enableCppPropsIteratorSetter`, are unchanged.
  - No new platform directory on the include path ships a header of the same name.
