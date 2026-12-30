# @react-native-linux/reanimated

The [upstream lock](upstream.lock.json) pins Reanimated. The overlay exports its
[vendored entry point and version check](package.json) directly. Core builds the shared C++ with the
[Linux module and callbacks](linux/README.md). The application supplies `react-native-worklets` as a peer.
Its patch lives in [the workspace](../../package.json) because Worklets releases under a separate tag.

Follow the [overlay workflow](../../docs/ecosystem/upstream-streaming.md#commands) to update the lock and patches.

## Patches

Every patch records what it changes and what deletes it, so that carrying one forever is a decision instead of an
accident. A patch that upstream merges is deleted on the bump that first contains it.

| Patch | What it changes | Upstream ask | Deletion trigger |
| --- | --- | --- | --- |
| `0001-generic-platform-synchronous-props` | On a platform that is neither Android nor Apple, `SynchronouslyUpdateUIPropsFunction` takes Apple's `(int, const folly::dynamic&)` shape and `writeSynchronousPropsToViews` calls it the Apple way. Without it `PlatformDepMethodsHolder.h` does not compile, and the synchronous props batch would be dropped. | RFC ask 1 (`docs/research/animation-on-linux.md`, appendix A) | The bump to a release whose `PlatformDepMethodsHolder.h` has an `#else` branch. |
| `0002-operations-loop-registry-cycle` | `OperationsLoop` holds the `UpdatesRegistryManager` weakly. The manager owns the CSS registries and they own the loop, so every `ReanimatedModuleProxy` leaked them, and through `ViewStylesRepository` the `UIManager` and the whole Fabric graph with them; LeakSanitizer reports it on every proxy teardown (#140), which on Linux is every reload. | Upstream issue to file: the cycle exists on every platform. | The bump to a release whose `OperationsLoop` does not own the manager. |
| `0003-backend-mount-hook-node-removals` | With `USE_ANIMATION_BACKEND`, `ReanimatedMountHook::shadowTreeDidMount` still drains removed nodes (`handleNodeRemovals` under the registry lock) before it returns. Upstream returns first (`initializeFabric`: "for now we leave this to leak the memory"), so every unmounted view Reanimated's JavaScript marked removable kept its `ShadowNodeFamily` and its registry and static-props entries for the proxy's lifetime; Linux enables the flag for every app (#140). | Upstream's own TODO in `initializeFabric` names the follow-up. | The bump to a release whose backend path handles node removals. |
| `0004-idle-mapper-runs` | `mappers.native.ts` queues a mapper run only when a mapper starts or stops, one of its inputs changes, or a mapper-run finalizer is requested outside a run. Upstream re-queues the run as a frame finalizer after every run, so an app that starts Reanimated requests a UI-runtime frame every frame, its animation-backend callback never goes idle, and the frame clock ticks at the refresh rate forever (#671). | software-mansion/react-native-reanimated#11237, the Reanimated half. The [Linux Metro resolver](../cli/src/metro-worklets.ts) supplies a virtual scheduler for Worklets 0.13 and uses the upstream scheduler from 0.14 onward. | The bump to a release that contains #11237. |

## Conformance

After [harness setup](../../docs/cpp-toolchain.md#third-party-components-in-the-e2e-window-806), run
`bun run e2e --scenario reanimated-timing`. See the [scenario](e2e/timing.json) for the expected trace,
screenshot and frame budget.
