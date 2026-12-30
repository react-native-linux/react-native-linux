# ADR-0002: Reach the ecosystem with a C++-first compatibility layer and fork-and-overlay packages

- Status: Accepted. [ADR-0006](0006-porting-libraries-to-linux.md) amends the porting strategy and order.
- Date: 2026-09-03
- Deciders: Vitalii Yehorov
- Amends: ADR-0001's M4 paragraph ("Ecosystem porting programme, not a single milestone")
- Research: `docs/research/ecosystem-compatibility.md`
- Epic: [#96](https://github.com/react-native-linux/react-native-linux/issues/96)

## Context

ADR-0001 named M4 an ecosystem porting programme and stopped there. This ADR decides *how* the
ecosystem is reached, and records the number that shapes the answer.

**Of the fifty most-downloaded React Native libraries with native code, one runs on Linux today with
zero Linux-specific code.** That library is `@shopify/flash-list` 2.3.2, and it qualifies because
version 2 deleted its native side. Zero are portable C++ TurboModules or C++ Nitro modules that would
link unchanged. The survey behind that count was taken on 2026-09-02 over last-month npm download
figures and the libraries' own repositories; the method and the per-library classification are in
`docs/research/ecosystem-compatibility.md` §2.

The flagship is the same story from the other end: of its thirty direct native dependencies, nineteen
are Expo modules, which are a module system with no C++ author surface at all — `expo-modules-core`
is 238 Kotlin and 181 Swift files against 29 shared C++ files, and the `Module { … }` DSL exists only
in Kotlin and Swift. `react-native-gesture-handler` has no shared C++ whatsoever: 62 Kotlin files and
57 Objective-C files, a third implementation.

The second premise is about us, not about them. **This project is in its validation phase.** No
library maintainer has asked for Linux support, none has agreed to review a port, and none owes us
anything. Every integration is ours to build, carry and prove before it can be offered.

## Decision

### 1. A C++-first compatibility layer

Any library whose native side is already portable C++ must run on Linux with no Linux-specific code:
C++ TurboModules (codegen `modulesCxx`), Nitro modules declared `"all": {"language": "c++"}`, Fabric
components whose shadow nodes are C++, and JSI libraries. The layer is discovery (`platforms.linux`
plus a pure-C++ fallback rule), a CMake consumer that adds a discovered library's sources to our
build, generated registration, a documented Linux support contract for library authors, and a
conformance kit they can run without our machinery. Issues [#146](https://github.com/react-native-linux/react-native-linux/issues/146)–[#160](https://github.com/react-native-linux/react-native-linux/issues/160).

The honest accounting: the layer buys one library in fifty *today*. Its value is that it shrinks every
port and makes libraries written after it free. It is an investment, not a shortcut into the existing
ecosystem, and anyone reading this in a year should hold it to that claim rather than to a larger one.

### 2. Fork-and-overlay packages, one per library

[ADR-0006](0006-porting-libraries-to-linux.md) replaced the default overlay with the published
upstream package and the minimum Linux integration it needs. It retains overlays as a last resort.

This ADR originally chose one vendored overlay per library that needed a port. The overlays pinned
an upstream tag and carried Linux code and an ordered patch queue. Metro aliases selected the
replacement package on Linux. [#179](https://github.com/react-native-linux/react-native-linux/issues/179)
introduced the tooling to replay the patches and detect drift. That reduced the recurring rebase
cost that the ecosystem survey (§6.5) raised. See the [overlay workflow](../ecosystem/upstream-streaming.md)
for existing overlays and new ones that need to vendor upstream code.

## Rejected, with the evidence

- **Emulate the Objective-C runtime so `react-native-macos` code loads.** The runtime is not the
  dependency; the frameworks are. No surveyed library ships an Objective-C binary — they ship sources
  importing UIKit, AppKit, Metal, AVFoundation and CoreGraphics. `react-native-svg`'s Apple half alone
  is 212 files and ships compiled `.metallib` resources. Emulation buys the ability to load code that
  fails at its first framework symbol, and it would make our paint model UIKit's, reversing ADR-0001's
  central decision. (§6.1)
- **Emulate the Android JNI ABI.** The shim is the easy half; ART, `android.*`, `androidx.*`, Play
  services and the resource system are the library. `react-native-gesture-handler`'s Android half is
  62 Kotlin files typed in `MotionEvent`, `ViewGroup` and `ViewConfiguration` — running them means
  running Android. Amazon Vega is the proof by example: a Linux OS running React Native that ported
  React Common, Yoga and Hermes instead. (§6.2)
- **Route native libraries through `react-native-web`.** It makes `Platform.OS` a lie for any library
  that branches on it, and most `.web` implementations are stubs. Retained as a per-library shim
  *source*, recorded per use, never as policy. (§6.3)
- **Wait for an upstream out-of-tree module contract.** `react-native-community/discussions-and-proposals#195`
  asked in 2020 and the answer in the thread is still literally `?`. We file the one-line upstream PRs
  that cost nothing and compound; nothing on the roadmap waits on them. (§6.4)

## Deferred, on the record

[ADR-0004](0004-expo-javascript-runs-unmodified-over-the-native-module-seam.md) later settled the Expo host decision.

- **The Expo host.** A C++ Expo module host, a JavaScript shim tier, or neither, decided in
  [#155](https://github.com/react-native-linux/react-native-linux/issues/155). The survey recommends
  the shim tier first because it reaches eleven flagship modules without adopting a new module system.
- **The Tier B scene extension point** for custom-paint third-party components, deliberately gated on
  two consumers landing first ([#151](https://github.com/react-native-linux/react-native-linux/issues/151)),
  per the Prime Directive.

## Consequences

- [ADR-0006](0006-porting-libraries-to-linux.md) supersedes this ADR's original port order (§7 of
  the ecosystem survey). T3 Code usage sets priorities, with shared unblockers first.
- Each vendored overlay carries a recurring rebase cost. The drift gate makes that cost visible.
- `packages/*/upstream` is vendored third-party code: the lint, format, typo and duplication gates
  ignore it, and our own sources never mix into it.
- The first package is `@react-native-linux/reanimated`
  ([#181](https://github.com/react-native-linux/react-native-linux/issues/181)), whose first patch is
  the JavaScript bring-up rung decided in [#133](https://github.com/react-native-linux/react-native-linux/issues/133).
  See the [current patch queue](../../packages/reanimated/README.md#patches).
