# C++ toolchain

[Prerequisites](#prerequisites) · [Commands](#commands) · [Window](#building-and-running-rnl_window) ·
[Autolinking](#autolinking-146-147-149) · [Goldens](#golden-images) · [E2E](#e2e-driver-7) ·
[Coverage](#unit-tests-and-coverage) · [Known hazards](#known-hazards)

`packages/core` builds `hello_react`: a bridgeless `ReactInstance` running a JavaScript bundle on Hermes, linked
against the React Native renderer core and Yoga. It is the toolchain proof for issue #3, the engine-embedding proof
for issue #9, and the headless half of the Fabric bootstrap for issue #10.

`packages/core` also builds `rnl_window`: an xdg-shell window on Wayland, a FIFO Vulkan swapchain, and a Skia Ganesh
`GrDirectContext` on that device, driven by `wl_surface` frame callbacks. That is issue #8. With
`--fabric <bundle>` it boots the same `ReactInstance` and `FabricHost` inside the window process and draws the
retained scene when a frame is needed — issue #32, the first React-driven pixels. Without the flag it draws the static
placeholder card and runs no JavaScript.

`rnl_window --screenshot <output.png> [--frames N]` is the same window, run for `N` frames (presented frames and
idle ticks, #703) and then read back: the last presented swapchain image is copied into a host buffer and written as
a PNG, and the process exits. That is issue #33, and with a headless compositor and lavapipe it is the only rig that
proves `SkiaVulkanRenderer`. See *Window goldens*.

`hello_react --golden <bundle> <output.png>` is the third mode and the producer half of the golden-image rig from
issue #6: it boots the same headless Fabric host, renders the settled scene into an **offscreen raster**
`SkSurface` and writes a PNG. No GPU, no Vulkan driver, no Wayland compositor. See *Golden images*.

`hello_react --inject-pointer <bundle> <x> <y>` is the fourth, and the proof for issue #18: it boots the same
headless Fabric host, synthesises a mouse sweep and a click at those coordinates through the same input pipeline
the window uses, and lets the bundle report what reached JavaScript. See *Input*.

`hello_react --type <bundle> <out.png> "<sequence>"` is the fifth, and the proof for issue #17: it boots the same
headless Fabric host, presses Tab to land on the fixture's `<TextInput>`, types a key sequence written in a one-line
notation — literal characters, `{Left}`, `{Shift+Left}`, `{Ctrl+A}`, `{Backspace}`, `{Enter}` and the composition
tokens `{Preedit:...}` and `{Commit:...}` — and renders the result. The bundle prints the event trace and the PNG
shows the caret, the selection and the composing underline. See *TextInput*.

`rnl_window --ime-debug` is issue #26's proof and needs a compositor, not a bundle: it enables `zwp_text_input_v3`
on the window as soon as it has focus and prints every composition batch an input method sends, so typing CJK with
fcitx5 running prints the pre-edit and the commit. See *IME*.

Two halves are shared rather than duplicated: `rnl_react_core` is a static library carrying the instance, the
Fabric host and the retained scene, and `rnl_scene_painter` is a static library carrying `paintScene`, the single
implementation that turns a `SceneSnapshot` into draw calls. `rnl_window` calls it once per frame into a
swapchain-backed surface; `hello_react --golden` calls it once into a raster surface. A golden produced by a second
painter would prove nothing about the window, so there is only one.

## Scope

`hello_react` boots the upstream bridgeless stack: a `JSRuntimeFactory` that wraps `makeHermesRuntime` in
`JSIRuntimeHolder`, `ReactCxxPlatform`'s `MessageQueueThreadImpl` as the JS thread, a `PlatformTimerRegistry`
implementation on a `TaskDispatchThread` feeding `TimerManager`, and `JsErrorHandler::OnJsError` printing structured
errors to stderr. `console` and `nativeLoggingHook` are installed in C++ and write to stdout and stderr. The
executable takes an optional bundle path and falls back to an inline smoke line without one.

`react/runtime/hermes` (`bridgelesshermes`) is deliberately not used: it needs `hermes_executor_common` and
`hermes_inspector_modern`, and the debugger is off in this build. The consequence is that `JSRuntime` falls back to
`FallbackRuntimeTargetDelegate`, so no CDP-backed console or sampling profiler.

## Fabric bootstrap

`hello_react --fabric <bundle>` adds a headless Fabric host on top of the same `ReactInstance`:

- `FabricHost` builds a `SchedulerToolbox` (context container carrying the `RuntimeScheduler`, buffered runtime
  executor, unbuffered bindings executor, a `FrameEventBeat`, and a component registry with the `RootView`,
  `View`, `Image`, `ScrollView`, `Paragraph`, `Text`, `RawText` and `TextInput` descriptors), constructs a `Scheduler`, and starts one
  `SurfaceHandler` with an 800x600 layout constraint. Constructing the `Scheduler` is what installs
  `nativeFabricUIManager` into the runtime, and constructing the `Paragraph` descriptor is what constructs the
  `TextLayoutManager`; see *Text*. Constructing the `Image` descriptor is what constructs the `ImageManager`;
  see *Image*.
- The surface is started with an **empty module name**, so `SurfaceHandler::start` goes through
  `UIManager::startEmptySurface` instead of `AppRegistryBinding::startSurface`. That is the whole reason a bundle
  without React Native's JavaScript runtime can drive the renderer. `SurfaceHandler::stop` has no such branch and
  always calls `RN$stopSurface`, so `FabricHost` installs a no-op for it.
- `SerializedSchedulerDelegate` pulls each `MountingTransaction` and hands it, under one mutex, to
  `LinuxMountingManager`, our `IMountingManager`, which applies the five `ShadowViewMutation` operations to
  `RetainedScene`. The scene is mutated in place across commits; Fabric owns the diff, we do not.
- The surface root is created by the host, not by a mutation: the differ only emits an `Update` for the root
  shadow node when its `ShadowView` changed, and on the first commit it has not.

`packages/core/test-bundles/fabric-view.js` calls `createNode`, `appendChild`, `createChildSet`,
`appendChildToSet` and `completeRoot` directly — the same `nativeFabricUIManager` surface React's Fabric
reconciler uses. Its outer `<View>` carries no paint props and is flattened away by Fabric before mounting; the
inner one carries `backgroundColor` and reaches the mounting layer. Expected output:

```text
fabric-view: committed surface 1
RootView #1 frame=(0.00, 0.00, 800.00, 600.00)
  View #4 frame=(24.00, 24.00, 120.00, 80.00) backgroundColor=rgba(51, 102, 204, 1)
```

The `(24.00, 24.00)` origin is the flattened parent's padding folded into the child's frame by the differ, and the
frame itself is Yoga output. The dump is ordered by mount order under sorted root tags, and the same scene is what
`--golden` rasterises; see *Golden images*.

Nothing in this bootstrap is headless-only. `hello_react` and `rnl_window` construct the same `ReactHost` and the
same `FabricHost`; the headless host dumps the scene once the JavaScript thread goes quiet, and the window host
draws it every frame. See *The retained scene, and the threads it crosses*.

Every applied transaction is reported to `Scheduler::reportMount` by `SerializedSchedulerDelegate`, once its mount
mutex and the scene lock are released. That runs `UIManager`'s mount hooks
as the other platforms' mounting layers do: Event Timing's report of an event whose update has mounted, and
IntersectionObserver's recomputation. Additional surfaces exist for `Fantom.createRoot`; see *Upstream itests
through Fantom*.

Not covered yet, each with an owning milestone: every component past `View`, `Paragraph`, `Image`, `ScrollView`
and `TextInput`. Events are covered;
see *Input*. Scrolling is covered; see *ScrollView*. Text editing is covered; see *TextInput*.
`dispatchCommand` is ordered and delivered but not yet executed against a component; see *Commit termination and
mounting atomicity*.

## Commit termination and mounting atomicity (#125)

`ReactCommon`'s commit and mounting code is compiled into `rnl_window`, so its Fabric-era defects reach this
platform by linkage rather than by analogy. Three of them have a contract here, and
`packages/core/tests/ShadowTreeCommitTest.cpp` asserts them against a real `facebook::react::ShadowTree` and its
`MountingCoordinator` rather than against a scripted mutation list.

### The missing-tag policy

A mutation that updates, removes or deletes a tag `RetainedScene` does not hold — upstream's "Unable to find
viewState for tag N. Surface stopped: false", [core#49077][core-49077] — used to be a silent skip: `deleteNode`
erased nothing, `removeChild` unlinked nothing, and `updateNode` quietly conjured a node that no commit had
created. Silence is the bug. The policy is now loud but not fatal:

- `LinuxMountingManager::verifyTagIsKnown` asks `RetainedScene::hasNode` before an `Update`, a `Remove`, a
  `Delete` or a `dispatchCommand` is applied.
- Every miss increments `MountDiagnostics::unknownTagOperations`. The **first** one is kept whole — which
  operation, which tag, which transaction number — and logged once through `LOG(ERROR)`. Logging once is what
  keeps a systematically broken commit from turning the frame thread into a log writer.
- The operation is then applied anyway and the transaction runs to its end. The frame thread never throws and
  never aborts, because a wrong frame is recoverable and a dead frame thread is not.

`mountDiagnostics()` is the read side, and it is cumulative for the life of the surface: reading it does not clear
it. A well-formed transaction leaves it at zero, which is what the `ShadowTree`-driven tests assert after mounting
a real transaction — the strongest available statement that our mounting layer and upstream's differ agree about
which tags exist.

### The command ordering contract

`dispatchCommand` arrives on the JavaScript thread and names a node the frame thread owns, so executing it where
it arrives would race mounting — [core#47576][core-47576] with the sign flipped. Instead:

- A command is appended to a queue under the same mutex `executeMount` takes, in arrival order.
- The frame consumer calls `takeCommands()` right after `takeFrame()`. It drains the whole queue and empties it.
- Therefore a command queued after a transaction is observed after that transaction has been applied to the
  scene, and before any transaction that lands afterwards. `LinuxMountingManagerCommandTest` asserts exactly that
  with a sequence log built from what the consumer sees: `mounted 10x10`, `command scrollToEnd #2`,
  `mounted 20x20`.
- A command naming an unknown tag is recorded in the diagnostics and **still delivered**. Dropping it would be
  the same silence the missing-tag policy exists to remove.

Executing a command against a component is still out of scope; the ordering is the part that had to be decided
before any component could rely on it.

### What the ShadowTree tests prove

`ShadowTreeCommitTest.cpp` builds the real thing: a `ShadowTree` with a pass-through `ShadowTreeDelegate`, a
`ViewComponentDescriptor` for the children, and the `MountingCoordinator` the tree owns. It needs no Hermes, no
JSI runtime and no upstream test-utility tree — `react_renderer_mounting`, `rrc_root` and `rrc_view` are already
linked into `rnl_core_tests`, so the only build change is the source file itself.

- **Termination.** `ShadowTree::commit` retries `tryCommit` in a loop that, with the default feature flags, has no
  bound other than `react_native_assert(attempts < 1024)` — [core#51870][core-51870]. A transaction whose
  re-entrant state update moves the base tree once converges on the second attempt and reports `Succeeded`. One
  that moves it on every attempt is only bounded when `preventShadowTreeCommitExhaustion` is on, where the loop
  stops after three attempts, takes the recursive revision lock, tries once more, and reports `Failed` — four
  transaction calls, an outcome instead of a spin. That is the flag this platform wants on, and runs with: an
  animated prop the scene cannot paint commits every frame (#1023).
- **Atomicity.** Two commits before a single `pullTransaction` produce **one** `MountingTransaction` whose
  mutations describe only the final tree: the child the first commit rendered never appears in any mutation, so
  the intermediate tree is not observable through the coordinator at all. That is [core#44111][core-44111]'s
  visible intermediate frame, ruled out at the coordinator rather than papered over downstream.
- **Cross-thread serialisation.** Commits on one thread and `pullTransaction` on another —
  [core#52373][core-52373], which is this platform's default rather than an edge case — leave the scene holding
  exactly the last committed tree with zero unknown-tag operations, whatever the interleaving. The test is
  deterministic by construction: a `std::latch` starts both threads and a commit counter, not a sleep, ends the
  consumer loop.

### Commits from two threads mount in revision order (#843)

The JavaScript and frame threads both commit and mount, so an older tree could reach the scene last in two ways.
`MountOrderTest.cpp` forces each one.

- **A late push.** `ShadowTree` numbers a revision before it pushes it, so a newer one can be mounted in between.
  `MountingCoordinator` then rejects the late revision. `packages/core/CMakeLists.txt` inserts that check from
  [upstream's fix](https://github.com/facebook/react-native/pull/59468) at configure time.
- **A late apply.** `SerializedSchedulerDelegate` holds one mutex from pulling a transaction to applying it, so a
  second thread cannot pull and apply a newer transaction in between.

`onLoad` and `insetsChange` are queued while a transaction is applied and sent once both locks are released (#969),
because a listener runs inside the send and may write a view or commit. `LinuxMountingManager::finishMount` sends them
and then reports the mount. One thread runs that queue at a time, so events keep the order of their mounts and the last
report hands the mount hooks the newest tree (#965); a thread that finds another one running it leaves its events and
report to it. Native Animated ignores an event sent from a thread that never ran an animation frame, so a native-driven
`Animated.event` misses those the JavaScript thread sends: the ones it mounted, and any it sends for the frame thread.

### Follow-ups

- **TSan.** `ConcurrentPullTransactionIsSerializedAgainstCommitsOnAnotherThread` is written to run under the
  `tsan` preset; wiring it into the sanitizer job is separate work.
- **Draining commands in the window.** `takeCommands` has no production consumer yet: `FabricHost`,
  `WindowSession` and `WindowMain` still call only `takeFrame`. Nothing dispatches a command on this platform
  today, so the queue stays empty, but the first component that accepts one has to pull `takeCommands` through
  those three files in the same change.
- **E2E.** A frame-by-frame capture proving no intermediate frame reaches the compositor for a layout-effect
  update needs the harness, not a unit test.
- **Drift.** The code under test is vendored, so this file re-runs on every React Native bump as part of the
  upstream-parity oracle.

[core-44111]: https://github.com/facebook/react-native/issues/44111
[core-47576]: https://github.com/facebook/react-native/issues/47576
[core-49077]: https://github.com/facebook/react-native/issues/49077
[core-51870]: https://github.com/facebook/react-native/issues/51870
[core-52373]: https://github.com/facebook/react-native/issues/52373

## Window host

`rnl_window` is six files under `packages/core/src`, in the order the frame flows through them:

- `WaylandWindow` owns one connection, one `wl_surface`, one `xdg_toplevel` titled and identified by `--title`
  and `--app-id` (both defaulting to `react-native-linux`) at 800x600, and the run loop. It never attaches a
  buffer; `vkQueuePresentKHR` does that. `xdg_toplevel.close` sets the exit flag, `xdg_toplevel.configure`
  records a resize, `xdg_wm_base.ping` is answered, and `zxdg_decoration_manager_v1` is negotiated. See
  *Decorations and app_id (#329)*.
- `WaylandSeat` owns the `wl_seat` the window binds, and turns pointer, keyboard and touch events into a queue of
  platform-neutral ones. See *Input*.
- `SkiaVulkanRenderer` owns the `VkInstance` (`VK_KHR_surface` + `VK_KHR_wayland_surface`), the device, the FIFO
  swapchain, and the `GrDirectContext`. It is the top three rungs of the ladder below; `SharedMemoryRasterRenderer`
  is the fourth, and `WindowRenderer` is the four calls the frame loop makes of whichever came up.
- `WindowSession` is the React half, and only exists with `--fabric`: it owns a `ReactHost` and a `FabricHost`
  sized by the window, loads the bundle, and hands the frame thread a scene snapshot per frame.
- `WindowMain` parses the flag, owns the run loop, and paints. Without a bundle it clears to `#14161A` and draws
  one rounded rectangle in `#3366CC`, inset 64 px with a 24 px corner radius. With one it calls `paintScene` from
  `ScenePainter`, which clears to the same background and fills one `SkRect` per painted scene node. That function
  lives outside the window because `hello_react --golden` calls it too; see *Golden images*. Under client-side
  decorations it also shifts that paint below the drawn title bar and calls `TitleBarPainter` over it.
- `WindowDecorations` decides who decorates and where the bar's rectangles are, and `TitleBarPainter` draws
  them. See *Decorations and app_id (#329)*.

### The renderer ladder (#368)

ADR-0001 accepts Vulkan driver defects "for which we have no workaround" as a risk and stops there, which leaves
the third consecutive failed initialisation with no answer but `exit`. On Linux that is not an honest answer: the
users of [electron#32317](https://github.com/electron/electron/issues/32317) are describing installations that
never show a window again after a GPU fault, and cannot tell that from a crash. So the window has a ladder, and
its bottom rung needs no driver at all.

Four rungs, best first, in `RendererLadder.h`:

| Rung | `--renderer` | What it is |
| --- | --- | --- |
| `PreferredVulkanDevice` | `preferred-vulkan` | The first presentable device in preference order: discrete before everything else, ties in enumeration order. |
| `AlternateVulkanDevice` | `alternate-vulkan` | The *second* in that order, so a second attempt can never land on the device the first one crashed. |
| `SoftwareVulkanDevice` | `software-vulkan` | The first `VK_PHYSICAL_DEVICE_TYPE_CPU` device, which is lavapipe where it is installed. |
| `SharedMemoryRaster` | `raster` | `SharedMemoryRasterRenderer`: Skia's CPU backend into a `wl_shm` buffer. No `VkInstance`, no driver, no GPU. |

Two mechanisms, because there are two ways a rung fails. A rung that *throws* at bring-up — no second device, no
lavapipe installed, a driver that refuses a context — is walked past in the same process, by `bringUpRenderer` in
`WindowMain.cpp`, until one comes up. A rung that *crashes* cannot be recorded after the fact, because a driver
fault is a fatal signal on the render thread rather than a `VkResult` (that is the whole of #369), so it is
recorded before the fact: the attempt is persisted to
`$XDG_STATE_HOME/react-native-linux/renderer-ladder` immediately before bring-up with its crash count
incremented, and the first presented frame — #373's signal — rewrites the file with the count cleared. A process
that never came back therefore leaves a number behind, and the next launch reads it.

`rendererStartRung` is the whole start policy, as one pure function with no Vulkan, no Wayland and no file
handles in it, and it is table-tested at the 100 % gate:

- `--renderer` wins outright, including over a record that says the rung it names crashed. It is the one
  documented escape hatch, and a user who types it is answering a question this table got wrong.
- A changed driver identity — the device names and driver versions `probeVulkanDriverIdentity` reads from a
  throwaway `VkInstance` before anything is brought up — invalidates the record entirely. That is what a driver
  update, a new GPU or a changed adapter set gets the top rung back with.
- A record with no outstanding crash resumes its rung; a record with one advances past it, and the failed rung is
  never selected again on that record. This is Chromium's rule, from
  `content/browser/gpu/gpu_data_manager_impl_private.cc`, where modes the GPU process reported unsupported are
  erased from `fallback_modes_` rather than merely deprioritised.
- After `kRasterSessionsBeforeRetryingTopRung` consecutive sessions that presented a frame on raster, the ladder
  starts at the top again. Without that cap one crash on a machine whose driver is later fixed would degrade that
  installation forever, which is the state electron#32317's reporters are actually complaining about.

`--window-debug` prints the rung the policy chose and the reason in its own words, each rung that failed to come
up and what it said, and the device the rung that succeeded is running on. The Vulkan-only parts of that flag —
the injected swapchain loss and the four `SurfaceCommitFault` states — are skipped on the raster rung, which has
neither a swapchain to lose nor a surface-commit state machine to fault.

The automation channel's `DescribeRenderer` answers the rung the window is drawing on and why it was chosen: the
start policy's own reason when the first rung attempted came up, otherwise that the rungs above it failed and what
the last one said. `--inject-renderer-failures <count>` makes the first `count` attempts fail as if their bring-up
had thrown, and neither reads nor writes the ladder record, so a forced fallback never becomes the next launch's
start. `packages/core/e2e/renderer-fallback.json` uses both: with `--inject-renderer-failures 3` the three Vulkan
rungs fail, the scenario's `automation.rendererRung: "raster"` fails the run unless `DescribeRenderer` names the
raster rung (the driver prints the reason it gave), and the click on `pressable.js` is compared against the same
`pressable-click.png` golden the Vulkan run of `pressable.json` is.

The raster rung is deliberately the least clever code in the renderer. Two buffers alternate in one
`wl_shm_pool`; `wl_buffer.release` says which is free and a frame that finds neither presents nothing rather than
painting over pixels the compositor is reading; every frame repaints the whole surface, because with two buffers
the untouched one is an unknown number of frames stale and the buffer-age bookkeeping that would fix that is not
worth carrying on the rung whose only job is to work at all.

### Wayland dispatch errors (#331)

`wl_display_dispatch_pending`, `wl_display_flush` and `wl_display_read_events` returning negative all used to mean
the same thing to `WaylandWindow::dispatchWithTimeout`: `closed_ = true`, no diagnostic. That collapsed three
different failures into one, and the process exited with libwayland's own `Broken pipe (os error 32)` on stderr
regardless of which one actually happened — indistinguishable from the user closing the window.

`WaylandDispatchDiagnostics.h` is the fix, kept dependency-free (no `<wayland-client.h>`) the same way
`ToplevelState.h`'s `decodeToplevelStates` is, so it sits in the unit-test coverage gate rather than needing a
live compositor to exercise. `classifyWaylandDispatchResult(result, displayErrno, callErrno)` turns a return
value, `wl_display_get_error`'s errno and the plain C `errno` the failing call itself left behind into one of
four outcomes: `Continue` for success — which is also the "clean close" case, since `xdg_toplevel.close` sets the
exit flag from inside a dispatch that itself succeeded — `Retry` when either errno is `EAGAIN`, `ProtocolError`
for `EPROTO`, and `DisplayError` for everything else. The two errno inputs matter separately: `wl_display_flush`
reports socket back-pressure by returning `-1` and setting only `errno` to `EAGAIN`, leaving the display's own
fatal-error state at `0` — reading `displayErrno` alone therefore misclassified a transient flush stall as a
`DisplayError` and closed the window on ordinary back-pressure. `WaylandWindow::reportDispatchFailure` captures
`errno` immediately after each dispatch/flush/read call, reads `wl_display_get_protocol_error` for the interface,
object id and code on a `ProtocolError`, and reports either message through `reportNativeError` (#214), which is
what puts it on `ListErrors` as well as the trace:

```
[rnl-window] wayland protocol error: <interface>#<id> code <n> (<errno text>)
[rnl-window] wayland display error: <errno text>
```

It returns the classified outcome rather than a bare "did this close" bool, so `WaylandWindow::dispatchWithTimeout`
can act on `Retry` instead of merely not closing on it: a `Retry` from `wl_display_flush` adds `POLLOUT` to the one
poll that also watches for events and wakes, and the next call flushes the rest.

`--inject-protocol-error` and `--inject-protocol-error-after-frame` are the fault-injection hooks this needed to
prove end to end: both acknowledge the initial `xdg_surface.configure` a second time with a serial no `configure`
ever sent, which xdg-shell requires the compositor to reject — the wlroots-based compositor CI runs under posts
that rejection against `xdg_wm_base`, code 4, not against `xdg_surface` itself, so the scenarios assert on
`xdg_wm_base#` rather than guessing the object from the spec alone. They differ in when: `--inject-protocol-error`
injects before the first frame, which is the fatal-before-dispatch path — the failure this needed CI to find,
where a renderer failure that happens before the client has read the socket (an unrecoverable `VkResult` from a
surface the compositor has already torn down, say) used to report its own symptom and exit before
`WaylandWindow::dispatchWithTimeout` ever saw the protocol error at all. `WaylandWindow::reportPendingDisplayError`
closes that gap: it drains the socket without blocking and reports whatever is on it exactly the way
`reportDispatchFailure` already does, and `WindowMain`'s top-level catch calls it before its own fatal report so
the Wayland cause, when there is one, lands on the trace ahead of the symptom that came from it.
`--inject-protocol-error-after-frame` injects the same rejection once a frame has already presented instead,
proving the *ordinary* path needs none of that: the surface is healthy, so the error reaches
`dispatchWithTimeout`'s own event loop with nothing to catch. The `protocol-error` and `protocol-error-loop` e2e
scenarios run the two, assert the structured line appears in the trace, and — via the scenario schema's `reject`
list — assert libwayland's own bare "Broken pipe" never does, so an `allowErrors` scenario that tolerates the
structured line can still fail on an unrelated regression in the same trace; `reject` failures are checked outside
`expectFailure`'s inversion for the same reason, so a rejected substring cannot be waved through by a negative
control expecting a different failure. The `xdg_wm_base.ping` responsiveness contract is #331's other remaining
half; this change is the diagnostic, the flush retry and the two fault-injection paths, not the whole event-loop
rework.

Both scenarios name `ready` as a line printed before their own injection, not `hello.js`'s own "bundle evaluated":
the before-bring-up hook can kill the process ahead of the bundle ever running, and the after-frame hook injects
before `WindowSession` — and therefore the bundle — even exists, so either scenario waiting on the bundle's own
line would be waiting on a race it can lose. `[rnl-decorations] mode=bare` prints unconditionally before both
hooks fire and is what each scenario waits on instead. Once the window dies on the injected error, `rnl_inject`
loses its socket and exits with status 1 the same way a closed window does, so both scenarios name
`expectsExitAfter` — the generalised form of `window-decorations-close`'s own opt-in — as the structured line's
own substring, `wayland protocol error: xdg_wm_base#` without the object id, which moves whenever another global is
bound before it (#60's data device moved it from 7 to 8): `resolveInjectionFailure` forgives that status only
once the trace carries it. `resolveExpectedOutcome` also takes `compositor.signalCode` now, alongside `trace`, and
folds `describeCompositorCrash` into the same unwaivable set `reject` already sits in — a signal there is `cage`
or the `rnl_window` child crashing, never a scenario's own exit, and it fails the scenario regardless of
`allowErrors` or `expectFailure` — the gap that let a run ending in a Hermes abort still print "passed", and that
let `expectFailure` on top of it wave the crash away as the negative control's own expected failure.

### Swapchain to SkSurface

Each swapchain `VkImage` is wrapped directly as an `SkSurface` through `GrBackendRenderTargets::MakeVk` plus
`SkSurfaces::WrapBackendRenderTarget`. There is no offscreen surface and no blit, because the wrap path is both the
simpler one and the one Skia's own `tools/window/VulkanWindowContext.cpp` uses, and it leaves every image barrier to
Skia. The only layout handling in our code is the `skgpu::MutableTextureState` requesting
`VK_IMAGE_LAYOUT_PRESENT_SRC_KHR`, passed to `GrDirectContext::flush`.

Per frame: create a semaphore, `vkAcquireNextImageKHR`, `SkSurface::wait` on that semaphore (Skia takes ownership
and destroys it), paint, flush with one signal semaphore and the present state, `submit`, then `vkQueuePresentKHR`
waiting on the signal semaphore. Render semaphores are per backbuffer and there is one more backbuffer than there
are swapchain images, so a command buffer retires before its semaphore is reused. That structure is copied from
Skia's reference implementation rather than invented.

`VK_ERROR_OUT_OF_DATE_KHR` from either acquire or present rebuilds the swapchain; `xdg_toplevel.configure` rebuilds
it too, so a resize is handled from whichever side notices first. What every *other* result does is the next
subsection.

### VkResult policy (#327)

`vkAcquireNextImageKHR` and `vkQueuePresentKHR` are the only two calls on the frame path whose failure is a normal
desktop event rather than a bug. A lid close, a suspend and resume, an output hotplug, a compositor restart and a
GPU reset all arrive as a `VkResult`, and an application that throws on all but one of them is not shippable — the
failure mode Zed carries in [zed#23288](https://github.com/zed-industries/zed/issues/23288),
[zed#14225](https://github.com/zed-industries/zed/issues/14225) and
[zed#43851](https://github.com/zed-industries/zed/issues/43851).

`VulkanResultPolicy` is the answer, as a table rather than a chain of `if`s at two call sites:

| `VkResult` | Recovery | Why |
| --- | --- | --- |
| `VK_SUCCESS` | proceed | — |
| `VK_SUBOPTIMAL_KHR` | present anyway, then recreate the swapchain | The image is valid and already drawn; dropping it would cost a frame the compositor could have shown. The swapchain merely no longer matches the surface. |
| `VK_ERROR_OUT_OF_DATE_KHR` | recreate the swapchain now | The image is not presentable at all, so there is nothing to salvage. This is the lid-close and the resize. |
| `VK_ERROR_SURFACE_LOST_KHR` | recreate the surface, then the swapchain | An output hotplug or a compositor restart invalidates the `VkSurfaceKHR` without invalidating the device, so the device, the queue and the `GrDirectContext` all survive. |
| `VK_TIMEOUT`, `VK_NOT_READY` | retry on the next frame | No image was free within the acquire timeout. A pacing outcome, not a fault. |
| `VK_ERROR_DEVICE_LOST` | rebuild the device, the queue and the `GrDirectContext`, then the swapchain | A lid close, a suspend and resume, a driver update and a GPU reset all arrive as this result, so an application that dies on it is not shippable — zed#23288. See below for what has to be dropped first. |
| `VK_ERROR_OUT_OF_HOST_MEMORY`, `VK_ERROR_OUT_OF_DEVICE_MEMORY` | fatal with a named diagnostic | No recovery exists that does not first free the allocation that failed. |
| `VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT`, everything else | fatal with a named diagnostic | An unrecognised result is a driver contract this code has never been read against; guessing a recovery would hide the bug rather than fix it. |

**The device-loss invalidation contract.** Rebuilding the device is the easy half; the half that decides whether
the next frame crashes is that no handle created on the lost device may reach the fresh one, which is the crash
[zed#62998](https://github.com/zed-industries/zed/issues/62998) reports, and that no handle may survive with its
texture emptied, which is the garbling [zed#58382](https://github.com/zed-industries/zed/issues/58382) reports.
That is a contract across classes rather than a code path, so it is written as one:
`GpuResourceInvalidation.h` enumerates every kind of cached resource in this process and what a device loss owes
each one.

| Cached resource | On device loss | Why |
| --- | --- | --- |
| `GaneshResourceCacheAndGlyphAtlas` | dropped before the next paint | The `GrDirectContext`'s own resource cache is where an uploaded image texture and the glyph atlas the text pipeline's paragraphs draw through actually live. It is *abandoned* rather than released, because releasing would free through a device that is already gone, and abandoning is what stops Ganesh issuing any further Vulkan call. |
| `SwapchainImageSurfaces` | dropped before the next paint | Every `SkSurface` wrapping a swapchain image, and the semaphores beside them, belong to the lost device. |
| `WebGPUSharedImages` | dropped before the next paint | Release shared images and fences after Ganesh and the swapchain surfaces, before destroying their device. |
| `RetainedSceneDecodedImagePixels` | re-uploaded from host memory | `SkImages::RasterFromPixmapCopy` bitmaps held by the nodes drawing them. They name no `VkDevice`, so the fresh one re-uploads them on first use — dropping them would blank the window for no reason. |
| `TextPipelineParagraphLayouts` | re-uploaded from host memory | `layoutParagraph` builds a `Paragraph` fresh for every measurement and every paint and stores none across frames, so there is nothing here to go stale. |

`kGpuCachedResources` is an array rather than a set because the order is load-bearing: the context is abandoned
before the surfaces built on it are released, so the last reference to a surface cannot free through a device that
is gone. `SkiaVulkanRenderer::recreateDevice` walks it, and `dropDeviceOwnedResource` switches over the
enumeration without a `default`, which is what makes a cache added to this process later a compile error here
rather than a garbled frame after a resume. The rebuild then re-selects the physical device against the
`VkSurfaceKHR` it already holds — the instance and the surface both survive a lost device — which re-queries
presentation support and re-reads the driver identity, because a device lost to a driver update comes back as a
different one. `createSwapchain` seeds every image's damage list with the whole surface, so the frame after the
recovery is a full repaint by construction.

The table is `GpuResourceInvalidation.{h,cpp}`, which includes neither Vulkan nor Skia for the same reason
`VulkanResultPolicy` does not, and is in the `rnl_core_tests` coverage gate at 100 % of lines and branches;
`GpuResourceInvalidationTest` asserts the whole of it as data, including the order the recovery walks it in.

There is no fence wait to police on this path: the acquire signals a semaphore and passes `VK_NULL_HANDLE` for its
fence, and every submission fence belongs to Ganesh, which does its own device-lost reporting. The swapchain
*creation* calls keep `checkVulkanResult` rather than the table, because a surface lost while rebuilding for a
lost surface has no recovery left to try.

Recreating the surface also re-queries `vkGetPhysicalDeviceSurfaceSupportKHR` for the retained queue family, since
the spec ties presentation support to a specific `VkSurfaceKHR` rather than to the physical device, and fails fatally
with the queue family and surface named if the new one does not support it, without rebuilding the device.

The table lives in `VulkanResultPolicy.{h,cpp}`, which include neither Vulkan nor Skia: it states the ten result
values as its own constants, exactly as `ToplevelState` states xdg-shell's four, which is what puts it inside the
`rnl_core_tests` coverage gate at 100 % of lines and branches. `SkiaVulkanRenderer.cpp` compiles a
`static_assert` per constant against `vulkan_core.h`, so a drift between the two is a build error rather than a
silently wrong policy.

**Proving the recreations.** The lavapipe-under-weston window job never returns any of these results: the rig
does not resize the toplevel, never hotplugs an output, never restarts the compositor and never resets the GPU,
so both recreation paths are unreachable from CI as it stands. `--window-debug` therefore arms one injected
`VK_ERROR_OUT_OF_DATE_KHR` at the first acquire and one injected `VK_ERROR_DEVICE_LOST` at the next, which are
fault injections and not mocks — the renderer takes the real recoveries, rebuilding a real swapchain against the
real surface and then a real `VkDevice`, `VkQueue` and `GrDirectContext` against the real driver. Each prints the
result it injected, the size it rebuilt at and the driver it came back on, so the recovery is visible in the trace
rather than inferred.

Under Hyprland on a `AMD Radeon 890M Graphics (RADV STRIX1)`, both injections rebuild and the run goes on to
present, and `--window-debug --screenshot` and a plain `--screenshot` of the same fixture produce a
byte-identical image (sha256 `ce989cec…7051`) — which is the assertion that the rebuilt device renders the same
frame the original one would have: the recovery is complete, not merely survived. The tables themselves are
proved by `VulkanResultPolicyTest` and `GpuResourceInvalidationTest`.

**What is still not proved.** Issue #327's third acceptance criterion is an e2e step that restarts the headless
compositor mid-scenario and asserts the application renders afterwards, and it is not built because as written it
is not reachable. `scripts/e2e.ts` runs the window as cage's child in one process tree, so killing the compositor
kills the window with it; and even given a compositor started independently, a Wayland client does not survive its
compositor's death at all — the `wl_display` socket goes away, every object with it, and the client would have to
reconnect and rebuild its surface, its toplevel and its seat, which no desktop toolkit does. A compositor restart
is therefore a process-model question and not a `VkResult` one, and it belongs to #369. What a compositor restart
*does* deliver to a surviving Vulkan surface — `VK_ERROR_SURFACE_LOST_KHR` — is already a recovery in the table
above.

### Surface commit ordering (#328)

A Wayland client that is mapped but never shown is this platform's *default* failure rather than an exotic one,
and Zed carries the whole class: [zed#16428](https://github.com/zed-industries/zed/issues/16428) is the tracking
issue with forty comments, [zed#37918](https://github.com/zed-industries/zed/issues/37918) is a toplevel that was
never mapped because a buffer was committed before the configure was acked,
[zed#16414](https://github.com/zed-industries/zed/issues/16414) is an empty window under llvmpipe, and
[zed#52062](https://github.com/zed-industries/zed/issues/52062) is a frame the compositor never showed. Our CI
*is* lavapipe under headless weston, which is the configuration all of them are least reliable in, so the failure
mode our entire golden suite depends on is a silently blank window.

There are four reachable causes and they share one symptom, no error and no log line anywhere:

1. A buffer attached before the initial `xdg_surface.configure` was acknowledged. xdg-shell forbids it; a
   compositor either raises a protocol error or never maps the toplevel.
2. A buffer whose extent disagrees with the configured one, which is a content update the compositor did not ask
   for.
3. An acquire that keeps returning no image, which a software driver given `minImageCount` images does under load.
   Retrying it forever *is* the blank window.
4. A content update the compositor `discarded`. It never turned into light and it is owed no `wl_surface.frame`
   callback, so a client that only draws on one stops there and shows whatever was last accepted — after the first
   frame, nothing.

All four are one question asked once per frame — may this frame attach a buffer, and if not, what has to happen
instead — so `SurfaceCommitGate.{h,cpp}` is one table rather than four guards spread through the renderer. Like
`VulkanResultPolicy` and `ToplevelState` it includes neither Vulkan nor Wayland, which is what puts it inside the
`rnl_core_tests` coverage gate at 100 % of lines and branches. `SkiaVulkanRenderer::drawFrame` gathers the state
and carries the action out; it decides nothing.

The rule is in precedence order, because more than one cause can hold at once and only the earliest is actionable:

| Precedence | Condition | Action | Why |
| --- | --- | --- | --- |
| 1 | No acknowledged configure | `WaitForConfigure` | Nothing may be attached, and the configured extent does not exist yet, so nothing below can even be assessed. |
| 2 | The swapchain extent disagrees with the configure | `RecreateSwapchainAtConfiguredExtent` | The frame attaches nothing and the next one is at the extent the compositor asked for. |
| 3 | `kAcquireStarvationLimit` (3) starved acquires in a row, and the swapchain has grown fewer than `kMaxExtraSwapchainImages` (2) times | `RecreateSwapchainWithMoreImages` | One starved acquire is the pacing outcome `VulkanResultPolicy` already answers with `RetryNextFrame`; a run of them is evidence the swapchain is too small under this driver. |
| 4 | The last content update was discarded | `RepresentDiscardedFrame` | Draw and present again rather than waiting for a callback that is not owed. The re-present is a **full repaint**, not an idle present, so what the compositor gets this time is a complete frame. |
| 5 | Otherwise | `AttachBuffer` | The ordinary frame. |

The ceiling in row 3 is the part that running it under a real compositor taught. A compositor is allowed to hold
every buffer of a surface it is not showing — Hyprland does, for a window on an inactive workspace — so an
occluded window starves *every* acquire, forever, with nothing wrong. Without the ceiling the shortage recovery
fires every fourth frame and allocates a swapchain each time. Two extra images relieve a real shortage; past
that, retrying is the correct behaviour and the rule says so.

A discard also has to reach the run loop, not only the renderer, because the frame clock would otherwise never
schedule the frame that replaces it: `WaylandWindow::hasContentUpdateDiscarded` joins `shouldDraw` and a pending
capture as the third reason `WindowMain` draws regardless of the clock, and the frame that draws is the one that
consumes it through `takeContentUpdateDiscarded`.

#### Forcing each state

None of the four has a trigger a developer can otherwise pull: no compositor withholds the initial configure on
request and no driver starves an acquire to order. `--window-debug` therefore walks all four, one fault every
other frame, through `injectSurfaceCommitFaultOnNextFrame`. A fault is applied to the state the frame actually
observed and changes exactly the one field it names, so the action it provokes and the recovery that follows are
the real ones rather than a fabricated path. The frame between two faults is an ordinary one, which is what makes
its present the proof of recovery rather than a present the fault happened to allow. Under Hyprland the trace
reads:

```text
[rnl-window] injecting surface-commit fault commit-before-configure
[rnl-window] surface-commit wait-for-configure attached nothing
[rnl-window] injecting surface-commit fault buffer-extent-mismatch
[rnl-window] surface-commit recreate-swapchain-at-configured-extent attached nothing
[rnl-window] surface-commit attach-buffer presented
[rnl-window] injecting surface-commit fault acquire-starvation
[rnl-window] surface-commit recreate-swapchain-with-more-images attached nothing
[rnl-window] surface-commit attach-buffer presented
[rnl-window] injecting surface-commit fault content-update-discarded
[rnl-window] surface-commit represent-discarded-frame presented
```

Every injected state is followed by a present. The window recovers rather than going blank, which is the whole
claim.

#### The first-frame golden

`window-first-frame.png` is a third window fixture and it asserts what the other two cannot. It takes no bundle
and exactly one frame. A bundle mounts on the JavaScript thread, so its first frame is legitimately empty and
proves nothing; `WindowMain`'s placeholder is painted synchronously, so the very first content update this client
commits already carries the whole picture. Capturing that one frame is therefore the assertion that the *first*
buffer attached is the one the compositor shows — an invisible window fails it, and a settled capture sixty frames
later does not. See *Window goldens*.

### Surface format and composite alpha (#328)

An invisible window has a second, unrelated cause besides the ordering rule above: a swapchain created with a
composite alpha or an image format the surface does not actually support, or one Skia's premultiplied output
blends incorrectly against. `SkiaVulkanRenderer::createSwapchain` used to answer both with a loop and a ternary; both are
now one table each in `SurfacePresentationPolicy.{h,cpp}`, which — like `VulkanResultPolicy` and
`SurfaceCommitGate` — includes neither Vulkan nor Skia, which is what puts it inside the `rnl_core_tests` coverage
gate at 100 % of lines and branches.

**Composite alpha**, over the reported `VkSurfaceCapabilitiesKHR.supportedCompositeAlpha`:

| Precedence | Supported bit | Choice | Why |
| --- | --- | --- | --- |
| 1 | `VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR` | pre-multiplied | Matches Skia's output exactly: `SkSurfaces::WrapBackendRenderTarget` always paints `kPremul_SkAlphaType`, so nothing further has to change per pixel. |
| 2 | `VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR` | opaque | The compositor ignores the alpha channel entirely. Transparency is lost, but nothing blends incorrectly. |
| 3 | `VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR` | post-multiplied | Expects straight alpha; premultiplied colour composited through it blends translucent edges incorrectly, but the swapchain is still valid. |
| 4 | otherwise (INHERIT is the only bit reported) | inherit-from-window-system | The Vulkan specification guarantees at least one bit is always set, so this is reached only on an INHERIT-only surface. |

**Surface format**, over the sRGB non-linear candidates `vkGetPhysicalDeviceSurfaceFormatsKHR` reports, reduced to
which of the two formats `colorTypeForFormat` can wrap (`VK_FORMAT_B8G8R8A8_UNORM`, `VK_FORMAT_R8G8B8A8_UNORM`):
the preferred format wins if it is present, the fallback wins if only it is present, and `NoUsableFormat` — the
missing-preferred-format case — is a named failure rather than an unreachable default when neither is.

`SkiaVulkanRenderer.cpp` compiles a `static_assert` per composite-alpha constant against
`VkCompositeAlphaFlagBitsKHR`, exactly as it does for `VulkanResultPolicy`'s `VkResult` constants, and prints the
choice it made — `[rnl-present] swapchain format=<bgra8|rgba8> composite-alpha=<choice>` — on every swapchain
creation, so the table's decision is visible in the trace rather than inferred. The line is tagged
`[rnl-present]` rather than `[rnl-window]` because `ERROR_TRACE_PATTERNS` in `scripts/e2e/trace-grading.ts`
treats every `[rnl-window]` line as a fault: that prefix is reserved for diagnostics, and an informational
line wearing it fails every e2e scenario that starts a window. On this project's own RADV
development driver the trace reads `format=bgra8 composite-alpha=pre-multiplied`.

**Proving the blend.** `--transparent-background` clears the scene to `SK_ColorTRANSPARENT` instead of
`kSceneBackgroundColor`, so the swapchain image carries a real alpha channel outside whatever the scene paints —
the `window-translucent.png` golden fixture (`translucent-view.js`) is a single half-transparent box painted this
way, over the window's own transparent background, and the `composite-alpha` e2e scenario runs the same bundle
against a live compositor asserting the trace line above appears. What that scenario cannot yet prove is what the
*compositor* actually composited: `rnl_window --screenshot` reads back the swapchain image before the compositor
touches it, so proving the compositor's own output is not uniformly transparent needs a compositor-side capture —
`zwlr_screencopy_v1` against cage, which this rig does not have a client for. #328 stays open for that capture.

### Pacing

`wl_surface.frame` throttles drawing. `requestFrameCallback` runs
immediately before `vkQueuePresentKHR`, because present is what commits the surface and `wl_surface.frame` applies
to the next commit on the connection. The run loop then waits in `poll` on the Wayland file descriptor.

A poll timeout keeps the loop responsive when a compositor withholds callbacks, for example on an inactive
workspace. `FrameClock` decides whether a timeout needs a redraw. Scheduling with `wp_fifo_v1` and
`wp_commit_timer_v1` remains [planned](https://github.com/react-native-linux/react-native-linux/issues/20).

### Frame clock (#59)

The fallback in *Pacing* keeps the connection dispatching, but on its own it says nothing about whether the frame
it wakes for should actually be drawn. Gating that naively on "did the callback fire" would make an occluded
window's animation stop dead the moment Hyprland stops sending callbacks for it; drawing unconditionally on every
wakeup, callback or fallback, makes a hidden window redraw every 50 ms forever for no reason. `FrameClock`
(`packages/core/src/FrameClock.h`) is the state machine that picks neither of those: a pure, dependency-free class
with no Wayland and no clock reads of its own — every timestamp is a `std::chrono::steady_clock::time_point` the
caller passes in.

Two inputs, one flag, and both draw only if `hasPendingWork` is true:

- `onFrameCallback(now, hasPendingWork)`. An idle visible window must not present an unchanged picture on every
  callback (#703). It still draws for `kSettleCallbacks` (two) callbacks after the work runs out, so a commit
  landing just after the last change is still met by a callback. A timer draw restarts the settle too. These draws
  change nothing, so they commit without a buffer (*Damage tracking*). Skipping the draw is also what stops the
  callbacks, because only a draw re-arms `wl_surface.frame`; `WaylandWindow::skipFrame` consumes the fired callback
  so the next wait sleeps the fallback interval instead of returning at once. That interval is
  stretched from `FrameClock::pacingPeriod`: after a skip it is the display period `wp_presentation` reported (or,
  where the compositor reports zero, `FrameTiming::refreshNanoseconds`, the median of recent frame times above a 2
  ms floor), and after a draw, with a callback armed, it is two display periods and never under 60 Hz, so a slightly
  late callback is not beaten by an off-vsync timer draw. The first tick that finds pending work draws and re-arms
  the callback. Every producer is therefore one of the signals `hasPendingWork` composes, read on the frame thread:
  a JavaScript commit, an image decode or a `<TextInput>` editor state that changed (a caret blink, not the
  unchanged state `TextInputController` publishes every frame) is mounting damage, a `requestAnimationFrame` or a
  worklet job is `ReactHost::hasPendingFrameRequests`, and a running animation is the choreographer's flag. A JS
  timer is not a producer: `HostTimerRegistry` fires it on its own thread and what it changes arrives as a commit,
  so an app holding a 60 s interval still goes idle. Input needs no signal: it arrives on the Wayland socket, which
  ends the wait. A resize, a chrome change, a
  pending capture and a discarded content update draw regardless, and so does every tick after a draw that presented
  nothing (`FrameClock::recordDrawOutcome`). A failed acquire or present already took the damage, so the clock
  retries even when the window has no new work and the compositor sends no callback. `IdleWakeTest`
  proves each producer wakes an idle clock from another thread and that a pending timer or an unchanged editor state
  does not, and the `idle-wake` and `text-input-typing` scenarios prove the window presents nothing while idle. The
  frame presented after a skip starts a new `FrameTiming` run, also when the first update after the skip is
  discarded, so the idle span is not a frame time, and `--frames` counts idle ticks beside presented frames, so a
  fixture still ends.

  **An idle loop sleeps (#711).** After an iteration that drew nothing the loop does not poll at the display's rate. It
  waits on `FrameWake`'s eventfd, the Wayland socket, the clipboard's pipes, the desktop portal's and the
  single-instance bus and the automation socket, until the caret's next blink, and never longer than a second. Whatever
  publishes work from another thread calls `FrameWake::signal` after it, and the loop drains the eventfd before it
  reads any state, so a change lands either in that read or in the next wait. A Debug build reports `[rnl-window] an
  idle wait expired with work pending` when the second passes and there is something to draw nobody signalled, which
  fails every e2e scenario. It sees draw work only, and only while no field is focused, because the caret ends that
  wait first. So every other producer needs its own test with `takeFrameWake`. `idle-wake` also counts the sleeps
  (`maxIdleWaits`), and `idle-wake-caret` does with a focused field.

  A native delay on the frame thread is not a producer, so a new one needs a deadline in that wait. The caret blink is
  the only one today. These keep the display's rate instead: an animated image on screen until its last repetition, an `onScroll` its throttle
  still owes, a held key, a WebGPU canvas waiting for the GPU, a `--screenshot` run its driver does not hold open and
  injected steps. JavaScript delays (Pressable, Gesture Handler, `Animated.delay`) are timers of their own thread,
  Reanimated's `withDelay` asks for every frame, and LayoutAnimation is not driven yet (#123). The first iteration
  after a sleep advances images, switches, spinners and scrolling by one display frame, because they start there; only
  the caret and `scrollEventThrottle` count the sleep.

  A window the compositor stopped pacing sleeps the same way once it has nothing to do. While it still animates, it
  keeps the stretched fallback interval.

  **An empty commit's wait ends early (#1005).** No frame is on its way after a commit without a buffer, so damage and
  input end its wait, and what is ready is painted within the same refresh. Every other `FrameWake` signal still waits
  for the callback, or a `requestAnimationFrame` loop that changes nothing would run ahead of the display. For the same
  reason JavaScript's `requestAnimationFrame` always waits for the callback. The queued `runOnUI` jobs, worklet frame
  callbacks and animations run in an early turn only when it has damage to paint, and `--frames` does not count such a
  turn. Painting arms the painted frame's own callback, so at most one painted frame is in flight. `EmptyCommitWaitTest`
  proves the wait against a fake compositor, `raf-idle` and `reanimated-clipped-count` the rate, and `early-paint` the
  latency. An early paint has its own journal interval even if the previous frame still awaits presentation feedback.

  **Input during a painted frame (#1079).** While a buffer is in flight, a physical pointer button or key press
  or release, a touch down, up or cancel, or any IME event triggers early delivery. The window drains the queue
  in order through the last such event, including preceding motion and scroll axis events. Trailing motion stays
  queued. A pending resize defers delivery until the window applies the new layout. While the decoration mode
  differs from the one at entry, the window keeps waiting and leaves input queued for the normal turn to
  update the chrome before routing input.

  The window routes chrome events and sends the rest to `WindowSession::deliverEarlyInput`. Hit testing uses
  the live mounted tree, which can already differ from the last presented picture. The window keeps no snapshot
  of that tree at presentation time. After dispatch, `FabricHost::deliverEarlyInput` calls `publishPendingChange`
  for the focused field before inducing the event beat. The compositor's text-input flush stays on the normal
  turn to avoid an extra commit that could invalidate a pending IME serial. The window resumes the same wait.
  An event worklet can run inline, but frame callbacks, animation steps, scroll integration and key repeat keep
  their usual cadence.
- `onFallbackTimeout(now, hasPendingWork)`. An idle occluded window with a static picture must not spin the GPU on
  every fallback wakeup; a window with something still moving must not stall just because nothing sent it a
  callback.

The delta each drawing tick reports is wall-clock time since the *last drawing tick*, regardless of which input
produced either one — a fallback-timeout draw is not measured from the last callback, and a skipped (no-work)
timeout does not move that reference at all, so the next real tick's delta is still correct. The first callback to
arrive after one or more fallback-driven ticks is flagged `resumed`, exactly once, which is what a caller would use
to detect "the frame source came back" rather than "vsync ticked again". Liveness is otherwise just counters:
`callbackTicks`, `timerTicks`, `resumeTransitions` and `lastCallbackAt` — a frame source that has gone silent shows
up as `timerTicks` climbing while `callbackTicks` stops. `WindowSession::frameClock()` is a plain getter; the
per-frame timeline is Tracy's, below.

**Tracy (#20).** `-DRNL_ENABLE_TRACY=ON` fetches TracyClient, pinned to v0.14.1 by commit, and links it into
`rnl_window`. Run the window and attach a Tracy viewer to see each frame marked (`FrameMark` after the draw) and
split into four named zones:

| Zone | Where |
| --- | --- |
| `input and event beat` | `WindowSession::deliverInput` |
| `animation tick` | `WindowSession::tickAnimations` |
| `take frame` | `WindowSession::takeFrame` |
| `paint` | the paint callback inside `drawFrame` |

- **Off is the default.** A normal build fetches and links nothing, because `FrameProfiling.h` defines the two
  macros away. A default `rnl_window` contains no Tracy symbol at all.
- **A Tracy build is a profiling build.** The client's start-up and the cost of each zone are its own, so the e2e
  frame budgets are not expected to hold under it.
- **TracyClient's own `TRACY_ENABLE` is forced on.** It came up off in this configure, which compiles the client
  as no-ops.

`WindowSession` owns one `FrameClock`, separate from the `lastFrameTime_` clock `deliverInput` already uses for
scroll physics and the caret blink — that clock paces *input*, once per loop iteration regardless of whether a
paint happens, and does not need to know about draw gating. `recordFrameTick` is the bridge: `WindowMain`'s run
loop calls it once per iteration with `Source::Callback` when `WaylandWindow::hasFrameCallbackFired()` is true (the
callback fired during the previous `waitForRedraw`) and `Source::Timer` otherwise, and only calls `takeFrame` plus
`SkiaVulkanRenderer::drawFrame` when the returned `Tick::shouldDraw` is true. Skipping the call is what skips the
GPU work — `drawFrame` is also what re-arms the next frame callback, so a skipped iteration correctly leaves the
previous callback (or lack of one) outstanding rather than requesting a new one it would just have to skip again.

`hasPendingWork` for a `Timer` tick is four signals, ORed, computed by `WindowSession` and `FabricHost` between
them:

- `LinuxMountingManager::hasPendingDamage()` — a mount, an image decode, a focus change or an editor-state change
  since the last `takeFrame`. This is a dedicated flag on the mounting manager, not a peek at `RetainedScene`'s
  damage list, because the retained scene has no non-consuming way to ask "is there damage" without changing its
  mutation-tracking contract.
- `ScrollController::isScrollActive()` — any target still being dragged or still gliding, read from the controller's
  own state rather than by calling `advance` a second time for the same frame.
- `ReactHost::hasPendingFrameRequests()` — a `requestAnimationFrame` callback or worklets' frame work outstanding.
  A JS timer is not part of it (#703): `HostTimerRegistry` fires a timer on its own thread whatever the window does,
  and what the callback changes reaches the window as mounting damage.
- `LinuxAnimationChoreographer::isActive()` — a running animation, which is the signal #129 added. `resume` and
  `pause` come from `AnimationBackend::start` and `::stop`, so this is exactly "the backend has a frame callback
  registered", and it is what stops an animation freezing the moment Hyprland withholds callbacks for a background
  workspace. See *Animation choreographer*.

What this does not cover: an end-to-end test under the headless compositor that actually withholds frame callbacks
and asserts the window keeps animating from the fallback alone is a follow-up, not part of this change. `FrameClock`
itself is unit-tested exhaustively (`packages/core/tests/FrameClockTest.cpp`); the withheld-callback path is
exercised today only by reasoning about `WaylandWindow` and `SkiaVulkanRenderer`, not by a running compositor.

#### requestAnimationFrame (#263)

`requestAnimationFrame` is the JavaScript-visible face of the frame clock, and the one upstream does not give a
new platform for free. `TimerManager::attachGlobals` installs it as `setTimeout(callback, 0)` — its own comment
says as much — and on this platform that means `HostTimerRegistry` hands each registration to a
`TaskDispatchThread` whose `std::priority_queue` orders tasks by deadline alone. Two consequences, both reported
upstream: callbacks registered in one turn share one deadline and come back in heap order rather than registration
order (react-native#48005), and a callback that registers another gets it back as soon as the dispatch thread pops
it — there is no frame in the picture at all, so a `requestAnimationFrame` loop spins the dispatch thread instead
of running at frame rate.

`AnimationFrameQueue` (`packages/core/src/AnimationFrameQueue.h`) replaces that path for the two globals, which
`ReactHost` installs after `attachGlobals` — `ReactInstance::initializeRuntime` runs the bindings installer second,
so assigning the properties there is what decides which implementation JavaScript sees. Like `FrameClock` it is
pure: no JSI, no clock reads, every timestamp passed in. Three rules:

- **Registration order, once per frame.** `dispatchFrame(timestamp)` invokes everything registered before it, in
  order, each exactly once, all with the same `timestamp`. One timestamp per frame is what makes "which frame did
  this run in" answerable from JavaScript, which is how the fixtures assert it.
- **A request made inside a callback belongs to the next frame.** The batch is swapped out of the pending list
  before the first callback runs, so a re-registration lands in a list this dispatch will not touch. That is what
  paces a self-perpetuating loop at frame rate.
- **Cancellation from inside a callback is honoured.** A cancelled entry of the batch being dispatched is emptied
  rather than erased, so cancelling the callback after the running one drops it without moving the entries behind
  it. A handle is never zero and never reused, so a stale or negative handle cancels nothing, as on the web.

Liveness is `hasPendingRequests`, which `ReactHost::hasPendingFrameRequests` ORs into the frame clock's pending-work
signal above. Without it a window whose compositor withholds `wl_surface.frame` — occluded, or on an inactive
workspace, which ADR-0001 decision 3 names — would draw no frame, dispatch no callback, and the loop would stop
until something else woke it: react-native#57592 as seen from JavaScript. It stays true *through* a dispatch as
well as before one, so a loop that re-registers from inside its own callback is never observed idle by the frame
thread asking mid-dispatch.

Threading contract: `request`, `cancel` and `dispatchFrame` all run on the JavaScript thread — the first two from
the host functions, the third from the task `ReactHost::dispatchAnimationFrames` posts there, which is why
callbacks are invoked with no lock held and may re-enter the queue. `hasPendingRequests` is read by the frame
thread, which is the only reason the state is behind a mutex. `WindowSession::tickAnimations` drives the dispatch,
beside `LinuxAnimationChoreographer::tick` and from the same `now`, so the native and the JavaScript animation
drivers of one frame integrate against one instant. `ReactHost`'s destructor empties the queue before it destroys
the instance, for the same reason it releases the TurboModules first: the callbacks are `jsi::Function`s.

Three test layers, per the acceptance of #263. `packages/core/tests/AnimationFrameQueueTest.cpp` is the queue,
table-tested, at the 100 % gate — including a thousand registrations dispatched in order, the self-perpetuating
loop advancing exactly one callback per frame across fifty frames, each cancellation shape, and what a throwing
callback leaves behind. **The fallback path is proved there too**, and not by an end-to-end run: a test composes
`AnimationFrameQueue::hasPendingRequests` with `FrameClock::onFallbackTimeout` exactly as
`WindowSession::hasPendingWork` does, drives a hundred fallback timeouts with no `wl_surface.frame` ever arriving,
and asserts the loop advanced once per timeout — with a negative control that the same timeout stops drawing once
the loop stops re-registering. `hello_react --raf-trace packages/core/test-bundles/raf-order.js 3` is the three
ordering rules as a trace a bundle prints for itself, over synthetic 60 Hz timestamps so the trace is
reproducible; the `raf-order` e2e scenario asserts that trace under cage. The `raf-idle` scenario asserts the
narrower end-to-end claim: `raf-idle.js` commits one static view and then does nothing but re-register for 120
ticks, so nothing damages, nothing scrolls and no native animation runs, and its tick counter advancing is the
proof that **the loop keeps ticking while nothing else repaints**. Tick 120 then changes the color, and `minIdleGapMs` needs a
second without a presented frame before it, so an idle tick that presents fails the scenario.

It fails on any Vulkan validation error too (#985), so a local run needs the Khronos validation layer,
`vulkan-validationlayers` on Ubuntu. Without it the scenario fails because the layer never loads.

What this does not cover: no e2e scenario proves fallback-only progress, because cage always delivers
`wl_surface.frame` and no scenario step can suspend it — withholding the callback needs a compositor the harness
does not have, which is the gap the end of this section's parent already names as a follow-up. `raf-idle` is
therefore "keeps ticking while nothing else repaints", never "ticks on the fallback alone"; the fallback claim
rests on the unit composition above. The one seam with no test at all is the wiring — that
`ReactHost::hasPendingFrameRequests` is the thing that ORs the queue into that signal — because reaching it needs a live
runtime; it is covered by `raf-idle` and by inspection.

### Desktop lifecycle contract (#218)

macOS's lesson, made positive: `KeyEvent.h`, `MouseEvent.h` and secure text entry shipped on react-native-macos
with zero tests and a focus-group capability that silently disappeared between fork generations, because CI there
only proves `build-macos` exits 0. The contract this section names — `xdg_toplevel.configure`'s
activated/maximized/fullscreen/resizing bits, `wl_surface` enter/leave, keyboard focus enter/leave, and
close-request teardown — is the Wayland equivalent, and every desktop-only behaviour below lands with its
assertion in the same change that adds it, which is the rule macOS did not follow.

**The decode is pure, and that is what the coverage gate scores.** `ToplevelState`
(`packages/core/src/ToplevelState.h`) is a struct of flags — `activated`, `maximized`, `fullscreen`, `resizing`,
the four tiled edges and `suspended` — and `decodeToplevelStates` maps the raw `uint32_t` values
`xdg_toplevel.configure`'s `wl_array` carries onto it. The function takes a pointer and a count rather than a
`wl_array`, and the numeric values it switches on (`MAXIMIZED = 1` through `SUSPENDED = 9`) are xdg-shell's own
frozen wire values rather than the generated enum, because the generated header only exists under `RNL_ENABLE_WINDOW` and this file has to
compile under `RNL_BUILD_TESTS`, which does not probe for Wayland at all. That is what puts the decode itself —
the part of this contract that can be arithmetically wrong — under the 100% line-and-branch gate
(`packages/core/tests/ToplevelStateTest.cpp`) the same way `FrameClock` and `DimensionsSource` are, without
pulling libwayland into the test configure.

**`WaylandWindow` is the seam that decode feeds.** `onToplevelConfigure` decodes every `configure`'s state array
and coalesces a burst of them into one pending change, mirroring `DimensionsSource::takeChangeIfAny`:
`toplevelState()` reads the current bits and `takeStateChange()` reports whether they moved since the last call.
The same class now also counts `wl_surface.enter`/`.leave` (`outputEnterCount`/`outputLeaveCount`) and forwards
`WaylandSeat::hasKeyboardFocus`, which `wl_keyboard.enter`/`.leave` set directly.

**Activation and suspension reach JavaScript as `AppState` (#765).** `WindowSession` seeds `AppStateModel` with
`toplevelState()` before the bundle loads, then `deliverToplevelState` hands it the state every frame, and the
model emits only when its answer changes. The status is visibility, as react-native-web's is: a `suspended` window
(xdg-shell version 6, which the window binds) is `background` and every other window `active`. Activation is focus
alone — `appStateFocusChange`, which `AppState.js` turns into `focus`/`blur` — and never `inactive`, because apps
written for iOS pause media and reconnect around `inactive`, and a desktop window loses focus on every alt-tab. The
model is written on the frame thread and read on the JavaScript thread under one mutex, and its events reach
JavaScript through the module's `CallInvoker`. Maximize/fullscreen and window-level keyboard focus
still have no JavaScript landing spot; `--window-debug` on `rnl_window` prints every transition this section
describes to stdout, which is the manual, real-compositor proof for those. The `app-state` e2e scenario replays a
deactivation, a suspension and a reactivation through `--inject-window-sequence`'s `{Deactivated}`, `{Suspended}`,
`{Resumed}` and `{Activated}` tokens, because cage never takes activation away from its only window.

**Window focus does not touch node focus, by construction rather than by a guard.** `FocusModel` owns which node
is focused and has no window-level concept at all — nothing calls it from `WaylandSeat`'s keyboard enter/leave
handlers, so a window losing and regaining keyboard focus leaves `focusedTag_` exactly where it was. That is the
whole of how "deactivating the window must not lose the focused node's state, and reactivating must restore it"
holds today: there is nothing to restore, because nothing was ever lost. See the docblock on `WaylandSeat` for
the same statement next to the code it describes.

**What is proven where, and why not more of it is e2e.** cage is a kiosk compositor: one window, always
fullscreened, always focused. It cannot deactivate the window it owns (there is no second window to focus
instead), cannot resize or maximize it (the client is fullscreened to the output, and neither the compositor nor
`rnl_inject`'s script vocabulary exposes an output-mode change), and the e2e driver never sends
`xdg_toplevel.close` (`scripts/e2e.ts` lets `rnl_window` exit on its own `--frames` budget). So:

- **Initial `configure` → initial commit** is proven by every existing e2e scenario, structurally: `WaylandWindow`'s
  constructor blocks on `wl_display_roundtrip` until `configured_` is true before `rnl_window` can load a bundle
  at all, so a scenario's `ready` line printing is itself the assertion.
- **Activate/deactivate, maximize/fullscreen, resize, `wl_surface` enter/leave** cannot be driven by cage as
  built, so each is covered by `ToplevelStateTest.cpp`'s decode coverage plus `--window-debug`'s manual proof
  instead of an e2e trace, per the exception this issue's brief carves out for exactly this situation.
- **Keyboard focus enter** happens implicitly the moment `rnl_inject` attaches its virtual keyboard — wlroots
  sends `wl_keyboard.enter` to the focused client when the resource is created (see *The injector* in *E2E driver
  (#7)*) — so every scenario that types or presses a key, `text-input.json` included, already exercises it; there
  is no `.leave` under cage for the same single-window reason as deactivation.
- **Close-request teardown.** `xdg_toplevel.close` sets `WaylandWindow::closed_`, and `WindowMain`'s loop exits
  through the same `~WaylandWindow`/`~WindowSession` path a normal exit takes — stop the surface, drain the
  JavaScript thread, then destroy the Fabric host and the instance. Neither class is part of the Hermes-free
  `RNL_BUILD_TESTS` configure (both need libwayland or Skia), so there is no unit test exercising that destructor
  order under ASan/TSan today: the sanitizer jobs run the ordinary unit suite, which does not touch this path,
  so close-request teardown is not proven under a sanitizer or under a real close event anywhere yet. That gap
  is named on issue #218
  rather than closed by this change, since exercising it needs either a fake `xdg_toplevel` the window build can
  substitute for the real one or an e2e step that sends a close request — both bigger than this issue's remit.

### The serial ledger (#330)

Five upcoming pieces of work each need a Wayland serial — `wl_data_device.set_selection`/`start_drag` for #60,
`xdg_popup.grab` for #62, `xdg_toplevel.move`/`resize` for the decoration work, `wl_pointer.set_cursor` for #40,
and `xdg_activation_v1.get_activation_token` — and each is silently declined by the compositor when given the
wrong one. zed#52170 is the canonical shape of the bug: "Copy Path" worked from the keyboard and failed from a
mouse click, because `set_selection` was built from whichever serial happened to still be in scope rather than
the one the click itself carried.

**`WaylandSerialLedger` (`packages/core/src/WaylandSerialLedger.h`) is the one place a serial is written down.**
It is libwayland-free — every argument is a `uint32_t` a listener has already unwrapped — which is what puts it,
like `ToplevelState`, under the 100% line-and-branch gate without pulling libwayland into the test configure
(`packages/core/tests/WaylandSerialLedgerTest.cpp`). Two rules, both GPUI's (`crates/gpui_linux/src/linux/wayland/
serial.rs`):

- **Only a press updates its kind.** `wl_pointer.button` and `wl_keyboard.key` fire on release too, and a
  request built from a release serial is declined, so `recordPointerButton`/`recordKeyboardKey` take the
  pressed/released state and the release branch is a no-op.
- **The merged kinds track arrival order, not numeric magnitude.** `InteractiveMove` (the latest pointer button
  or touch press, for `xdg_toplevel.move`/`resize`/`show_window_menu`) and `Selection` (the latest press of any
  kind, for `set_selection`/`start_drag`) are each updated by an unconditional overwrite inside every qualifying
  `record*` call. `uint32_t` wraps, so comparing "the larger serial" against "the more recent" one breaks the
  instant it does; never comparing at all, and relying on the event loop delivering events in the order they
  arrived, is what survives the rollover.

`PointerEnter` and `KeyboardEnter` are their own kinds, separate from a press: `wl_pointer.set_cursor` (#40)
needs the *enter* serial specifically, and sending it a press serial is exactly the "serial from the wrong seat
event" failure this ledger exists to rule out. `Configure` is independent of every input kind, because
`xdg_surface.ack_configure` needs exactly the serial its own `configure` carried and nothing else. A kind that
has never recorded a qualifying event reads as zero from `serial()`; `requestSerial()` is the version an actual
request should call, and it returns `std::nullopt` with a `[wayland-serial-ledger]` log line instead — a request
built from zero fails exactly as silently as one built from a stale serial, so a caller with no qualifying event
yet must not send the request at all.

**`WaylandWindow` owns the one ledger; `WaylandSeat` is given a reference to it.** `WaylandSeat`'s pointer and
keyboard listeners feed `PointerEnter`, `PointerButtonPress`, `KeyboardEnter` and `KeyboardKeyPress` from inside
the same dispatch that fills its `InputEvent` queue. `WaylandWindow::handleSurfaceConfigure` records `Configure`
and then acks the serial it just read back out of the ledger rather than the raw listener argument a second
time, which is what keeps this the one `ack_configure` call site a future edit could otherwise point at the
wrong event's serial. The seat records each `wl_touch.down` serial with `recordTouchDown` so a title-bar touch
can start an interactive move or resize.

**`WaylandClipboard` is the first request built from it**: `set_selection` reads `Selection` (#60, below). #62,
#63 and #40 are each still open, and `WaylandWindow::serialLedger()` is the seam each of them reads from when it
lands.

### Clipboard (#60)

Text copied in this process reaches other applications, and text they copy pastes here, over the seat's
`wl_data_device`. `src/Clipboard.cpp` stays the one clipboard Ctrl+C/X/V and `RNCClipboard` read and write;
`src/WaylandClipboard.cpp` keeps it in step with the selection on the frame thread, so no Wayland object is ever
touched from the JavaScript thread.

- **Copy.** `setClipboardText` marks the text for publishing; `WaylandWindow::waitForRedraw` calls
  `publishPendingText` once per frame, which offers a `wl_data_source` in `text/plain;charset=utf-8`,
  `text/plain` and `UTF8_STRING` (the X11 name XWayland clients ask for), plus the private type
  `application/x-react-native-linux-<pid>-<random token>` (the token because sandboxed applications in separate PID
  namespaces share pids), and sets it with the ledger's `Selection` serial. A copy made before any press waits,
  still pending, for the first one, unless another client's selection arrives first. JavaScript's `setString` therefore lands on the next frame,
  within one fallback interval on an idle window. A `cancelled` source is another client's copy taking over.
- **Paste reads eagerly.** A `selection` from another client — on keyboard enter, or when another client copies
  while this one is focused — is the truth: it empties the clipboard at once, so a paste before its text arrives is
  empty rather than stale, drops a copy made here that was still waiting for a press to be published, and is read
  in the background; the text lands with `receiveClipboardText` and the window traces
  `[rnl-clipboard] received a selection of <n> bytes`. Ctrl+V and `getString` never wait on a pipe. A selection
  that offers this process's private type is its own copy coming back and is not read: ownership is decided from
  the offer, not from still holding a source, because a compositor that ignores a `set_selection` (a stale serial,
  an unfocused client) never cancels it. A selection with no text type leaves the clipboard empty. No selection at
  all — what focus-in reports when the seat's clipboard is empty — is not a newer copy: it empties the clipboard
  only when no copy made here is still waiting for a press to be published.
- **Never blocking.** Every transfer is a non-blocking pipe in `src/ClipboardTransfers.cpp`, polled beside the
  display in `dispatchWithTimeout` and advanced after each wake: one pending read, which a newer selection or
  shutdown abandons, and one write per `send`, closed when written or when the reader has gone. A read stores its
  text under the clipboard revision it started with, so a copy made here while it was in flight is never
  overwritten. `SIGPIPE` is
  blocked only around each `write` and a pending one consumed after an `EPIPE`, so a reader that closes early costs
  an `EPIPE`, and nothing the process spawns inherits a changed mask or disposition. The price of eager reads is
  one background read per focus change after another application copied, whether or not anything is pasted.
- **Not yet.** The primary selection (`zwp_primary_selection_v1`, middle-click paste) and drag-and-drop stay on
  #60; a drag's offer is declined. The data device is bound at version 1, which is the whole selection protocol.

The e2e scenario `text-input-system-clipboard` proves both directions against a second client under cage:
`clipboard-expect <text>` reads the selection with `wl-paste`, and `clipboard-set <text>` sets one with
`wl-copy`, which leaves a background copy serving it. The scenario then awaits the window's `received` trace line
before Ctrl+V; an `await` after a clipboard step counts what traced while the step ran, because the window can
receive the selection before `wl-copy` returns. noble's cage 0.1.5 offers no data-control protocol, so
wl-clipboard takes keyboard focus with a surface of its own and gives it back on exit; see *E2E driver (#7)*. The
pure half — publish-once, the revision check, the MIME preference and every transfer over real pipes, including
the JavaScript-thread race under TSan — is in `ClipboardTest` and `ClipboardTransfersTest`, with `Clipboard.cpp`
and `ClipboardTransfers.cpp` at 100% line and branch.

### Decorations and app_id (#329)

GNOME and Mutter implement no `zxdg_decoration_manager_v1`, so under the desktop most Linux users run there is
nobody to ask and nobody else to draw. A window with no drawn chrome there has no title, no buttons, no resize
gutter and no focus indication, which is what zed#14165, zed#31884 and zed#14202 each are. We draw everything, so
this is ours by construction.

**The decision is a pure table; the drawing is the painter's.** `WindowDecorations`
(`packages/core/src/WindowDecorations.h`) is libwayland-free and Skia-free for the reason `ToplevelState` and
`WaylandSerialLedger` are — the generated headers only exist under `RNL_ENABLE_WINDOW`, and this has to compile
under `RNL_BUILD_TESTS`, which probes for neither — so the part of the chrome that can be arithmetically wrong is
under the 100% line-and-branch gate (`packages/core/tests/WindowDecorationsTest.cpp`). It holds six things and
nothing else: `decideDecorationMode`, `layoutTitleBar`, `hitTestDecorations`, `resizeEdgeOfHit`/`contentExtentOf`,
the `surfaceToLogical`/`logicalToSurface` conversion pair (#374, below), and `DoubleClickDetector`.

The mode table is one sentence — **we draw only when we are told to, or when there is no one to ask** — with a
third mode, `bare`, for a rig that wants neither: no server-side request, no drawn bar, zero inset.

| `--force-client-decorations` | `--no-decorations` | manager | `zxdg_toplevel_decoration_v1.configure` | mode |
| --- | --- | --- | --- | --- |
| yes | either | either | any | client |
| no | yes | either | any | bare |
| no | no | absent | — | client |
| no | no | present | `client_side` (1) | client |
| no | no | present | `server_side` (2) | server |
| no | no | present | none yet | server |
| no | no | present | an unrecognised value | server |

The last two rows are the same rule as the ones above them, not an exception to them: `WaylandWindow` asked for
`server_side`, and drawing a second title bar over one the compositor is already drawing is the worse of the two
failures. `--force-client-decorations` creates no decoration object at all, which is exactly what a client that
means to decorate itself does; it exists because both CI compositors implement the manager and there would
otherwise be nothing of ours to screenshot or click. `--force-client-decorations` still wins when both flags are
given, because forcing the bar is how the bar itself gets proven under these same compositors.

**Both CI compositors — cage for e2e, weston for the window goldens — implement no `zxdg_decoration_manager_v1`
at all**, so without `--no-decorations` every window under them fell through to the drawn-bar fallback and every
scripted coordinate landed `titleBarHeight` points off content. The e2e driver and `window-golden.ts` now run
`--no-decorations` by default so scripted coordinates stay content-relative; the one fixture that pins the drawn
bar (`window-decorations.png`) keeps `--force-client-decorations` instead.

**The geometry, in surface points.** A 32-point bar across the top; 8-point resize edges on all four sides; three
40-point buttons — minimize, maximize, close, in that order — flush against the right edge, with what is left of
the bar as the drag region. The resize edges are hit-tested **first** and win over everything including the
buttons, so a corner stays grabbable. Below the bar is the application's, and `contentExtentOf` is the extent the
Fabric surface is laid out at: the window's height less the bar, floored at one point.

**There is no shadow gutter, and that is why there is no `set_window_geometry` call.** zed#44528 is what a gutter
costs — the client-side inset and the window geometry disagreed, so the resize handles landed outside the window
the compositor believed existed. With no gutter the geometry is the surface's own bounding box, which is already
xdg-shell's default, so there is no second number to keep in step. The tiled-edge inset collapse GPUI needs
(`inset_by_tiling`) has nothing to collapse here for the same reason.

**Button order is fixed rather than read from `org.gnome.desktop.wm.preferences button-layout`** (zed#14120):
that setting needs a GSettings or portal client this platform does not have. The gap is named on #329.

**`WaylandWindow` negotiates, `WindowMain` routes and paints.** The window binds the manager at version 1, asks
for `server_side`, records the answer, and answers `decorationMode()` live rather than caching it. Its four new
requests are the bar's: `startInteractiveMove`, `startInteractiveResize`, `toggleMaximized` and `minimize`; the
first two take their serial from the ledger's `InteractiveMove` kind (*The serial ledger*) and are simply not
sent when nothing has recorded a qualifying press, because a request built from a zero serial is declined exactly
as silently as one built from a stale one. `requestClose` sets the same flag `xdg_toplevel.close` sets, so the
drawn close button and the compositor's close request tear down through one path.

`WindowMain` splits each frame's events: a pointer event over the bar or the gutter never reaches the scene — the
compositor takes over the pointer the instant `move` or `resize` is sent, so forwarding it as well would leave a
press the application never sees released — and everything below the bar is translated into the content's
coordinate system, which is the same shift the canvas gets before `paintScene` runs. A chrome change (activation,
a resize, the mode itself) repaints the whole surface rather than adding another damage rectangle: it happens
once per user gesture, so it damages the whole surface.

**`TitleBarPainter` draws into the same swapchain-backed `SkSurface` the scene is painted into**, above the
surface root, for the reason the scene itself is one picture: one present, one screenshot. A golden of a
client-decorated window therefore contains the bar. The bar's only visual state is `xdg_toplevel.configure`'s
`activated` bit — zed#14202 is a client-decorated window with no way to tell whether it has focus, and the whole
of the answer is that the bar and its text are dimmer when the bit is clear. Its text resolves from the same
pinned family the scene's text does, so the bar is the same face on every machine.

**`--app-id` is not the title.** zed#53962 is KWin window rules silently not applying and zed#33897 is the window
missing from the GNOME switcher, both because `xdg_toplevel.set_app_id` was wrong or absent; the string has to
equal the installed desktop file's name without its suffix. It was previously set to the title, which is the
mistake both issues describe, and is now its own flag defaulting to `react-native-linux`. `--title` is the other
half of the pair.

**What is proven where.** The mode table, the layout, the hit table, the edge mapping, the content extent and the
double click are the unit gate. weston, like cage, offers no `zxdg_decoration_manager_v1`, so the two default
window goldens run `--no-decorations` and render through the `bare` path instead — the scene still fills the
surface to its top row and nothing of ours is drawn over it — and the third, `window-decorations.png`, is the
same window under `--force-client-decorations`, carrying the bar, its title and its three buttons with the scene
pushed below them.
The e2e scenario `window-decorations-close.json` runs under cage with the same flag, clicks the close area and
asserts the mode line, the `[rnl-decorations] close` line and the ordinary teardown diagnostic that follows it;
it carries `allowErrors` because that diagnostic — the window closed before its screenshot frame — is the proof
of the clean exit rather than a fault. Two things are **not** proven and are named on #329 rather than closed
here: the inactive-bar golden, because both CI compositors run one window and cannot deactivate it (the same
single-window limit *Desktop lifecycle contract (#218)* records), and an e2e assertion that a gutter drag issues
`xdg_toplevel.resize` with the right edge, because neither the trace nor the automation channel can observe a
request the client sent.

**The inset is applied exactly once (#374).** Five things read a window's size — Yoga's root node, `Dimensions`,
`useWindowDimensions`, the swapchain extent and hit-testing — and `contentExtentOf` was already the one function
all of them went through for the paint-and-hit-test direction; what #374 fixes is the two gaps that let it drift:
a fullscreen client-decorated window kept reporting the bar's inset to every one of those five consumers for a bar
`TitleBarPainter` had stopped drawing, and there was no inverse of the conversion at all, which is what a size
constraint (`xdg_toplevel.set_min_size`/`set_max_size`) would need before this platform binds one. Electron's three
open bugs (electron#50017, electron#51679, electron#45916) are three call sites that had each grown their own
answer to "how big is the inset" instead of one function all three read; `ElectronDesktopWindowTreeHostLinux::
GetMinimumSizeForWindow`/`GetMaximumSizeForWindow` inflate a logical constraint by `GetRestoredFrameBorderInsets()`
to avoid double subtraction against a widget-bounds path that already expects the inset included, and a maximum of
`0` is deliberately left uninflated because zero is xdg-shell's and Chromium's shared spelling of "no constraint".

`contentExtentOf` now takes `isFullscreen` as well as `mode`: the bar term is zero whenever `mode` is `Server`
*or* `isFullscreen` is true, because a fullscreen window draws no chrome under either decoration mode.
`surfaceToLogical`/`logicalToSurface` (`packages/core/src/WindowDecorations.h`) are the general, invertible form
of the same rule, with a `scale` parameter alongside `mode` and `isFullscreen`: `surfaceToLogical` removes the bar
and then divides by scale, `logicalToSurface` multiplies by scale and then adds the bar back, and a zero
component of the *logical* side is left at zero in the surface direction rather than inflated by the bar or the
scale, mirroring `GetMaximumSizeForWindow`'s own rule so it cannot drift between the two directions the way it
did across Electron's three bugs. `scale` is `1.0` at every call site today — the chrome is painted in logical
units on a canvas already scaled to the output (see *Scale*) — so this pair is not wired into a production call
site beyond `contentExtentOf` itself; it exists, fully tested including the round trip at scale 1, 1.25 and 1.5,
so the day a size constraint lands is a call-site change here rather than a second design of this arithmetic.

**The tiled predicate.** `ToplevelState` now decodes xdg-shell's four tiled-edge states (`TILED_LEFT` = 5 through
`TILED_BOTTOM` = 8, added in the protocol's version 2) individually, and `isEffectivelyTiled` is the one
expression anything downstream may trust: any edge tiled, and not maximized. Electron's own
`OnWindowTiledStateChanged` collapses the same four booleans into the same one expression for the same reason —
"GNOME on Ubuntu reports all edges as tiled even if the window is only half-tiled, so do not trust individual edge
values" — and a maximized window's edges are reported tiled too, so maximized wins outright rather than combining
with the tiled reading. This platform draws no shadow gutter under any state (the decision two sections above), so
tiling changes no extent at all; the one real consumer is `hitTestDecorations`, which now takes
`isEffectivelyTiled` and drops all four resize-edge hits together — not per edge, for the same don't-trust-a-
single-edge reason — because there is nothing to grab on the side the compositor placed against the screen's own
border. The bar's buttons and drag region are untouched, so a tiled window still moves and closes the way a
floating one does.

**What is proven where.** The conversion pair's round trip over no decorations, server-side, client-side,
maximised, fullscreen and tiled, plus the zero-maximum rule, is `WindowDecorationsTest.
TheConversionPairRoundTripsOverEveryDecorationScenario` and `...AZeroLogicalMaximumIsNotInflatedByTheBarOrTheScale`
in the unit gate; the tiled predicate's own table, including the GNOME all-edges case, is
`ToplevelStateTest.TheTiledPredicateIsAnyEdgeTiledAndNotMaximized`; the resize-edge suppression is
`WindowDecorationsTest.ATiledWindowHasNoResizeEdgesButKeepsItsButtonsAndDragRegion`. The e2e scenario
`decoration-content-point.json` reuses the `pointer-offset` fixture under `--force-client-decorations`, clicking
32 surface points below each of that fixture's original content points, and asserts the same content-relative
`clientX`/`clientY` the un-decorated scenario asserts — proving the bar's inset reaches the pointer pipeline
exactly once rather than zero or twice. `decoration-inset-client.json` and `decoration-inset-bare.json` replay a
floating `800x600` configure and then a tiled `960x700` one through `--inject-window-sequence`, and assert on the
`decorations-target` fixture's trace that the content view's layout and the `didUpdateDimensions` window size
both settle on the configure minus the bar under client decorations (`800x568`, `960x668`) and on the configure
itself without them (`800x600`, `960x700`). Each ends with a press two points inside the tiled window's left
edge, which reaches the content (at `2,268` and `2,300`) and never issues a resize, while
`window-decorations-requests.json` is the floating counterpart that does. A golden for the drawn gutter appearing
and disappearing with tiling is not part of this fix: there is no drawn gutter to diff, per the decision above,
so nothing about tiling changes a pixel this platform paints.

### The retained scene, and the threads it crosses

`rnl_window --fabric <bundle>` runs the whole stack in one process: `WindowSession` constructs a `ReactHost`
(bridgeless instance, JavaScript thread, timers, error handler) and a `FabricHost` sized by the window, then loads
the bundle. `BundleRunner` uses the same `ReactHost`; it differs only in the policy layered on top — it runs to
quiescence and exits, which a window cannot do, so the session variant exists to keep the JavaScript thread alive
for the life of the window and nothing else.

The handoff is ADR-0001 decision 6 applied literally. JavaScript runs on the instance's JavaScript thread; a commit
driven from JavaScript mounts there, when the `RuntimeScheduler` drains its rendering update. The window loop is the
platform-owned frame thread, and it calls exactly two things on the session:

- `takeFrame`, once per frame, which copies the scene out under `LinuxMountingManager`'s mutex **and** takes the
  damage accumulated since the last frame in the same lock. The copy carries
  absolute frames — parent-relative Fabric frames are accumulated during the walk, in the scene, not in the paint
  loop — plus the absolute transform, the inherited `overflow: hidden` clips, the resolved border metrics, and
  packed ARGB colours with the inherited opacity already multiplied in. See *View props fidelity*. Nodes with
  neither a visible background nor a visible border, including the surface root, contribute nothing, because the
  background clear already covers them. The pair is atomic on purpose: a transaction landing between a snapshot
  and a damage take would hand the frame thread damage its scene cannot satisfy, and that region would be painted
  from stale state and never repainted. See *Damage tracking*.
- `resize`, on `xdg_toplevel.configure`, which calls `SurfaceHandler::constraintLayout` with the new size as both
  the minimum and the maximum. That commit uses the default commit options, whose `mountSynchronously` is true, so
  the Yoga relayout **and** the resulting mount run on the frame thread. Thread affinity is therefore not what keeps
  the scene consistent — the mutex is, and it is the only thing that is.

A snapshot is still a full copy — at this scene size that is cheaper than any alternative — but a frame is no
longer a full repaint. See *Damage tracking*.

Shutdown is stop, drain, destroy, in that order: `~WindowSession` stops the surface, drains the JavaScript thread so
the queued unmount runs while the scheduler delegate is still alive, and then lets the Fabric host and the instance
destruct. `xdg_toplevel.close` and a `wl_display` error both leave the run loop normally, so both take that path.
`Ctrl-C` does not: there is still no signal handler, so `SIGINT` terminates the process where it stands and the
compositor reclaims the surface when the connection's file descriptor closes.

Not drawn yet, each with an owning milestone: elevation, `filter`, `mixBlendMode`, `outline`, and
`display: none`. Backgrounds, per-corner radii, per-side borders, opacity, transforms, `overflow` clipping,
gradients and shadows are drawn; see *View props fidelity*. Text is drawn; see *Text*.
Images are drawn; see *Image*. Pointer and keyboard events reach JavaScript once per frame; see *Input*. The scene
is also what a press is hit-tested against, which is what keeps the pressed node and the painted node the same
node while an animation is running; see *Hit-testing under animation*.

### Skia acquisition

Skia publishes no official binaries and recommends tracking tip-of-tree, so the choice was a maintained third-party
prebuilt or a `gn`/`ninja` source build. M0 takes the prebuilt, and specifically **rust-skia's**:

| Candidate | Verdict |
| --- | --- |
| `aseprite/skia` `m151` | Rejected. Its shipped `out/Release-x64/args.gn` sets no `skia_use_vulkan`, and `gn/skia.gni` defaults it to false, so Ganesh is GL-only. Vulkan headers ship, the implementation does not. |
| `JetBrains/skia` `m152` (skiko) | Rejected. Vulkan is on, but the Linux build is gcc-10 with `-D_GLIBCXX_USE_CXX11_ABI=0 -fno-exceptions -fno-rtti`. The old libstdc++ string ABI is viral across the whole link, and this build already links ReactCommon and Hermes with the modern ABI. `JetBrains/skia-pack` is archived and its Linux build had no Vulkan either. |
| `rust-skia/skia-binaries` `0.153.2` | **Chosen.** Vulkan and Ganesh both on, modern cxx11 ABI, clang-20 against libstdc++, system freetype and fontconfig, and a `textlayout` variant that already carries SkParagraph for M1. |
| Source build at a `chrome/mNNN` branch | Deferred. It is the documented follow-up, not the M0 path. |

The pin is split because the rust-skia release ships archives without headers:

| Component | Pin |
| --- | --- |
| Skia milestone | `m153` |
| Static libraries | `skia-binaries-b0260d93e48425b4b39f-x86_64-unknown-linux-gnu-ganesh-gl-jpegd-jpege-pdf-textlayout-vulkan.tar.gz` from release `0.153.2`, sha256 `918fa4ff44211ea0df405ae1e86cb1fbcd5593a6500f67b12a378690d8b49668` |
| Headers | `rust-skia/skia` at `c9c3c5a91e9d74181a2ca34de81d78fef9b4d2b6`, sparse `include` and the three module `include` trees |

Both live in `scripts/skia.lock.json` and are fetched by `scripts/vendor-skia.ts` into `third_party/skia`, which
verifies the sha256 before extracting and writes a stamp so a re-run is a no-op. Re-pinning is an edit to the lock
file followed by `bun run --filter @react-native-linux/core vendor:skia`.

**Tracked risk.** ADR-0001 already records that Skia has no ABI and no releases; this adds a second-hand build to
that. The archive is produced by a Rust binding project for its own consumption, on its own schedule, from a fork
of `google/skia`; `0.153.2` is a release of the binaries repository, and the corresponding crate version was still
mid-flight when it was pinned. Nothing about it is a contract. The sha256 makes the artifact immutable for us, and
the documented exit is a source build at a `chrome/mNNN` branch with `skia_use_vulkan=true`, which is the same
recipe the AUR `skia-static` package uses. That exit should be taken before Skia lands in CI, because CI cannot
depend on a third party's release cadence.

## Pins

| Component | Pin | Source of truth |
| --- | --- | --- |
| React Native | `v0.88.2` | `scripts/vendor.lock.json` |
| Hermes | `hermes-v260318099.0.5` | `third_party/react-native/packages/react-native/sdks/hermes-engine/version.properties`, read at configure time |
| folly | `v2024.11.18.00` | `RNL_FOLLY_VERSION` in `packages/core/CMakeLists.txt`, mirroring RN's `gradle/libs.versions.toml` |
| fast_float | `v8.0.0` | `RNL_FAST_FLOAT_VERSION`, same mirror |
| Boost (fallback only) | `1.83.0` | `RNL_BOOST_VERSION`, same mirror; used only when no system Boost is found |
| glog (fallback only) | `v0.7.1` | `RNL_GLOG_VERSION`; used only when no system glog is found |
| Skia | `m153` prebuilt | `scripts/skia.lock.json` |
| Noto Sans | `notofonts.github.io@2ad4e55`, per-file sha256 | `scripts/fonts.lock.json` |
| Noto Color Emoji | `googlefonts/noto-emoji@22e5646` (v2.047), per-file sha256 | `scripts/fonts.lock.json` |
| xdg-shell | system `wayland-protocols` | `pkg-config --variable=pkgdatadir wayland-protocols` |

The Hermes tag is derived, never hardcoded: `hermes-v${HERMES_VERSION_NAME}`. `sdks/.hermesversion` was removed
upstream and must not be used. The Hermes CMake library target is `hermesvm`, not `libhermes`.

Re-vendoring on a React Native bump: edit `tag` in `scripts/vendor.lock.json`, run `bun run --filter @react-native-linux/core vendor`,
reconfigure. The script re-clones when the pin or the patch changes and is a no-op otherwise.

That reconfigure is also the bump gate for *Upstream animated tests* below: `UpstreamTestDriftOracleTest` (#230)
fails the build if any of the 41 vendored `tests/` directories under `ReactCommon` and `ReactCxxPlatform` was
added, removed, or had its file list change, whether or not that directory is linked into `rnl_core_tests` today;
`rnl_core_tests` itself fails if any upstream test that is linked changed behaviour — both are read before a bump
PR merges, not after an app looks wrong.

## Core codegen (#21)

React Native's TurboModule and Fabric component artifacts are generated, not shipped. Upstream produces them from
Gradle on Android and from CocoaPods on Apple, and neither exists here, so `scripts/codegen-core.ts` drives the
same `@react-native/codegen` entry points the upstream executor calls and writes the result into
`packages/core/generated`, which is checked in.

```bash
bun run codegen   # node scripts/codegen-core.ts
```

It reads every platform-agnostic spec file under `third_party/react-native/packages/react-native/src` — the
`jsSrcsDir` React Native's own `codegenConfig` declares for its single `FBReactNativeSpec` library, and the same
directory `ReactAndroid/build.gradle.kts` passes as `jsRootDir`. That directory is vendored for this reason;
`scripts/vendor.lock.json` lists it as a sparse path. A file qualifies when its name matches `Native*` or
`*NativeComponent` with exactly one extension, it is not `NativeUIManager.js`, no directory on its path starts
with `__`, and its contents declare `extends TurboModule` or `export default codegenNativeComponent<`. That is
`combine-utils.js`' `filterJSFile` plus `combine-js-to-schema.js`' content test, restated here so the file list
can be sorted before it is merged.

It writes:

```text
packages/core/generated/
├── codegen.lock.json
├── FBReactNativeSpec/
│   └── FBReactNativeSpecJSI.h
└── react/renderer/components/FBReactNativeSpec/
    ├── ComponentDescriptors.h, ComponentDescriptors.cpp
    ├── EventEmitters.h, EventEmitters.cpp
    ├── Props.h, Props.cpp
    ├── ShadowNodes.h, ShadowNodes.cpp
    └── States.h, States.cpp
```

The two subtrees are the two include spellings the C++ sources use. `ReactCxxPlatform`'s `DeviceInfoModule.h` and
nine siblings include `<FBReactNativeSpec/FBReactNativeSpecJSI.h>`; the Fabric artifacts are included as
`<react/renderer/components/FBReactNativeSpec/...>`. `packages/core/generated` is the one include root that
answers both, and it is what `react_codegen_rncore` exports. That target keeps the `rncore` name because
`GenerateModuleJniH.js` renames `FBReactNativeSpec` to it and every ReactCommon CMakeLists in this graph links
the old name; `ReactCommon/react/renderer/components/rncore/*.h` are deprecation shims that include the
`FBReactNativeSpec` headers, so they resolve through the same directory. The five `.cpp` files are compiled; the
JSI header is header-only and its consumers are `src/TurboModuleRegistry.cpp` and, since #128,
`react/renderer/animated`, which is why `rnl_react_core` links the target rather than merely naming its include
directory, and why the target itself links `react_nativemodule_core` — see *Animated backend* below.

The generator is reached through the two entry points upstream's `scripts/codegen/generate-artifacts-executor`
reaches through `codegen-utils.js`, `FlowParser` and `RNCodegen`:

| Call | Arguments | Output |
| --- | --- | --- |
| `FlowParser#parseFile` | one spec path at a time, in sorted order | a per-file `SchemaType`, merged into one `modules` map |
| `RNCodegen.generate` | `{libraryName: 'FBReactNativeSpec', schema, outputDirectory: '<generated>/FBReactNativeSpec', packageName: 'com.facebook.fbreact.specs', assumeNonnull: false}` and `{generators: ['modulesCxx']}` | `FBReactNativeSpecJSI.h` |
| `RNCodegen.generate` | the same options with `outputDirectory: '<generated>'` and `{generators: ['componentsIOS']}` | `react/renderer/components/FBReactNativeSpec/*` |

`componentsIOS` is the generator group whose composed output folder is the `react/renderer/components/<library>`
path this build needs. It is a superset of the C++ generators by exactly one file, `RCTComponentViewHelpers.h`,
which is Objective-C++ and is deleted after generation; that deletion is the only normalisation the script
performs. `combine-js-to-schema.js` is deliberately not called: it globs with `tinyglobby`, and glob order
decides the merge order and therefore the declaration order inside every generated file. Doing the walk here,
sorting it, and merging in that order is what makes the output byte-identical from one machine to the next.
Nothing else in the generator is non-deterministic — no timestamps, no random values, no environment reads in
any template.

`codegen.lock.json` records the codegen package version and the sha256 of every input, so a generation that
predates a React Native bump is detectable without rerunning the generator. The `validate` CI job runs
`bun run codegen` and fails on any diff under `packages/core/generated`; that is issue #85's determinism gate.

Third-party library module specs are generated per autolinked library by `scripts/autolink.ts`; see
*Autolinking* below. Deliberately not generated yet: third-party component specs, the
`RCTThirdPartyFabricComponentsProvider` equivalent, and the JNI, Java and Objective-C++ artifact families, none
of which a Linux target can compile. Those are follow-ups to #21 and #22.

## Networking (#79)

`fetch` and `XMLHttpRequest` reach upstream's C++ `NetworkingModule` (`ReactCxxPlatform/react/io`, compiled into
`rnl_react_core` on its own rather than through the `react/io` glob), and this platform supplies only the
`IHttpClient` it is built from: `src/CurlHttpClient.cpp`, over libcurl's multi interface on one worker thread the
client owns. TLS is libcurl's against the distribution's trust store. Redirects are followed, `Accept-Encoding`
is negotiated and decoded, a timeout is reported as one, and a cancelled request completes with no callback.

The Networking module is a streaming contract. A text request with incremental updates hands every chunk to
JavaScript as it arrives and never buffers; anything else is buffered without a ceiling and delivered once. That
is the difference between this client and the five react-native-windows bugs #79 cites, and
`CurlHttpClientTest` proves both halves with a 12 MB body against a loopback server, plus a multipart upload with
a file part. `test-bundles/networking.js` is the end-to-end proof through the TurboModule. A bundle location may also be an `http://` or `https://` URL:
`ReactHost::loadBundle` fetches it through `fetchBundle`, over the same client, which is how `hello_react` and
`rnl_window` load an app from a Metro dev server. Anything but a 2xx fails, naming the URL and carrying the
response body, because Metro reports a build error as an HTTP 500 with the error as JSON.
`goldens/metro-golden.spec.ts` serves the test-harness app from a real Metro
(`packages/test-harness/scripts/serve.ts`) and requires the render from
`index.bundle?platform=linux&dev=false&minify=false` to be identical to `test-harness-app.png`.

`WebSocket` reaches upstream's C++ `WebSocketModule` through `src/BeastWebSocketClient.cpp`. One I/O thread
per socket drives Boost.Beast. Plain `ws://` and Metro's `http://` default to port 80. Secure `wss://` and
`https://` default to 443 and require TLS 1.2 or the system minimum, whichever is higher. Before the WebSocket
upgrade, OpenSSL verifies the peer against the system trust store and Asio checks the certificate against the
URL's host name or IP address.
Only DNS names go in SNI. URLs with empty hosts, leading dots in host names, raw spaces or ASCII control
characters fail before resolution. A leading dot would tell OpenSSL to match any subdomain. Percent-encoded
bytes stay encoded in the upgrade request.

After DNS resolution, one deadline covers the TCP connection, TLS negotiation and WebSocket upgrade. The
client ignores overlapping pings. Closing or destroying a client never waits: the I/O thread owns the
connection, sends queued messages and the close frame, and frees the connection when it ends. A separate close
deadline starts when the client requests a close or receives a close frame, whichever comes first. Tearing down
a `ReactHost` closes every connection and shortens the deadline to one second, as does process exit, which then
joins the I/O threads. A terminal read closes TCP and cancels the deadline so a
half-closed peer cannot leave a write pending. If the deadline expires, the client reports the close and stops
the event loop. The I/O thread then closes TCP, restarts the loop and polls for queued completions. A queued
read can start waiting on a Beast lock during a poll, so the thread cancels any remaining operations and
polls again until no work remains. It then releases queued messages, the TLS session and the trust store.

Upstream's cxx client instead defaults to port 0, can block forever on an unanswered close and only logs a
server-initiated close.

`BeastWebSocketClientTest` covers the loopback protocol and teardown. `SecureWebSocketTest` uses the OpenSSL
CLI to create a temporary localhost certificate. Only the test process trusts it through `SSL_CERT_FILE`.
The tests check SNI, a round trip, a clean close, an untrusted certificate, a host mismatch and the minimum
protocol version configured on the client TLS context.
`WebSocketModuleTest` drives the module from JavaScript against the plain loopback server.

A `dev=true` bundle needs four things a production one does not. `SourceCode` answers the URL `ReactHost::loadBundle`
was given, which is how the bundle finds its dev server; it is upstream's module. `DevSettings` is a no-op of ours
until reload and Fast Refresh land (#81), because upstream's links `DevServerHelper` and with it OpenSSL and the
inspector. `ImageLoader` is upstream's module with no `IImageLoader` behind it, so `Image.getSize` and `prefetch`
reject; LogBox requires it as `Image.android.js` loads. And `FabricHost` binds upstream's
`__nativeComponentRegistry__hasComponent` to the components it registered, which `UIManager.hasViewManagerConfig`
answers through when the app root asks about `DebuggingOverlay`. `DevBundleModulesTest` proves each, and
`goldens/metro-golden.spec.ts` renders the test-harness app from Metro with `dev=false` and with `dev=true`,
both identical to `test-harness-app.png`. The harness's `.babelrc` turns off the preset's deep-import warnings,
which fire only because this monorepo's `src-linux` overlays are not under `node_modules`; in an installed app
they are, and the preset never warns about them.

Once a `dev=true` bundle from a dev server has loaded, `WindowSession` has `ReactHost::startHotModuleReplacement`
call `HMRClient.setup` with the
arguments upstream's `DevServerHelper::setupHMRClient` passes, and the bundle opens Metro's `/hot` socket through
`BeastWebSocketClient` — which takes the `http://` URL `HMRClient` builds, as React Native's own clients do.
The headless runner does not, because the open socket and the client's heartbeat would keep it from ever
reaching quiescence. `HotModuleReplacementSetupTest` proves the call and its arguments; applying an edit is #81's
Fast Refresh test.

The harness Metro server answers `/status` with `packager-status:running` and the
`X-React-Native-Project-Root` header, following the community CLI's
[status middleware](https://github.com/react-native-community/cli/blob/main/packages/cli-server-api/src/statusPageMiddleware.ts).
The handler lives in `serve.ts` because starting Metro directly omits that CLI middleware; all other requests
continue to Metro. `metro-golden.spec.ts` verifies the status body, project identity and unrelated-route handling
against the real server even when the native renderer is unavailable.

The same suite posts a generated location from a `platform=linux&dev=true&minify=false` bundle to Metro's
upstream `/symbolicate` endpoint. It asserts the original `index.ts` line and source code frame. No separate
symbolication service is needed; this verifies the server contract, while automatically sending native error
stacks to it is tracked in #80.

The HTTP client's [libcurl cookie engine](https://curl.se/libcurl/c/CURLOPT_COOKIEFILE.html) is enabled in memory.
A [libcurl share handle](https://curl.se/libcurl/c/CURLOPT_SHARE.html) retains cookies between requests on the
same client. Only its worker accesses the shared store; completed transfers detach before callbacks, and teardown
joins the worker before detaching in-flight transfers. A request token can outlive either path. Libcurl applies
cookie domain, path and expiry rules. `CurlHttpClientTest` proves redirect and subsequent-request delivery,
unrelated-path exclusion, isolation between clients, server-driven expiry and completed-token teardown. No cookie
file is used.

Blob request and response bodies remain open in #79. Other follow-ups cover HTTP caching (#829), image
headers and shared cookies (#830), and explicit cookie clearing (#831).

## react-native-worklets (#134)

`rnl_worklets` compiles react-native-worklets' shared C++ (`Common/cpp/worklets`, 49 translation units at `0.13.1`)
from the installed package. There is no vendored copy: the version is pinned by the `react-native-worklets` entry in
the root `package.json` catalog, the way `scripts/vendor.lock.json` pins React Native. `0.13.x` accepts React
Native `0.86`–`0.88` and is the line Reanimated `4.7.x` (`packages/reanimated`) requires (#651). The root
`package.json` also names `react-native`: worklets' `@react-native/metro-config` peer is installed once, outside any
package, and resolves `react-native/setup-env` from the repository root. knip's `ignoreDependencies` names both
because nothing in the root's TypeScript imports them.

The target is built exactly as the package's own `android/CMakeLists.txt` builds it: React Native's
`target_compile_reactnative_options` (`-Wall -Werror`, clean), `WORKLETS_VERSION` from the package's `package.json`,
and `WORKLETS_FEATURE_FLAGS` from its `src/featureFlags/staticFlags.json`, the two files its podspec reads. Because
both come from the installed files at configure time, a bump cannot leave a stale define; `WorkletsVersionTest`
reads `package.json` again at test time, so a bump without a reconfigure fails there instead of in worklets' own
runtime version check. `0.13` compiles its networking (`Networking/`) unconditionally and installs it only on a
worklet runtime in Bundle Mode, with a platform `NetworkingBackend`. Linux supplies no worker networking backend (#921).
A worker starts with the default settings, but calling `fetch` throws `ReferenceError: Property 'fetch' doesn't exist`.

**Frame scheduling.** For Worklets 0.13, the Linux resolver supplies a virtual `requestAnimationFrame.ts`
based on [upstream #11237](https://github.com/software-mansion/react-native-reanimated/pull/11237).
After startup, only callbacks, finalizers and microtasks request native frames. Worklets 0.14 and later use
their own scheduler. `bun run test:fresh-project` checks that a packed app idles after a UI worklet returns.
The `worklets-round-trip` scenario also checks that a UI timer wakes the idle runtime (#671).

**Patch policy.** `patches/react-native-worklets@0.13.1.patch` retains two workspace fixes. The harness Babel
plugin backports [import forwarding](https://github.com/software-mansion/react-native-reanimated/pull/11995).
The native build's `RuntimeManager.cpp` copies a worker initialization error's message before the worker and its
JSI values expire. Drop that hunk when upstream propagates errors safely across runtimes (#916).

`patches/react-native-unistyles@3.8.1.patch` takes the prop parser's `ContextContainer` from the `UIManager`. The
package reads it from the root shadow node, where React Native leaves it null. Drop the patch when a release fixes
both lines (#988). Both patches apply only in this workspace. Apps install the published packages (#681).

Where `Common/cpp` does not build on a third platform, `src/WorkletsLinuxPrefix.h` — the
counterpart of the package's Android `WorkletsPCH.h`, compiled in as a precompiled prefix — makes up the
difference, and each entry is an upstream ask:

- `<algorithm>` (`Tools/JSISerializer.cpp`), `<stdexcept>` (`Tools/FeatureFlags.h`) and `<iterator>`
  (`Tools/WorkletsJSIUtils.cpp`) are used without being included; the Android precompiled header and fbjni supply
  them there.
- `RunLoop/AsyncQueueImpl.cpp` treats every platform that is not `ANDROID` as Apple and calls the one-argument
  `pthread_setname_np`; the prefix declares that form over glibc's.

The one platform file `Common/cpp` needs, `PlatformLogger`, is `src/WorkletsPlatformLogger.cpp` and writes to stderr.
Build cost against #78: 39 s wall clock for the 30 translation units at `-j16` under the `tsan` preset on a 24-thread
machine.

### The UI scheduler (#135)

Worklets' UI thread is the frame thread (ADR-0003). `LinuxUIScheduler`, compiled into `rnl_worklets`, answers
`queryIsOnUIThread` for the thread that constructed it:

- A job scheduled on that thread runs inline, as `IOSUIScheduler` does on the main thread.
- A job scheduled from any other thread is queued, and runs once each when the frame thread calls upstream's own
  `triggerUI`.

`LinuxUISchedulerTest` proves both, and that queued jobs are destroyed unrun at teardown. Its many-thread case is
the TSan proof that a job only ever runs on the frame thread. The worklet runtime that uses the scheduler, and the
frame's one `triggerUI` call, arrive with the WorkletsModule host (#136).

### The WorkletsModule host (#136)

`LinuxWorkletsModule` (`src/WorkletsModule.*`) is the C++ counterpart of worklets' `WorkletsModule.mm` and Android
`WorkletsModule.cpp`. `TurboModuleRegistry` constructs it on the frame thread, so its `LinuxUIScheduler` answers for
that thread, and it is compiled into `rnl_worklets`, which `rnl_react_core` now links.

- `installTurboModule` constructs the one `WorkletsModuleProxy` over a `JSScheduler` and attaches it to the React
  Native runtime, which installs `globalThis.__workletsModuleProxy`, and `start` initializes the UI worklet runtime.
  The `JSScheduler`'s `isJavaScriptQueue` answers for the thread that called `installTurboModule`, which is the
  JavaScript thread. Linux constructs the proxy there synchronously in both modes.
- `requestAnimationFrame` is an `AnimationFrameQueue`. `ReactHost::dispatchAnimationFrames` ticks the module on the
  frame thread every frame: first upstream's `triggerUI` runs the UI jobs that other threads queued, then the queue
  fires with the frame's own timestamp. A callback registered while the queue fires waits for the next frame.
  Pending UI jobs and frames count as pending work for the frame clock.
- At teardown `ReactHost` marks `RNRuntimeStatus` dead and destroys the proxy on the JavaScript thread before it
  quits that thread.
- For [Bundle Mode setup](https://docs.swmansion.com/react-native-worklets/docs/0.13/bundleMode/setup/), follow
  the upstream Babel and Metro instructions. As on mobile, Fast Refresh updates on the UI runtime require the
  upstream `metro-runtime` patch.
  `ReactHost` shares the application's `JSBigString` with Worklets until installation or host teardown
  if Worklets is never imported. Ordinary mode releases it at installation.
  In Bundle Mode upstream's `ScriptBuffer` keeps the bytes alive through the last runtime load, even after host
  teardown. `ScriptLoader` skips the application entry and calls Metro module `-2` on each runtime. Reload creates
  a fresh host and bundle. Create workers from the React Native runtime. Creating a worker inside a UI worklet
  can invert the runtime and registry lock order in Worklets 0.13.1 (#920).
- For Worklets 0.13 and 0.14, the Linux resolver serves generated `.worklets/<id>.js` files as virtual modules.
  This preserves numeric IDs and lets Metro load files created after its initial crawl. Worklets 0.15 and later
  bypass this adaptation. When Worklets wraps the Linux resolver, add one line after `getBundleModeMetroConfig(config)`.
  The Suuudokuuu harness already runs the Linux resolver outside Worklets (#917), so it needs no extra line.

  ```js
  config.resolver.resolveRequest = require('@react-native-linux/cli/metro-config.ts').withLinuxWorklets(config.resolver.resolveRequest);
  ```

- For Bundle Mode import forwarding with stock Worklets 0.13, keep `@babel/traverse` below 7.29.16.
  The coordinated native upgrade to Reanimated 4.9 and Worklets 0.15 supports React Native 0.87–0.89 (#954).
- The spec's three methods are registered by hand instead of from a generated `NativeWorkletsModuleCxxSpec`.
  Generating library specs is the autolinking driver's job, which is #137. The worklets Babel plugin and Metro
  resolution are #137 as well, so the `runOnUI`/`runOnJS` end-to-end test lands there.

## react-native-reanimated (#139)

`rnl_reanimated` compiles Reanimated's shared C++ (`Common/cpp/reanimated`, 106 translation units at `4.7.1`) from
the vendored `packages/reanimated/upstream`, with that package's patch queue applied, plus `src/ReanimatedPlatform.cpp`.
It is built like `rnl_worklets`: `target_compile_reactnative_options` (`-Wall -Werror`, clean), `REANIMATED_VERSION`
and `REANIMATED_FEATURE_FLAGS` from the vendored `package.json` and `src/featureFlags/staticFlags.json`, and
`REACT_NATIVE_VERSION_MINOR`/`_PATCH` from `scripts/vendor.lock.json`, because `Common/cpp` switches to React Native's
animation backend on them. The shared-transition boundary's codegen props, which the layout animations include,
are generated from the vendored spec at build time by `scripts/codegen-spec.ts`.

**The compile-only guard.** Linux defines neither `ANDROID` nor `__APPLE__`, so building `rnl_reanimated` is the
guard: the native job's `dev` entry builds it on every pull request, React Native and Reanimated bumps included, and
`next-minor.yml` builds it against the next React Native minor. An upstream two-way platform `#ifdef` fails the
build instead of an animation. `rnl_react_core` links it for the module proxy host (#140).

**Patches:** four, listed with their upstream asks in `packages/reanimated/README.md`. On a platform that is neither
Android nor Apple, `SynchronouslyUpdateUIPropsFunction` takes Apple's `(int, const folly::dynamic&)` shape, which is
`IMountingManager::synchronouslyUpdateViewOnUIThread`'s, and `writeSynchronousPropsToViews` hands it the batch the
Apple way instead of dropping it. `OperationsLoop` holds the updates registry manager weakly, which breaks the
ownership cycle that leaked every proxy's Fabric graph (#140). `4.7` reads the mounting coordinator's base revision
outside the layout-animation proxy's mutex itself, so the lock-order patch `4.6` needed is gone (#651).

`makePlatformDepMethodsHolder` (`src/ReanimatedPlatform.*`) fills the platform contract. Its docblock is the one
table of which members are real (`requestRender` on the frame queue, `getAnimationTimestamp` on `steady_clock`,
synchronous props to the mounting manager, `maybeFlushUIUpdatesQueue` as a frame request) and which are stubs that
throw an error naming themselves. `ReanimatedPlatformTest` in `rnl_core_tests` covers every member, inside the
coverage gate.

**The module proxy host (#140).** `LinuxReanimatedModule` (`src/ReanimatedModule.*`) is the `ReanimatedModule`
TurboModule. Its `installTurboModule`, which Reanimated's JavaScript calls on import, builds the
`ReanimatedModuleProxy` over worklets' UI runtime, UI scheduler and frame queue, attaches it to Fabric, which
registers Reanimated's commit and mount hooks, and installs `__reanimatedModuleProxy`. The `UIManager` comes from the
runtime's `UIManagerBinding`, and the mounting manager from the `ContextContainer`, where `FabricHost` publishes it.

Reanimated is compiled with `USE_ANIMATION_BACKEND` on, and `ReanimatedModule.cpp` static_asserts it, so its whole
frame loop is one callback on React Native's shared animation backend. `FabricHost::tickAnimations` runs it each
frame, the backend applies the props it returns, and that callback is the frame's flush: upstream forbids
`performOperations` on this path, so the host never calls it. On this path Reanimated's commit hook passes commits
through and React Native's `AnimationBackendCommitHook` re-applies animated props to a React commit, so the two hooks
never both write one tree. `ReanimatedModuleTest` in `rnl_core_hermes_tests` covers install, a transform reaching the
scene with no commit, a React re-render during an animation, Reanimated leaving the backend when no UI-runtime loop
re-arms it, an unmounted view's registry entries being freed, React commits and registry writes from JavaScript
racing the frame thread under TSan, and an install that no UI-runtime frame sees half done. The `reanimated-timing`
e2e scenario runs a stock `useSharedValue` + `withTiming` while the JavaScript thread is held, and compares the
final frame against a golden.

Stock Reanimated re-queues its mapper run as a frame finalizer after every run, so with the Worklets scheduler alone an
app that starts Reanimated still requests a UI-runtime frame every frame, and its backend callback never goes idle.
Patch `0004-idle-mapper-runs` (`packages/reanimated/README.md`) queues a mapper run only when a mapper starts or
stops, one of its inputs changes, or a finalizer is requested: the Reanimated half of the same upstream ask. With
both, the backend leaves the frame loop once an animation ends (#671). The `reanimated-timing` scenario's
`maxJournalledFrames` is the proof: after its mount animation a tap replays the slide from idle, and the run is
capped at 203 journalled frames (measured 152–156 with the longer animations of #710, against 770–771 unpatched).

## React Native bump procedure (#58)

React Native's stability promise covers its JavaScript API, not its C++ or out-of-tree platforms, and this platform
sits behind upstream on purpose. The oracle for "did this still work" is `bun run conformance`: every golden image
(headless, plus the window goldens when weston and lavapipe are present) and every e2e scenario with its event
trace and frame-timing budget, run against the vendored pin. A bump is:

1. Move `tag` in `scripts/vendor.lock.json`, then run `node scripts/vendor-react-native.ts` and `bun run codegen`.
2. Build and run `bun run conformance` before writing any adaptation code.
3. Triage every difference. A golden that changed is a behaviour change to explain in the pull request, not a golden
   to regenerate: regenerating one because it failed deletes the test.
4. Only then adapt, each change citing the difference it answers.

**Patch policy.** `scripts/vendor-react-native.ts` applies `scripts/react-native-pointer-capture.patch`, the C++
sources of [react/react-native#60365](https://github.com/react/react-native/pull/60365) at commit `bd8d4bce78a3`: a
captured view that unmounts no longer crashes the app, and a re-render keeps the capture (#948). The capture holds
its node until the next event for that pointer, or until the runtime is destroyed; stopping the surface alone does
not end it. Drop the patch when a React Native release contains the change.

It also applies `scripts/react-native-animated-commit.patch` to `AnimationBackend` (#1023). Without it, a prop the
fast path cannot paint is dropped (*Sync props fast path*). The patch sends a surface's animation batch through
`commitUpdates` when any of its props is not `opacity`, `backgroundColor` or `transform`, marks that commit as the
end of an animation frame, so the backend's commit hook applies the accumulated animated values to it and it does not
mount an older one over a value painted without a commit, keeps those values through `clear` until a React commit has
read them, and locks the registry's maps, which two threads then read. Drop the patch when the Linux fast path paints every prop an
animation can carry, or when a React Native release lets the platform name what its synchronous update paints and
keeps those values through a commit.

The weekly [next-minor workflow](../.github/workflows/next-minor.yml) changes the vendor tag, builds
`hello_react` and `rnl_reanimated` and runs the golden suite. Codegen and E2E still need the full bump procedure.

### 0.88.2 (#842)

React Native now releases the scheduler lock before destroying discarded tasks. The Hermes suite runs upstream's
`clearQueuesAllowsTaskDestructorsToScheduleTasks` and loads `throws.js` through the Linux host with native cleanup
queued. Both run in separate processes with the 300-second timeout in the dev, ASan and TSan presets.
Run `ctest --preset dev -R 'clearQueuesAllowsTaskDestructorsToScheduleTasks|RuntimeSchedulerErrorTest'` after
building `rnl_core_hermes_tests`.

Hermes, the prop ledger and the native bindings are unchanged. Only the tool version moved in the codegen lock.
For Linux bundles, Metro 0.87.3 and later use virtual copies of `TextInput.js`, `TextInputState.js` and
`ScrollView.js` from the app's React Native package. The Linux resolver applies guarded edits before Metro inlines the
platform: the text input files select the Linux host and enable its render, focus, and blur branches, and
`ScrollView.js` gives a press during a glide to the row under it (#1104). This works with the stock React Native
package.

### 0.87.1 to 0.88.1 (#636)

The pins that moved with it: Hermes `250829098.0.17` to `260318099.0.5` (read from `version.properties`, nothing
to edit), React `19.3.1` (0.88 peers on `^19.3.0`), `@react-native/*` `0.88.1`. Metro stays on its 0.87 line,
which is what 0.88.1 depends on (`^0.87.1`); the pins move to its newest patch, `0.87.3`, so one Metro is
installed. Every upstream change that needed a local edit:

| Upstream change in 0.88 | Local edit |
| --- | --- |
| `react/cxxstableapi`, a new header-only target; `oscompat` and most ReactCommon headers include its `PrivateGuard.h` | Added to `RNL_REACT_COMMON_SUBDIRS` |
| `DefaultTurboModules` registers the new ResizeObserver module, so `react_nativemodule_defaults` links `react_nativemodule_resizeobserver` | `react/renderer/observers/resize` and `react/nativemodule/resizeobserver` join the runtime-only TurboModule lists, beside the intersection and mutation observers |
| `ImageProps::tintColor` is `std::optional<SharedColor>` | `RetainedScene` reads it with `value_or(SharedColor{})`, the old unset value |
| `ImageProps` reads `loadingIndicatorSource` under its wire name, `loadingIndicatorSrc`, the name `Image.android.js` always sent | `test-bundles/image-props.js` sends the wire name; `image-props.png` is unchanged. Through the JavaScript `<Image>`, the prop reaches C++ for the first time |
| `ShadowTree::commit` no longer emits `onLayout`; the `LayoutEventEmitter` commit hook `Scheduler` registers does | Nothing in the platform, which runs `Scheduler`. The tests' `PassThroughShadowTreeDelegate` forwards each commit to `LayoutEventEmitter`, as `Scheduler` would |
| `getDirectManipulationAllowlist()` advertises `filter` | Listed in `AnimatedPropAllowlistTest`'s unpainted props; `filter` is not drawn yet |
| Three new upstream tests in directories already linked (`TextAttributesHashTest`, `AccessibilityPropsTest`, `MountingTransactionTest`) and two new `tests/` directories | The drift oracle's file lists; the new files compile through the existing globs and pass. The two new directories are excluded with reasons |
| Codegen drops `NativeModalManager` and adds `NativeResizeObserver` | `bun run codegen`; nothing here used the dropped spec |
| `TextAttributes::fontVariationSettings` | Ledgered not-implemented in `docs/prop-coverage.json`, owned by #655 |
| Three derived overrides' bases moved: `BaseViewConfig.android.js` (unprefixed `background*` attributes, which arrive through the import), `PlatformTypes.js` (formatting), `PlatformColorValueTypes.android.js` (a trailing `{fallback}` argument) | New `baseHash` values. `PlatformColorValueTypes.linux.ts` ports the `{fallback}` argument (#656): a trailing object with a string `fallback` is kept beside the names and processed as a colour when none resolves; one anywhere else is ignored, as upstream ignores it |
| react/react-native#57975, the nanosecond round trip `scripts/react-native-timing.patch` carried, is in the release | The patch and the code that applied it are deleted |
| `RuntimeSchedulerCallInvoker` is `[[deprecated]]`, and `enableBufferedCallInvoker` defaults on, so upstream hosts order async TurboModule calls against buffered `callFunctionOnModule` calls through `ReactInstance::createJSCallInvoker()` | Not yet: `ReactHost` still builds a `RuntimeSchedulerCallInvoker`, which keeps 0.87's ordering and prints a deprecation warning. #674 owns the switch |
| Hermes ships `TextDecoder` as a contrib extension (`API/hermes/extensions/contrib`), on by default and installed into every runtime `makeHermesRuntime` builds | `HERMES_ENABLE_CONTRIB_EXTENSIONS` is set `ON` explicitly beside the other Hermes options, because T3 Code's bundle constructs a `TextDecoder` at startup (#641); `TextDecoderTest` decodes multibyte UTF-8, a sequence split across streamed chunks and a fatal error through `HermesJSRuntimeFactory` |
| Hermes destroys a collected object's `jsi::NativeState`, `HostObject` and `HostFunction` on its own JSI finalizer thread (`finalizerExecutor_`), after `collectGarbage` returns, rather than on the thread that collected | The platform's native states (`ExpoSharedObject.h`'s handle, the SQLite and file-system handles, `IntlBinding`'s formatters) are plain data whose destructors touch nothing owned by the JavaScript thread; `ExpoSharedObject.h` states it. `ExpoSharedObjectTest` counts live states atomically and waits for the finalizer, which `tsan` reported as a race |
| react-native-worklets `0.12.2` declares React Native `0.83 - 0.87` | #651 moved the pin to `0.13.1`, which declares `0.86 - 0.88`, and Reanimated to `4.7.1`; see *react-native-worklets* below |

## Autolinking (#146, #147, #149)

`node scripts/autolink.ts <react-native config JSON> <output directory>` reads the dependency tree the community
CLI's `react-native config` prints, gives every dependency one verdict (`packages/cli/src/linux-autolinking.ts`,
the rules of docs/research/ecosystem-compatibility.md §4.1), and writes two files. `rnl_autolinking.cmake`
defines each library's `react_codegen_<codegenConfig.name>` target over module codegen generated into the output
directory, adds the library's own CMakeLists unchanged, and lists its target. `rnl_autolinking.cpp` registers each
`cxxModuleHeaderName` class into upstream's `globalExportedCxxTurboModuleMap`, exactly as the `cpp-library`
template's iOS `OnLoad.mm` does; `TurboModuleRegistry` serves every entry of that map it does not already serve.
A library that needs a different codegen name, spec directory or type on this platform sets them under
`codegenConfig.linux`, which overrides the shared keys the way react-native-windows reads `codegenConfig.windows`
(#21).

Each run regenerates everything, codegen into a staging directory, and then writes only what changed
(`syncGeneratedTree` and `writeFileIfChanged` in `packages/cli/src/autolinking-cmake.ts`). An output whose
content is unchanged keeps its mtime, so an unrelated edit does not reconfigure or rebuild; a dependency, a spec, the
output location or a deleted generated file all change or restore exactly the files they affect, and a file no
longer generated is removed. A key over hand-picked inputs was tried first and rejected in review: it cannot see
every file codegen and discovery read.

Configure with `-DRNL_AUTOLINKING_CMAKE=<output directory>/rnl_autolinking.cmake`. Core then defines
`reactnative`, the umbrella a `cpp-library` links beside `jsi` and its codegen target, includes the file, and
compiles the registration source into `hello_react` and `rnl_window` — into the executables rather than into an
archive, so the static initializer cannot be dropped. CI autolinks `packages/cli/test-fixtures/cpp-library`, the
unmodified `create-react-native-library` 0.63 template, and calls it from `test-bundles/autolinking.js`.

**An application's own Expo module (#640).** An app's local Expo module, such as T3 Code's
`modules/t3-native-controls`, keeps its Linux code in a `linux/` directory beside `android/` and `ios/`. That
directory holds a `CMakeLists.txt` and a C++ TurboModule registered under the Expo module's name. The app names the
module in its own `react-native.config.js`, because a local module has no `node_modules` entry for discovery to
find:

```js
dependencies: {
  't3-native-controls': {
    root: path.join(__dirname, 'modules/t3-native-controls'),
    platforms: {
      android: null,
      ios: null,
      linux: { cxxModuleCMakeListsModuleName: 't3-native-controls', cxxModuleHeaderName: 'T3NativeControls' },
    },
  },
},
```

The community CLI reads `root` and merges these keys over the `sourceDir` that `platform-config.ts` finds. The
explicit rule then builds `linux/CMakeLists.txt` and registers the class that `cxxModuleHeaderName` names.
`android: null` and `ios: null` leave those platforms to Expo's own autolinking. Expo's unmodified
`requireNativeModule` reaches the module through the TurboModule fallback that ADR-0004 (#657) describes. This needs
no discovery code of ours and no fork. The CMakeLists can rely on the `jsi` and `reactnative` targets, and the class
lives in `facebook::react`, because the generated registration names it there.

`packages/test-harness/modules/t3-native-controls` is the fixture and T3 Code's template. Its `linux/` directory
answers the DPoP functions over the system libcrypto, so building it needs `libssl-dev`, and so does every test
configure (`test`, `asan-tests`, `tsan-tests` and `coverage`), because the module's unit tests link it. CI autolinks
the fixture beside the `cpp-library` one and calls it from `packages/test-harness/test-bundles/t3-native-controls.js`.
Its unit tests are `tests/DpopKeysTest.cpp`, which the coverage gate scores, and the Hermes test is
`tests/hermes/T3NativeControlsModuleTest.cpp`.

Since #276 every configure needs `libssl-dev`, not only the test ones: `rnl_react_core` links the same libcrypto for
`ExpoCrypto` (`src/ExpoCrypto.h`), whose digests, random bytes and UUIDs `tests/ExpoCryptoTest.cpp` checks against
RFC 1321 and FIPS 180-2. libcurl already loads libcrypto at run time, so a built app gains no new library.

CI autolinks the pinned T3 Code `modules/t3-highlights` package unchanged (#153). It ships no portable CMake
include. The [Nitro generator](../packages/cli/src/nitro-cmake.ts) builds `rnl_nitro_T3Highlights` from the
shared Nitrogen specs and `cpp/` implementations. The [harness target](../packages/test-harness/modules/t3-highlights/linux/CMakeLists.txt)
builds the package's four C sources as `t3-highlights-lexer`. The [probe](../packages/test-harness/test-bundles/t3-highlights.js)
creates `T3Highlights` through Nitro and checks that invalid numeric language IDs return `undefined`. CI compares
all 16 token pairs for TSX containing CRLF and `é` with the expected WebAssembly output.

A module whose view this platform already ships needs no `linux/` directory and no config entry. T3 Code's
composer (`modules/t3-composer-editor`, #683) is this platform's `TextInput`, selected by a
`T3ComposerEditor.linux.tsx` beside the app's `.native.tsx`. Metro resolves `.linux` before `.native`. The variant is
`packages/test-harness/modules/t3-composer-editor/src/native/T3ComposerEditor.linux.tsx`, and T3 Code copies it to
`apps/mobile/src/native/`. The `src/lib` and `src/features` files beside it stand in for T3 Code's own, and the file
is written in T3 Code's style, so this repo's oxlint and oxfmt skip `modules/t3-composer-editor/src`. Return and its
chords use `onKeyDown`, with the Android view's `returnSubmission` rules: in send mode only a bare Return and
Ctrl+Return send, and a repeat never sends. The field itself inserts the line break of a Return held with Shift, Alt
or Meta, in order with the keys around it. This platform sends every key to
the focused field's React handler, with its modifiers and `isComposing`, before the field edits, and delivers an
earlier edit in the same frame as `onChange` first. `submitBehavior` keeps a sending Return out of the text. The
e2e `packages/test-harness/e2e/t3-composer-editor.json` drives it under cage.

`bun run e2e:t3code` copies the `.linux` files of `t3-composer-editor`, `t3-expo-ui` and `t3-review-diff` into the
T3 Code checkout it builds. Everything such a file needs from this repository has to be named `.linux` too, or it stays
behind. After the composer it changes two files in a project, hands the window the link to that review through a second
launch, and checks that the diff and its file list are there and the raw patch is not (#1110). The
golden `t3code-review.png` holds the colours. They arrive after the rows, so the check waits for the picture.

Our C++ ABI toward a library is the vendored React Native pin's; what a library may assume beyond that is #89's
question, not this generator's.

**Components (#149).** Every dependency with a `codegenConfig`, whether its native code is linked or not, has its
specs run through `@react-native/codegen`: `modulesCxx` for module specs, and `componentsIOS`, upstream's generator
for the shared C++ props, shadow nodes, event emitters, states and descriptors, for component specs (core's own
components use it too). A library with components gets a static `react_codegen_<name>` that the host links, and
`rnl_autolinking.cpp` appends each component that is not `interfaceOnly` to `autolinkedComponentDescriptorProviders()`
(`src/AutolinkedComponents.h`). `FabricHost` adds those after the built-ins and refuses a name that is already
registered, a built-in's or another library's, rather than letting one descriptor replace another. Such a component
paints as a `View` because its props derive from `ViewProps`; `LinuxMountingManager` names one whose props do not
in its diagnostics (#150). An `interfaceOnly` component's descriptor is the library's own C++, in the
`common/cpp/react/renderer/components/<name>` its podspec and Android CMakeLists compile: its `.cpp` files join
`react_codegen_<name>`, and each descriptor its react-native.config.js lists under Android's `componentDescriptors`
is appended when codegen generates it or a header there defines it, as a class or a `using` alias; that header is
included. A declared name nothing defines is skipped with a printed line. Specs are found as upstream codegen finds
them, in `jsSrcsDir` and its subdirectories. CI autolinks react-native-safe-area-context 5.11.1 and
react-native-screens 4.30.1 from registry tarballs and react-native-svg 15.16.1 from the harness install into
every host. It mounts `RNCSafeAreaProvider`, `RNCSafeAreaView` and screens' `RNSScreenStackHeaderConfig`
(`test-bundles/layout-only-component.js`). `FabricHost` puts an empty `std::shared_ptr<void>` under
`"RCTImageLoader"` in its `ContextContainer`, because that descriptor and screens' tabs host read the key in
`adopt` off Android and only store the pointer. The fixture's `CppLibraryView` is the CI proof
(`test-bundles/autolinked-component.js`). It is registered when the mount tree names it with its frame, and no
"`[component] 'CppLibraryView' has no native component registered`" line appears. The interop fallback would lay
out and paint an unregistered name too, so the frame alone proves nothing.

That line names the file that should have registered the component (#56). A build configured with
`RNL_AUTOLINKING_CMAKE` passes the path of its `rnl_autolinking.cpp` into `rnl_react_core` as
`RNL_AUTOLINKING_SOURCE`, and the line says the registration belongs there. A build configured without autolinking
says so instead, and says which command produces the file. `FantomTesterTest` asserts the name of the generated file
in either configuration.

## A React Native application (#22)

`packages/test-harness` is an ordinary React Native 0.88.2 application — `react`, `react-native`, `@babel/runtime`,
Metro and the React Native Babel preset, an `index.ts` that calls `AppRegistry.registerComponent("TestHarness", …)`
and a `View`/`Text`/`StyleSheet` screen — and `node packages/test-harness/scripts/bundle.ts [out]` bundles it with
Metro for `--platform linux`. `hello_react --app-golden <ModuleName> <bundle> <out.png>` runs it the way an
application runs: `FabricHost` starts its surface with that module name, and upstream's `AppRegistryBinding` calls
`RN$AppRegistry.runApplication` once the bundle has registered it. The `application golden` case in
`goldens/golden.spec.ts` bundles, renders and compares `goldens/test-harness-app.png`.

`rnl_window` starts its surface empty and picks the key once the bundle has run (#777): `--module <key>` when it is
passed, otherwise `"main"` when the bundle registered it, otherwise none, and `FabricHost::runApplication` hands
the key to the same `AppRegistryBinding`. `"main"` is the key Expo's `registerRootComponent` registers and leaves
its host to run, as Expo's own Android and iOS hosts do, so an Expo app needs no flag. A bundle that registered no
`"main"` keeps the empty surface it commits into by hand. The key is the host's to name, as Android's
`getMainComponentName`, the iOS app delegate's `moduleName` and react-native-windows' `ReactViewOptions.ComponentName`
are, and react-native-windows' init template bakes `app.json`'s `name` into the last of these. The init template does
the same through its `linux` script's `--module HelloWorld`, which the community CLI renames with the project. The
`expo-entry`, `expo-font`, `expo-startup-modules` and `expo-notifications` e2e scenarios register `"main"` and
never run it themselves; `selectApplicationKey` is unit-tested in `ApplicationKeyTest.cpp`.

What it took, all of it upstream's code except the resolver table:

- **Resolution.** `createLinuxResolveRequest` in `packages/cli/src/metro-config.ts` is the `resolveRequest`: Metro's
  own `linux`, `native`, default extension chain, then an overlay substitution on the *resolved* file. React Native
  ships twelve files as `.android`/`.ios` pairs behind a base file that re-exports `./Self`, which a `linux`
  resolution would resolve back to itself and import as `undefined`. `Platform` and `BaseViewConfig` have overlays in
  `src-linux`; the other ten take the upstream variant `linuxUpstreamVariantIndex` names, each with its reason.
  `BaseViewConfig.linux.ts` is both upstream configs merged, because neither is a superset of the other and a prop
  missing from `validAttributes` never reaches the native side.
- **Modules.** React Native's own JavaScript asks for the default C++ TurboModules — feature flags, microtasks, idle
  callbacks, DOM, the observers, web performance — as soon as `InitializeCore` runs, so `TurboModuleRegistry` falls
  back to upstream's `DefaultTurboModules`, and `ExceptionsManager` is upstream's `NativeExceptionsManager` reporting
  through the host's own error handler.

## AsyncStorage (#23)

`@react-native-async-storage/async-storage` 3.x resolves its `.native` variant on Linux and asks for the
`RNAsyncStorage` TurboModule, which `TurboModuleRegistry.cpp` serves over `src/AsyncStorage.cpp`: one SQLite table
keyed by database name and key, in one file per application at `$XDG_DATA_HOME/<app-id>/async-storage.sqlite`, where
`<app-id>` is `rnl_window`'s `--app-id`. A headless host (`hello_react`, the golden runner) keeps the store in memory
and never writes into the user's home. `set` and `remove` are one transaction each. The `legacy_*` v2 methods use
the database named by the empty string; `legacy_multiMerge` rejects, because no 3.x code path calls it.
`AsyncStorageTest` covers the store, including a batch that fails part-way and lands nothing, and
`test-bundles/async-storage.js` is the end-to-end proof through the TurboModule.

## expo-sqlite (#638)

The published `expo-sqlite` JavaScript calls `requireNativeModule('ExpoSQLite')`. On Linux, `expo-modules-core`
finds the TurboModule through `TurboModuleRegistry.get` and exposes its methods and `getConstants()` values
through `createTurboModuleToExpoProxy`. `src/ExpoSQLiteModule.cpp` wraps the system SQLite store in
`src/ExpoSQLite.cpp` (ADR-0004).

- `defaultDatabaseDirectory` is `$XDG_DATA_HOME/<app-id>/SQLite` in `rnl_window` and `null` in a headless host.
  `bundledExtensions` is empty. `ensureDatabasePathExistsSync` and `ensureDatabasePathExistsAsync` create the
  parent directory for a database file.
- `NativeDatabase` provides `Sync` and `Async` forms of `init`, `isInTransaction`, `close`, `exec` and `prepare`.
  `NativeStatement` provides both forms of `run`, `step`, `getAll`, `reset`, `getColumnNames` and `finalize`.
  Both classes use plain JavaScript objects with JSI native handles and prototype methods. They lack Expo's
  `SharedObject` API.

One `SQLiteDatabases` worker runs queued operations in submission order across all connections. Asynchronous
calls return promises that settle through the call invoker. A synchronous call blocks the JavaScript thread
while the worker finishes earlier queued operations and produces the call's result or exception. Reload drains
queued writes. Each `NativeDatabase` opens a separate connection. A write that conflicts with another connection's
exclusive lock fails with `database is locked` and can be retried after rollback.

Linux does not support BLOB parameters or results, sessions, serialization, backups, database deletion, asset
import, extensions, interruption or change listeners. The database constructor rejects serialized data and
enabled open options other than `useNewConnection` and `finalizeUnusedStatementsBeforeClosing`.

`ExpoSQLiteTest` covers the store. `SQLiteModuleTest` exercises both forms from JavaScript, including mixed
call ordering, lock conflicts and teardown. The [expo-sqlite scenario](../packages/expo/e2e/expo-sqlite.json)
uses the published package to check isolation with `withExclusiveTransactionAsync`, rollback and persistence
of database rows, `kv-store` and `localStorage` across reload. The
[expo-sqlite-reload scenario](../packages/core/e2e/expo-sqlite-reload.json) calls the native module directly,
commits a row with `BEGIN` and `COMMIT` on a second connection, reloads through `DevSettings` and reads the row back.

## I18nManager (#72)

`I18nManager` is `NativeI18nManager` over `src/I18n.cpp`'s `I18nModel`. The surface is right to left when
`forceRTL` is on, or when `allowRTL` is on (the default) and the locale's language is right to left; the locale is
the first non-empty of `LC_ALL`, `LC_MESSAGES` and `LANG`, and the language list is the one documented in
`I18n.h`. `left` and `right` swap to `start` and `end` only while the surface is right to left and
`swapLeftAndRightInRTL` is on, which is the default. The three choices persist in the AsyncStorage file, in the
reserved database `@react-native-linux/I18nManager`, so they survive a restart (react-native-windows#7070).

A choice reaches the surface without a reload. The module runs on the JavaScript thread and only records the
choice; `WindowSession::deliverInput` takes it on the frame thread and calls `FabricHost::setLayoutDirection`,
which relays the surface out at its current size and scale. The persisted choice is applied the same way before
the bundle loads. `I18nManager.isRTL` in JavaScript keeps its startup value until the next reload, as it does
upstream, because `I18nManager.js` reads the constants once. A headless host never applies a choice.
`I18nTest` covers the rule, the locale and the restart, and `e2e/i18n-direction.json` flips a running bundle's row
to right to left and back.

## expo-document-picker (#650)

`ExpoDocumentPickerModule` answers `getDocumentAsync`, and `FileChooserPortal` asks
`org.freedesktop.portal.FileChooser.OpenFile` for the files. The module copies each pick into
`<cache>/DocumentPicker/<uuid><extension>` on its own worker, or answers the portal's `file:` URI when
`copyToCacheDirectory` is `false`. A pick that is not a readable local file rejects. The extension is the only part of
a portal's name that reaches a path.

- **MIME types** come from shared-mime-info's `/usr/share/mime/globs2`, by file name. A host without it answers no
  `mimeType`, which the upstream type allows.
- **The parent window handle is empty**, because the window exports none through `xdg-foreign` yet, so the chooser is
  not modal to it.
- **A dismissed chooser** is any non-zero portal response. `gtk` answers `2`, not `1`, when its window is closed.
- **`base64`** is a web-only option upstream and is ignored.
- Without a session bus or `libsystemd` the call rejects.

## Dimensions and TurboModules (#50)

`DeviceInfo` is the first TurboModule this platform registers, and registering it is what builds the TurboModule
path at all: before #50 nothing installed a `TurboModuleBinding`, so `nativeModuleProxy` did not exist and no
native module was reachable from JavaScript. `ReactHost` installs one from inside the same `initializeRuntime`
bindings installer that installs the console binding, over a provider that started out answering exactly one name
(`src/TurboModuleRegistry.cpp`) and is a name-to-factory map since #127. Upstream's `ReactCxxPlatform` does the
same thing through `ReactCxxTurboModuleProvider`, a chain of provider callbacks across every core module it ships;
the chain is what a platform with a dozen modules needs, and a map is what this one needs.

Two ReactCommon subdirectories join the build for this: `react/nativemodule/core`, which is where
`TurboModuleBinding` and `TurboModule::emitDeviceEvent` live, and `react/bridging`, whose `LongLivedObject.cpp`
the binding's destructor calls. `react_codegen_rncore` is linked into `rnl_react_core` for the same reason — the
generated `NativeDeviceInfoCxxSpec`, the payload structs and their `Bridging` specialisations come from
`<FBReactNativeSpec/FBReactNativeSpecJSI.h>` and `<react/coremodules/DeviceInfoModule.h>`.

`ReactInstance` defines `RN$Bridgeless` before it calls the bindings installer, so `TurboModuleBinding::install`
takes its bridgeless branch and the lookup global is `nativeModuleProxy`, not `__turboModuleProxy`. React
Native's JavaScript `TurboModuleRegistry` tries the second and falls back to the first, so a bundle that reaches
for a module by hand has to do the same.

Upstream's `ReactCxxPlatform` ships a `DeviceInfoModule`, and it is not reusable here: its `getConstants` returns
a hardcoded 1280x720 with a `TODO` to wire it to a real app size. `LinuxDeviceInfoModule` is ours, and it answers
from `DimensionsSource` (`packages/core/src/DimensionsSource.h`) instead.

### Never 0x0

`Dimensions.get('window')` on react-native-macos answers from `[NSApp keyWindow]`, which is `nil` whenever no
window has keyboard focus, and reports `{width: 0, height: 0}` for that perfectly ordinary state
(rn-macos#2296, #2129). Wayland makes the naive port worse: there is no key window, and the only authoritative
extent is the last `xdg_toplevel.configure`. So the extent lives in one place per surface and:

- it starts at the surface's requested default — 800x600 for the headless harness, the window's requested size
  for `rnl_window`, both applied before the bundle is loaded, so a `Dimensions.get` at module scope is already
  right;
- `configure` ignores any non-positive width, height or scale instead of storing it, and the last good value
  survives;
- there is therefore no ordering, no focus state and no compositor behaviour that can produce a zero.

`DimensionsTest.cpp` asserts each of those, including the explicit "no configure sequence yields a zero" case,
and `DimensionsSource.cpp` is in the 100% line-and-branch scope of `scripts/cpp-coverage.ts`.

### screen equals window

This is the `needs:decision` half of #50, and the decision is that `screen` reports the same metrics as `window`.
A Wayland client cannot ask for a screen size. The only route to one is `wl_output`'s mode, which requires
tracking `wl_surface.enter` to know which output the surface is even on, and which is still wrong the moment a
window straddles two outputs or the compositor scales the output. `WaylandWindow` binds no `wl_output` today.
Reporting the one extent that is true, twice, is better than reporting a plausible number that is not; #50 allows
the equality explicitly. If `wl_output` is bound later, `screen` is the field that changes and `window` is not.

### Scale

`scale` is the compositor's preferred scale (#51, slice 1). `WaylandWindow` binds `wp_fractional_scale_manager_v1`
and `wp_viewporter` when both are advertised, creates a `wp_fractional_scale_v1` and a `wp_viewport` for its
surface, and keeps the scale exactly 1 when either is missing — fractional scale without a viewport has no way to
map the buffer back onto the surface. `preferred_scale` arrives in units of 1/120 and is handled as a resize: it sets the
same pending-resize flag a configure does, so the frame loop resizes the renderer and the session through the one
existing path.

- `WaylandWindow::size` stays in logical surface units and `wp_viewport.set_destination` is set to it whenever it
  changes. `bufferSize` is `round(size * scale / 120)`, half away from zero as the protocol specifies for toplevels,
  and is what both renderers allocate. The buffer scale stays 1; the viewport does the mapping.
- `WindowMain` scales the canvas by the output scale before painting, so the scene, the placeholder and the drawn
  title bar keep working in logical units. Scene damage is converted to buffer pixels on the way into the renderer
  and back to logical units on the way into `paintScene`, both by `scaleDamageOutward`, which grows a fractional
  edge outward so converted damage never covers less. The raster rung damages with `wl_surface.damage_buffer`;
  the Vulkan WSI damages the buffer itself.
- `WindowSession::resize` hands the scale to `FabricHost::setSurfaceSize`, which commits it as
  `LayoutContext::pointScaleFactor`, so Yoga rounds frames onto the physical pixel grid, and to
  `DimensionsSource::configure`, so `PixelRatio.get()` answers it. `BundleRunner` has no output and passes 1.
- Input needs no scaling: `wl_pointer` and `wl_touch` coordinates are surface-local, which is logical units.

The arithmetic is in `OutputScale.{h,cpp}`, pure and inside the coverage gate (`OutputScaleTest.cpp`); the
layout grid at 1.25, 1.5 and 2 is `OnLayoutEmissionTest.cpp`'s `EveryFrameLandsOnThePixelGrid...`.

Not done yet: `wl_output` enter/leave tracking (and so `screen` and a per-output refresh), re-hit-testing the
pointer when a scale change moves content under a stationary cursor, a 1.5x golden, and an e2e that runs under a
compositor configured at a fractional scale. `fontScale` stays 1, as nothing reads a desktop text-scaling setting
yet.

### One change per frame, at most

`useWindowDimensions` re-rendering per event is its own macOS bug (rn-macos#2083), and an interactive Wayland
resize is a stream of configures. `WindowSession::resize` only records the extent; `WindowSession::deliverInput`,
which the run loop calls exactly once per frame, calls `takeChangeIfAny` and emits at most one
`didUpdateDimensions` for everything that accumulated. A configure that repeats the current metrics is not a
change at all, so a compositor that re-sends the same size emits nothing.

The event itself is `TurboModule::emitDeviceEvent`, upstream's own path: it posts through the module's
`CallInvoker` — a `RuntimeSchedulerCallInvoker` over the instance's `RuntimeScheduler` — and calls
`global.__rctDeviceEventEmitter.emit('didUpdateDimensions', payload)` on the JavaScript thread. That global is
what `RCTDeviceEventEmitter` installs in a real app, and what `Dimensions` listens on. The payload is the
generated `DimensionsPayload`: `window` and `screen`, each `{width, height, scale, fontScale}`.
`windowPhysicalPixels` and `screenPhysicalPixels` stay absent — they are the Android half, and the generated
bridging omits an empty `std::optional` rather than sending a null.

### Proving it

`packages/core/test-bundles/dimensions.js` reads the module the way `TurboModuleRegistry` does and answers the
emitter the way `RCTDeviceEventEmitter` does, because a bare bundle has neither:

```bash
hello_react --fabric packages/core/test-bundles/dimensions.js
hello_react --resize packages/core/test-bundles/dimensions.js 640 480
```

`--resize` runs the bundle at the headless surface size and then applies the pair a window applies on a
configure — `FabricHost::setSurfaceSize`, then the same extent into `DimensionsSource`, then one publish — so the
change event is reachable without a compositor. CI greps both the boot constants and the single change event.

What this does not cover: an end-to-end resize under the headless compositor. The window rig drives `weston
--backend=headless` at a fixed size and has no way to ask it to resize a client, so the compositor half of the
resize path is still proven by reasoning about `WaylandWindow::onToplevelConfigure` rather than by a running
compositor.

## Appearance and PlatformColor (#52, #260)

`Appearance.setColorScheme` from upstream's `NativeAppearance.js` is an app-level override of the colour scheme
that wins over whatever the source of truth reports, until it is cleared. The source of truth is
`org.freedesktop.appearance color-scheme` over `org.freedesktop.portal.Settings`. #260 built the precedence rule
between the two; #52 is the module, the portal client and `PlatformColor` on top of it.

The precedence rule lives in `packages/core/src/Appearance.h`/`.cpp` as three pure functions rather than a class
that depends on D-Bus:

- `resolveEffectiveColorScheme(override, portalValue)` — the override if one is set, otherwise the portal value.
  This is `getColorScheme()`.
- `shouldEmitOnOverrideChange(previousOverride, nextOverride)` — `setColorScheme` fires `appearanceChanged`
  exactly once whenever the override itself changes (set, switched, or cleared), independent of whether the
  *effective* scheme also changed. Clearing an override back to a portal value that happens to match the override
  is still one event, because an app that reacted to the override reacts to its removal too.
- `shouldEmitOnPortalChange(currentOverride, previousPortalValue, nextPortalValue)` — a portal signal fires only
  when there is no override in place and the reported value actually moved. An override in effect swallows the
  signal entirely, but `AppearanceModel` still records the new portal value, so the override's own
  `setColorScheme(null)` resolves to it immediately rather than waiting on a second round trip.

`AppearanceModel` is the small stateful wrapper both write paths meet in: `setColorScheme` is the module's,
`onPortalColorSchemeChanged` is the portal's, `colorScheme()` is `getColorScheme()`, and `setChangeListener` is
where `appearanceChanged` gets its callback.

### The module

`LinuxAppearanceModule` in `TurboModuleRegistry.cpp` is `NativeAppearanceCxxSpec` over that model, registered
under `Appearance` beside `DeviceInfo` and `AnimatedModule`. It owns no policy: `getColorScheme` is the model's
resolved answer as a `ColorSchemeName`, `setColorScheme` decodes a `ColorSchemeOverride` with
`colorSchemeFromName` — `light` and `dark` set an override, `auto` and `unspecified` clear it — and
`appearanceChanged` is emitted from the model's change listener through `emitDeviceEvent`, so a portal signal and
an override change reach `RCTDeviceEventEmitter` by one path. `addListener` and `removeListeners` are the
`RCTEventEmitter` bookkeeping the spec carries and are empty, exactly as they are in upstream's C++ modules.

The emit is asynchronous: `emitDeviceEvent` goes through the module's `CallInvoker`, so an event queued by a
synchronous `setColorScheme` lands after that call returns. Fixtures assert the trace from a timer, not at module
scope.

### The portal client: sd-bus

Nothing in this tree linked a D-Bus client before #52, so the choice was open. **sd-bus**, from libsystemd, won
it: libdbus needs its own main-loop integration and a hand-written marshalling layer, GDBus drags in GLib and a
`GMainContext` this platform has no other use for, and `sdbus-c++` is a third-party wrapper over sd-bus itself.
sd-bus is already on every systemd host, is one `pkg_check_modules(libsystemd)`, and is the only one of the four
whose loop can be *pumped* rather than *owned*.

That last property is the whole threading design. `AppearancePortal::processPendingSignals` calls
`sd_bus_process` until the connection is empty, from `WindowSession::deliverInput` — the same once-per-frame
place `publishPendingDimensions` is called from. The `SettingChanged` match callback therefore runs on the frame
thread, and the unsynchronised `AppearanceModel` has exactly one writer. There is no dispatch thread and no
mutex, and no TSan case to write, because nothing here crosses a thread: a portal signal reaches JavaScript
exactly as a compositor configure does, recorded on the frame thread and published through the `CallInvoker`.

The initial value is read once at construction with `ReadOne`, and applied by `WindowSession::seedColorScheme`
before the bundle's script runs, so a module-scope `Appearance.getColorScheme()` already sees the desktop's
scheme rather than the fallback followed by a change event a frame later.

**The documented fallback:** no session bus, no `org.freedesktop.portal.Desktop` on it, a portal older than
xdg-desktop-portal 1.15 (which introduced `ReadOne`), or the value 0 "no preference" all leave the portal silent,
and the platform keeps `kFallbackColorScheme` — light, which is what the XDG specification says an unset
preference means. `setColorScheme` still works, so an app on a portal-less desktop themes itself rather than
failing to start. A build without libsystemd compiles `AppearancePortal.cpp` out entirely
(`RNL_ENABLE_APPEARANCE_PORTAL`) and CMake says so at configure time.

### PlatformColor

#52 carried `needs:decision` for the token set. The decision is six names —
`labelColor`, `secondaryLabelColor`, `windowBackgroundColor`, `controlBackgroundColor`, `separatorColor`,
`linkColor` — in `packages/core/src/PlatformColor.cpp`, as a pure table from name and scheme to packed ARGB.
macOS and iOS expose the whole `NSColor`/`UIColor` catalogue and then spend issues on the parts Fabric never
wired up (rn-macos#2736, rn-macos#1846); Linux has no system catalogue to mirror, because the portal publishes a
colour *scheme* rather than a palette, so a hundred names would be a hundred invented colours. An unrecognised
name resolves to nothing, which is what lets the JavaScript side throw something readable instead of putting an
undefined colour into a prop — rn-macos#413 is the version where it does not. A trailing `{fallback}` argument,
React Native 0.88's `PlatformColor('labelColor', {fallback: '#333'})`, is drawn instead of throwing (#656).

It reaches JavaScript as one host function, `globalThis.__rnlPlatformColor(name)`, installed beside the
TurboModule binding. A global rather than a module method because `PlatformColor` has no TurboModule spec on any
platform: a colour has to be resolvable synchronously from `processColor`, which is not a call site an
asynchronous module method can serve. It reads the scheme on every call, so **there is no resolved value anywhere
that can go stale** — which is the answer to the bug cluster the issue was filed for. A theme change re-renders,
the re-render resolves the same names again, and the commit that carries the new colours damages what it changed
like any other commit.

### Proving it

```bash
hello_react packages/core/test-bundles/appearance.js
hello_react --appearance-golden packages/core/test-bundles/appearance-color.js out.png <light|dark> [override]
```

- **Unit.** `AppearanceTest.cpp` tables the precedence rule (#260), `colorSchemeFromPortalSetting` over the three
  values the portal defines and the reserved rest, `colorSchemeFromName` over both `ColorSchemeName`s and both
  spellings of "clear", and the whole `PlatformColor` token set in both schemes plus a name outside it.
  `Appearance.cpp` and `PlatformColor.cpp` are in the 100% line-and-branch scope of `scripts/cpp-coverage.ts`.
- **Trace.** `appearance.js` reads the scheme, overrides it, restates the same override, clears it, and prints
  every `appearanceChanged` it receives. The trace is `dark,light` — two events for three `setColorScheme` calls,
  because a restated override is not a change. It resolves `labelColor` at each step, so the same name answering
  a different colour and then the original one again is the JavaScript-visible proof that nothing caches.
- **Golden.** `appearance-color.js` renders three bands from one bundle: the tokens as the run booted, under an
  override to dark, and after clearing it. Three renders of that one bundle are the triple —
  `appearance-light.png` (portal light), `appearance-dark.png` (portal dark) and `appearance-override.png`
  (portal dark, `setColorScheme('light')` already in force). The override render differs from the light render in
  exactly one band: band three is dark, because clearing an override falls back to what the *portal* said and not
  to what the app last displayed. That is `shouldEmitOnPortalChange`'s recorded-portal-value contract in pixels,
  and no cached colour could produce it.

What this does not cover: a `SettingChanged` signal arriving under a running compositor. `AppearancePortal.cpp`
needs a live session bus and a real portal, so it is outside the coverage gate like `WaylandWindow.cpp`; the
decode it depends on is the tabled `colorSchemeFromPortalSetting`, and the frame-thread pump has no concurrency
to race. An e2e case that drives a real portal setting change under the headless compositor is the remaining
layer of #52's acceptance criteria.

## Animated backend (#127, #128)

React Native 0.87 ships the whole `Animated` native driver in portable C++ —
`ReactCommon/react/renderer/animated/` is `NativeAnimatedNodesManager`, sixteen node types, four drivers, the
event driver and `AnimatedModule`, a `NativeAnimatedModuleCxxSpec` TurboModule — so a platform integrates it
rather than writing one. Background and citations are in `docs/research/animation-on-linux.md`, section 1.

### What is built

`react/renderer/animated` joins `RNL_REACT_COMMON_SUBDIRS` and `react_renderer_animated` joins
`RNL_REACT_COMMON_TARGETS`. Its own `CMakeLists.txt` names `react_codegen_rncore` and seven ReactCommon targets,
all of which were already in the closure of `react_renderer_animationbackend`. One thing was missing:
`AnimatedModule.h` includes `<ReactCommon/TurboModuleWithJSIBindings.h>` and the generated
`FBReactNativeSpecJSI.h` includes `<ReactCommon/TurboModule.h>`, and both of those directories belong to
`react_nativemodule_core`, which nothing in the animated link list names. Upstream's generated codegen target
carries that usage requirement; ours did not, so `react_nativemodule_core` was added to
`target_link_libraries(react_codegen_rncore ...)` — the one place every consumer of the spec header already links.

### The flags

`ReactNativeFeatureFlagsDefaults` answers false to `cxxNativeAnimatedEnabled`, `useSharedAnimatedBackend` and
`optimizedAnimatedPropUpdates`. `ReactNativeFeatureFlagsOverridesLinux`
(`packages/core/src/ReactNativeFeatureFlagsOverridesLinux.h`) subclasses `ReactNativeFeatureFlagsOverridesOSSStable`
and turns the first two on; `ReactHost` installs it where it used to install OSS-stable. Upstream's
`ReactNativeFeatureFlagsOverridesOSSCanary` is the class that enables `cxxNativeAnimatedEnabled`, and it is
`@generated` and carries four unrelated experiments, which is why this subclasses stable rather than adopting
canary. `optimizedAnimatedPropUpdates` stays off: its documentation describes Android JNI batching and an iOS
`cloneProps` path, neither of which is ours.

**These three flags are ours to re-verify on every React Native bump.** `packages/core/tests/FeatureFlagsTest.cpp`
reads all three back through `ReactNativeFeatureFlags` after installing the provider, plus the two OSS-stable
overrides it inherits, so a changed upstream default is a test failure rather than a silent behaviour change. It
uses `dangerouslyReset` around `override` because the accessor is process-global and throws once any flag has been
read.

`useSharedAnimatedBackend` reaches further than Animated. `Scheduler`'s constructor reads it and, when it is set,
builds an `AnimationBackend` and calls `setAnimationBackend` on `SchedulerToolbox::animationChoreographer` with no
null check — so turning the flag on makes a choreographer mandatory for every host that builds a `Scheduler`.
`FabricHost` supplies `LinuxAnimationChoreographer`; see *Animation choreographer*.

### What is registered

`TurboModuleRegistry` (`packages/core/src/TurboModuleRegistry.{h,cpp}`) grew from the one-name provider of #50
into a name-to-factory map behind the same single `TurboModuleBinding`. `DeviceInfo` is still constructed eagerly,
because the frame thread needs a handle to it; `AnimatedModule` is built per lookup as
`std::make_shared<AnimatedModule>(jsInvoker, animatedNodesManagerProvider)`, which is exactly what
`ReactCxxPlatform`'s `ReactCxxTurboModuleProvider` does. `ReactHost` owns the one
`NativeAnimatedNodesManagerProvider`, for the same reason upstream's host does: it is what makes the module and
the scheduler share a `NativeAnimatedNodesManager`.

Destruction order is load-bearing and is now explicit in `~ReactHost`: quit the JavaScript thread, release the
registry, release the manager provider, release this host's own `TimerManager` reference, then destroy the
instance. A `TurboModule` owns a `jsi::WeakObject` — the cached JavaScript representation
`TurboModuleBinding::getModule` attaches to it — and a JSI pointer that outlives its runtime aborts a debug Hermes
with *"This PointerValue was left dangling after the Runtime was destroyed"*. `DeviceInfo` is the module that made
this reachable: it is held eagerly by the registry, so before this ordering the last reference to it was released
after `reactInstance_.reset()` had already torn the runtime down, and only on a bundle that actually looked the
module up — `--resize dimensions.js` aborted at exit in the Debug CI job while the Release presets did not.
Members alone do not give this order, because the instance is reset explicitly in the destructor body and members
are destroyed only after it returns. Nothing in `TurboModuleRegistry` or `LinuxDeviceInfoModule` caches a
`jsi::Value` of its own; the representation inside the base class is the whole of the JSI state a module carries.

The same failure has a second, later-discovered source: upstream's `TimerManager::timers_` holds a real
`jsi::Function` per pending `setTimeout`/`setInterval` callback, and `TimerManager::quit()` — called from its own
destructor — never clears that map. `ReactHost` passes `timerManager_` into `ReactInstance`'s constructor, so the
two are joint owners of the same `TimerManager`, and `ReactInstance`'s own member order (correctly) drops its
copy before it destroys its runtime — but that only destroys `TimerManager` itself, callbacks and all, if it was
the *last* owner. Before this host also released its copy first, `ReactHost::timerManager_`'s own destruction
happened in the compiler-generated epilogue after `reactInstance_.reset()` had already returned, which is after
the runtime was gone; a bundle closed with a `setTimeout` still pending — `--inject-protocol-error-after-frame`
on `hello.js`, which schedules two, is what found it — hit the same "dangling `PointerValue`" abort on exactly
that map entry. `timerManager_.reset()` ahead of `reactInstance_.reset()` makes this host's copy the one that
goes second only when it needs to, and guarantees `TimerManager` is never the one still holding a `jsi::Function`
once the runtime beneath it is gone.

Building the module per lookup is also what defers `NativeAnimatedNodesManagerProvider::getOrCreate` until
JavaScript first reaches for the module. That call resolves the `UIManager` out of the runtime through
`UIManagerBinding::getBinding`, so it only works under a Fabric host, and it picks its architecture there and then:
with an `AnimationBackend` attached to the `UIManager` it takes the shared-backend path, and without one it takes
the legacy path with `MergedValueDispatcher` and `AnimatedMountingOverrideDelegate`. The choreographer therefore
has to be in place before the first module lookup, not merely before the first animation.

### Proving it

`packages/core/test-bundles/animated.js` reads the module the way React Native's `TurboModuleRegistry` does and
queues a whole batch through it:

```bash
hello_react --fabric packages/core/test-bundles/animated.js
```

It prints `animated: module present` for a non-null `NativeAnimatedModule` and `animated: batch ok` after
`startOperationBatch`, `createAnimatedNode` twice, `connectAnimatedNodes`, `setAnimatedNodeValue`,
`startAnimatingNode` and `finishOperationBatch`, which proves registration, the JSI bindings install, and the full
argument path through the generated spec. `animated: value 0.75` is the third line, and it is the one that needs a
frame; see *Animation choreographer*. CI greps all three.

## Animation choreographer (#129)

`AnimationChoreographer` is the one part upstream's `__docs__/AnimationBackend.md` says a new platform has to
implement: "On iOS, it has a corresponding `RCTDisplayLink`, and on Android, it uses the `Choreographer`." The
interface is three calls — `resume`, `pause` and a defaulted `now` — plus a non-virtual `onAnimationFrame` that
forwards to the weakly-held `UIManagerAnimationBackend`. `LinuxAnimationChoreographer`
(`packages/core/src/LinuxAnimationChoreographer.h`) is that seam and nothing else: an atomic flag and one
forwarding call, because this platform already owns a frame source and does not need a second one.

`resume` and `pause` are `AnimationBackend::start` and `::stop`, which are called when the first render callback is
registered and when the last one goes away. They can arrive from either side — the JavaScript thread when
`AnimatedModule::finishOperationBatch` schedules a batch, the frame thread when a frame drains the last active
animation and `NativeAnimatedNodesManager::stopRenderCallbackIfNeeded` runs inside `pullAnimationMutations` — so
the flag is `std::atomic<bool>` and nothing else in the class is shared state.

The timestamp is `AnimationTimestamp`, which is `std::chrono::duration<double, std::milli>`, and the value handed
over is `steady_clock` time since epoch — the same basis as `AnimationChoreographer::now`'s default, which is why
that virtual is not overridden. It is the *tick's* timestamp, not a fresh clock read: `FrameAnimationDriver` and
the spring and decay drivers all integrate against the delta between the timestamps they are given, so a driver
stepped with a clock read taken after the frame's other work would drift away from the scroll physics and the caret
blink, which are already paced by the tick.

### The tick point, in both loops

One `tick` per drawn frame, after the frame's input has been released onto the JavaScript thread and before the
scene is taken:

- `WindowMain`'s run loop: `session->deliverInput(frameEvents)`, then `recordFrameTick`, then — only when
  `Tick::shouldDraw` — `session->tickAnimations(frameTime)` and `session->takeFrame()`. `frameTime` is read once
  and used for both the frame clock and the choreographer, so the two never disagree about when the frame was.
- `BundleRunner`'s headless loop: `deliverInputFrame` calls `dispatchInput`, `induceEventBeat`, `tickAnimations`,
  then `runUntilQuiescent` — so whatever an animation frame posts back to JavaScript is delivered by the drain that
  immediately follows it. `runFabricBundle` runs three of those frames rather than the one it used to: a headless
  run has no compositor to supply frames, and one is not enough to both step a driver and answer the read-back the
  driver's end callback asks for.

Ordering matters in one direction only: a layout-affecting animated mutation takes the Fabric-commit path, and that
commit carries `mountSynchronously = true`, so it relayouts *and* mounts on the calling thread. Ticking before
`takeFrame` is what puts it in the snapshot the same frame paints instead of the next one.

### A stalled JavaScript thread does not stall the animation (#19)

Nothing in the tick waits on JavaScript: `tickAnimations` steps the drivers and writes the scene on the frame
thread, and the only thing an animation hands back to JavaScript is its end callback, posted rather than awaited.
`e2e/animated-stall.json` is the proof. `test-bundles/animated-stall.js` fades a view in for one and a half seconds
and holds the JavaScript thread in a busy loop for two. When JavaScript runs again, the end callback has already
reported a finished animation and the value it reads back is the end of the ramp, where a driver stepped by
JavaScript would still be at the start. The scenario's frame budget (`maxHangs: 0`) is the other half: the window
presented every step of the ramp on time.

### The pending-work coupling

`isActive()` is the fourth signal in `hasPendingWork` (see *Frame clock*), reached through
`FabricHost::hasPendingWork`. Without it a running animation stops dead the moment the compositor withholds
`wl_surface.frame` — an occluded window, an inactive workspace — which is the failure #59 exists to prevent,
restated for animation. With it, and only with it, the fallback timeout keeps drawing; an idle window with no
animation still performs no GPU work, because the flag is false exactly when the backend has no callback
registered.

The loop terminates itself, which is the part worth stating: nothing calls `pause` from the outside. The frame that
finds no active animation left is the frame that calls `stopRenderCallbackIfNeeded`, which is
`AnimationBackend::stop`, which is `pause` — so an animation that ends costs exactly one more tick, and the flag it
was holding open is what delivered that tick. A choreographer that stopped being ticked once its animations ended
would never be told to pause and would keep the fallback awake forever.

### What the tick is for

A ticked choreographer with nowhere to put a non-layout frame is half a system. `AnimationBackend` splits every
frame's mutations: with layout, or with a prop the scene cannot paint (#1023), it commits, and otherwise it calls
`UIManager::synchronouslyUpdateViewOnUIThread`. That second half is *Sync props fast path*, below, and the two are
one mechanism read from opposite ends — this section says when a frame happens, that one says what a frame that
needs no commit does.

## Sync props fast path (#130)

`LinuxMountingManager::synchronouslyUpdateViewOnUIThread` is the platform side of `AnimationBackend`'s non-layout
half. It used to be `IMountingManager`'s defaulted no-op, which meant every animated frame that changed no layout
was silently dropped. The path in is upstream's: `AnimationBackend::synchronouslyUpdateProps` →
`UIManager::synchronouslyUpdateViewOnUIThread` → `SchedulerDelegateImpl` →
`IMountingManager::synchronouslyUpdateViewOnUIThread`. At 120 Hz the alternative is 120 Fabric commits per second
with a Yoga relayout in each one, so this is not an optimisation layered on a working path; it is the difference
between an animation that costs a matrix multiply and one that costs a relayout.

### Which props, and what they are worth

`animationbackend::packAnimatedProps` repacks `AnimatedProps` into a `folly::dynamic` object, and
`ReactCommon/react/renderer/animated/internal/NativeAnimatedAllowlist.h` is the upstream oracle for which keys can
appear in it, and `kAnimatableProps` — see *Native-driver allowlist* — is the one place the three below are
written down. Three are applied:

- `opacity`, a double, clamped to `[0, 1]` exactly as `readPaintProps` clamps `ViewProps::opacity`. The snapshot
  folds it into every colour the subtree paints, so an opacity ramp is arithmetic on the alpha channel and nothing
  else.
- `backgroundColor`, a packed int32 ARGB — the same representation `HostPlatformColor` uses on this platform, so
  it is a `SharedColor` cast rather than a conversion. A fully transparent colour is stored as no colour at all,
  which is what `meaningfulColor` decides for the commit path too.
- `transform`, the raw JS operation array. It is read back through `fromRawValue` — the same overload `ViewProps`
  parsing uses, so `{"translateX": 20}`, `{"rotateZ": <radians>}` and `{"translateX": "50%"}` mean here exactly
  what they mean in a commit — and then resolved by the static `BaseViewProps::resolveTransform(frameSize,
  transform, transformOrigin)`, which is the same cascade `readPaintProps` reaches through the member overload.
  The frame is load-bearing: a percentage translation is only meaningful against the node's own size. So is the
  origin, which is why `SceneNode` now retains `transformOrigin` unresolved next to the resolved matrix — a
  `transform` arrives without one, and resolving it about the centre when the node mounted with a corner origin
  would make the fast path paint a different picture from the commit path.

Everything else — text and border colours, border radii, `pointerEvents`, a `<TextInput>`'s `text`, a background
image — never reaches this path: a batch that carries any of it is committed as a whole, on the frame thread, by
the patched backend (*Patch policy*). The mounting manager still **rejects, counts and names** what it cannot paint,
for a caller that hands it such a prop directly. A react-native-svg child node takes no synchronous update at all, so
an animation of only its `opacity` or `transform` is still dropped.

### The diagnostic policy

The same policy as the missing-tag one, for the same reason: silence is the bug.

- An unknown tag goes through `verifyTagIsKnown`, which now returns whether the tag was known. The miss is counted
  in `MountDiagnostics::unknownTagOperations` under the operation name `SyncUpdate`, logged once with the tag and
  the last transaction number, and then the update is **dropped** — nothing is written, no damage is recorded, and
  `hasPendingDamage_` stays as it was, because damage a frame cannot satisfy is worse than a missed frame.
- A prop outside the applied three, and an allowlisted prop carrying a non-finite value, both increment
  `MountDiagnostics::rejectedAnimatedProps`; the first one is kept in `firstRejectedAnimatedProp` and logged once,
  with the message `rejectedAnimatedPropMessage` composes. The rest of the payload still applies, exactly as a bad
  mutation never stops the rest of its transaction. See *Native-driver allowlist* for the table both the applying
  and the naming read from, and for the exact text.
- Nothing on this path throws. A payload that is not an object is a no-op, and no prop value is trusted far enough
  to matter beyond the type `packAnimatedProps` gives it.

### No commit, and the mutex that makes that safe

`RetainedScene::applyAnimatedProps` is one entry point rather than three setters because the damage has to bracket
the whole payload: `damageSubtree(tag)` before the writes and again after, which is what `updateNode` does and what
makes a node that moved repaint where it was as well as where it is. The manager then sets `hasPendingDamage_`, so
a window pacing off a withheld `wl_surface.frame` still knows there is something to draw (see *Frame clock*).

No `ShadowTree` commit happens on this path and none is wanted: the shadow tree is not the source of truth for an
animated value between commits — `AnimationBackendCommitHook` re-applies animated props on top of whatever React
commits next, which is what keeps a rerender mid-animation from painting a stale frame. The write is to the
retained scene only.

The call arrives on the frame thread, inside the animation tick that runs just before `takeFrame`, while the
JavaScript thread may be committing. `sceneMutex_` is therefore the only thing keeping the scene consistent — the
same statement this file already makes about `resize` — and it is the same mutex `takeFrame` takes, so a
synchronous update is never half-visible to the frame that follows it.

### The proof

`packages/core/tests/AnimatedPropsTest.cpp`, inside the 100% line and branch gate that covers
`LinuxMountingManager.cpp` and `RetainedScene.cpp`:

- an `opacity` update folds into the painted alpha, damages exactly the node's bounds, and is carried by the next
  `takeFrame`, which clears the pending flag;
- a packed int32 `backgroundColor` becomes the painted colour, and a fully transparent one leaves the node
  painting nothing;
- a `transform` array — translate then rotate, and a percentage translation that needs the frame — produces the
  **same matrix** as mounting the same `Transform` on `ViewProps` through a mounting transaction, and resolves
  about the `transformOrigin` the node mounted with. The payload is built with upstream's own
  `updateTransformProps`, which is the serializer `packAnimatedProps` uses, so the test parses what the driver
  would have sent;
- an unknown tag is a `SyncUpdate` diagnostic with no damage and no pending flag;
- a non-allowlisted key is counted with its name while the rest of the payload still applies, and a second
  rejection is counted without displacing the first.

### Follow-ups

- **Golden-image.** An opacity ramp and a translate ramp at three fixed progress values, driven by the injected
  clock, are still owed; the unit equality above says the fast path computes what the commit path computes, not
  that Skia paints it identically. Both remain #130 acceptance criteria that this change does not close.
- **E2E and perf.** The 120-frame transform animation that performs **no Fabric commit while it runs** and exactly
  one when it settles — see *The one commit an animation does make* — asserted from the event trace, and its p95
  frame time under #20's harness, are also still owed: a unit test can count the commits a manager asked for, but
  only the harness can observe what the surface actually did with them.
- **TSan.** Synchronous updates on the frame thread concurrent with commits on the JavaScript thread need the
  sanitizer job, like `ShadowTreeCommitTest`'s cross-thread case.
- **Border colours.** Rejected and counted today; see above for why they are a re-cascade rather than a write.

## Event-driven Animated (#131)

`Animated.event([{nativeEvent: {contentOffset: {y}}}], {useNativeDriver: true})` is the other half of the native
driver, and it is a different code path from a time-driven animation: an `EventAnimationDriver` per
(view tag, event name), fed by an `EventEmitterListener`, updating a value node from a payload path. React Native
0.86 fixed a one-frame latency in it — *"processing the animation graph synchronously on every scroll event,
matching the Java implementation"* — and this section is where our frame-batched event delivery and that
synchronous requirement are reconciled.

### The listener came for free

Nothing in `FabricHost` registers an `EventEmitterListener`, and nothing needs to.
`NativeAnimatedNodesManagerProvider::getOrCreate` calls `uiManager->addEventListener(...)` **after** its
if/else, so both the legacy path and the shared-backend path this platform takes get it, and the listener it
registers forwards into the `EventEmitterListenerContainer` the manager's own listener was added to two lines
earlier. From there the chain is entirely upstream's: `UIManager::addEventListener` →
`Scheduler::uiManagerShouldAddEventListener` → `EventDispatcher::addListener`, and both
`EventDispatcher::dispatchEvent` and `dispatchUniqueEvent` consult the listeners **before** they enqueue.

Two consequences are ours, and they are what makes this work rather than compile:

- **`ScrollViewEventEmitter::onScroll` is `dispatchUniqueEvent`**, so the driver sees every `onScroll` the
  controller emits, on the thread that emitted it — the frame thread — synchronously inside `advanceScroll`,
  before the event is queued and long before the JavaScript thread sees it. Coalescing is downstream of the
  listener: a beat that collapses two frames' `onScroll` into one for JavaScript still gave the driver both.
- **The registration is deferred to the first module lookup.** `getOrCreate` runs from
  `AnimatedModule::installJSIBindingsWithRuntime`, which `TurboModuleRegistry` reaches when JavaScript first asks
  for `NativeAnimatedModule` (see *Animated backend*). A bundle that never touches Animated registers no listener
  and pays nothing.

`NativeAnimatedNodesManager::handleAnimatedEvent` then rejects any event that does not arrive on the thread an
animation frame has run on — `isOnRenderThread_` is a `thread_local` set inside `pullAnimationMutations`. The
frame thread claims it on the first frame that ticks the choreographer after the bundle's operation batch, which
in a window is the first drawn frame and in a headless run is one deliberate warm-up frame; see *The proof*.

### The order inside a frame

`FabricHost::advanceScroll` is the one call site, so the window loop and the headless runner cannot disagree
about it. Reading `WindowSession::deliverInput` and `WindowMain`'s loop top to bottom:

```text
publishPendingDimensions
advanceCaretBlink
dispatchInput                    scroll routed to a ScrollView, pointer to InputDispatcher
advanceScroll                    ── one frame of ScrollPhysics per axis, per ScrollView
  ├─ LinuxMountingManager::setScrollOffset   the content moves in the scene, here, now
  ├─ ConcreteState::updateState      contentOffset queued for the JavaScript thread
  ├─ ScrollViewEventEmitter          onScroll → EventDispatcher listeners, on this thread:
  │    └─ EventAnimationDriver           the value node takes contentOffset.y
  └─ UIManagerAnimationBackend::trigger  the graph is walked and the props applied, here, now
induceEventBeat                  everything the frame queued is released onto the JavaScript thread
recordFrameTick
tickAnimations                   the choreographer's frame, for time-driven animations
takeFrame                        the scene the compositor is shown
```

**The synchronous animation push sits after `advanceScroll`'s state write-back and its `onScroll`, and before
`induceEventBeat`.** That is the ordering statement #131 asks for. It is inside `advanceScroll` rather than beside
it, and it is skipped on a frame that dispatched no `onScroll`, which `ScrollController::hasDispatchedScrollEvent`
answers without a `UIManager` lookup.

`trigger()` is upstream's own entry point for exactly this — `AnimationBackend::trigger` is `onAnimationFrame` with
a fresh `steady_clock` read, and its documentation calls it the path "for updates that need to be applied
synchronously (e.g. gesture events)". The mutations it produces have no layout in them for a `translateY`, so they
take the *Sync props fast path* to `RetainedScene::applyAnimatedProps` on this same thread, under the same
`sceneMutex_` `takeFrame` takes. No Fabric commit happens, and the value is in the scene the frame paints.

Upstream's `handleAnimatedEvent` already calls `pushAnimationMutations` itself, inside the listener, which is the
0.86 fix. The platform's `trigger()` is therefore not the only mechanism — it is the one this platform can state a
frame order about. It costs one graph walk per scrolling frame and re-applies values that are already current;
what it buys is that the same-frame guarantee holds for the whole frame's worth of scroll events rather than for
whichever of them got past a `thread_local` check inside a vendored file.

**The content, its scroll indicator and the animated value use one offset in one frame**, whatever the JavaScript
thread is doing: all three reach the scene on the frame thread before `takeFrame`. `ScrollWhileBlockedTest` asserts
it with the JavaScript thread held.

### The proof

```bash
hello_react --animated-scroll packages/core/test-bundles/animated-scroll.js 160 100 3
```

`packages/core/test-bundles/animated-scroll.js` is a 200x150 `<ScrollView>` over 470 points of content, plus a
100x100 view **outside** it whose `translateY` is driven by the ScrollView's `contentOffset.y`. There is no React
and no Animated JavaScript in a bare bundle, so it builds the graph `Animated.event` would have built directly
through `nativeModuleProxy.NativeAnimatedModule`: a value node, a `transform` node reading it, a `style` node, a
`props` node, `connectAnimatedNodeToView`, and
`addAnimatedEventToView(scrollViewTag, 'topScroll', {nativeEventPath: ['contentOffset', 'y'], animatedValueTag})`.
`EventEmitter::normalizeEventType` is what makes `topScroll` here and `scroll` on the emitter the same key.

`connectAnimatedNodeToShadowNodeFamily` is the call the fixture would silently die without: in the shared-backend
path `NativeAnimatedNodesManager::insertMutations` **drops** any update whose props node has no
`ShadowNodeFamily` behind it, and `connectAnimatedNodeToView` carries only the tag. The bundle throws if the
module does not expose it rather than printing a trace that proves nothing.

`--animated-scroll` (`BundleRunner::runAnimatedScroll`) drives the glide one frame at a time in the window loop's
order, inducing the beat **per frame** — the opposite of `--scroll-to`, which induces once at the end because it
only cares where the content stopped. It spends one warm-up frame before the wheel, because the bundle's operation
batch is drained by an animation frame and because that frame is what claims the frame thread as the manager's
render thread.

Each frame prints one line, from JavaScript:

```text
animated-scroll: offset 3.87 value 3.87
...
animated-scroll: offset 120.00 value 120.00
```

The offset is the frame's `topScroll` payload and the value is the animated node's, delivered through
`onAnimatedValueUpdate` on `__rctDeviceEventEmitter`. The two arrive on the JavaScript thread in that order — the
value's `invokeAsync` is scheduled from inside the event's own dispatch, the beat is induced after
`advanceScroll` returns, and both are `ImmediatePriority` work on the `RuntimeScheduler` — which is what lets one
line carry both numbers. A value applied a frame late prints the previous frame's number on the right of every
line, so the CI step greps a backreference (`offset ([0-9]+\.[0-9]{2}) value \1`), asserts that **no** trace line
fails it, and asserts the settled `offset 120.00 value 120.00` that three 40-point notches have to end on.

### Tests

The event driver's own unit coverage is upstream's and already runs here:
`ReactCommon/react/renderer/animated/tests/EventAnimationDriverTests.cpp` is compiled into `rnl_core_tests` by
#132, and it is the test that asserts a value node takes `contentOffset.y` from a synthesised `ScrollEvent`
through `getEventEmitterListener()`, with a second driver on `zoomScale` proving the path resolution. We do not
write the animated node graph, so we do not write its tests either — see *Upstream animated tests*.

No new pure logic landed in the coverage gate. The only platform state this added is
`ScrollController::hasDispatchedScrollEvent`, and `ScrollController.cpp` is outside `scopedSourcePaths` for the
reason *ScrollView* gives: what is in it is a `UIManager` hit test, an ancestor walk and upstream calls that need
a committed shadow tree. The trace above is its test, at the same level `--scroll-to` is.

### Deferrals, with owners

- **Detach.** `removeAnimatedEventFromView` is never called by this fixture, and nothing on this platform
  unregisters a driver when the view it is attached to unmounts — upstream drops the drivers with the node graph
  when JavaScript says so, which is the only path React Native ever uses. #131's *"detaching mid-scroll stops
  delivery without touching a removed node"* is asserted by nothing here; it needs a fixture that scrolls,
  detaches and scrolls again, and it belongs with whoever writes the first JavaScript-side `Animated` surface.
- **Golden.** A picture of the header and the content at three scroll positions is still owed, for the same
  reason *Sync props fast path* owes one: the trace proves the numbers agree, not that Skia paints them.
- **E2E under a compositor.** `rnl_inject` grew a `wheel up|down <notches>` command with #244, so a scroll step is
  writable now; what is still owed here is the animated-header trace itself, which needs a fixture that scrolls
  and reads the driven prop back, not a new injector capability.

## Hit-testing under animation (#97, #121)

After #130 a native-driven `opacity`, `backgroundColor` or `transform` animation writes the retained `SceneNode`
every frame and performs **no Fabric commit while it runs** — the one it does perform is at the end, and *The one
commit an animation does make* below is what that is for. That is the right thing for the picture and it splits
geometry in two: the painter reads the animated scene, and everything that reads the committed shadow tree — hit
testing,
`measure`, `getRelativeLayoutMetrics` — reads the value the node last mounted with. Upstream shipped exactly this
split and [core#51621](https://github.com/facebook/react-native/issues/51621) has been open ever since: `onPress`
does not fire while a view animates on the new architecture, because
[PR 43374](https://github.com/facebook/react-native/pull/43374) syncs the animated value back into the shadow tree
only when the animation **ends**. Reproducing it here by design was the default, and #97 exists to not take it.

### The decision

**Hit testing reads the retained scene.** `RetainedScene::findNodeAtPoint(rootTag, surfacePoint)` returns a
`SceneHit` — the deepest painted node under the point and the absolute origin it was painted at — and
`InputDispatcher::resolveTarget` asks it first. `LayoutableShadowNode::findNodeAtPoint` is kept only for a painted tag that
the committed shadow tree does not contain.

The alternative was upstream's: keep the shadow-tree hit test and fold the animated value into a mounting override
so the tree stays consistent. It was rejected on cost. A mounting override is a commit per animated frame, with a
Yoga relayout inside it — the exact cost *Sync props fast path* exists to avoid — and it makes correctness of the
click depend on a commit landing before the next press, which is a race rather than a guarantee. The retained
scene, by contrast, already holds everything a hit test needs and already holds it in the composed form the
painter uses: absolute frames, the composed 2D affine matrix, and the inherited `overflow: hidden` clip stack.
Reading it costs one tree walk and no commit, and it makes the answer true on **every** frame rather than after
the last one.

The objection this replaces — recorded in the old *Input* text — was that "a second hit-test implementation would
be a second chance to disagree with React about what was clicked". That is answered by construction rather than by
avoidance: `findNodeAtPoint` calls the same `visitNode` that `appendPrimitives` calls, so the frame, the matrix
and the clips a press is decided against are the same objects the next snapshot paints. There is one composition,
not two. What the scene does not have — event emitters — is not duplicated either: the scene answers with a Fabric
tag and the shadow tree is searched for that tag, so the node React is told about is still a committed shadow node.

### The algorithm

`hitTestNode` is a pre-order walk carrying a `ScenePaintState`, the same struct the snapshot walk carries:

1. Compute the node's geometry with `nodeGeometry` — its composed frame and matrix — the same function
   `visitNode` paints from. The state its children inherit (`childPaintState`, which copies the clip list) is
   built only when there are children to recurse into, and no primitive is built at all: a pointer motion over a
   list costs two allocations whether the list has 50 rows or 500 (#36, `HoverCostTest`), where building each
   row's primitive cost two per row.
2. If the node's `pointerEvents` allows children to be targets (`auto` or `box-none`), recurse into `childTags`
   **backwards**. Child order is mount order is paint order, so the last sibling painted is the one on top, and
   the first hit found front-to-back wins.
3. Otherwise, or if no child was hit, the node itself is the answer when its `pointerEvents` allows it to be a
   target (`auto` or `box-only`) and the point lands on it.
4. "Lands on it" is the inverse of the composed matrix. The surface point is mapped back into the untransformed
   coordinates the node's frame is written in, and the frame is tested for containment. Every inherited clip is
   tested the same way, through its own matrix, because a node paints only inside the `overflow: hidden`
   ancestors that cut it. A matrix whose determinant is under `1e-6` — `scale: 0` — maps the node onto a line and
   is never hit, which is also what it paints.

The inverse rather than upstream's forward-mapped bounding box is what makes a rotated node hit where it is drawn
rather than inside the axis-aligned box around it, and it is why the vertical- and horizontal-inversion special
cases `LayoutableShadowNode::findNodeAtPoint` carries have no equivalent here: an inverted matrix inverts.

Four rules are stated rather than inherited:

- **`pointerEvents` is scene state.** `SceneNode` retains it — the only prop it keeps that paints nothing —
  because the painted-geometry answer still has to obey the same rule
  `ConcreteViewShadowNode::canBeTouchTarget` and `canChildrenBeTouchTarget` apply to the shadow tree.
- **A node animated to `opacity: 0` is still hittable**, exactly as a statically transparent one is. The scene
  drops invisible nodes from the *snapshot*, never from the tree, so the hit walk still sees them. Upstream chose
  the same, and [core#50465](https://github.com/facebook/react-native/issues/50465) is iOS choosing the opposite
  by accident.
- **A node that paints nothing is still a target.** An empty `<View>` contributes no primitive and is still
  pressed, which is what a `<Pressable>` with no background needs.
- **Corner radii are consulted**, which is issue #99 and a departure from upstream. A press outside a rounded
  card's corner arc misses the card, and a press outside a rounded `overflow: hidden` ancestor's arc misses
  everything inside it. `coversPrimitive` asks `roundedBoxContainsPoint` of the `roundedBorderBox` of the
  primitive and of each clip — the same three functions the painter fills, rings and clips with, so the corner a
  press misses is a corner no pixel was painted in. Upstream's `LayoutableShadowNode::findNodeAtPoint` presses
  the bounding rectangle instead, which is why a `<Pressable>` ripple can paint outside its own rounded border
  there ([core#34553](https://github.com/facebook/react-native/issues/34553)). See *One rounded box* under *View
  props fidelity*.

There is no re-sync step at animation end, because nothing was ever wrong: the scene held the current value on
every frame, so the frame after the last one changes no answer.

### What still uses the shadow tree

- **A painted tag with no shadow node.** `resolveTarget` falls back to `LayoutableShadowNode::findNodeAtPoint` when the tree
  does not contain the tag the scene named — a node from another surface, or a revision this thread has not seen.
- **Focus traversal.** The focusable set is a walk of the committed shadow tree, filtered by props, and it is not
  a geometry question at all. See *Focus and keyboard*.
- **Keyboard activation.** `emitActivation` measures the synthetic click at the focused node's layout origin
  through `getRelativeLayoutMetrics`. It is not a hit test, and the coordinates of a keyboard press are not a
  claim about where anything was painted.

### What `measure()` reports

**React Native's own answer, from the committed shadow tree, un-animated** (#115; the project owner decided on
2026-10-06 that this platform matches React Native). `measure`, `measureInWindow` and `measureLayout` resolve
through upstream's `dom::measure`, `dom::measureInWindow` and `dom::measureLayout` on the committed shadow tree,
unpatched:

- `measure` and `measureInWindow` fold committed ancestor transforms in: a node under a `scale(2)` parent reports
  doubled width, height and page position. That is upstream's behaviour on every platform, and
  [core#54988](https://github.com/facebook/react-native/issues/54988) reports it as a bug; this platform keeps it
  so it answers what React Native answers. A non-integer scale composes the same way, and a fractional output
  scale is that case in practice.
- `measureLayout` against an ancestor leaves transforms out, and it also leaves a ScrollView's content offset out.
  So it equals the difference of the two `measureInWindow` rectangles only while every ScrollView between them is
  unscrolled.
- `measureInWindow` includes the content offset of every ScrollView above the node, as written back by this
  platform's `ScrollController` state updates.
- A clip does not shrink a frame. A node inside `overflow: hidden` reports its full rectangle.
- A node Fabric flattens away is still measurable, because measuring reads the shadow tree rather than the mounted
  views. That is the case [core#29712](https://github.com/facebook/react-native/issues/29712) reports broken on
  Android's old architecture.

`MeasureGeometryTest` pins every one of these over one tree, before and after a real wheel scroll, and upstream's
`ReactNativeElement-itest.js` runs in the Fantom corpus for `getBoundingClientRect`, the scroll, client and offset
metrics, and the legacy measure callbacks.

"Un-animated" is the part this platform decides. The native-driven fast path writes only the scene, never the
shadow tree, so a running transform animation does not reach `measure`:

- `measure` is what layout code reads to place things. A value that moved 60 times a second would make every
  consumer of it race the animation.
- Hit testing is the one caller that must be paint-true, because it answers a question about pixels the user
  pointed at. It no longer goes through `measure`, so the two can hold different answers honestly.

The consequence to know: during a native-driven transform animation, `measure()` and the pointer's target
disagree, on purpose. A component that measures itself and then compares the result with a pointer coordinate is
asking two different questions.

### The one commit an animation does make

`measure()` is *eventually* consistent, and the thing that makes it so is upstream's end-of-animation re-sync —
the same [PR 43374](https://github.com/facebook/react-native/pull/43374) that #97 and #121 exist to survive. It is
kept, unchanged, because with hit testing off the shadow tree it is no longer load-bearing for input and is
exactly right for layout.

The mechanism, read from the frame that runs it: `NativeAnimatedNodesManager::onAnimationFrame` collects the value
nodes whose drivers reported `getIsComplete()` into `finishedAnimationValueNodes` and hands them to `updateNodes`,
whose BFS marks everything downstream of a finished value as `connectedToFinishedAnimation` and calls
`PropsAnimatedNode::update(forceFabricCommit = true)` on the props node it reaches. Every other frame calls
`update()` with that flag false. So for the props the scene can paint the count is exactly **zero commits per frame
while an animation is in flight, and one when it finishes**, whatever the animation's length. A frame that carries any
other prop commits (*Sync props fast path*).

What that one commit does differs by configuration, and the window runs the second:

- **Direct-manipulation configuration** (`schedulePropsCommit`'s non-shared branch, which is what the unit test
  builds): `forceFabricCommit` puts the props into `updateViewProps_` **and** `updateViewPropsDirect_`, so
  `commitProps` calls the Fabric callback and the direct one, in that order. The comment upstream leaves on the
  second — "must call direct manipulation to set final values on components" — is the statement that the picture
  is still the fast path's even on the settling frame.
- **Shared-backend configuration** (`useSharedAnimatedBackend`, which *The flags* turns on): `forceFabricCommit`
  inserts the tag into `shouldRequestAsyncFlush_`, the mutation still travels the non-layout half, and
  `AnimationBackend::requestAsyncFlushForSurfaces` posts an **empty commit** onto the JavaScript thread so
  `AnimationBackendCommitHook` pushes the animated props into the shadow tree React sees. Same purpose, no
  props payload, one commit.

Nothing about hit testing depends on that commit landing, which is the difference from upstream: there, the
re-sync is what eventually makes a click work again, and here it is only what eventually makes `measure()` agree.
The scene held the current value on every frame either way.

### The proof

`packages/core/tests/AnimatedHitTestTest.cpp`, inside the 100% line and branch gate that covers
`RetainedScene.cpp` and `LinuxMountingManager.cpp`:

- `ATranslationAppliedWithoutACommitMovesWhereAPressLands` is the issue. A `transform` translation is applied
  through `LinuxMountingManager::synchronouslyUpdateViewOnUIThread` — no commit, no mutation — and the node is
  then found at its new painted centre and **not** at the position it mounted at.
- `ThePressedOriginIsThePaintedFrameMappedByThePaintedMatrix` is the one-computation claim: the origin the hit
  reports is recomputed from the snapshot's own matrix and frame, so changing either half alone fails it.
- `ANodeAnimatedToFullTransparencyPaintsNothingAndIsStillPressable` pins the `opacity: 0` rule against a snapshot
  that is empty.
- `AnOverflowHiddenAncestorClipsWhatCanBePressed`, the three `PointerEvents*` cases,
  `TheSiblingPaintedLastIsTheOneThePointFinds`, `ANodeScaledToNothingCannotBePressed` and the surface-root cases
  cover the rest of the walk.
- `packages/core/tests/BorderGeometryTest.cpp` is the rounded half, issue #99:
  `APressJustInsideARoundedCornerMissesTheNodeNoPixelWasPaintedFor`,
  `ARoundedOverflowHiddenAncestorClipsAPressToItsOwnCorner`, and
  `TheHitRegionIsTheSameRoundedBoxTheSnapshotIsPaintedWith`, which samples a grid over the node and asserts that
  the hit test and `roundedBoxContainsPoint` of the snapshot's own box agree at every point.
- `AnimatedFrameAgreementTest.EveryTickLeavesTheSceneAtTheValueTheDriverJustHandedOver` is #121. It builds a real
  `NativeAnimatedNodesManager` — value → transform → style → props → view, a `frames` driver, an injected
  `g_setNativeAnimatedNowTimestampFunction` clock — whose direct-manipulation callback is
  `synchronouslyUpdateViewOnUIThread`. The graph is installed through `scheduleOnUI`, which is the batch
  `AnimatedModule::finishOperationBatch` queues, so it is built on the render thread inside the first tick exactly
  as it is in the window. For each of three ticks it asserts that one payload arrived (no lag, nothing a frame
  late), that the snapshot's matrix equals the translation the driver handed over, and that the hit test finds the
  node at that painted centre with that painted origin. It also records the Fabric commits each tick caused and
  asserts the sequence is `{0, 0, 1}`: nothing commits while the animation is in flight, and the tick the frames
  driver completes on carries the one re-sync *The one commit an animation does make* describes. That tick is
  pinned by the final value being exactly `toValue` rather than by its index, and the clean `MountDiagnostics`
  afterwards is the third consumer — the painter's read, the hit test and the diagnostics all derived from one
  scene state.

The manager in that test is built with the direct-manipulation constructor rather than the shared-backend one the
window uses. The shared-backend path needs an `AnimationBackend`, a `UIManager` and a live `ShadowNodeFamily` per
animated node — `insertMutations` drops a mutation whose weak family does not lock — which this test does not set up;
`packages/core/tests/AnimationCommitTest.cpp` drives that path in the same Hermes-free binary. The payload is
identical either way: `TransformAnimatedNode::collectViewUpdates` produces
the same raw operation array that `animationbackend::packAnimatedProps` serializes, which is what the fast path
parses.

### The differential against upstream (#235)

Everything above is `RetainedScene` checked against itself. `packages/core/tests/HitTestDifferentialTest.cpp` checks
it against the algorithm it replaced: every tree in upstream's own `react/renderer/core/tests/FindNodeAtPointTest.cpp`
is built with the same `Element`/`testUtils.h` helpers upstream uses, mounted into a `RetainedScene` tag for tag and
frame for frame, and `LayoutableShadowNode::findNodeAtPoint` and `RetainedScene::findNodeAtPoint` are asked the same
grid of points — plus `pointerEvents` crossed two levels deep and `transform` trees (translate, scale, rotate) upstream's
ten cases do not reach. All ten agree, including `considersOverflowAreaOfTheParent`: upstream needs
`layoutMetrics.overflowInset` as an escape hatch only because its recursion is gated on the point landing inside the
current node's own frame first, and `RetainedScene::hitTestNode` has no such gate — it recurses into every child
unconditionally and lets each descendant's own `coversPrimitive` decide, so a zero-area parent never hides what is
laid out past it. Translate and scale agree everywhere a grid can probe, because both stay axis-aligned. Rotation is
the one documented, on-purpose exception: a point inside upstream's forward-mapped bounding box but outside the
rotated rectangle the scene actually painted is a hit upstream and a miss here, by the same inverse-mapping decision
*The algorithm* above describes — the test asserts that divergence explicitly rather than papering over it, so a
change that made the two agree there would be the regression. The one thing both sides had to be told to ignore is
`roundedBoxContainsPoint`'s own half-open right and bottom edge (issue #35, at pixel scale): the grid samples pixel
centres, `x + 0.5`, `y + 0.5`, the same convention `--hit-paint-golden` uses, so a point does not land exactly on an
edge where the two algorithms are known and intended to differ by one pixel.

### Follow-ups

- **Golden-image.** A frame captured mid-animation, so the painted position the hit test is asserted against is a
  reviewed artifact rather than a computed one. Still a #97 acceptance criterion; this change does not close it.
- **E2E under cage.** #97 asks for `--inject-pointer` at a scripted offset into a running animation, and #121 for
  the same through the compositor. The rig exists — `scripts/e2e.ts` and `packages/core/e2e/*.json`, see *E2E
  driver* — and the scenario is not written yet, because the bundle it needs does not exist. It has to combine
  `pressable.js`'s hand-built fiber-shaped instance handles with `animated.js`'s operation batch, and in the
  shared-backend configuration the window runs, a batch is not enough: `connectAnimatedNodeToView` records a tag
  and no family, and `NativeAnimatedNodesManager::insertMutations` skips any mutation whose weak
  `ShadowNodeFamily` does not lock. The bundle therefore also has to call `connectAnimatedNodeToShadowNodeFamily`
  with the object `nativeFabricUIManager.createNode` returned. Its timing is coupled to *Animation choreographer*'s
  pending-work rule: the animation only keeps ticking while `LinuxAnimationChoreographer::isActive` holds the
  fallback timeout open, so the scenario's `frames` budget and its `sleep` steps have to bracket the animation
  rather than the other way round. Owner: whoever writes the first animated fixture bundle.
- **`ScrollController`.** Its hit test is still the shadow tree's; see above.
- **TSan.** The scene hit test runs on the frame thread under `sceneMutex_` while the JavaScript thread commits.
  It joins the same sanitizer gap *Sync props fast path* already names.
- **`InputDispatcher.cpp` is outside the C++ coverage gate**, because it needs a `UIManager` and is not compiled
  into `rnl_core_tests` — `scripts/cpp-coverage.ts`'s `scopedSourcePaths` has never listed it. The scene half of
  this change is fully gated; the dispatcher half is proved only by `--inject-pointer` and by the e2e scenario
  above.

## The animation that outlives its view (#74)

`react-native-windows` [#16309](https://github.com/microsoft/react-native-windows/issues/16309) is a **permanent
UI thread hang**: an unbounded `ProcessDelayedPropsNodes` retry loop when a native-driver animation targets a view
the Fabric registry does not hold. The animated node graph and the mounting layer have independent lifetimes, so a
driver can name a tag that was never mounted, was unmounted mid-animation, or was mounted again after that — and
the thread that answers is the one that draws. ADR-0001 puts us in exactly that configuration: the shared C++
animated graph, driven from a platform-owned frame thread, where an unbounded retry has no way out but SIGKILL.

**It cannot happen here, and the reason is an absence:** there is no delayed-props queue.
`synchronouslyUpdateViewOnUIThread` asks the scene once, counts a diagnostic if the tag is unknown, and returns.
Nothing is parked, so nothing is retried.

That is only true while nobody adds a queue, so `AnimatedPropsLifetimeTest` writes the answer down:

- **An animation that outlives its view** costs one diagnostic per frame and nothing else. 120 frames after the
  unmount produce 120 counts, no damage, and an empty frame — bounded work, in the shape a report of it would
  need: the first unknown operation, tag and transaction number are kept whole.
- **An animation attached before its view mounts** applies from the mount onwards. The tag is not poisoned by
  having been unknown for 120 frames.
- **A tag mounted again after its unmount** animates as the *new* node: the second node mounts red and animates to
  half red, so nothing survived the unmount that should not have.
- **Animating while another thread mounts and unmounts the same tag** is serialized by `sceneMutex_`, which both
  sides take. The assertions only say the run finished and the scene holds either the node or nothing;
  ThreadSanitizer is what checks the claim, and the CI TSan job runs this suite.

## pointerEvents across two levels (#64)

`pointerEvents` is two predicates in `RetainedScene` — `isPointerTarget` (is this node itself pressable) and
`arePointerChildrenTargets` (does the walk descend into it) — and the four values are the four combinations.
react-native-windows spent a decade finding those combinations one report at a time
([#8496](https://github.com/microsoft/react-native-windows/issues/8496)), so
`PointerEventsComposeAcrossTwoLevelsAsTheTableSays` in `AnimatedHitTestTest.cpp` is the whole contract at nesting
depth two: the parent's value crossed with the child's, sixteen rows, probed inside the child and inside the parent
only. The row that matters most is the inherited one — a `none` parent makes an `auto` child unreachable because
the walk never descends into it — and it needs no special case, because it is what the two predicates compose to.

**The prop is re-read on every commit.** `readPaintProps` runs from `writeNode`, which `updateNode` goes through,
so a `pointerEvents` that changes from `none` to `box-none` changes the hit answer in the commit that changed it.
That is [#10493](https://github.com/microsoft/react-native-windows/issues/10493) — the prop applied once at
mount and never invalidated — and `ChangingPointerEventsInALaterCommitChangesTheAnswerInThatCommit` is the test.

The two other halves of the issue were already proved elsewhere and are pointed at rather than re-proved: a
rounded corner is transparent to the pointer because the hit region is `roundedBoxContainsPoint` of the same box
the painter fills (#99), and an ancestor's `overflow: hidden` removes the clipped area from the hit region because
`--hit-paint-golden` compares the two at every pixel (#35).

## Animation frame cost (#124)

Upstream shipped a 20× native-driver animation regression to a stable release
([core#50716](https://github.com/facebook/react-native/issues/50716)) and CI did not catch it. Allocation is the
mechanism behind that class of regression, so #124's unit half is a **zero-allocation assertion on the frame-thread
animation path**: not "is it fast today" but "does a steady state frame reach the allocator, and how often". The
number is a gate rather than a note, because a per-frame allocation that appears in a refactor is invisible in a
p95 until the machine is loaded, and by then it is in a release.

### The probe

`packages/core/tests/AllocationProbe.h` replaces the global allocation operators with counting `std::malloc` and
`std::free`. Two properties keep that safe inside a binary that also runs every other suite:

- **Counting only.** No pooling, no poisoning, no bookkeeping header on the allocation. Nothing a test can observe
  except the counters, so no other suite's behaviour changes when this header is linked in.
- **Only inside an `AllocationScope`, only on that scope's own thread.** The counters and the arming flag are
  `thread_local` and the flag is false everywhere outside a scope, so GoogleTest's own allocations — registering
  tests, formatting failures, building strings for `EXPECT_*` — are never counted. That is also why every
  assertion in the suite reads the counters inside the scope and asserts on the copies afterwards.

Global operator replacement is program-wide by nature; what is scoped is the counting, not the replacement. The
operator definitions are therefore deliberately **not** `inline`, so a second translation unit that includes the
header is a duplicate-symbol link error rather than a silent second replacement. Today that one includer is
`AllocationCostTest.cpp`, which is why the animation frame cost of #124 and the mounting cost of #106 are
measured in one file: there is exactly one place the allocator can be watched from. Over-aligned allocations are left to the library's own
`operator new(size_t, align_val_t)`, which the library pairs with its own aligned delete: the counts stay balanced
and the uncounted path is one nothing on the animation frame path takes.

The header and the test are **outside** the 100% coverage gate — `scripts/cpp-coverage.ts`'s `scopedSourcePaths`
only ever lists `packages/core/src` files. Nothing under `src` changed for this, so every gated file keeps the
coverage it already had.

### What is measured

`packages/core/tests/AllocationCostTest.cpp` drives the two calls the window makes between delivering a
frame's input and taking its scene, after two warm-up frames — the first frame through any of these paths also
pays for the runtime's, the feature flags' and the containers' one-time initialisation, and a gate that measured
that would be measuring startup.

Every case asserts twice: `EXPECT_LE` against a stated ceiling, and `EXPECT_EQ` between two consecutive steady
state frames. The equality is the assertion that actually catches a regression — a path that starts allocating per
frame stops being equal to the frame before it long before it crosses any ceiling — and the ceiling is what stops
the equality from being satisfied by a uniformly expensive frame. Each test prints the count it measured, so the
numbers are tracked rather than only gated.

| Path | Asserted | Why |
| --- | --- | --- |
| `LinuxAnimationChoreographer::tick` | **0 allocations, 0 deallocations** | An atomic load, a `weak_ptr::lock`, one virtual call. The test's backend records into two scalars rather than a vector, so the measurement is of the path and not of the recorder. |
| `synchronouslyUpdateViewOnUIThread`, `opacity` | ≤ 12, equal frame to frame | Six by construction, all of them the damage bracket — see below. The ceiling is set at twice the read count so an incidental container in the subtree walk is not a build break. |
| `synchronouslyUpdateViewOnUIThread`, `backgroundColor` | ≤ 12, equal frame to frame | Same six. `SharedColor` is an `int32_t` wrapper on this platform, so the colour itself costs nothing. |
| `synchronouslyUpdateViewOnUIThread`, `transform` | ≤ 64, equal frame to frame | The six above **plus a `folly::dynamic` parse that inherently allocates** — see *The transform ceiling*. |
| `RetainedScene::takeDamage` | **0 allocations** | `std::exchange(damage_, SceneDamage{})` is a move; the empty replacement never allocates. |
| `RetainedScene::applyAnimatedProps` damage | ≤ 12, equal frame to frame | The same six, measured at the scene rather than at the manager. |

The six are all damage, and none of them are the payload: `applyAnimatedProps` brackets its writes with
`damageSubtree` before and after, each run builds one `std::vector<const SceneNode*>` of ancestors and one
`SceneSnapshot` of the subtree's primitives, and each then appends one rectangle to `damage_`. The prop names are
short enough for the small-string buffer, the rejected-prop list stays empty, and the node's own containers are
empty, so nothing else on the path is a container at all.

Two of the six are the damage list itself, and that is the one number that could be zero and is not: `takeDamage`
moves the buffer out, so the next frame starts from capacity 0 and pays for the first `push_back` and then for the
growth to two. Keeping the capacity means `takeDamage` copying into its return value instead of moving out of the
member, which moves the allocation rather than removing it — the fix worth making is on the consumer side, where
the frame could hand its own buffer down and get it refilled. Left as a follow-up rather than a one-liner, and
deliberately not done here: `RetainedScene` is the shared surface of several open changes and this is not the one
that should move its ownership model.

### The transform ceiling

The transform payload is the one path with a ceiling instead of a small constant, and the reason is upstream's
parser, reached on purpose. `RetainedScene::parseAnimatedTransform` hands the raw operation array to
`fromRawValue`, the same overload `ViewProps` parsing uses, which is what makes an animated `{"translateX": 20}`
mean exactly what a committed one means (see *Sync props fast path*). `parseProcessedTransform` copies the payload
three times on the way to a `Transform`: into the `RawValue`'s own `folly::dynamic`, into a
`std::vector<RawValue>` of operations, and into a `std::unordered_map<std::string, RawValue>` per operation — each
copy carrying that operation object's node and bucket array — before pushing the parsed `TransformOperation` onto
`Transform::operations` and copying that vector into the result. On the smallest possible payload, a single-axis
translation, that is on the order of twenty allocations per frame, every frame, for a value that changes only in
its magnitude.

**Follow-up, and the one worth doing:** pre-parse transforms into a POD in the animated payload. The shape of an
animated transform is fixed for the life of the animation — the driver knows at `connectAnimatedNodeToView` time
that it is sending a translation — so the per-frame message could carry the operation list as a fixed-size struct
and skip `folly::dynamic` entirely. That is a change to what `animationbackend::packAnimatedProps` sends rather
than to anything on this side, which is why the ceiling is documented here instead of the number being driven
down: the parse is upstream's, and matching it exactly is the point of the equality tests in
`AnimatedPropsTest.cpp`.

### What the perf and e2e half still owes

`animated.js` drives a value node no view is connected to, so it presents nothing and has no frame budget.
`animated-views.js` is [core#50716](https://github.com/facebook/react-native/issues/50716)'s shape. Both scenarios
below run it at `{"p95Ms": 17.5, "minFrames": 60, "maxHangs": 1}`, see *E2E driver* for why 17.5 ms and not the
gospel's 8.33 ms:

- **`animated-views.json`: N = 32 views animating continuously.** Each view has its own value, transform, style
  and props nodes and an endless `frames` animation (`iterations: -1`, what `Animated.loop` hands the native
  driver) on `translateX`.
- **`animated-views-scrolling.json`: the same, while a 50-row ScrollView is wheeled.** This is the
  [core#34583](https://github.com/facebook/react-native/issues/34583)/[core#38470](https://github.com/facebook/react-native/issues/38470)
  combination, the shape that freezes rather than merely stutters.

What N costs, measured on this rig with a probe around the frame loop's phases (Debug build, lavapipe; p50/p95 in
ms; the probe is not in the tree):

| scenario | input + scroll | animation step | take | draw | frame-thread total |
| --- | --- | --- | --- | --- | --- |
| scrolling, no animations | 0.15 / 0.23 | 0 | 0.10 / 0.14 | 2.31 / 3.10 | — |
| 32 views | 0.04 / 0.06 | 1.54 / 1.92 | 0.08 / 0.12 | 0.67 / 1.07 | 2.34 / 2.97 |
| 32 views, scrolling | 1.30–1.56 / 2.07 | 0.89–1.03 / 1.68 | 0.07 / 0.12 | 4.05–4.30 / 6.63 | 6.38–7.01 / 9.62 |
| 64 views, scrolling | 2.09 / 3.29 | 1.96 / 2.83 | 0.09 / 0.14 | 7.01 / 10.57 | 11.41 / 15.31 |

The step costs about 50 µs per animated view per frame in this Debug build, and degrades linearly. Scrolling
under animation costs more than either alone for two reasons:

- **Input.** Each scroll commit carries the animated nodes' props with it.
- **Draw.** The frame's damage spans the list and the animated grid.

N = 32 is the stated N because it keeps the scrolling scenario's frame-thread work near half a 60 Hz frame on
this rig. That margin survives a slower CI runner, while a regression of core#50716's size, 20x, still misses
every frame. N = 64 measured 15.3 ms at p95, a vsync's width from flaking.

- **The animation step's own budget, separately from the frame's.** Measured with `wp_presentation` feedback at
  60 Hz and 120 Hz, per #20's harness. Today the driver asserts the frame, not the step inside it.
- **CI artifact trend.** `build/e2e` is uploaded on every run, but nothing reads yesterday's numbers, so a
  regression that stays under the ceiling is invisible. The allocation counts this suite prints have the same gap
  and the same fix.

## Mounting cost (#106)

Upstream shipped a first mounting transaction that allocated about **6.9 GB of raster data** while the JavaScript
bundle was still evaluating, and the crash report blamed the engine
([core#56980](https://github.com/facebook/react-native/issues/56980)); a separate report measured about a
millisecond per view on the new architecture
([core#51869](https://github.com/facebook/react-native/issues/51869)). Neither is visible without a counter, so
`MountingCostTest` in `AllocationCostTest.cpp` is the counter — the same `AllocationProbe.h` the frame-cost gate
uses, because the header permits exactly one includer.

Two shapes of claim, because the two paths have two different costs, and the second is the one worth having:

| What | Measured | Gate |
| --- | --- | --- |
| One mounting transaction, 2000 decorated nodes | 10,023 allocations, **5.01 per node** | ≤ 6 per node |
| One snapshot of those 2000 primitives | **2 allocations, total** | ≤ 4 |
| The same snapshot at 500 versus 2000 nodes | 2 versus 2 | large ≤ 3 × small |
| Mount and unmount 500 nodes, cycle over cycle | 5,522 then **5,522** | exactly equal |
| Append one view under 20 versus 2000 mounted views (#126) | transaction 8 versus 8, frame 2 versus 2 | exactly equal |
| Snapshot 50 versus 200 paragraphs (#126) | 2 versus 2, was 102 versus 402 | exactly equal |

- **The mounting transaction is per node** and always will be: each mutation writes a node into the scene. A
  ceiling per node is what catches a new container per mounted view — the shape of core#56980.
- **The snapshot is not per node**, and asserting a ceiling alone would not prove it: a per-primitive allocation
  hides under any ceiling at a small enough tree. The assertion that a four-times-larger tree does not cost four
  times as much is what actually holds the line. The snapshot list is reserved at the node count, so it is one
  allocation whatever the size. Before #126 it grew from empty every frame: 11 allocations at 500 nodes and 13 at
  2000. That was the one place a single appended view still cost more under a large tree than under a small one.
- **Mounting is per mutation, not per tree** (#126). Appending one view costs the same transaction and the same
  frame whether 20 views are mounted or 2000.
- **The cycle is exact, not bounded.** Mounting and unmounting the same screen twice costs the same number of
  allocations both times, which is issue #106's second item —
  [core#57198](https://github.com/facebook/react-native/issues/57198), memory not reclaimed across repeated
  navigations — as a deterministic count where a resident-set number would be noise.

What this does **not** cover, with the issues that own it: raster memory and peak RSS under the headless
compositor are #20's harness and #76's leak gate, and decoration rasterization keyed by its parameters is a cache
that does not exist yet — there is no raster cache for borders, gradients or shadows to key, because those are
painted straight onto the canvas every frame.

## Upstream animated tests (#132)

We do not write the animated node graph, so we do not write its unit tests either. React Native ships them at
`ReactCommon/react/renderer/animated/tests/`, and that whole path is already inside the `packages/react-native/ReactCommon`
sparse path `scripts/vendor.lock.json` lists for *Core codegen*'s and everything else's sake, so no sparse-path
change was needed to reach it. Verified at `v0.87.1` against `gh api .../animated/tests?ref=v0.87.1`, the tree is
exactly six files: `AnimatedNodeTests.cpp`, `AnimationDriverTests.cpp`, `AnimationTestsBase.h`,
`DecayAnimationDriverTest.cpp`, `EventAnimationDriverTests.cpp` and `ManagedPropsMountingOverrideTests.cpp` — the
same six the vendored checkout already has on disk.

All five `.cpp` files include only `AnimationTestsBase.h` (quoted, resolved relative to their own directory —
no include-path change needed), `<react/renderer/animated/...>`, `<react/renderer/core/ReactRootViewTagGenerator.h>`,
`<react/renderer/graphics/Color.h>` and, for the event-driver test, `<react/renderer/components/scrollview/ScrollEvent.h>`.
Every one of those is already in `RNL_REACT_COMMON_TARGETS` — `react_renderer_animated`, `react_renderer_core`,
`react_renderer_graphics` and `rrc_scrollview` are all linked into `rnl_core_tests` already, from *Animated backend*
and from ScrollView support elsewhere in this file. None of them need `react/test_utils`, `react/renderer/element`
or `rrc_view`/`rrc_root`: `AnimationTestsBase` builds a bare `NativeAnimatedNodesManager` and drives it with
`folly::dynamic` operation payloads, the same shape `AnimatedModule` sends, so nothing here needs a shadow tree,
a `ComponentBuilder`, or a mounted view. That is the same reason `ShadowTreeCommitTest.cpp` avoided
`test_utils::simpleComponentBuilder`, restated for a suite that never touches mounting at all. The five `.cpp` files
therefore compile directly into `rnl_core_tests` — the smaller change over adding subdirectories nothing in this
suite actually calls into. All five build and pass unmodified; none is skipped.

`packages/core/tests/UpstreamTestDriftOracleTest.cpp` lists this vendored tests directory, among the other 38
(#230), with `std::filesystem` and asserts it against the same six-name list above, resolved from the
`RNL_UPSTREAM_REACT_COMMON_DIR` definition set in `packages/core/tests/CMakeLists.txt`. An upstream add or remove
on the next version bump fails that test instead of silently changing what this suite covers.

None of the six sources are in `scripts/cpp-coverage.ts`'s `scopedSourcePaths` — that list only ever named our own
`packages/core/src` files, so vendored upstream sources were already outside the 100% gate before this change and
stay there; there is nothing to exclude because there was never anything to include. *Pins*' re-vendoring paragraph
names this suite as a bump gate: a version bump that changes the tests directory's file list is a build-time
`UpstreamTestDriftOracleTest` failure, and a version bump that changes what the five suites assert is a CTest
failure, both before either reaches an app.

## Layout conformance suite (#118)

`packages/core/tests/LayoutConformanceTest.cpp` is the harness the layout conformance issues hang their tables on.
Every case commits a real tree through `ShadowTree` — the same Yoga layout the platform runs on the commit thread —
and reads absolute frames back out of the committed revision, so a case fails exactly when our pipeline would lay
the tree out differently from the rule the case states. Nothing talks to Yoga directly; props are parsed through
`ViewComponentDescriptor::cloneProps` from the same top-level style keys the JavaScript bundles send, and the
ScrollView cases reuse the production content-size state path. Cases are named after the upstream reports they pin:
#48527 (`alignItems: 'flex-end'` must not change where `flexWrap` breaks lines), #49984 (`alignContent: 'stretch'`
distributes leftover cross space across lines), #35351 (gap participates in available space, with `alignContent`)
and #36024 (gap sizing inside a `ScrollView` matches the same container outside one). The golden for this suite is
`test-bundles/wrapping.js`: one tile grid rendered at two container widths so a break-point regression is a visible
image difference, not a number in a table.

React Native's default flex direction is `column`, not CSS's `row`, so every wrapping case states `row` explicitly —
the questions these cases ask are about horizontal line breaking.

Known deviation from CSS, pinned as observed rather than "fixed":

- **Percentage gaps with an indefinite dimension resolve circularly.** CSS Box Alignment treats a percentage
  `row-gap`/`column-gap` as zero when the corresponding dimension is indefinite. Yoga instead resolves it against
  the resulting content height — a `row-gap: 25%` on a two-line container whose content height comes out at 40
  points becomes a 10-point gap — and then lets the shifted line overflow the container instead of re-including it
  in the measured height. `PercentageRowGapWithIndefiniteHeightResolvesAgainstTheContentHeightLikeYogaNotCss` pins
  this; if a Yoga bump changes it, that test is the tripwire, and the definite-dimension case
  (`PercentageGapsResolveAgainstTheContainerDimensionTheyAreDeclaredOn`) states the correct-dimension rule: percent
  `column-gap` resolves against width, percent `row-gap` against height.

## aspectRatio constraint ordering (#117)

`aspectRatio` is Yoga's constraint solver, and the conformance table
(`CoreIssue57304AspectRatioClampsAndReDerivesThroughTheRatio`) pins the order it actually applies, which is not the
order its consumers assume in the upstream reports:

- The **width anchors**. A definite height does not survive a defined ratio: Yoga re-derives the height as
  width / ratio even when the height was itself definite, so `width: 100, height: 40, aspectRatio: 2` lays out
  100x50.
- Min/max on the anchoring axis clamp **before** the derivation and the clamp re-derives the other axis through the
  ratio: `height: 60, aspectRatio: 2, maxWidth: 100` lays out 100x50, not 100x60 — the width clamp feeds forward.
- Min/max on the derived axis clamp **without** propagating back: `width: 100, aspectRatio: 2, maxHeight: 30` lays
  out 100x30, and the width never learns about it. Contradictory constraints on the derived axis resolve to the
  min, as CSS says.
- **Contradictory constraints on the anchoring axis keep the min but derive the height from the max**:
  `height: 60, aspectRatio: 2, minWidth: 150, maxWidth: 100` lays out 150x50 — the width honours `minWidth`, but
  the height was already derived from the max-clamped 100, so the ratio does not hold between the final axes. CSS
  would re-derive 75. This is the one place the table pins a genuine Yoga inconsistency; a Yoga bump that changes
  it fails `heightAndRatioContradictoryWidthConstraintsKeepTheMinButTheHeightFollowsTheMax`.
- Degenerate ratios — zero, negative, NaN, infinity — default to auto at the parse boundary
  (`CoreIssue35858DegenerateAspectRatioValuesDefaultToAuto`). Zero and infinity are normalised by `Style::setAspectRatio`
  itself, NaN is Yoga's undefined, and a negative ratio falls out of the derivation and bounds to zero; none of
  them reaches the layout engine as a usable number.

The golden for this table is `test-bundles/aspect-ratio.js`: one image at width + ratio, and the same image clamped
by `maxWidth`, side by side.

## Native-driver allowlist (#122)

*Sync props fast path* explains why `opacity`, `backgroundColor` and `transform` are the three props an animation
frame can change without a Fabric commit. This section is about keeping that number honest: what the fast path
applies, what the JavaScript side advertises, and what a user is told when the two do not meet.

### One table

`packages/core/src/AnimatedPropAllowlist.h` is the single definition. `AnimatableProp` is the enumeration,
`kAnimatableProps` is a `constexpr std::array` of name-to-enumerator entries, and `animatablePropFor` is the
lookup. `RetainedScene::applyAnimatedProps` no longer compares strings: it calls `animatablePropFor`, pushes a
`RejectedAnimatedProp` when the lookup misses, and otherwise switches over the enumerator. That switch is what
makes the table load-bearing in both directions — an entry added to `kAnimatableProps` without a `case` is a
`-Wswitch` warning on a build that already runs `-Wall -Wextra`, and paint code added without an entry is
unreachable, because the lookup that gates it would still miss.

### The oracle, and drift in both directions

`ReactCommon/react/renderer/animated/internal/NativeAnimatedAllowlist.h` is upstream's
`getDirectManipulationAllowlist()`: the thirty-three style keys `NativeAnimatedAllowlist.js` advertises as direct
manipulation eligible, vendored as C++ rather than JavaScript, so nothing here parses anything. It is the same
function `StyleAnimatedNode` uses to decide whether an update is a layout update, which is what decides whether a
frame reaches us through the fast path at all — so it is the oracle by construction rather than by convention.

`packages/core/tests/AnimatedPropAllowlistTest.cpp` holds the two lists against each other:

- `EveryPropWePaintIsOneTheJavaScriptSideAdvertises` — every name in `kAnimatableProps` is in upstream's set. We
  never claim more than JavaScript offers, and an upstream removal on a version bump fails here.
- `EveryAdvertisedPropWeDoNotPaintIsAnEnumeratedDifference` — the thirty upstream names outside `kAnimatableProps`,
  sorted, against a written-out list. Painting a new prop means deleting its line; an upstream addition on a
  version bump appears in the difference and fails here.
- `TheTableIsWhatDecidesWhetherTheFastPathAppliesAProp` — `animatablePropFor` answers for each of the three and
  misses for a prop that is only advertised.

The thirty are the ten border and shadow colours minus `backgroundColor`, the thirteen border radii, `color`,
`tintColor`, `elevation`, `zIndex`, `shadowOpacity`, `shadowRadius` and the four legacy Android transform
operations. None is a refusal in principle. Border colours and radii live inside `BorderMetrics`, which
`resolveBorderMetrics` cascades out of nine props, so animating a single edge is a re-cascade rather than a field
write; it belongs with whoever needs it first.

### The diagnostic

`rejectedAnimatedPropMessage` in `LinuxMountingManager.cpp` composes the line, joining the supported set out of
`kAnimatableProps` so the message cannot name a set the code does not implement. It is a free function of its
arguments, so the assertion on the exact text is a unit test rather than a log-capture rig, and it is inside the
100% gate because `LinuxMountingManager.cpp` is. The two shapes, asserted verbatim:

```text
[mounting] synchronous update carries prop shadowRadius, which the Linux native driver cannot animate; supported:
opacity, backgroundColor, transform — animate it with useNativeDriver: false or file an issue
```

```text
[mounting] synchronous update carries prop opacity with a non-finite value, which the Linux native driver cannot
paint; supported: opacity, backgroundColor, transform — check the interpolation output range or animate it with
useNativeDriver: false
```

The counting policy is unchanged: every rejection increments `MountDiagnostics::rejectedAnimatedProps`, the first
name is kept in `firstRejectedAnimatedProp`, only the first is logged, and the rest of the payload still applies.

### The non-finite boundary

The second shape exists because `std::clamp` propagates `NaN` through both of its comparisons, so a `NaN` opacity
would have reached `toArgb`, multiplied every alpha in the subtree and been rounded by `std::lround` into an
unspecified value. `applyAnimatedProps` now refuses any allowlisted prop whose payload is a non-finite double —
issue #73's boundary rule applied to animation — and counts it like any other rejection.
`ANonFiniteOpacityFromTheRealNodesManagerIsRejectedAndCounted` drives it through a real
`NativeAnimatedNodesManager`: a value node holding `NaN`, a style node, a props node connected to a mounted view,
one `onRender`, and the assertion that the scene still paints the colour it mounted with. A `NaN` inside a
`transform` operation array is not covered by this check — the guard reads the payload value, and a transform
arrives as an array — and is a follow-up.

### What upstream's suites cover, and what they do not

Items 2 to 4 of #122 are interpolation and node-graph behaviour, which is upstream's code and, where it is tested
at all, upstream's tests. Read against `react/renderer/animated/nodes`, the five suites compiled in by #132 cover:

- **Node types:** `value` (including `setOffset` idempotence), `color`, `style`, `props`, `modulus`, `diffclamp`,
  `round` and `object`. `AnimatedNodeTests` builds an RGBA colour graph and an opacity graph and asserts the props
  that reach the mounting callback.
- **Drivers:** `frames` (`AnimationDriverTests`, including reconfiguration and deferred start) and `decay`
  (`DecayAnimationDriverTest`, five cases against the analytical curve).
- **Events:** `EventAnimationDriverTests` maps a `ScrollEvent`'s `contentOffset.y` and `zoomScale` onto two value
  nodes through `getEventEmitterListener`.
- **Managed props:** `ManagedPropsMountingOverrideTests` covers the live-value mirror across frames, on connect,
  mid-flight, and per view.

Nothing upstream covers, and therefore nothing this platform's animation stack has a test for:

- **Interpolation, entirely.** No suite creates an `interpolation` node. That means no numeric output range, no
  `extrapolateLeft`/`extrapolateRight` (`identity`, `clamp`, `extend`), no `easingStops`, no degenerate
  `inputMin == inputMax` range, and no non-finite input — the whole of #122 item 2.
- **Colour interpolation** (`outputType: "color"` and `"platform_color"`), which is the crash path of core#34022.
- **Unit-carrying output ranges** (`deg`, `rad`, `%`), which is core#36608. `InterpolationAnimatedNode` reads a
  non-colour output range with `asDouble()`, so a unit suffix is a `folly` conversion rather than a modelled type.
- **The remaining node types:** `interpolation`, `addition`, `subtraction`, `multiplication`, `division`,
  `transform` and `tracking`. `transform` is exercised end to end by our own `AnimatedHitTestTest` and
  `AnimatedPropsTest` rather than by a node unit test; the operators and `tracking` are untouched. `division` by
  zero is the one that produces a non-finite value with no guard anywhere upstream, which is what the boundary
  check above exists for.
- **Value listeners.** `startListeningToAnimatedNodeValue` has no coverage, so core#37061 and core#49719 —
  listeners never firing on operator-built values — are unverified here.
- **The spring driver.** `SpringAnimationDriver` has no suite at all.

Writing those tests is upstream work; the entry cost is `AnimationTestsBase`, which is already compiled into
`rnl_core_tests`, so an interpolation suite is a new `.cpp` in the vendored tests directory and an
`UpstreamTestDriftOracleTest` list update, not new plumbing.

## Prerequisites

Use CMake 3.28 or newer, Ninja and a C++20 compiler. See [workspace setup](../README.md#build-prerequisites)
for Bun, Node and vendoring. [Core](../packages/core/CMakeLists.txt) requires double-conversion, fmt, CURL,
SQLite3, OpenSSL 3 (Crypto and SSL) and ICU 74 or newer (uc and i18n). CMake looks for system Boost and glog first
and fetches their sources if needed.

The [test builds](../packages/core/tests/CMakeLists.txt) also require pkg-config, xkbcommon and libsystemd.
The window uses libsystemd for portals, activation, the keyring, notifications and sharing. For the full E2E
suite, install it before configuring so CMake builds `rnl_fake_notifications`.

### Arch Linux

```bash
sudo pacman -S --needed base-devel git cmake ninja ccache python \
  boost boost-libs double-conversion fmt google-glog icu curl sqlite openssl pkgconf
```

`rnl_window` needs, on top of that:

```bash
sudo pacman -S --needed wayland wayland-protocols libxkbcommon vulkan-headers vulkan-icd-loader \
  freetype2 fontconfig libwebp
```

For tests and desktop integration add `systemd-libs` and `libxkbcommon`. See the [window checks](../packages/core/CMakeLists.txt)
for the required protocol XML files. A missing file disables `rnl_window` at configure time.

Typing CJK into the window needs an input method, which is a developer-machine dependency rather than a build one
and is never installed in CI: `sudo pacman -S --needed fcitx5 fcitx5-configtool fcitx5-chinese-addons`. See the
checklist in *IME*.

`hello_react --golden` needs only `freetype2`, `fontconfig` and `libwebp` from that list, plus the vendored Skia archive and,
for anything with text in it, the vendored fonts. It never opens a Wayland connection and never loads a Vulkan
driver.

For headless tests, use Weston for window goldens and Cage for E2E. Both use lavapipe.

```bash
sudo pacman -S --needed weston vulkan-swrast
# E2E also needs
sudo pacman -S --needed cage dbus wlr-randr wl-clipboard
```

`weston` is the headless compositor and `vulkan-swrast` is lavapipe, whose ICD manifest the rig finds at
`/usr/share/vulkan/icd.d/lvp_icd.x86_64.json`. Note that lavapipe is **not** in the `mesa` package on Arch; a
machine with `mesa` and a hardware driver still has no `lvp_icd` manifest and the rig will say so and skip. See
*Window goldens*.

`wayland-scanner` ships inside the `wayland` package and is located through
`pkg-config --variable=wayland_scanner wayland-scanner`, so it is never assumed to be on `PATH`. A Vulkan driver
package is separate from the loader: `vulkan-radeon`, `vulkan-intel`, `nvidia-utils`, or `vulkan-swrast` for
lavapipe.

`clang` and `llvm` are optional but recommended: Meta's own Linux C++ host (`react-native-fantom`) builds with
`CC=clang`, and Hermes' Linux CI does the same, so clang is the better-tested path for the Hermes and llvh sources.

### Without root

`cmake` and `ninja` can come from a user-space version manager; prefix every CMake invocation, for example
`mise exec cmake@latest ninja@latest -- cmake --preset dev`. Boost and glog are then fetched from source. The Boost
fallback downloads the classic 145 MB source archive into the preset's `build/<preset>/_deps`, once per build
directory, so installing system Boost is still the faster path when it is available.

### Ubuntu (CI)

Install the groups needed for your [CI jobs](../.github/workflows/ci.yml) on Ubuntu 24.04.

```bash
# Core and raster rendering
sudo apt-get install -y build-essential git cmake ninja-build ccache python3 pkg-config \
  clang-18 clang-tools-18 libboost-dev libdouble-conversion-dev libfmt-dev libgoogle-glog-dev \
  libcurl4-openssl-dev libsqlite3-dev libssl-dev libicu-dev libfreetype-dev libfontconfig-dev \
  libwebp-dev
# react-native-audio-api, which the test harness links
sudo apt-get install -y libfdk-aac-dev libpipewire-0.3-dev pipewire pipewire-bin wireplumber dbus-daemon
export CC=clang-18 CXX=clang++-18

# Unit tests, coverage and sanitizers
sudo apt-get install -y libclang-rt-18-dev llvm-18 libsystemd-dev libxkbcommon-dev libwayland-dev wayland-protocols
export LLVM_COV=llvm-cov-18 LLVM_PROFDATA=llvm-profdata-18

# Window and desktop integration
sudo apt-get install -y libwayland-dev wayland-protocols libxkbcommon-dev libvulkan-dev libsystemd-dev

# Window goldens and E2E
sudo apt-get install -y weston mesa-vulkan-drivers
sudo apt-get install -y cage dbus-daemon wlr-randr wl-clipboard
```

`pkg-config`, `libfreetype-dev`, `libfontconfig-dev` and `libwebp-dev` are what `RNL_ENABLE_SKIA` probes for; without them
configure disables the painter and `hello_react --golden`, and the golden-image rig has nothing to run.

Version caveats on Ubuntu 24.04, all understood and accepted:

- `libfmt-dev` is 10.x while React Native pins fmt 12.1.0. folly's subset only needs fmt >= 8.
- `cmake` is 3.28.3, exactly the minimum this build declares.
- `libboost-dev` is 1.83.0, exactly `RNL_BOOST_VERSION`, and it ships
  `/usr/lib/x86_64-linux-gnu/cmake/Boost-1.83.0/BoostConfig.cmake`, so `find_package(Boost CONFIG)` resolves
  `Boost::headers` and the 145 MB source fallback never runs. The two paths deliver the same Boost, so installing
  it is a pure saving rather than a divergence.
- `libgoogle-glog-dev` is 0.6.0, not the 0.7.1 the fallback builds. It ships its own CMake package files defining
  `glog::glog`, and it pulls `libgflags-dev` and `libunwind-dev`, which its config module looks for. Only the
  logging macros ReactCommon uses are involved, and those are unchanged between 0.6 and 0.7.

`fast_float` has no Ubuntu package, so it is fetched at React Native's pinned version rather than split across
two acquisition paths.

The compiler is `clang-18`, Ubuntu 24.04's default clang, and not the clang 22 the fix ledgers below were written
against. Newer clang is stricter than older clang, not laxer, so the ledger entries are a superset of what 18
needs; the libstdc++ include-hygiene workarounds are keyed to the standard library, which is libstdc++ 14 on the CI runner
image, where clang picks the newest GCC installed, and 13 on a stock Ubuntu 24.04.
Two packages exist only because Debian splits them out of `clang`: `libclang-rt-18-dev` carries the ASan, UBSan
and TSan runtimes, without which the sanitizer presets fail at link, and `clang-tools-18` carries
`clang-scan-deps`, which CMake demands if any subproject resets `CMP0155` to `OLD` and re-enables C++20 module
scanning. If clang 18 ever proves to be the problem, the documented escape is to pin a specific `apt.llvm.org`
toolchain rather than to float on whatever `clang` resolves to.

gcc remains the documented-but-untested alternative. CI builds one compiler, clang, because it is the one the
local development machine, Hermes' own Linux CI, and Meta's `react-native-fantom` host all use; a gcc column
would double the wall-clock cost of the matrix to test a path nothing else exercises.

`bun run format:cpp:check` (part of `bun run validate`) shells out to `clang-format-18` specifically, refusing to run
under any other major version: the `validate` job installs the standalone `clang-format-18` apt package for it,
separately from the `unit`/`native`/`window` jobs' `clang-tools-18`. Every branch that reformats `packages/core`
against the checked-in `.clang-format` runs the same command; see `scripts/format-cpp.ts`.

## Commands

```bash
bun run --filter @react-native-linux/core vendor        # bun scripts/vendor-react-native.ts
bun run --filter @react-native-linux/core vendor:skia   # bun scripts/vendor-skia.ts
bun run --filter @react-native-linux/core vendor:fonts  # bun scripts/vendor-fonts.ts — see *Text*
bun run codegen                                        # bun scripts/codegen-core.ts — see *Core codegen*
bun run --filter @react-native-linux/core configure    # cmake -S <repo root> --preset dev
bun run --filter @react-native-linux/core build        # cmake --build build/dev
bun run --filter @react-native-linux/core run:hello    # build/dev/bin/hello_react
bun run --filter @react-native-linux/core run:fabric   # build/dev/bin/hello_react --fabric <bundle>
bun run --filter @react-native-linux/core run:golden   # hello_react --golden <bundle> /tmp/rnl-fabric-view.png
bun run --filter @react-native-linux/core run:golden:damage  # hello_react --damage-golden damage.js /tmp/rnl-damage.png
bun run --filter @react-native-linux/core run:golden:text    # hello_react --golden text.js /tmp/rnl-text.png
bun run --filter @react-native-linux/core run:golden:image   # hello_react --golden image.js /tmp/rnl-image.png
bun run --filter @react-native-linux/core run:golden:image:animated  # hello_react --animated-image animated-image.js ... 20
bun run --filter @react-native-linux/core run:golden:scroll  # hello_react --scroll-to scroll.js /tmp/rnl-scroll.png 160 100 3
bun run --filter @react-native-linux/core run:golden:focus   # hello_react --focus-tab focus.js /tmp/rnl-focus.png 3
bun run --filter @react-native-linux/core assets:test-image  # node scripts/make-test-image.ts — see *Image*
bun run --filter @react-native-linux/core assets:test-animation  # bun scripts/make-test-animation.ts — see *Image*
bun run --filter @react-native-linux/core run:input    # hello_react --inject-pointer pressable.js 200 140
bun run --filter @react-native-linux/core run:animated-scroll  # hello_react --animated-scroll animated-scroll.js 160 100 3
bun run --filter @react-native-linux/core run:window   # build/dev/bin/rnl_window
bun run --filter @react-native-linux/core run:window:fabric  # build/dev/bin/rnl_window --fabric <bundle>
bun run --filter @react-native-linux/core run:window:ime      # build/dev/bin/rnl_window --ime-debug — see *IME*

bun run test:golden          # compare renders against the checked-in goldens
bun run test:golden:update   # regenerate the goldens, for review before committing
bun run test:golden:window          # the same, for the window goldens: weston + lavapipe + the real swapchain
bun run test:golden:window:update   # regenerate the window goldens
bun run test:golden:window:render   # run the rig alone, writing PNG files into build/window-goldens
bun run test:native          # configure/build the `test` preset, run ctest, gate on coverage — see *Unit tests and coverage*

bun run format:cpp           # clang-format -i over packages/core/src and packages/core/tests
bun run format:cpp:check     # the same, --dry-run --Werror; part of `bun run validate`
```

The same sequence without Bun, from the repository root:

```bash
node scripts/vendor-react-native.ts
node scripts/vendor-skia.ts
node scripts/codegen-core.ts
cmake --preset dev
cmake --build build/dev
./build/dev/bin/hello_react
./build/dev/bin/hello_react packages/core/test-bundles/hello.js
./build/dev/bin/hello_react --fabric packages/core/test-bundles/fabric-view.js
./build/dev/bin/hello_react --inject-pointer packages/core/test-bundles/pressable.js 200 140
./build/dev/bin/hello_react --focus-tab packages/core/test-bundles/focus.js /tmp/rnl-focus.png 3
./build/dev/bin/hello_react --focus-click packages/core/test-bundles/focus.js /tmp/rnl-focus-click.png 100 120
./build/dev/bin/rnl_window
./build/dev/bin/rnl_window --fabric packages/core/test-bundles/fabric-view.js
./build/dev/bin/rnl_window --ime-debug
```

Without an argument the expected output is `react-native-linux: hermes alive`. With
`packages/core/test-bundles/hello.js` the bundle prints its own evaluation, microtask and timer lines and the
process exits 0. `packages/core/test-bundles/throws.js` is the error fixture: it prints a `[js-error] fatal` block
with a parsed stack to stderr and exits 1. `--fabric` takes the bundle path as its own argument and prints the
retained scene after the JavaScript thread goes quiet; see *Fabric bootstrap* above. `--golden` takes the bundle
path and an output path, prints nothing of its own, and writes a PNG. `--damage-golden` takes the same arguments,
runs a bundle that commits twice, and writes a PNG only if the damage-clipped redraw of the second commit is
byte-identical to a full one; see *Golden images*. On a build configured
without Skia it exits 1 with a message naming `scripts/vendor-skia.ts`. `--scroll-to` takes the bundle path, an
output path, a surface coordinate and a wheel notch count, turns the wheel over that point, lets the momentum
settle, and writes the PNG of where it stopped; see *ScrollView*. `--focus-tab` takes the bundle path, an output
path and a press count, presses Tab that many times and writes the PNG of where the focus ring landed, printing
whatever the bundle prints on the way; see *Focus and keyboard*. `--focus-click` takes the bundle path, an output
path and a surface coordinate, clicks there instead of pressing Tab, and writes the PNG of the same node focused
with no ring; see *Focus and keyboard*. `--inject-pointer` takes the bundle path
and a surface coordinate, clicks there, and prints whatever the bundle prints; see *Input*. `--animated-scroll`
takes the bundle path, a surface coordinate and a wheel notch count, drives the whole glide one frame at a time
with the beat induced per frame, and prints whatever the bundle prints on each of them; see *Event-driven
Animated*. `--resize` takes the
bundle path, a width and a height, runs the bundle at the headless surface size and then resizes the surface to
them, so the bundle can print its boot constants and the `didUpdateDimensions` that follows; see *Dimensions and
TurboModules*. `--ime-debug` takes no
value, composes with every other `rnl_window` flag, and prints composition events; see *IME*.

When `cmake` and `ninja` are not on `PATH`, wrap the two CMake steps:

```bash
mise exec cmake@latest ninja@latest -- cmake --preset dev
mise exec cmake@latest ninja@latest -- cmake --build build/dev
```

Presets: `dev` (Debug), `release` (Release), `asan` (ASan + UBSan), `tsan` (TSan). The sanitizer presets also flip
Hermes' own `HERMES_ENABLE_*_SANITIZER` options, because Hermes disables its Boost.Context fibers under ASan and
cannot infer that from `CMAKE_CXX_FLAGS`. Hermes' automatic choice keeps the fibers under TSan, so `tsan` also sets
`HERMES_ALLOW_BOOST_CONTEXT=0`. Hermes compiles every `eval` and `Function` source on that fiber, and TSan is not
told about the stack switch. The fiber's frames unbalance the thread's shadow stack, and the next report or
allocation crashes inside TSan's `StackDepot` (#83, when `Intl` started building its constructors with `Function`).
Without the fiber, Hermes compiles on its `SerialExecutor` thread, which TSan understands. `CMAKE_EXPORT_COMPILE_COMMANDS`
is on in every preset, so clangd works from a fresh configure.

### Building and running rnl_window

```bash
node scripts/vendor-skia.ts
mise exec cmake@latest ninja@latest -- cmake --preset dev
mise exec cmake@latest ninja@latest -- cmake --build build/dev --target rnl_window
./build/dev/bin/rnl_window
```

Two options gate the drawing targets, both defaulting to `ON`:

- `RNL_ENABLE_SKIA` covers everything that draws. When Skia, freetype, fontconfig, libwebp or `pkg-config` is
  absent, configure prints `Skia is unavailable, missing: ...` and skips `rnl_scene_painter`, `rnl_window` and
  `hello_react --golden`. `hello_react` itself still builds and still runs bundles.
- `RNL_ENABLE_WINDOW` covers the Wayland host. [Core CMake](../packages/core/CMakeLists.txt) checks the Wayland
  client and scanner, xkbcommon, protocol XMLs, Vulkan loader and headers and the scene painter. Missing
  dependencies produce `rnl_window is disabled, missing: ...` and skip the target. The scanner generates
  bindings in `build/<preset>/packages/core/wayland-protocols`.

Use `-DRNL_ENABLE_WINDOW=OFF` to skip the window or `-DRNL_ENABLE_SKIA=OFF` to skip all drawing.

### Window test checklist

Run these under a real Hyprland session, from the repository root. The expected picture is a dark `#14161A`
background filling the window with one blue `#3366CC` rounded rectangle inset 64 px on every side.

1. `./build/dev/bin/rnl_window` opens a window titled `react-native-linux` at 800x600 with the picture above, and
   prints nothing.
2. Drag a corner to resize. The rectangle keeps its 64 px inset on all four sides at every size, with no stretching,
   no tearing, and no black band at the edge while dragging. Resize to a very small window and back.
3. Close the window with the compositor's close binding (`SUPER Q` on stock Omarchy). The process exits 0 —
   `echo $?` — and no `wl_display` protocol error is printed.
4. `Ctrl-C` in the terminal also terminates it. There is no signal handler, so this is a plain `SIGINT` kill and the
   compositor should not leave a stale window behind.
5. Move the window to another workspace, wait ten seconds, come back. It must still be alive and repainting. This is
   the frame-callback fallback: Hyprland stops sending frame callbacks off the active workspace, so without the poll
   timeout the process would be stuck in `poll` forever.
6. With the window on another workspace, close it from the compositor. It must still exit, on the same path.
7. `WAYLAND_DISPLAY= ./build/dev/bin/rnl_window` prints
   `[rnl-window] wl_display_connect failed; is WAYLAND_DISPLAY set?` and exits 1.
8. Optional, for a driver-independent check:
   `VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json ./build/dev/bin/rnl_window` renders the same
   picture through lavapipe. That is the driver the window goldens use; the raster golden rig renders offscreen on
   the CPU and never reaches one. See *Window goldens*.
9. `./build/dev/bin/rnl_window --fabric packages/core/test-bundles/fabric-view.js` opens the same window on the
   same dark background with one flat blue `#3366CC` rectangle, 120x80, its top-left corner at (24, 24) — the
   frame `hello_react --fabric` prints for `View #4`, drawn instead of dumped. The bundle's
   `fabric-view: committed surface 1` line goes to stdout as usual.
10. Resize that window. The rectangle keeps its size and its (24, 24) origin, because the bundle uses fixed sizes
    and a padded root; the point of the check is that the surface relayouts without crashing. Close it, and the
    process exits 0 — the surface is stopped and the JavaScript thread drained before anything is destroyed.
11. `./build/dev/bin/rnl_window --fabric` with no path prints
    `[rnl-window] --fabric requires a bundle path` and exits 1. A path that does not exist exits 1 through the
    same `[rnl-window]` handler.
12. `./build/dev/bin/hello_react --golden packages/core/test-bundles/fabric-view.js /tmp/fabric-view.png` writes
    that same picture as an 800x600 PNG without opening a window, without a Vulkan driver and with
    `WAYLAND_DISPLAY` unset. That is the golden-image rig; see *Golden images*.
13. `./build/dev/bin/rnl_window --fabric packages/core/test-bundles/damage.js` shows a blue tile, a green tile and
    a red tile, and one second later the green tile has moved down and right and turned amber while the red one is
    gone. **No stale rectangle is left behind at either old position**, which is what partial redraw gets wrong
    when it gets anything wrong; and both before and after that second, the window is idle and drawing nothing.
    Resize it while it is idle — the picture must come back intact, because a new swapchain full-damages every
    image. See *Damage tracking*.

14. `./build/dev/bin/rnl_window --fabric packages/core/test-bundles/text.js` shows the text golden's picture in a
    real window: a bold heading, a wrapping paragraph with coloured fragments, a one-line paragraph ending in an
    ellipsis, centred and right-aligned lines, a letter-spaced line and an underlined one. Resize it — the text
    must not reflow, because every element is absolutely positioned and fixed-width, which is what makes the
    picture comparable to the golden. Run
    `bun run --filter @react-native-linux/core vendor:fonts` first; without it the paragraphs are shaped with a
    system font and the window will not match the golden. See *Text*.

15. `./build/dev/bin/rnl_window --fabric packages/core/test-bundles/image.js` shows the image golden's picture in
    a real window: twelve tiles, five of them one `resizeMode` each. The point of running it in a window rather
    than headless is the **damage** path — the tiles appear a frame or two after the window opens, because the
    decodes finish after the first commit, and every one of them has to appear. A tile that stays empty panel
    until the window is resized means the decode-completion damage did not reach the frame thread. The
    `https://` tile at (182, 360) is expected to stay empty panel forever. See *Image*.

16. `./build/dev/bin/rnl_window --fabric packages/core/test-bundles/scroll.js` shows a 200x150 dark panel at
    (60, 60) with a red band at its top, and a blue marker rectangle at (60, 240) that must never change. Turn the
    wheel over the panel: the coloured rows move, they are cut cleanly at the panel's top and bottom edges, and
    **nothing paints outside the panel** — a row appearing beside or on the marker is a broken clip. Let the wheel
    go and the rows keep gliding and slow to a stop rather than halting with the notch. Turn it up past the top or
    down past the bottom and the content stops dead at the edge, with no bounce, which is the deferred rubber band.
    Two-finger scroll on a touchpad tracks the fingers one-to-one and flings when they lift. See *ScrollView*.

Not covered by this checklist, because it is not implemented yet: fractional scale, pointer and keyboard input,
`wp_presentation_feedback` timing, and any measurement of the frame budget. Composition has a checklist of its own,
because it needs an input method running; see *IME*.

## Damage tracking

ADR-0001 decision 2 asks for per-frame cost proportional to change rather than to scene size. This is issue #12,
and it is three pieces: the scene accounts for what changed, the renderer decides what a given swapchain image
still owes, and `paintScene` turns that into a clip. Nothing about the scene model changed to make room for it.

### What a mutation damages

The rule is uniform, and it is the whole of the accounting: **every mutation damages the extent of the affected
subtree as it was before the mutation and as it is after it.** A create has no before, a delete has no after, and
everything else has both. `createSurfaceRoot` is the one special case: it damages the whole surface, because a new
or resized surface has no relationship at all to the pixels that were there.

| Mutation | Damage |
| --- | --- |
| `Create` | The new extent. Fabric emits `Create` before `Insert`, so this measures the node where it stands, parentless — one redundant rectangle per created node, which the cap below absorbs. |
| `Insert` | The extent before the insert and after it, which is what makes a reparent damage both places. |
| `Remove` | The same pair. A removed node is not a deleted node: it becomes its own root and keeps painting at its own frame origin until the `Delete` arrives. |
| `Delete` | The old extent. |
| `Update` | The old and the new extent, which covers a move, a resize, a colour change, an opacity change and a transform change without distinguishing between them. |
| `createSurfaceRoot` | The whole root frame. |

A **subtree extent** is the union of the bounds of every primitive the subtree paints, where one primitive's bounds
are its absolute frame's four corners mapped through its absolute matrix and bounded, then intersected with every
`overflow: hidden` clip it inherited — each clip's own frame mapped through the clip's own matrix. Three
consequences are worth stating because they are the reason the rule stays this short:

- **Borders need no term.** React Native draws them inside the frame, so the frame already contains them.
- **A parent's transform, opacity or clip change damages its whole subtree**, because the extent is defined over
  the subtree rather than over the node. That is the correct answer and it is also the cheap one; per-descendant
  precision would cost an analysis nobody has asked for yet.
- **A primitive that its clips cut away entirely damages nothing**, and a subtree that paints nothing — a layout
  container with no background, an `opacity: 0` subtree — has no extent and damages nothing.

The extent is computed by running the ordinary snapshot walk over that one subtree, seeded with the paint state its
ancestors produce. There is no second implementation of frame composition, transform composition or clip
inheritance for damage to get subtly wrong; that is the point.

A node whose parent chain is broken — an insert under a tag that was never created — is measured as if it were a
root. Nothing paints it, so the damage is a region that did not need repainting. A superset is safe; the inverse
is not.

### Skipping what a clip hides

A scroll step costs what the viewport shows, not what the list holds (#884). Each node caches one rectangle per child,
`SceneNode::childExtents`: everything that child's subtree can paint or be pressed in, relative to the node's content
origin. It covers shadows, transforms, children outside their parent and an upper estimate of the ink a paragraph
draws outside its frame (`textExtent`). A node that clips its children contributes only its own box and shadow.

Three walks skip a child whose rectangle misses the clips it inherits, or the point being pressed: the damage walk,
`findNodeAtPoint`, and the snapshot `takeFrame` hands the window. `snapshotScene` stays complete, for automation, for
the goldens and as the reference the skipping is tested against: every golden of one settled scene paints both and
fails if one pixel differs.

`damageSubtree` empties the arrays of a node's ancestors, and every write to the scene goes through it, an animated
transform without a commit included. The node's own array stays, because a scroll offset moves the content origin the
array is relative to. The next walk rebuilds what is missing.

The painter keeps 512 laid-out paragraphs. When all of them are taken, it drops the ones the previous frame did not
draw, so a long scroll keeps laying out only the rows that enter. A screen that shows more than 512 paragraphs still
lays the rest out every frame.

What stays proportional to the number of rows is one rectangle test per row and walk, one rebuild of the array in the
frame after a row changed, and `sortedRootTags`.

### The merge policy

Damage is a list of absolute-space rectangles, capped at **eight**. The ninth rectangle collapses the entire list
into its bounding rectangle, and accumulation continues from there. Rectangles are never merged pairwise and
overlapping rectangles are kept: an overlap costs the intersection being painted twice, and a merge heuristic costs
code that would need its own tests. A mutation batch large enough to blow the cap is a batch whose bounding
rectangle is most of the surface anyway.

`mergeDamage` applies the same policy when one damage list is folded into another, which is what the renderer does
per swapchain image.

### Swapchain images are not one buffer

`vkAcquireNextImageKHR` returns whichever image is free. The pixels already in it are **not** last frame's — they
are from the last frame that used *that* image, two or three frames ago. Clipping to the damage since the previous
frame would leave every image carrying the changes it personally missed.

`SkiaVulkanRenderer` therefore keeps **one damage list per swapchain image**, adds every frame's damage to all of
them, hands the acquired image its own accumulated list, and clears that list once the image is painted. That is
the buffer-age approach — the region an image owes is everything that changed since it was last drawn — without
needing `VK_EXT_swapchain_maintenance1`'s age query, because we know when we drew each image. The alternative,
falling back to a full redraw whenever the acquired image is not the most recent one, was rejected: with three
images it would make two frames out of three full redraws, which is most of the win.

Two properties fall out of it rather than being special-cased:

- **A new swapchain is a full repaint.** `createBackbuffers` seeds every list with the whole surface, so startup
  and every resize repaint everything, for every image, before any partial redraw happens.
- **An idle frame uses no Vulkan.** An empty list means that image was painted after the last change, so the picture
  on screen is current. `drawFrame` then acquires, submits and presents nothing. `WaylandWindow::commitWithoutBuffer`
  only asks for the next `wl_surface.frame` and commits, and the compositor keeps showing the last buffer. It does
  neither while the last frame's callback is outstanding, because a commit would discard that frame's feedback. That
  keeps `requestAnimationFrame` at the display rate while nothing changes. The other images keep what they owe and
  take it when they are next presented. Before, an idle frame acquired and presented an unchanged image with a
  submission that had no fence, so the renderer destroyed acquire semaphores that were still in use (#985).

  A pending `--screenshot` capture is the one thing that overrides the idle path: the frame is painted even when
  every image is current, so the readback is ordered after real submitted work. See *Window goldens*.

Not done, and deferred to the perf issue #20: `wl_surface.damage_buffer` and `VK_KHR_incremental_present`. Both
tell the *compositor* which part of the surface changed, so it can composite less. Everything above only stops
*us* from drawing; the compositor still treats every commit as a full-surface update. They are additive to this
design — the per-image list is already exactly the rectangle set both APIs want — and neither is a correctness
requirement.

### Where the clip happens

`paintScene` takes the damage and, when it is non-empty, clips to the union of its rectangles before it clears.
Each rectangle is rounded out to whole pixels and outset by one, and the clip is not anti-aliased: a partially
covered clip edge would blend new drawing into whatever the previous frame left there, and a partial pixel is
exactly what a full repaint would not produce. `SkCanvas::clear` is `SkBlendMode::kSrc` and respects the clip, so
the damaged region is replaced rather than blended and everything outside it is left byte-for-byte as it was.

An empty damage list means no clip at all — the full repaint the golden rig and the first frame of a surface want.

Primitives outside the damage are still submitted to Skia and clipped there rather than culled in our loop.
Culling them is a CPU-side saving that belongs with the rest of the frame-time work in #20; the correctness
argument does not need it.

## View props fidelity

ADR-0001's paint-model ownership means React Native's `<View>` styling semantics are implemented on the canvas
rather than negotiated with a widget toolkit. This is what issue #13 implemented, and what it deliberately did not.

`RetainedScene` reads the props and does all the composition; `ScenePainter` only issues Skia calls. That split is
not stylistic: `RetainedScene.cpp` is inside the 100% line-and-branch coverage gate and `ScenePainter.cpp` is not,
so every number that can be wrong is computed where a unit test can see it.

| Prop | How it is implemented |
| --- | --- |
| `backgroundColor` | Filled as the outer rounded rect. Skipped when `isColorMeaningful` is false, as before. |
| `opacity` | Multiplied down the tree during the snapshot walk and folded into the alpha channel of every colour the node emits. |
| `borderRadius` and the per-corner props | `BaseViewProps::resolveBorderMetrics` — the same call iOS and Android make — cascades the corners, resolves percentages against the frame, and applies the CSS corner-overlap clamp. `roundedBorderBox` turns the result into the one `SceneRoundedBox` below, and the painter turns that into an `SkRRect` with per-corner x/y radii. |
| `borderWidth` and the per-side props | Read from the Yoga style through `resolveBorderMetrics`, then promoted to at least one device pixel by `visibleBorderWidth`, drawn **inside** the frame as the ring between the border box and the content box `roundedContentBox` leaves inside it (`drawDRRect`). |
| `borderColor` and the per-side props | One `drawDRRect` when the four colours are equal; otherwise one mitred wedge clip per side, overlapping its neighbours by one point, so each side keeps its own colour, each corner is split on the diagonal and no background survives between two sides. |
| `overflow: hidden` | `childPaintState` pushes the node's rounded padding box onto the clip stack for descendant paint and hit tests. The node's own hit region uses the rounded border box. ScrollView's viewport clip uses its rounded border box. |
| `transform` | `BaseViewProps::resolveTransform` resolves the operation list and folds in `transformOrigin`; the scene applies it about the centre of the absolute frame, composes it with every ancestor transform, and reduces the 4x4 to a 2D affine the painter hands to `SkMatrix`. |
| `zIndex` | Nothing to implement. Fabric sets `ShadowNode::orderIndex_` from `zIndex` in `ConcreteViewShadowNode` and stable-sorts siblings by it in `sliceChildShadowNodeViewPairs` before diffing, so mount order — which is the scene's child order and therefore paint order — is already `zIndex` order. |

### One rounded box (#99)

Every consumer of a node's shape derives from one value. `RetainedScene.h` declares it:

```text
SceneRoundedBox roundedBorderBox(frame, radii)          the node's own rounded border box
SceneRoundedBox roundedContentBox(borderBox, widths)    the box a ring of those widths leaves inside it
bool            roundedBoxContainsPoint(box, point)     the containment every hit test asks
```

There are six consumers and none of them computes a rounded rect of its own:

| Consumer | Where | Which box |
| --- | --- | --- |
| background fill | `ScenePainter::paintPrimitive` | `roundedBorderBox` |
| gradient layers | `ScenePainter::paintBackgroundImages` | the same value, passed in |
| `<Image>` content clip | `ScenePainter::paintImage` | the same value, passed in |
| border ring | `ScenePainter::paintBorder` | `roundedBorderBox` and `roundedContentBox` of it |
| focus ring | `ScenePainter::paintFocusRing` | `roundedContentBox` of it, inset by half the stroke |
| `overflow: hidden` clip | `childPaintState`, consumed by `ScenePainter::paintScene` and `coversNode` | `roundedContentBox` of the clipping view |
| hit region | `RetainedScene::coversPrimitive` | `roundedBorderBox` of the primitive |

The type carries `facebook::react::Rect` and `BorderRadii` and no Skia type, because the hit test is one of those
consumers and `RetainedScene.cpp` links no Skia. `roundedBoxContainsPoint` tests the bounds and then each corner's
ellipse, scaled by `(horizontal * vertical)^2` so there is no division and a zero radius needs no case of its own.

The consequence that is a behaviour change: **a press outside a rounded corner's arc misses.** Upstream's
shadow-tree hit test presses the bounding rectangle; see *Hit-testing under animation* for why this one does not.

### Dashed and dotted borders (#101)

A dashed ring is **one stroke down the middle of the band**, with `SkDashPathEffect` on it, rather than four
dashed sides. That is the whole reason it looks right: the dash phase runs continuously around the corner arcs,
where a hand-rolled per-side implementation restarts it four times and produces the corners
[core#32918](https://github.com/facebook/react-native/issues/32918) has been open about since 2022. `drawDRRect`
cannot do it — it fills the difference between two rounded rects and has no path to dash along — so this is the
one place the ring is a stroke instead of a fill.

- The pattern is in **multiples of the border width**, not absolute points: a dash is three widths on and two
  off, and a dot is a zero-length on-interval under a round cap. A four-point dashed border and a one-point one
  are then the same border at two sizes, which is what an author means by `dashed`.
- **Per-side colours still work**, through the same wedge clips the solid ring uses. Each side is a clipped
  portion of the *same* stroked path, so a four-colour dashed ring keeps one phase rather than four.
- **Four different widths fall back to solid.** A stroke has one width, and a ring with four is four strokes that
  no dash phase can be continuous across. That is the deviation, and it is this narrow: uniform width, any
  radius, any colours, dashes.
- **The background is untouched by any of it.** The fill is painted before the ring and the ring is a stroke over
  it, so [core#42289](https://github.com/facebook/react-native/issues/42289) and
  [core#45368](https://github.com/facebook/react-native/issues/45368) — a dashed or dotted border taking the
  background down with it — cannot happen here. `NoBorderStyleAtAnyWidthChangesWhatIsPaintedBehindTheRing` asserts
  the whole table: three styles by three widths by an opaque and a translucent background.

The picture is the sixth row of `border-matrix.png`, which is why that golden is 700 points tall rather than 600.

### Border painting (#100)

- **Per-side colours are mitred wedge clips over one `drawDRRect`**, not four filled trapezoids. The ring is
  where two rounded rects differ and Skia has that primitive; building each side as a path would re-derive the
  outer arc, the inner arc and the CSS inner-radius rule by hand, next to a `SceneRoundedBox` that already
  carries all three. Four equal colours skip the clips entirely and draw the whole ring at once.
- **The wedges overlap by one point.** Two anti-aliased wedges that merely abut leave the diagonal half covered
  by each, and compositing them one after the other leaves a quarter of the background showing — the seam
  [core#33950](https://github.com/facebook/react-native/issues/33950) reports and this renderer had. Overlapping
  them means the later side is drawn at full coverage over the earlier one, so a mitre is a colour boundary
  rather than a gap. The cost is that the diagonal is displaced by up to one point toward whichever side is
  painted later; the order is top, right, bottom, left, so each corner is won by a different side. The
  overlap is why `view-props.png` was regenerated with this change: 144 of its 480,000 pixels differ, all of them
  on the four mitre diagonals of its per-side-widths tile, where the background used to show through.
- **A sub-pixel width is promoted to one device pixel** by `visibleBorderWidth`, against
  `LayoutMetrics::pointScaleFactor`, which is what `StyleSheet.hairlineWidth` needs and what
  [core#58054](https://github.com/facebook/react-native/issues/58054) reports missing. A width of exactly zero
  stays zero: "no border" is not a thin one. The promotion is in the scene rather than the painter so the ring,
  the content box it leaves behind and the coverage gate all read the same number.
- **A transparent side removes only itself.** Each side is drawn independently, so the
  [core#34722](https://github.com/facebook/react-native/issues/34722) failure — one transparent side erasing all
  four — cannot happen here.
- **A translucent ring composites against what is under it.** The ring is drawn straight onto the canvas with no
  intervening layer, which is [core#39286](https://github.com/facebook/react-native/issues/39286), and a radius
  changes nothing about that, which is
  [core#49606](https://github.com/facebook/react-native/issues/49606).

**Group opacity (#105).** A translucent node composites itself and its subtree as one layer, as React Native
does: the snapshot marks the first primitive the subtree paints with `opensLayers` (the alpha, outermost first) and
the last with `closesLayers`, and `paintScene` wraps them in `saveLayerAlphaf`. That node's opacity is then left
out of every colour beneath it, text included, so overlapping descendants no longer blend against each other.
A translucent leaf is a layer too, because it paints overlapping operations of its own (background, border,
shadow, text, focus ring) that per-primitive alpha would blend into each other; a node at `opacity: 0` is dropped
primitive by primitive. `view-props.png`'s nested-opacity box is the golden that changed:
`0.5·background + 0.25·red + 0.25·white` rather than per-primitive alpha's `0.375 + 0.375 + 0.25`.

A layer is as large as what the subtree paints, not as large as the window (#1080): the extent the culling walk uses,
which counts shadows, glyphs and children outside the frame, cut by the clips the node inherits. The damage cuts it
further, because `saveLayer` intersects its bounds with the canvas clip. Only a layer that holds a backdrop still
covers the whole clip, because its blur reads pixels from outside the subtree. The pixels do not change, except that
Skia rounds the antialiased edge of a rotated clip a few levels differently when the layer does not hold all of it.

What a layer per translucent node costs, measured rather than assumed (#105). `translucent-depth.json` nests
sixteen views at opacity 0.95, each beside a translucent bordered leaf, which is 32 layers. A natively animated box
at the bottom is enclosed by the sixteen nested ones, which therefore re-composite every frame; the sixteen leaves
are repainted wherever its damage reaches them.

| tree (lavapipe, Debug) | paint recording p50 / p95 | frame-time p95 | first frame |
| --- | --- | --- | --- |
| 32 opacity layers | 0.22 / 0.34 ms | 16.07–16.29 ms | 41–55 ms |
| the same tree, opaque | 0.11–0.15 / 0.18–0.19 ms | 16.40–16.58 ms | 24–32 ms |

The layers add about a tenth of a millisecond per frame and no measurable frame time. Limiting layers to subtrees
whose descendants actually overlap would buy nothing a frame can show, so it is not done. The one cost the layers
do have is warm-up. On CI the first three painted frames took 113, 40 and 34 ms while the layers were first set
up, against a steady p95 of 16.58 ms. The scenario therefore gates on p95 and sets no `maxHangs`, because a hang
cap here would only measure warm-up. The scenario holds the 17.5 ms p95
budget so that a regression in layer cost has somewhere to fail.

Known deviations from iOS and Android, all deliberate:

- **`borderStyle` draws, and a ring with four different widths is the one case that does not** (#101). See
  *Dashed and dotted borders* below.
- **`borderCurve` is ignored.** Corners are always circular, never iOS' `continuous` squircle.
- **An unset `borderColor` draws nothing, and cannot be told from a transparent one.** Upstream's own cxx
  `HostPlatformColor` is `using Color = int32_t` with `UndefinedColor = 0`, and `transparent` processes to
  `rgba(0, 0, 0, 0)`, which is also 0. Unset and transparent are therefore the same value in the type
  `resolveBorderMetrics` returns, so falling back to black for the unset case — which is what iOS and Android
  both do — would black out every explicitly transparent edge instead. That is
  [core#34722](https://github.com/facebook/react-native/issues/34722) turned inside out, and the literal reading
  is taken instead: a border with no colour draws nothing. Distinguishing the two needs a change to upstream's
  colour type, not to this renderer.
- **Transforms are 2D only.** The 4x4 is reduced to its affine part, and `backfaceVisibility` is not honoured. For a
  flat view the reduction is exact for `rotateX` and `rotateY` without `perspective`: the dropped depth column only
  ever multiplies a zero. With `perspective`, the dropped divide is the whole error. On a 100x50 frame turned 30
  degrees about Y, a corner lands 1.28 pixels from where the projection puts it at `perspective: 1000`, and 7.14
  pixels at `perspective: 200` (`TransformOriginTest`). `transform-origin.png` shows what the second case paints.
  `transformOrigin` itself is exact for what reaches C++: the lengths and percentages upstream's JavaScript
  `processTransformOrigin` turns keywords into pivot as CSS says they should, and a `matrix` operation paints
  exactly as the operation list it spells (#104). The keyword spelling itself is upstream's JavaScript, not tested
  here.

The proof is `packages/core/tests/BorderGeometryTest.cpp`, inside the 100% gate — the content-box arithmetic, the
corner containment, the hairline promotion, and the identity between what the hit test answers and what
`roundedBorderBox` says was painted, sampled over a grid — plus the goldens `rounded-box.png`,
`border-matrix.png` and `overflow-border.png`; see *Golden images*. The third layer is the `rounded-press.json`
e2e scenario, which presses a real card through a compositor's `wl_pointer` and watches the hit flip at the arc;
see *The scenarios*.

Not implemented at all, and owned elsewhere: `elevation`, `filter`, `mixBlendMode` and `isolation`, and
`outline*`. Each needs its own issue under M1; none of them is a variation on what is here.
`experimental_backgroundImage` gradients and `boxShadow` with the legacy `shadow*` quartet were on that list and
are now implemented; see *Gradients* and *Shadows* below.

### Web-prop aliases (#259)

The W3C "web props" — `role`, `aria-*`, `tabIndex`, `id`, and the CSS logical-property style aliases — resolve in
two different places, and only one of them is this repository's to test. `role` and `accessibilityRole` are both
read by the vendored `AccessibilityProps` constructor and folded into one `accessibilityTraits` bitmask through
the same `fromRawValue(RawValue, AccessibilityTraits&)` call regardless of which raw key produced the string, so
setting either alone produces the same traits, and setting both resolves `role` first — upstream's own
`precedentRoleValue` picks `role` over `accessibilityRole` when both are present. The CSS logical-property style
aliases (`inset`, `insetInline*`, `insetBlock*`, `start`/`end`, `marginInline*`, `marginBlock*`,
`paddingInline*`, `paddingBlock*`, `gap`) are not separate fields at all: `YogaStylableProps::setProp` writes
each one straight into the same `yoga::Style` edge or gutter its physical name would, and Yoga's own
`Style::computeLeftEdge`/`computeTopEdge`/`computeRightEdge`/`computeBottomEdge` resolve the edge at layout time
with a fixed precedence — the direction-aware `start`/`end` first, then the physical edge, then the logical
`*Inline`/`*Block` shorthand, then the four-edge shorthand — shared verbatim by margin, padding and position.
Both are proved by `WebPropAliasTest.cpp`: the accessibility pair by parsing props through `ViewComponentDescriptor`
with no commit, the style pairs by committing a real tree through `ShadowTree` and comparing the laid-out frame,
including the precedence cascade with two conflicting values in the same commit.

`aria-*`, `tabIndex` and `id`→`nativeID` are not tested here because they are not resolved here: that mapping is
upstream's own `View.js`/`processAriaProps`, JavaScript this repository neither vendors nor overrides — there is
no `Libraries/` tree under `third_party/react-native`, only the C++ `ReactCommon` renderer. A `RawProps` object
built directly, as every fixture in this suite does, is already past that resolution; testing it here would prove
nothing about this platform and there is no fork of it to have silently diverged. `role`/`accessibilityRole` and
the CSS logical properties are different only because Yoga and `AccessibilityProps` do the resolving in vendored
C++ this platform links directly.

The ledger (`docs/prop-coverage.json`) gains no new rows for this issue: its enumeration
(`scripts/prop-coverage/enumerate-props.ts`) reads only `BaseViewProps.h`, Linux's `HostPlatformViewProps.h` and
`ViewProps.h` for `View`, and the alias fields above live in `AccessibilityProps.h` and `YogaStylableProps.h` —
base classes in different headers the enumerator does not scan. Adding entries for them without also teaching the
enumerator about those headers would be flagged as stale by `prop-coverage:check`; that enumerator lives in
`scripts/`, outside this issue's lane.

## Gradients

`experimental_backgroundImage` — CSS `linear-gradient()` and `radial-gradient()` as a `<View>` background. This is
issue #34, and almost all of it is upstream's: React Native already parses the prop into
`std::vector<facebook::react::BackgroundImage>`, a `std::variant<LinearGradient, RadialGradient>`, on
`BaseViewProps::backgroundImage`. Nothing in this repository re-models those types.

### The pipeline, end to end

```text
experimental_backgroundImage           a CSS string, or the list processBackgroundImage produces
  → BackgroundImagePropsConversions    upstream: LinearGradient / RadialGradient with ColorStop lists
  → RetainedScene::writeNode           copied onto SceneNode::backgroundImage, unresolved
  → SceneSnapshot                      ScenePrimitive::backgroundImage + backgroundImageOpacity
  → makeGradientShader                 src/GradientShader.cpp: the CSS geometry, one SkShader per layer
  → ScenePainter::paintBackgroundImages  filled into the same rounded border box the solid colour uses
```

The stops are **not** resolved in the scene, which is the one place this feature departs from the rule that
`RetainedScene` composes everything and `ScenePainter` only issues Skia calls. Resolving them needs the CSS
gradient line, and the gradient line needs the box being filled — so the arithmetic would have to be redone in the
painter anyway. Opacity is the visible consequence: every other colour a snapshot carries has the inherited
opacity multiplied into its alpha, and a gradient cannot, because it has an unbounded number of colours. It
travels as `ScenePrimitive::backgroundImageOpacity` and becomes the paint alpha, exactly as an untinted `<Image>`
already does.

A node whose only visible content is a gradient is painted and damaged like any other: `isPrimitiveVisible` counts
a non-empty layer list, so a `<View>` with no `backgroundColor` and no border still emits a primitive, and the
damage rules need no term of their own because a gradient is painted inside the frame.

### Paint order

CSS paints the **first** background image nearest the viewer, so the last entry in the list is bottom-most. The
painter therefore walks `ScenePrimitive::backgroundImage` back to front, which is what React Native's own Android
`BackgroundImageDrawable::draw` does — "iterate in reverse to match CSS spec i.e first background image appears
closer to user". A solid `backgroundColor` stays underneath all of them, and an `<Image>`'s pixels stay above.

### The formulas

All of them are ports of React Native's Android implementation
(`com.facebook.react.uimanager.style.{LinearGradient,RadialGradient,ColorStopUtils}`), which is itself a port of
Blink's `css_gradient_value.cc`. Porting rather than inventing is the point: a gradient that differs from Android
by a few degrees is a bug nobody can see until a designer notices.

- **Colour-stop fix-up** (`fixedColorStops`) is the CSS algorithm from
  [css-images-4](https://drafts.csswg.org/css-images-4/#coloring-gradient-line): an unpositioned first stop sits at
  0 and an unpositioned last stop at 1; a percentage is a fraction of the gradient line and a length is `px /
  gradient-line-length`; a position never moves backwards past the largest one before it; each run of unpositioned
  stops is spread evenly between the positioned stops around it. `ProcessedColorStop` is upstream's own struct.
- **Linear direction.** An angle arrives as a `Float` in CSS degrees — `to right` and the other three axis
  keywords are already turned into 0/90/180/270 by the JavaScript side. The four *corner* keywords arrive as
  `GradientKeyword` and become `atan(width / height)` offsets from the nearest axis, so the line is perpendicular
  to the box's other diagonal.
- **Linear gradient line.** Centred on the box, at that angle, ending where the perpendicular through the corner
  the angle points at crosses it. The four axis-aligned angles are returned directly, because the perpendicular
  slope is infinite there.
- **Radial position.** `left`/`top` resolve against width/height through upstream's `ValueUnit::resolve`;
  `right`/`bottom` resolve the same way and are subtracted from the box; an unset axis is the centre.
- **Radial size.** `closest-side`/`farthest-side` are the distances to the nearest or farthest edge on each axis,
  collapsed to one radius for a circle. `closest-corner`/`farthest-corner` take the ellipse through that corner
  with the aspect ratio of the same-named side-sized ellipse, per
  [css-images-3](https://www.w3.org/TR/css-images-3/#typedef-radial-size). Explicit lengths resolve directly.
- **Ellipses** are `SkShaders::RadialGradient` of the horizontal radius with a local matrix scaling y by
  `ry / rx` about the centre — one matrix rather than a second shader type, again matching Android.

### Shadows (#67)

`boxShadow` and the legacy iOS quartet — `shadowColor`, `shadowOffset`, `shadowOpacity`, `shadowRadius` — are
one drawing. `resolveShadows` in `RetainedScene.cpp` turns both into a list of `SceneShadow` in paint order: the
`boxShadow` entries first, as authored, then the quartet as one more outset shadow when it says anything at all.
The painter only ever sees the list.

- **The quartet maps onto `boxShadow` with the radius doubled.** iOS' `shadowRadius` is the Gaussian sigma;
  CSS' blur radius is the full blur width, two sigmas
  ([css-backgrounds-3](https://www.w3.org/TR/css-backgrounds-3/#shadow-blur)). `kSigmasPerBlurRadius` is that
  factor, and `shadowOpacity` is multiplied into the colour's alpha, so a design specified for iOS casts the same
  shadow here. A quartet whose `shadowOpacity` is at its default of zero, or whose colour is not meaningful,
  casts nothing — the same as iOS, and the reason a `<View>` with a stray `shadowColor` does not grow a halo.
- **Sigma is half the blur radius on the way back out.** `toBlur` is `SkMaskFilter::MakeBlur(kNormal, blur / 2)`,
  and no filter at all for a blur of zero, so a sharp shadow is a plain rounded rect rather than a blur with a
  degenerate sigma. Android's `CSSBackgroundDrawable` and the iOS `RCTBoxShadow` layer make the same choice.
- **The list is drawn back to front.** CSS paints the first shadow written on top of the ones after it, so both
  passes iterate the list in reverse — and because the legacy quartet is appended after the `boxShadow` entries,
  it lands underneath them, which is the order a component that sets both wants.
- **Outset shadows are painted before the fill, under a difference clip.** The canvas clips out the node's own
  rounded border box (`SkClipOp::kDifference`) and draws each shadow as the border box outset by
  `spreadDistance` and translated by the offset (`spreadAndOffset`). The clip is what keeps a translucent shadow
  from darkening the node's own background where the blur reaches back under it — CSS says the shadow is not
  drawn inside the border box, and a translucent background makes the difference visible.
- **Inset shadows are an even-odd ring drawn after the background image.** The clip is the border box; the path
  is a rect `kInsetShadowMargin` points larger on every side with the border box, spread inwards and offset,
  as its hole, filled even-odd so only the band between them takes the blur. The margin only has to exceed the
  widest blur a shadow can spread into the box, so it is a constant rather than a computation. Inset shadows sit
  above the background and below the border, which is the CSS stacking order.
- **The shadow damages where it reaches, which is further than its blur radius.** `shadowExtent` grows a
  primitive's frame by `spreadDistance + 1.5 * blurRadius` on every side, and by the offset on the two sides the
  shadow moves towards, over every outset shadow it carries; inset shadows add nothing. The one-and-a-half is the
  painter's own arithmetic read back: sigma is half the blur radius, and Skia's blur support is three sigmas
  (`SkBlurEngine` sizes its kernel at `ceil(3 * sigma)`), so pixels appear up to one and a half radii out and
  damage that stopped at the radius would leave the outermost of them stale. `primitiveDamageBounds` maps that grown rect through the node's
  matrix, so a shadowed card that moves repaints the strip its shadow vacated — the damage golden would show a
  ghost otherwise, and `ShadowDamageTest` asserts the extent rather than the picture.
- **`elevation`** is Android's shorthand for a material shadow, and the shared `ViewProps` does not carry it —
  `react/renderer/components/view/ViewProps.h` has no such field; Android reads it from the raw props on its own
  side — so there is nothing to map. It stays on the *not implemented* list above.

Three layers, as everywhere. `ShadowTest.cpp` covers the resolution (paint order, the quartet's doubling and
opacity, the two ways a quartet casts nothing, inherited opacity folding into the colour) and the extent (no
shadow, one shadow, an offset larger than the reach never pulling the extent inside the box, several shadows
reaching as far as the furthest on each side, inset reaching nowhere) — and the damage of a shadow *appearing*
and *going away*, each read after the mount's own full-surface damage has been drained, because that damage
would otherwise cover the extent whether or not `primitiveDamageBounds` knew about shadows; `shadow.png` is the golden of
`shadow.js`, one tile for each way a shadow interacts with the node: outset, inset, two in paint order,
per-corner radii, under an `overflow: hidden` ancestor, on a rotated node, the legacy quartet, and spread with no
blur. The e2e layer is not a separate scenario: a shadow neither receives input nor emits an event, and the
window golden of the same fixture would only re-prove the raster one.

Two things the tiles are there to catch, because both were wrong once during the work. The clipped tile's shadow
is cut where the *ancestor* cuts and nowhere else — a shadow clipped by its own node's box is the difference-clip
mistake in the other direction. The rotated tile's shadow rotates with the box: the shadow is drawn in the node's
matrix, not offset in screen space after the fact.

### Shadow composition (#102)

A shadow is the only View feature that paints outside its node's box, so where it sits in the composition order is
a decision rather than something inherited. The order is one sentence, and every layer below is a way of reading
it back:

**The shadow outline is the node's resolved rounded border box — the same `SceneRoundedBox` the fill, the ring and
the `overflow: hidden` clip come from — spread and offset and blurred in the node's own local space; then the
ancestor transform stack and the ancestor clip stack are applied to that drawing exactly as they are applied to
the node's own paint.**

Four consequences fall out of it, and each is where an upstream bug was:

- **A shadow scales and rotates with its node**, because it is drawn under the node's own matrix rather than
  composited afterwards. `paintScene` sets the canvas matrix once per primitive and `paintPrimitive` calls
  `paintOutsetShadows` first, so `offsetX`, `offsetY`, `blurRadius` and `spreadDistance` are all in pre-transform
  points — which is what iOS does, and what [core#50775](https://github.com/facebook/react-native/issues/50775)
  and [core#34320](https://github.com/facebook/react-native/issues/34320) report missing. The damage side agrees
  by construction: `primitiveDamageBounds` grows the frame by `shadowExtent` and *then* maps it through the
  matrix, so a node at `scale: 2` damages twice the shadow reach.
- **An ancestor's `overflow: hidden` cuts the shadow.** The ancestor clips are already on the canvas when
  `paintPrimitive` runs, each under its own matrix, so a shadow that reaches past a clipping ancestor is cut where
  the ancestor cuts. `primitiveDamageBounds` intersects the mapped extent with the same clips.
- **A node's own `overflow: hidden` does not cut its own outset shadow.** `visitNode` pushes a clipping node's box
  onto its *children's* clip stack and never onto its own primitive's, so the clip bounds descendants and leaves
  the node's outer shadow whole. An inset shadow is the opposite and needs nothing extra: `paintInsetShadows`
  intersects with the node's own border box, so it is bounded by the box whether or not the node clips.
- **A shadow is never a target.** `coversPrimitive` tests `roundedBorderBox(primitive.frame, ...)` and never
  `shadowExtent`, so a press in the blur falls through to whatever is behind it.

Three layers prove it. `shadow-composition.png`, from `shadow-composition.js`, is the matrix itself: eighteen
tiles on an 800x700 surface, {no transform, `scale: 1.5`, `rotate: 20deg`} across the columns and {no clip, self
clip, ancestor clip} x {outset, inset} down the rows. Each tile is a rounded card near the bottom-right corner of
a panel, so an outset shadow reaches past the panel and a panel that clips has somewhere to cut, and each card
holds a stripe wider than itself, so a card that is clipping says so in the picture and not only in its shadow —
the self-clipped rows are the ones whose stripe is cut short and whose shadow still reaches past the panel. `ShadowTest.cpp` holds the arithmetic: a scaled
node's damage is the extent grown before the matrix rather than after it, a repaint that changes only the
background colour still damages the whole reach — which is
[core#47920](https://github.com/facebook/react-native/issues/47920) — and a point inside the shadow extent but
outside the box hits the surface rather than the card. `packages/core/e2e/shadow-flicker.json` types five
characters into the shadowed `<TextInput>` of `shadow-input.js`: five damage cycles in a row, the trace asserting
each edit arrived and the screenshot asserting the shadow is still there at the end. That screenshot golden is
blessed from a CI artifact, because cage sizes the surface to its own output.

Item 4 of issue #102 — that a layer promotion introduced for a shadow, a filter or a `mixBlendMode` never changes
what descendants paint, [core#54612](https://github.com/facebook/react-native/issues/54612) — **is not applicable
yet**. Nothing in this renderer promotes a layer: `paintPrimitive` issues `drawRRect` and `drawPath` straight onto
the canvas and there is no `saveLayer` anywhere in `ScenePainter.cpp`, so there is no promotion whose paint could
leak down the tree. The decision table that item asks for arrives with the first feature that needs a layer, which
is `filter` and `mixBlendMode`; **#68** owns it, and it is deferred there rather than written here against a
`saveLayer` that does not exist.

### An unresolvable fontFamily says so (#70)

The default font manager is **fontconfig**, and fontconfig substitutes rather than failing. So a `fontFamily`
nobody registered does not fail to resolve — it resolves to whatever the system had, and the text draws in the
wrong face with no error anywhere. That is react-native-windows
[#16308](https://github.com/microsoft/react-native-windows/issues/16308) exactly: a registered icon font that
renders blank glyphs, reported as "silent failure in the DWrite font path".

Asking whether a name resolved is therefore the wrong question, because every name resolves. The right one is
whether the face that came back **is the family that was asked for**, and `toFontFamilies` compares the resolved
typeface's own family name to the request:

```text
[text] fontFamily "Totally Missing Icons" is not registered; drawing "Liberation Sans" instead
```

Three properties of that line, each deliberate:

- **The text still draws.** Falling back is the right behaviour and refusing to draw would be worse; what was
  missing is the sentence, not the glyphs.
- **It names the substitute**, because "not registered" alone does not tell an author whether the asset is missing
  or the name is misspelled, and the face that was used does.
- **Once per family name, not once per paragraph or per frame.** A missing family is missing on every frame, and a
  line per frame is a line nobody reads.

The CSS generic families — `serif`, `sans-serif`, `monospace`, `cursive`, `fantasy` — are exempt, because
resolving `monospace` to a real monospace face is the point of asking for it rather than a failure to find it.

**#70 item 3, the bold/italic slice.** `scripts/vendor-fonts.ts` now pins three static Noto Sans faces —
Regular, Bold and Italic, see *Font strategy, and why goldens need it* below — which raised a question the
original diagnostic did not answer: does `matchFamilyStyle("Noto Sans", SkFontStyle::Bold())` actually return
`NotoSans-Bold.ttf`, or does it nearest-match to whichever face is closest and let Skia synthesize a faux-bold
from it? A synthesized face still draws something, so nothing above would notice. `bundledFontFamilyResolvesPinnedBoldFile`
and `bundledFontFamilyResolvesPinnedItalicFile` in `TextPipeline.cpp` are the #314-pattern answer: each asks
`matchFamilyStyle` for `SkFontStyle::Bold()`/`Italic()` and checks the *resolved face's own style* — weight 700
for bold, slant 1 for italic — through `resolvedStyleMatchesExactly` in `PinnedFontFamilies.cpp`, the same
pure, Skia-free comparison the regular face's own check (`bundledFontFamilyResolvesPinnedFile`) already used.
`checkPinnedFontFamiliesResolve` now aborts on either one failing, exactly as it already did for the regular
face and the emoji face. Measured against the real,
vendored files, both resolve correctly: `test-bundles/text-style-matrix.js`'s `fontWeight`/`fontStyle` row draws
Regular, Bold, Italic and Bold+Italic side by side against `goldens/text-style-matrix.png`, and the visible
difference in letterforms (not just weight) between the bold and the regular runs is the proof the face changed,
not just its weight flag.

**Item 1, the application's own fonts**, follows the owner's decision: they live in an `assets/fonts` directory
beside the JavaScript bundle, React Native's usual convention.

- `ReactHost::loadScript` checks for that directory beside its source. When it exists, `registerApplicationFonts`
  (`TextGeometry.h`) makes it the `FontCollection`'s dynamic font manager, which Skia consults ahead of the
  vendored faces and fontconfig, so an app's `fontFamily` resolves to its own file.
- A source that is a URL, such as a Metro dev server, has no such directory and registers nothing.
- Each face also answers to its PostScript name, the way iOS resolves a font. Expo's `expo-font` config plugin
  embeds an app's fonts at build time, and the app then names each face that way: T3 Code asks for
  `DMSans-Medium`, a face of the family `DM Sans`. `registerApplicationFonts` registers every face of the
  directory into a `TypefaceFontProvider` under both names, and the #70 diagnostic accepts either.
- `ApplicationFontsTest` proves all three, and that a face of a registered family the directory does not ship
  still reports.
- A PostScript name names one face, so a `fontWeight` given with it is ignored: `{fontFamily: "DMSans-Regular",
  fontWeight: "700"}` draws Regular, where iOS picks the family's closest weight and Android synthesises bold.
- Expo's runtime loading, `useFonts` and `Font.loadAsync`, goes through the `ExpoFontLoader` native module, which
  needs Expo-module support first.
- Still open: the CLI copying a project's fonts into that directory when it packages the app, which is the CLI
  lane's, and an icon-font golden, which needs a pinned icon font.

Still open, and not attempted in this slice: **item 4**,
an inspectable fallback chain (react-native#48625), and **variable-font weight/style selection** — no variable
font is vendored, and vendoring one is its own decision about golden reproducibility, not a documentation gap.

### Truncation that is not at the tail (#251)

`ellipsizeMode` has four values and SkParagraph implements one of them. `ParagraphStyle::setEllipsis` appends its
string to the last line that fits and nowhere else, which is `tail`. iOS expresses the other two as
`NSLineBreakByTruncatingHead` and `NSLineBreakByTruncatingMiddle` on the paragraph style, Android as
`TextUtils.TruncateAt.START` and `MIDDLE`, and react-native-web as nothing at all — necolas/react-native-web#1336
is `ellipsizeMode` not working on web, because CSS `text-overflow` can only say `ellipsis` at the end. Ours is
neither a paragraph-style flag nor a giving-up: `head` and `middle` are computed, and `clip` is a clip.

**The search.** When `numberOfLines` is set and the mode is `head` or `middle`, `layoutParagraph` lays the whole
string out first and does nothing further unless SkParagraph reports `didExceedMaxLines`. If it did, the question
is how many graphemes have to go, and the answer is bisected: for a candidate count *k*, `planEllipsize`
(`src/EllipsizeSearch.cpp`) keeps the last *k* graphemes for `head`, or `⌈k/2⌉` at the front and `⌊k/2⌋` at the
back for `middle` — the odd one goes to the front, as it does on both platforms — the attributed string is rebuilt
around that cut with the ellipsis in the middle, and it is laid out with the same shaper, the same fonts and the
same width the paragraph will be painted at. Dropping a grapheme can never turn a paragraph that fits into one
that does not, so the predicate is monotonic in *k* and the widest fitting *k* is exact after `log2(graphemes)`
measurements rather than one per grapheme. `EllipsizeSearchTest.cpp` asserts that count as well as the answer,
because a linear scan would return the same string and would be the thing that made text slow.

**The cuts land on graphemes.** The candidate offsets are the entries of `TextSegments::graphemeStarts` — ICU's
own grapheme boundaries, from the `segmentText` the caret and selection already use — so no cut can split a
cluster, a surrogate pair or even a multi-byte sequence. A byte-wise cut that filled the last few points of the
box would; the unit table asserts it does not, on a string of four-byte emoji.

**The ellipsis carries the style of what it replaces.** It is appended as a fragment of its own, taking the
`TextAttributes` of the fragment that held the first byte the cut removed — the first fragment for `head`, the
fragment at the front cut for `middle`. react/react-native#37926 is the same ellipsis drawn in the paragraph's
base style instead, so a `…` standing for a run of bold amber text comes out thin and grey. The rule is asserted
in `EllipsizeSearchTest.cpp`, and the last two rows of `ellipsize.png` are the picture of it: a nested `<Text>`
is a styled fragment of the same paragraph — see *A nested `<Text>` is a fragment, not an attachment (#312)* —
so the fragments a search cuts carry their own attributes and the ellipsis takes the style of the run it stands
for.

**Both ends of the pipeline truncate identically**, because the search is inside `layoutParagraph` and
`TextLayoutManager::measure` and `ScenePainter` both go through it — the same reason `textTransform` is applied
there. That is what keeps *The measured-paragraph proof (#41)* true for a truncated paragraph: `--text-fit-golden`
asserts every box in `ellipsize.js` still holds the paragraph it was measured for.

**`clip` is a clip.** It sets no ellipsis, so the line limit alone cuts the text, and the paint is clipped to the
node's frame in `ScenePainter::paintParagraph`. The clip only ever cuts one thing — a token with no break
opportunity inside it, which SkParagraph lays past the end of the line because there is nowhere to break it — and
that is exactly what a null `TextUtils.TruncateAt` does on Android. It is deliberately not applied to any other
mode: a line box with a tall ascender legitimately overflows its frame, per *Vertical metrics (#110)*, and a
`<TextInput>` clips to its content box in `paintEditor` before it translates by its own scroll offset.

**A `<TextInput>` is never truncated at all.** `layoutEditorParagraph` clears `numberOfLines` and the `tail`
ellipsis as well as skipping the search, so a field lays out every line of its text; the multiline field in
`text-input.js` carries both props and its goldens show every line. A field is a window onto its whole text
rather than a truncated view of it: its caret, its selection, its composing run and its hit testing are all UTF-16 offsets into the
string React gave us — `measureEditorGeometry` takes them, `utf16IndexAtPoint` returns them — and a searched cut
rebuilds that string, so an offset either side of the cut would address a different character than the one drawn.
A field that does not fit scrolls instead (`SceneEditorContent::scrollOffsetX`), which is what keeps those
offsets meaning what they say. Every editor path — the geometry, the hit test and `paintEditor`'s own paint —
therefore goes through `layoutEditorParagraph` rather than `layoutParagraph`, so a field measures and hit-tests
its full text whatever its `numberOfLines` and `ellipsizeMode` say. The rule is
`EllipsizeSearch.cpp`'s `searchedEllipsizeSide` and is asserted under the unit gate, next to the two other
refusals it lives with.

**A paragraph carrying inline attachments is not searched.** `ParagraphShadowNode::layout` requires exactly one
measured attachment per attachment fragment, and `TextLayoutManager`'s walk pairs them with
`getRectsForPlaceholders` in fragment order, reporting the ones SkParagraph dropped off the end as clipped. That
pairing is only true because a line limit drops placeholders at the tail; a head or middle cut removes them from
the front or the middle, and every surviving placeholder would then be paired with the wrong attachment. Such a
paragraph therefore truncates the way `clip` does — the line limit cuts it, with no ellipsis — until the pairing
is by identity rather than by order.

The picture is `test-bundles/ellipsize.js` and `goldens/ellipsize.png`: the four modes at `numberOfLines` 1 and 2,
the two-line column also carrying `letterSpacing` — react/react-native#37511 is `middle` and letter spacing
disagreeing about where the text ends — plus the two rows for what the search does not do: an unbreakable token
wider than its box, which only `clip` cuts, and a paragraph with an inline attachment, which the line limit
truncates on its own. The last two rows are the same four modes over a paragraph whose middle run is a nested
`<Text>`, which truncates exactly as the unnested rows do.

### A nested `<Text>` is a fragment, not an attachment (#312)

Every component this platform registers answers to its unified C++ name — `Paragraph`, `RawText`, `View`,
`Image`, `ScrollView` — except one. `ComponentDescriptorRegistry::at` passes every name it is given through
`componentNameByReactViewName` before it looks the descriptor up, and that function rewrites `"Text"` to
`"Paragraph"`, because on the JavaScript side `RCTText` is what a `<Text>` with no `<Text>` around it mounts as.
The unified name `Text` is therefore unreachable by that name: the name a nested `<Text>` has to be created with
is the React view name `RCTVirtualText`, which the same function rewrites the other way.

A bundle that says `Text` gets a `ParagraphShadowNode` instead, and `BaseTextShadowNode::buildAttributedString`
has no branch for one: it is neither a `RawTextShadowNode` nor a `TextShadowNode`, so it takes the *any other
kind of `ShadowNode`* branch and becomes an inline attachment. The picture barely changed — the nested paragraph
measured and painted its own text at the placeholder's rect, in its own style — which is why this survived #111
and #250 unnoticed; what did not survive is everything that reads the fragments. `numberOfLines` and the
`ellipsizeMode` search apply to the paragraph they are on, so the outer paragraph truncated a single attachment
character it could not cut, and the *A paragraph carrying inline attachments is not searched* refusal above fired
on text that carried no attachment at all.

Every text golden was regenerated with the fix, not just `ellipsize.png`: `text.js`, `emoji.js`,
`text-metrics.js` and `text-style-matrix.js` all build a nested `<Text>`, so all four were drawing a nested
paragraph at a placeholder's rect. The differences are small — a run that sat on the attachment's box now sits on
the paragraph's own line box, and wrapping is decided once for the whole string — which is exactly why the
pictures were not what caught this.

`packages/core/tests/NestedTextFragmentTest.cpp` is the gate: it builds nodes by component name through a
descriptor registry, exactly as `nativeFabricUIManager.createNode` does, and asserts both halves — that
`RCTVirtualText` flattens into styled fragments with zero attachments and each run keeping its own `fontSize` and
`fontWeight`, and that `Text` resolves to `Paragraph` and becomes one attachment. The second assertion is the
regression pin: it is the bug itself, kept executable so a bundle cannot walk back into it.

Three things this does not do. **The search is over logical order**, so for a right-to-left run the ellipsis
stands where the removed characters were in memory rather than where iOS puts it on screen; the paragraph
direction is hardcoded left-to-right anyway (the *RTL is not handled* entry in *Fidelity limits*). **It costs
`log2(graphemes)` extra layouts per measure and per paint** of a paragraph that actually overflows, absorbed by
Skia's shaped-run cache and the measure cache but not free; it belongs with the rest of #20 if it ever shows up
in a frame-time budget. And **`clip` still cuts on a whole pixel column of the frame**, not on the glyph's own
advance, because the clip is a rectangle and not a re-shape.

### Fidelity limits

- **Transition hints are not interpolated.** `linear-gradient(red, 20%, blue)` is a stop whose colour is absent,
  and upstream's C++ `ColorStop` models an absent colour as `SharedColor{0}` — which is also what
  `transparent` processes to. The two are indistinguishable in that type, so the literal reading is taken:
  `transparent` stops are correct, and a transition hint paints a transparent-black stop instead of the nine
  interpolated stops browsers and Android insert.
- **Colours are interpolated unpremultiplied, in the destination colour space.** That is Skia's default and what
  Android gets from `android.graphics.LinearGradient`; the web premultiplies, so a ramp to `transparent` darkens
  differently here than in a browser. `interpolation` hints (`in oklch`, hue methods) are not supported at all —
  React Native does not parse them.
- **`repeating-linear-gradient` and `repeating-radial-gradient` are not supported**, because React Native does not
  parse them either. Every gradient is `SkTileMode::kClamp`.
- **`background-size`, `background-position` and `background-repeat` are ignored.** Each layer fills the whole
  border box. Upstream parses those props into `BaseViewProps`; honouring them is a separate issue.
- **The layer is clipped to the border box**, matching the solid `backgroundColor`, where CSS would paint a
  background image into the padding box by default.
- **The CSS string form needs a feature flag.** `fromRawValue` only routes a string through the native CSS parser
  when `ReactNativeFeatureFlags::enableNativeCSSParsing()` is on, and it is off in this build. A bundle that talks
  to `nativeFabricUIManager` directly must therefore send the list shape `processBackgroundImage` produces, which
  is what a real app sends anyway. `packages/core/test-bundles/gradient.js` does exactly that.
- **A radial layer must carry `size` for its `position` to be read**, because upstream's
  `parseProcessedBackgroundImage` nests the position branch inside the size branch, and must carry `shape`,
  because `RadialGradient::shape` has no default member initialiser. Both are always present in what
  `processBackgroundImage` emits.

The golden is `packages/core/goldens/gradient.png`, from `packages/core/test-bundles/gradient.js`; see
*Golden images*. The extraction half — the layers reaching the primitive, the opacity travelling beside them, and
a gradient alone being enough to paint and damage a node — is in `packages/core/tests/SceneTest.cpp`, inside the
100% gate. `GradientShader.cpp` is not in the gate, for the same reason `ScenePainter.cpp` is not: it produces
pixels, and the golden is what reads them.

## Text

ADR-0001 decision 7 chose SkParagraph. This is issue #14, and it is four pieces: a `TextLayoutManager` that
answers Yoga, a font strategy that makes the answer reproducible, the paragraph inputs travelling through the
scene, and the painter drawing the same paragraph that was measured.

### The pipeline, end to end

```text
<Text>/<RawText> shadow nodes
  → ParagraphShadowNode::getContent          flattens them into one AttributedString
  → TextLayoutManager::measure               SkParagraph layout → Size → Yoga
  → ParagraphState                           the AttributedString + ParagraphAttributes, mounted
  → RetainedScene::writeNode                 read off the state into SceneNode::text
  → SceneSnapshot                            SceneTextContent on the primitive, opacity folded in
  → ScenePainter::paintText                  the same layoutParagraph call, painted at the frame origin
```

`<Text>` and `<RawText>` never reach the mounting layer: they are not view-forming, and `ParagraphShadowNode`
flattens the whole subtree into a single `AttributedString`. `<Paragraph>` is the only text component the scene
ever sees, and `ParagraphState` is the only place its content exists there. All three descriptors are registered
in `FabricHost` anyway, because the reconciler cannot create a node for a component with no descriptor.

There is exactly one function that turns an `AttributedString` into a laid-out `skia::textlayout::Paragraph`,
`layoutParagraph` in `src/TextPipeline.cpp`, and both the measurement and the paint call it with the same two
values. That is deliberate and it is the whole reason the scene carries React Native's own types rather than a
resolved copy of them: a second description of the same text is a second chance for the drawn line breaks to
disagree with the measured ones, and a paragraph that wraps differently than it was measured is the classic text
bug in a GPU renderer.

Shaping is HarfBuzz, compiled into `libskshaper.a`. Segmentation — grapheme, word and line breaks — is ICU 78,
compiled with its data into `libskunicode_icu.a`. Rasterisation is FreeType. None of them is a system dependency:
only freetype, fontconfig and libwebp are linked from the machine, which `RNL_ENABLE_SKIA` already probed for.

### Replacing the upstream stub

`react/renderer/textlayoutmanager/platform/cxx/.../TextLayoutManager.cpp` is a stub whose `measure` returns
`layoutConstraints.minimumSize` and shapes nothing; `docs/research/prior-art.md` §2.4 names it as one of the two
real C++ gaps. Replacing it is replacing one translation unit, and the mechanism is a **source-list edit at our
own `add_subdirectory` call site**, in `packages/core/CMakeLists.txt`:

```cmake
get_target_property(RNL_TEXT_LAYOUT_MANAGER_SOURCES react_renderer_textlayoutmanager SOURCES)
list(REMOVE_ITEM RNL_TEXT_LAYOUT_MANAGER_SOURCES ${RNL_TEXT_LAYOUT_MANAGER_STUB})
list(APPEND RNL_TEXT_LAYOUT_MANAGER_SOURCES .../src/TextLayoutManager.cpp .../src/TextPipeline.cpp)
set_property(TARGET react_renderer_textlayoutmanager PROPERTY SOURCES ${RNL_TEXT_LAYOUT_MANAGER_SOURCES})
```

Four properties of that choice are load-bearing:

- **No vendored file is edited.** The vendored `CMakeLists.txt` globs its own platform directory; we change what
  the resulting target compiles, from outside it, after `add_subdirectory` returns. A re-vendor is still a clean
  checkout. The configure fails loudly with a named error if the stub ever moves, rather than silently keeping it.
- **Our sources join that object library rather than `rnl_scene_painter`,** because the references to
  `TextLayoutManager::measure` are in that library's own objects and a static archive only resolves backwards.
- **The declaration stays the vendored `platform/cxx` header,** which fixes the shape of the class. `measure` is
  the only method there, so the C++20 concepts in `TextLayoutManagerExtended` report `measureLines` and
  `prepareLayout` unsupported and `ParagraphShadowNode` takes its non-prepared path. See *Fidelity limits*.
- **It is conditional on Skia.** `-DRNL_ENABLE_SKIA=OFF` keeps the upstream stub, so the two sanitizer presets and
  the Hermes-free `test` configure link no Skia at all and are byte-for-byte the builds they were before. The cost
  is that text measures as zero under those presets, which is the pre-existing behaviour rather than a new bug.

### Font strategy, and why goldens need it

Pixel-exact goldens and system font resolution are incompatible: Arch and `ubuntu-24.04` do not ship the same
default sans-serif, so the same bundle would produce two different golden images. The `FontCollection` therefore has two
managers, and the order matters:

| Manager | What it is | Reproducible |
| --- | --- | --- |
| Asset | `SkFontMgr_New_Custom_Directory` over `packages/core/fonts` | Yes — pinned files, verified by sha256 |
| Default | `SkFontMgr_New_FontConfig` | No — whatever the machine has installed |

Skia consults the asset manager first, so the default family resolves to the vendored file everywhere. Fontconfig
remains behind it, which is what satisfies issue #14's "fonts resolved through fontconfig" for a bundle that asks
for a family by name, and what supplies glyph fallback for codepoints the bundled font does not cover.

**Goldens must stay inside the vendored fonts' coverage.** Anything that falls through to fontconfig — another
family, a script neither vendored face carries — is not reproducible and must not go into a checked-in PNG. That
is the honest reason `text.js` is ASCII. Emoji and Arabic and Hebrew were deferred for the same reason and are
no longer, because each now has a pinned face. See *Colour emoji and the fallback chain (#249)* below, and its
*Right-to-left scripts (#72)* paragraph for `rtl-script.png`.

The fonts are **Noto Sans**, hinted static Regular, Bold and Italic, and **Noto Color Emoji**, both under the
**SIL Open Font License 1.1**, pinned by commit and sha256 in `scripts/fonts.lock.json` and fetched by
`scripts/vendor-fonts.ts` into `packages/core/fonts`, which is git-ignored exactly like `third_party`. Each
source's licence text is fetched alongside its faces. They are vendored rather than checked in for the same reason
Skia is: the lock file is the artifact under review, and a re-run against an unchanged lock is a no-op. The lock
file is a list of `sources`, one per upstream repository, because the two faces come from two of them at two
commits.

```bash
bun run --filter @react-native-linux/core vendor:fonts
```

The directory path reaches the code as `RNL_BUNDLED_FONT_DIR`, an absolute path baked in at configure time. That
is deliberate for now — there is no asset packaging, and inventing one before the CLI exists is the kind of
scaffolding the Prime Directive rejects. Packaging fonts into an installable bundle belongs with M3.

### The default fontFamily (#372)

React Native's default `fontFamily` is unspecified — San Francisco on iOS, Roboto on Android, nothing in the API
for Linux — and every `<Text>` without an explicit family goes through it, so it is simultaneously the
most-used path in the text stack and the least specified. The wrong answer is visible on every screen:
electron/electron#53499 is an entire KDE Wayland interface rendered in monospace, because the generic family the
engine asked for resolved to the wrong face at the fontconfig layer.

`classifyFontFamilyRequest` (`DefaultFontFamily.h`/`.cpp`, pure and Skia-free, table-tested under the 100% gate)
sorts a requested `fontFamily` into one of three sources, and `toFontFamilies` in `TextPipeline.cpp` resolves each
one differently:

| Request | Source | Why |
| --- | --- | --- |
| Unset, `sans-serif`, `system-ui` | The vendored Noto Sans (`kBundledFontFamily`), asked for directly | These are React Native's own unspecified default and the two CSS spellings of "the platform's interface font." Asking fontconfig for `sans-serif` is exactly the query electron/electron#53499 got wrong, so this rule never asks it: the name is not put in `toFontFamilies`' request list at all, and the vendored face — already first in that list for `kEmojiFontFamily`'s sake, see *Colour emoji and the fallback chain* below — is what resolves. A golden built against it is reproducible on any host. |
| `serif`, `monospace`, `cursive`, `fantasy` | Fontconfig's own answer | There is no vendored serif or monospace face, and resolving a generic to a real face of that kind is the point of asking for one — the same exemption `classifyFontFamilyRequest` keeps from the #70 diagnostic. The resolved family is logged once per name, the same log-once discipline #70 uses, as an `[rnl-text]` line that the e2e trace grading does not count as an error, so a broken host answer (this repository's own `dev` container resolves both `serif` and `monospace` to `Noto Naskh Arabic` — the only face installed) is visible without being treated as a failure. |
| Anything else | The name itself, then the #70 diagnostic if it substitutes | Covered by *An unresolvable fontFamily says so (#70)* already: the text still draws, substituted by the vendored Noto Sans or fontconfig's fallback, and the substitution is reported once per name — including for a family nobody registered at all, which stays loud under this rule exactly as it was before it. |

The order every text run asks in is therefore: the requested family resolved per the table above (nothing, for
the vendored-default row), `kBundledFontFamily`, Noto Sans Arabic, Noto Sans Hebrew, `kEmojiFontFamily`, then
skparagraph's own `DEFAULT_FONT_FAMILY`.

**Unit.** `DefaultFontFamilyTest.cpp` is a table test over `classifyFontFamilyRequest`: unset, `sans-serif` and
`system-ui` classify as the vendored default; `serif`, `monospace`, `cursive` and `fantasy` as a fontconfig
generic; a real name (`Helvetica Neue`), a made-up one (`Totally Missing Icons`) and the same keywords with their
case changed (`Sans-Serif`, `Monospace` — CSS generics are not normalised) all classify as named, so the #70
diagnostic still fires for a made-up family exactly as it did before this rule existed.

**Golden.** `test-bundles/font-generics.js` draws six rows — unset, `sans-serif` and `system-ui`, each at
`fontSize` 16 and 40 — against `goldens/font-generics.png`. It stays inside the vendored fonts' coverage, per
*Font strategy, and why goldens need it* above, because none of the three rows can reach fontconfig. `serif` and
`monospace` are deliberately not in that picture: fontconfig's answer for them is whatever the host has
installed — this repository's own dev container answers both with `Noto Naskh Arabic`, not a serif or a
monospace face at all, which is itself a live instance of the bug this issue is about — so a checked-in golden of
either would not be reproducible across hosts, the same reason a Devanagari golden is deferred rather than
approximated. Arabic and Hebrew no longer are; see *Right-to-left scripts (#72)*. They are proved instead by `test-bundles/font-generics-fontconfig.js`, rendered proof-only by
`golden.spec.ts`'s `proofOnlyFixtures`: the render must still succeed and `--text-fit-golden` still asserts every
box holds the paragraph it was measured for, but there is no checked-in PNG for its pixels to match, because there
is no host-independent answer to match them against.

**E2E.** `TextPipelineState`'s constructor logs the resolved default family and the vendored file it came from —
`reportResolvedDefaultFontFamily` in `TextPipeline.cpp` — once, through the same `reportNativeError`/
`AutomationErrorLog` path #70's diagnostic uses, so the automation channel of #214's `ListErrors` command reports
it to an out-of-process driver without a new command.

### Colour emoji and the fallback chain (#249)

Noto Sans has no emoji, so every emoji is a codepoint the primary face lacks. What resolves it is the whole
subject of react-native#56183, where an emoji became a `[?]` box because a fallback lookup failed.

Skia offers two routes to a second face, and they are not equivalent:

| Route | Managers it asks | Method | Answers for our asset manager |
| --- | --- | --- | --- |
| Named family | dynamic, asset, test, default | `SkFontMgr::matchFamily` | Yes |
| Character fallback | dynamic, asset, test, default | `SkFontMgr::matchFamilyStyleCharacter` | **No** |

`FontCollection::getFontManagerOrder` puts the asset manager ahead of fontconfig on both routes, but
`SkFontMgr_New_Custom_Directory` — the class behind the asset manager — returns `nullptr` from
`matchFamilyStyleCharacter` unconditionally. So `FontCollection::defaultFallback` and `defaultEmojiFallback`, the
two functions `OneLineShaper` reaches for a codepoint no named family covered, can only ever be answered by
fontconfig. An emoji resolved that way is resolved from whatever the machine has installed, and a golden
containing one is not a golden: on a machine with no system emoji font it is a row of tofu boxes, which is what
the `ubuntu-24.04` runner would have drawn, since it installs no emoji font.

`TextPipeline.cpp` therefore names the emoji face in the family list rather than leaving it to fallback. Every
run asks for, in order: the bundle's own `fontFamily` if it set one, `Noto Sans`, `Noto Sans Arabic`,
`Noto Sans Hebrew`, `Noto Color Emoji`, and skparagraph's `DEFAULT_FONT_FAMILY`. `OneLineShaper::matchResolvedFonts` walks that list before it consults
either fallback function, so the emoji comes off the pinned file, and fontconfig still sits behind all of it for
everything neither vendored face covers. This is the same list the `#70` diagnostic inspects, and it is
unaffected: that check compares the *requested* family to the face it resolved to, and appending a face to the
end of the list changes neither.

**Which colour-glyph formats actually rasterize.** The pinned Skia archive is built against system FreeType, and
its undefined symbol list is the answer: `FT_Get_Color_Glyph_Layer`, `FT_Palette_Data_Get` and `FT_Palette_Select`
are there, `FT_Get_Color_Glyph_Paint` is not, and there is no Fontations backend.

| Format | Supported | Why |
| --- | --- | --- |
| CBDT/CBLC, sbix (bitmap) | Yes | `FT_LOAD_COLOR` plus `FT_Render_Glyph` into a BGRA bitmap; no extra entry point |
| COLRv0 (layers) | Yes | `SkScalerContextFTUtils::drawCOLRv0Glyph`, over `FT_Get_Color_Glyph_Layer` |
| COLRv1 (paint graph) | **No** | needs `FT_Get_Color_Glyph_Paint`, which this build does not reference |

That is why the pinned face is `NotoColorEmoji.ttf` from `googlefonts/noto-emoji` v2.047, the CBDT build, and not
the `Noto-COLRv1.ttf` beside it — which is half the size and would draw nothing.

**What the layers prove.** `test-bundles/emoji.js` is rendered as `goldens/emoji.png` under `--text-fit-golden`.
The bundle's five rows are a Latin control and the four ways a fallback can go wrong — a lone emoji codepoint, a
regional-indicator pair, a ZWJ sequence and a skin-tone modifier — each drawn inside the measured-frame-over-line-box
sandwich of `text-metrics.js` at its natural line height and at `lineHeight: 24`, and again at 40 points because a
bitmap face is scaled rather than outlined. The picture is the proof that the glyphs are in colour and that the
sequences shaped as one glyph each; the flag is the proof of react-native#47621, that the emoji face's own ascent
and descent did not push the line box past the frame Yoga measured. There is no unit-test layer for this: the
resolution happens inside `FontCollection` and `OneLineShaper`, and the `test` preset is Skia-free by design.

Still open, and owned elsewhere: a `fontFamily` fallback *list* rather than one name is react-native#48625 and
belongs with #70's item 3; the last-emoji clipping of react-native#57995 needs U+1FAE8, which v2.047 predates.

**The emoji golden's tolerance (#307, revised by #314).** `png-diff.ts`'s zero tolerance holds because this rig
renders on the CPU through Skia's raster backend, where one Skia build given one scene has produced the same bytes
on every toolchain tested so far — the CI runner and this host, both with the vendored face; a FreeType build that
rounds a scaled bitmap glyph differently would still be a real, measurable drift, and none has been measured.
#307 first read a one-host drift — one pixel off by one channel unit — as FreeType's CBDT bitmap
scaler not being byte-identical across builds, and #309 widened `emoji.png`'s budget to
`{ maxChannelDifference: 1, maxDifferentPixels: 16 }` to absorb it.

A second measurement, from a different host on the same commit, did not fit that diagnosis: 2325 of 480000 pixels
differed, 327 of them past the budget, with a worst-case channel delta of 9 spread across most of the emoji grid —
not the thin single-glyph fringe a rasteriser rounding difference produces. The actual cause was `packages/core/fonts`
holding a stale `.vendor-stamp.json` that predated the lock's `Noto Color Emoji` entry: with the pinned face absent,
`SkFontMgr_New_Custom_Directory` answered nothing for that family, and the run silently fell back to fontconfig's
*system* `NotoColorEmoji.ttf` — a different file by sha256 — which is exactly the fallback naming the family in
`toFontFamilies` was meant to prevent (see *Colour emoji and the fallback chain* above).

#314 closed that hole with two loud checks instead of a wider tolerance:

- **C++, at text-pipeline start.** `PinnedFontFamilies.h`/`.cpp` (Skia-free, table-tested against a fake
  resolution list) builds a fatal-diagnostic message naming every pinned family the asset font manager did not
  resolve. `TextPipelineState`'s constructor calls `assetFontManager->matchFamily(...)` for `kBundledFontFamily`,
  Noto Sans Arabic, Noto Sans Hebrew and `kEmojiFontFamily`, the families `scripts/fonts.lock.json` pins. If any
  comes back empty, it aborts with that message, naming `scripts/fonts.lock.json` and the vendor command.
- **TypeScript, in the golden rig.** `packages/core/goldens/fonts-vendored.ts`'s `checkFontsAreVendored` reads
  `scripts/fonts.lock.json`, confirms every pinned file exists under `packages/core/fonts`, and confirms
  `.vendor-stamp.json` matches the lock. `golden.spec.ts` calls it once, before any fixture runs, whenever the
  `hello_react` binary exists — throwing, not skipping, so a stale vendor directory fails the whole spec file
  loudly instead of quietly comparing pixels against the wrong face.

With the emoji face correctly vendored, `emoji.png` was regenerated ten times on this host and diffed against the
checked-in golden at zero tolerance: byte-identical every time (`sha256:e0d0b4a2…`, matching the checked-in file).
That confirms #307's original one-pixel reading was the same stale-vendor bug in miniature, not a real
cross-build rasteriser difference — so `fixtures.ts`'s `emoji.png` entry drops its `tolerance` field and compares
with `compareImages` like every other raster golden. The `tolerance` field, `compareImagesWithTolerance` and its
spec in `png-diff.spec.ts` stay: a real cross-FreeType rounding difference is still a category of drift this rig
has no other answer for, and the mechanism is proven, just unused for now.


**Right-to-left scripts (#72).** Arabic and Hebrew are codepoints Noto Sans lacks too, and they take the same
named-family route for the same reason. `toFontFamilies` names Noto Sans Arabic and Noto Sans Hebrew, pinned in
`scripts/fonts.lock.json` at the Noto Sans commit, between the bundled face and the emoji face. The startup check
that aborts on a missing pinned face covers both. Without them, an Arabic glyph is resolved by fontconfig's
character fallback, which is whatever this machine has installed. With them, `rtl-script.js` renders
byte-identically when fontconfig can see no system font at all, which is how the golden was checked.
### The cache

`TextLayoutManager` already owns `textMeasureCache_`, upstream's `TextMeasureCache`: a 1024-entry thread-safe LRU
keyed on the layout-affecting parts of the attributed string, the paragraph attributes, the layout constraints and
the pixel scale factor, with equality and hashing that deliberately ignore colour. `measure` populates it and
nothing else caches anything, because a paragraph cache keyed on the same inputs would be the same cache. Skia's
own `ParagraphCache`, inside the `FontCollection`, caches shaped runs underneath both.

What is **not** implemented is issue #14's measurable hit-rate probe. Instrumenting it belongs with the frame-time
work in #20, where there is somewhere to report a number to. What is counted is the shape behind every miss:
`paragraphLayoutCount()` (`TextGeometry.h`) is how many paragraphs `layoutParagraph` has built in the process.

`ResizeTextCostTest` (#42) drags a surface through 20 configures over six 6-point paragraphs, all wrapped or
ellipsised in boxes narrower than their text. Three are a fixed width and three take half the window. It asserts:

- each configure shapes at most the three resized paragraphs;
- each configure leaves exactly one frame of work;
- once the drag stops, nothing asks for another frame.

It measures 60 shapes over 20 configures: the three resized paragraphs once each per configure, and the fixed
ones never again. Yoga does not re-measure a node whose constraints did not change, so those never reach this cache
at all. The test is compiled only where Skia is, because the sanitizer presets have no text pipeline.
`ParagraphLayoutCache` (#342) is not on this path. It serves `measureParagraphMetrics`, the golden renderer's
diagnostics, and nothing calls its `endFrame`.

### Threading

`measure` runs on whichever thread commits, and the painter runs on the frame thread, so both can be inside
`layoutParagraph` at once. The `Paragraph` objects are per-call and never shared, but the `FontCollection` behind
them is a process-wide singleton carrying Skia's paragraph cache, and neither it nor `layout` is documented as
thread-safe. Build-and-layout therefore runs under one mutex in `TextPipeline.cpp`. Note that the TSan job
configures with `-DRNL_ENABLE_SKIA=OFF`, so TSan does not exercise this path; the mutex is reasoning, not a
measured result.

### Props implemented

| Prop | How it is implemented |
| --- | --- |
| `color` | `TextStyle::setColor`, with the inherited view opacity already multiplied into the alpha by the scene. |
| `backgroundColor` on a `<Text>` fragment | `TextStyle::setBackgroundPaint`. On the `<Paragraph>` itself it is a `<View>` background and upstream deliberately strips it from the text attributes. |
| `fontSize` | Multiplied by `fontSizeMultiplier`; unset means upstream's 14. |
| `fontWeight` | The numeric weight straight into `SkFontStyle`; synthetic bolding is Skia's business. |
| `fontStyle` | `italic` and `oblique` map to the matching `SkFontStyle::Slant`. |
| `fontFamily` | Asked for first, ahead of the bundled family and `sans-serif`, as one name rather than a CSS list. |
| `lineHeight` | Points converted to Skia's multiple-of-font-size `height`, with half leading, which is what CSS and both React Native platforms do. See *Vertical metrics (#110)*. |
| `letterSpacing` | `TextStyle::setLetterSpacing`. |
| `textAlign` | `left`, `right`, `center`, `justify`, `start`/`end`, and `auto` as `start`. |
| `textDecorationLine` | `underline`, `line-through` and both together; `textDecorationColor` falls back to the foreground colour. |
| `textDecorationStyle` | `solid`, `double`, `dotted`, `dashed`, `wavy` → the matching `TextStyle::setDecorationStyle`; unset is `solid`, which is also SkParagraph's own default. |
| `textShadowOffset`, `textShadowRadius`, `textShadowColor` | One `TextStyle::addShadow`, added only when `textShadowColor` is a colour someone actually set. `textShadowRadius` crosses with no conversion: it already is the Gaussian sigma `TextShadow::fBlurSigma` wants, the same iOS convention the `<View>` shadow quartet's `shadowRadius` follows (`RetainedScene.cpp`'s `kSigmasPerBlurRadius`). |
| `fontVariant` | The four variants the golden matrix covers — `small-caps`, `oldstyle-nums`, `lining-nums`, `tabular-nums` — as the OpenType feature tags `smcp`/`onum`/`lnum`/`tnum` on `TextStyle::addFontFeature`. The sixteen stylistic-set bits are not mapped; see *Fidelity limits*. |
| `textTransform` | `uppercase`/`lowercase`/`capitalize` applied to each fragment's string in `src/TextTransform.cpp` before it reaches `ParagraphBuilder::addText`, so both measurement and paint see the transformed string. Pure ASCII and Latin-1 Supplement case mapping — no ICU — so it is under the 100% gate; see *The text-style matrix (#250)*. |
| `numberOfLines` | `ParagraphStyle::setMaxLines`. |
| `ellipsizeMode` | `tail` is `ParagraphStyle::setEllipsis`; `head` and `middle` are a searched cut in `src/EllipsizeSearch.cpp` and `layoutParagraph`, except on a paragraph with inline attachments; `clip` truncates with no ellipsis and clips the paint to the frame. See *Truncation that is not at the tail (#251)*. |
| Inline attachments | Added as SkParagraph placeholders sized from the attachment's own measured frame, and reported back through `getRectsForPlaceholders`. |

### Vertical metrics (#110)

React Native's `lineHeight` is an absolute point value and SkParagraph's `TextStyle::height` is a multiple of the
font size, so the ratio is what crosses the boundary. The arithmetic on both sides of it is
`packages/core/src/LineBoxMetrics.h` — `lineHeightRatio` for the value SkParagraph takes, `measureLineBox` for
where the line actually lands — and it is pure, so it is under the 100% gate rather than under a rasteriser.

**The policy, for a font reporting ascent `A` and descent `D` at the resolved font size:**

- With no `lineHeight`, the line box is the font's own `A + D`. The font decides; nothing is added or removed.
- With a `lineHeight`, **the line box is exactly `lineHeight`**, and the difference `lineHeight - (A + D)` is split
  evenly above and below the glyphs. Half leading is `(lineHeight - (A + D)) / 2` and the baseline sits at
  `halfLeading + A` from the top of the box. react-native#39145 is what applying that leading to one side looks
  like; we do not do it.
- When `lineHeight` is smaller than `A + D` — which includes `lineHeight == fontSize`, since every real text font
  has `A + D > fontSize` — **half leading is negative and the glyphs overflow their line box**. They are not
  scaled down, the box is not grown, and the paragraph does not clip them: `ScenePainter::paintText` sets no clip,
  so ascenders and descenders draw outside the measured frame exactly as CSS `line-height` and both React Native
  platforms draw them. That is the deliberate answer to react-native#49886 and #53286. The only clip over text is
  a `<TextInput>`'s own content box, which is horizontal scrolling and predates this.
- **Measure and paint agree by construction.** Both go through the one `layoutParagraph`, so the height
  `TextLayoutManager::measure` hands Yoga is the height of the same line boxes the painter fills. A parent `<View>`
  with `overflow: hidden` still clips, because that is the view's rule, not the paragraph's.
- **First and last lines follow the same rule as interior lines.** `ParagraphStyle::setTextHeightBehavior` is set
  explicitly to `TextHeightBehavior::kAll`, so the first line's ascent and the last line's descent stay inside the
  applied height. `kDisableFirstAscent`/`kDisableLastDescent` would trim the leading off the top and bottom of the
  paragraph — the asymmetry upstream's platforms disagree about — and would make a one-line paragraph measure
  differently from the same line in the middle of a longer one. `kAll` is also SkParagraph's default; it is set at
  the call site so the choice is a line of code rather than an inherited default.

The SkParagraph settings that add up to that are `TextStyle::setHeight(lineHeight / fontSize)`,
`TextStyle::setHeightOverride(true)`, `TextStyle::setHalfLeading(true)` per fragment, and
`ParagraphStyle::setTextHeightBehavior(kAll)` per paragraph. `lineHeight` is ignored — no override at all — when
it is absent, which React Native spells NaN, or when the resolved font size is not positive, because a ratio
against zero is not a number SkParagraph can use.

With the synthetic font `packages/core/tests/LineBoxMetricsTest.cpp` asserts against, `A = 22` and `D = 6`, so the
natural line box is 28 points at a font size of 20:

| fontSize | lineHeight | Line box | Half leading | Baseline from top |
| --- | --- | --- | --- | --- |
| 20 | absent | 28 | 0 | 22 |
| 20 | 20 (`== fontSize`) | 20 | -4 | 18 |
| 20 | 14 (`0.7 * fontSize`) | 14 | -7 | 15 |
| 20 | 28 (`== A + D`) | 28 | 0 | 22 |
| 20 | 40 (`2 * fontSize`) | 40 | 6 | 28 |
| 0 | 40 | 28 | 0 | 22 |

The picture is `test-bundles/text-metrics.js` and `goldens/text-metrics.png`: one row per case, each drawing the
`<View>` frame Yoga was given under the `<Text>` fragment background SkParagraph fills, which is the line box. A
row with `letterSpacing` sits beside the same string without it at the same width, because react-native#46436 is
letter spacing changing the line count; and one row is Latin Extended, Greek and Cyrillic — U+01FA, U+01F0,
U+1E9E, U+038F, U+03BE, U+0402, U+045E — at `lineHeight == fontSize`, which is the tall-accent, deep-descender
case that clips first.

Two things this does not prove. The unit gate is a Skia-free build, so the table is arithmetic asserted against
itself and the golden is what ties it to SkParagraph's own metrics; and the Devanagari, Arabic and Tibetan case of
react-native#33704 needs those Noto faces vendored, which is a follow-up on #110 rather than something to
approximate with a font that would resolve through fontconfig. Nothing reports a baseline to Fabric yet either —
there is no `measureLines` and no `onTextLayout`, per *Fidelity limits* — so `measureLineBox` is the arithmetic
that path will report when the vendored header grows it.

### The text-style matrix (#250)

Five more props are shaping and paint inputs the same way `letterSpacing` is: `textTransform` changes the string
before it is shaped, `fontVariant` asks HarfBuzz for different glyphs through OpenType features, and
`textDecorationLine`'s two neighbours — `textDecorationStyle` and the `textShadow*` trio — are paint-time
decoration that has to agree with what was measured for the same reason every other prop here does. Before this
issue all five were ignored: `docs/prop-coverage.json`'s `Text` entries and the *Fidelity limits* list below both
named them, and `textDecorationColor` was already implemented in code but still marked `not-implemented` in that
file — a doc/code drift this issue also corrects.

- **`textTransform`** — `uppercase`, `lowercase`, `capitalize` — is string arithmetic in
  `src/TextTransform.cpp`'s `applyTextTransform`, run over each fragment's string in `layoutParagraph` before
  `ParagraphBuilder::addText` sees it. It has to run before shaping, not after: it changes the string's *length*,
  and a transform applied to an already-shaped run would let the measured string and the painted string disagree
  about where a line breaks, which is issue #41's equality failing for exactly the props this matrix is about.
  Case mapping covers ASCII and the Latin-1 Supplement letters the vendored Noto Sans carries — deliberately no
  ICU, so the function is pure and sits under the 100% unit gate rather than behind a rasteriser. `capitalize`
  uppercases the first letter of the string and of every run after ASCII whitespace; a hyphen is **not** a word
  boundary, matching React Native's actual behaviour rather than CSS's (react/react-native#34117 is the two
  disagreeing) — `multi-word-value` capitalizes to `Multi-word-value`, not `Multi-Word-Value`.
- **`fontVariant`** is a bitmask (`FontVariant` in `primitives.h`) of every variant a fragment can ask for at
  once. The four the matrix covers — `small-caps`, `oldstyle-nums`, `lining-nums`, `tabular-nums` — become the
  OpenType feature tags `smcp`/`onum`/`lnum`/`tnum` on `TextStyle::addFontFeature`, which SkParagraph passes
  straight through to HarfBuzz. The remaining sixteen stylistic-set bits are not mapped: nothing exercises them
  yet, and the Prime Directive is to map what is proven.
- **`textDecorationStyle`** — `solid`, `double`, `dotted`, `dashed`, `wavy` — is a direct
  `TextStyle::setDecorationStyle` next to the existing `textDecorationLine`/`textDecorationColor` mapping; unset
  is `solid`, SkParagraph's own default.
- **`textShadow*`** becomes one `TextStyle::addShadow`, added only when `textShadowColor` is a colour someone
  actually set — an offset or a radius with no colour has nothing to paint, and React Native's own default
  `textShadowColor` is unset rather than black. `textShadowRadius` crosses to `TextShadow::fBlurSigma` with no
  conversion, because it already **is** the Gaussian sigma, the same iOS convention the `<View>` shadow quartet's
  `shadowRadius` follows (`RetainedScene.cpp`'s `kSigmasPerBlurRadius` comment).

The picture is `test-bundles/text-style-matrix.js` and `goldens/text-style-matrix.png`: one row per property at
two font sizes, each proven independently by `--text-fit-golden` (every paragraph still fits the box it was
measured for) and, for `textTransform`, by `packages/core/tests/TextTransformTest.cpp` against the string
arithmetic directly — ASCII and Latin-1 Supplement case mapping both ways, the multiplication and division signs
that sit inside the Latin-1 letter ranges without being letters, a two-byte sequence outside that block
(Cyrillic), three- and four-byte sequences copied through unchanged, and malformed UTF-8 that still terminates.

### Fidelity limits

Each is deliberate, and each is a thing to fix rather than a thing to argue about:

- **No `measureLines`, so no baseline alignment and no `onTextLayout`.** Both go through
  `TextLayoutManagerExtended`, which detects them with a concept on the class the vendored header declares. Adding
  them means adding methods to a vendored header, which is a different decision from swapping one source file.
- **No prepared-layout path.** `prepareLayout`/`measurePreparedLayout` are absent for the same reason, so every
  measure lays out from scratch behind the measure cache.
- **RTL is partly handled.**
  - **What works.** The base direction comes from `writingDirection` or the layout direction (#530).
    SkParagraph's bidi orders mixed-direction runs. Arabic and Hebrew shape through the pinned Noto Sans Arabic
    and Hebrew faces, and `rtl-script.png` is their golden (#72). `I18nManager.forceRTL` and `allowRTL` flip a
    running window's layout without a reload and persist across restarts; see *I18nManager (#72)*.
  - **`textAlign` follows the paragraph's direction (#253).** `start` and `end` resolve against the base
    direction, so a right-to-left paragraph aligns `start` to the right; `left`, `right` and `center` do not move,
    and `justify` spreads every line but the last. `text-align.png` is the golden, both directions side by side.
  - **Hit testing is bidi-correct, and proven (#72 item 3).** `BidiHitTestTest` round-trips every strong character
    of wrapped right-to-left and mixed-direction paragraphs. Each paragraph wraps onto at least three lines, so the
    trailing character of every wrapped line is included (react-native-windows#7792). A point a quarter of the way
    into a character from the edge it starts at must hit-test back to that character's UTF-16 offset.
    - **Character boxes** come from the selection geometry.
    - **Starting edges** come from the script: the right edge for a Hebrew letter, the left for a Latin letter or
      digit. Neutral characters take their context's direction, so they are not asked.
    - **No fix was needed.** `utf16IndexAtPoint` is SkParagraph's `getGlyphPositionAtCoordinate`, which already
      resolves bidi runs.
  - **The caret is direction-aware (#72 item 4).** `caretRectangle` reads the `TextBox` direction SkParagraph
    reports for the neighbouring character:
    - a caret before a right-to-left character sits at that character's right edge;
    - a caret after the last right-to-left character sits at its left edge;
    - left-to-right is unchanged.
    `BidiHitTestTest` pins the edge for every strong
    character of both fixtures, and hit-tests a point just inside it back to the same offset (#343's
    position↔index round trip). Selection is already per visual run: `rangeBoxes` returns one rectangle per run, so
    a bidirectional range draws as several.
  - **#343's end-to-end proof.** `e2e/rtl-tap.json` taps the visually leftmost glyph of a left-aligned Hebrew
    word: the word's last letter. A tap in its right half reports caret 3 and a tap in its left half caret 4,
    through `topSelectionChange`. `goldens/text-input-mixed-direction-selection.png` selects offsets 5..11 of
    `Hi שלום you` across the direction boundary, and draws two rectangles with the unselected letters between.
- **Emoji rasterize from bitmap and COLRv0 faces only, and a `fontFamily` is one name.** The pinned Noto Color
  Emoji is CBDT and draws; a COLRv1 face would not, because this Skia archive references no
  `FT_Get_Color_Glyph_Paint`. A `fontFamily` fallback *list* — react-native#48625 — is still one name plus the two
  vendored faces. See *Colour emoji and the fallback chain (#249)*.
- **`adjustsFontSizeToFit`, `textAlignVertical` and `textBreakStrategy` are ignored.** `textTransform`,
  `fontVariant`, `textDecorationStyle` and `textShadow*` are no longer on this list; see *The text-style matrix
  (#250)*. `fontVariant`'s sixteen stylistic-set bits still are.
- **Every paint rebuilds the paragraph.** Skia's shaped-run cache absorbs the layout half; it is a #20 concern,
  not a correctness one. A snapshot no longer copies the attributed string: `SceneTextContent` shares it, and only
  an opacity below 1 copies it to rewrite the colours (#126).
- **`<TextInput>` is a section of its own.** It has no `platform/cxx` upstream, so its descriptor, shadow node
  and props are ours; the caret, the selection, the composing run and the editing model are in *TextInput*. It
  lays its text out through this same `layoutParagraph`, which is what makes a caret land on the glyph it looks
  like it lands on.

## Image

Issue #15, milestone M1. This is four pieces: an `ImageManager` that answers `ImageShadowNode`, a decode pipeline
that never runs on a frame thread, a bounded cache the painter reads, and a damage path for the one event in this
renderer that no Fabric mutation stands behind — a decode finishing.

### The pipeline, end to end

```text
<Image> props
  → ImageShadowNode::getImageSource        picks the source and stamps the laid-out size onto it
  → ImageManager::requestImage             queues the decode, returns an ImageRequest
  → ImageState                             the chosen ImageSource + that request, mounted
  → RetainedScene::writeNode               read off the state and the props into SceneNode::image,
                                           with the pixels the cache already has for that source
  → SceneSnapshot                          SceneImageContent on the primitive, opacity folded in
  → ScenePainter::paintImage               the node's own pixels, fitted and clipped to the frame

  decode worker thread → ImageCache → decode listener → LinuxMountingManager::damageImageSource
                                                     → the pixels, onto every node drawing that URI
```

The pixels travel with the node, and they are the only thing in the scene that is not a number or a string:
`SceneImageContent::pixels` is a `std::shared_ptr<void>`, so `RetainedScene` still links no Skia and the whole of
the image model stays inside the coverage gate, and the painter casts it back to `SkImage` where Skia is linked.
That is upstream's own type erasure — `ImageResponse` carries its bitmap the same way and for the same reason.

The scene asks `decodedImagePixels` for a source at two moments and never at paint time: when it mounts a node,
which covers a source decoded before this node existed, and in `damageImageSource`, which covers a decode that
finished after the node mounted. A frame therefore draws the pixels its nodes were holding when it was
snapshotted, which is what makes the two guarantees of issue #108 hold: **an eviction cannot blank a mounted
node** — react-native-macos [#921](https://github.com/microsoft/react-native-macos/issues/921) is what that looks
like when it can — and **the decoded bitmap is owned by the nodes drawing it and by the cache, and by nothing
else**, so the last node to drop a source, once the cache has evicted it too, is what frees its bytes.

The source is read off `ImageState`, not off `ImageProps.sources`. `ImageShadowNode` is what chooses between
several sources and what stamps the laid-out size and scale onto the one it chose, and that is the source
`requestImage` was given and therefore the source the decoder is filling the cache with; reading the props would
be a second answer to the same question. `resizeMode` and `tintColor` come off the props, because neither reaches
the state.

### Replacing the upstream stub

`react/renderer/imagemanager/platform/cxx/.../ImageManager.cpp` is marked `// Not implemented` and returns a
request nothing ever completes — the second of the two real C++ gaps `docs/research/prior-art.md` §2.4 names.
Replacing it is the same **source-list edit at our own `add_subdirectory` call site** the `TextLayoutManager` swap
uses, in `packages/core/CMakeLists.txt`, against `react_renderer_imagemanager` instead. `ImageContent.cpp`,
`ImageManager.cpp` and `ImagePipeline.cpp` join that object library; no vendored file is edited; the configure
fails loudly with a named error if the stub ever moves; and `-DRNL_ENABLE_SKIA=OFF` keeps the stub, so the
sanitizer presets and the Hermes-free `test` configure link no Skia and an `<Image>` there simply never paints.

Replacing the definition rather than subclassing `ImageManager` is deliberate, and it is why nothing inserts an
`"ImageManager"` entry into the context container. `ImageComponentDescriptor` resolves its manager with
`getManagerByName<ImageManager>(contextContainer, "ImageManager")`, which **constructs**
`std::make_shared<ImageManager>(contextContainer)` when that key is absent. Neither shipping platform registers
under it either; iOS and Android inject their loaders under their own keys from inside the manager. Replacing the
definition therefore gives every descriptor this implementation with no registration step and no second
implementation to disagree with.

### Threading, and what the frame thread is promised

`requestImage` runs during layout, on whichever thread commits. It queues the URI and returns immediately; one
process-wide worker thread does every decode. A frame is therefore never blocked on a codec, which is the whole
acceptance criterion, and the painter draws whatever is in the cache at the moment it asks — a source that has
not finished decoding draws nothing at all rather than stalling the frame.

Two requests for the same URI decode once: the second joins the first's completion list. The queue, the cache,
the completion lists and the listener live under one mutex, and **nothing but bookkeeping happens under it** — a
hash lookup, a set insert, a deque push or pop, a `std::function` move, and the cache insert whose eviction loop
is bounded by the entries the cache is holding. Reading the file, running the codec, calling the completions and
calling the listener are all outside it. A thread that blocks on this mutex therefore waits on microseconds of
pointer work rather than on a decode, which is why `waitUntilSettled` can pass through it without putting its
budget at risk. The listener may also take the mounting manager's lock without inverting a lock order.

`PendingImageDecodes` carries the only other mutex here, and the order between the two is one-way:
**whenever both are held, the pipeline's mutex is taken first and the counter's inside it**, which is
what `requestImageDecode` does when it counts a decode inside its own critical section. `waitUntilSettled` takes
the same two in the same order but sequentially rather than nested — it releases the pipeline's before it takes
the counter's, because the worker needs the pipeline's to publish. The reverse, the counter's held while the
pipeline's is taken, happens nowhere.

`ImagePipelineState` is a function-local static exactly like the text pipeline's `FontCollection`, and its
destructor stops and joins the worker before any member the worker touches is destroyed. That is what makes a
function-local static safe to hand a thread.

### Damage, because a decode is not a mutation

Every other thing that changes the picture arrives as a `ShadowViewMutation`, and *Damage tracking* accounts for
it. A decode does not: no shadow node changed, so Fabric emits nothing. The pipeline therefore calls one listener
with the URI it just decoded **and the frames it decoded into**, `FabricHost` installs a listener that calls
`LinuxMountingManager::damageImageSource`, and that attaches those frames to every node drawing that URI and
damages their subtree extents under the scene mutex. The next `takeFrame` hands the frame thread that damage with
the scene it belongs to, which is the same atomic pair every other mutation goes through.

The frames are handed over rather than looked up again, and that is load-bearing rather than tidy: **the cache is
allowed to refuse them**. One animation can be larger than the whole capacity, `ImageCache::insert` drops such a
source on the floor by design, and a listener that answered by asking the cache would hand the scene null and
paint an oversized GIF as an empty box. Admission decides what a *later* mount finds without decoding again; it
does not decide whether this decode reaches the screen. A source the cache refused is then owned by the nodes
drawing it and by nothing else, which is the lifetime rule of #108 with the cache's share of it left out.

The listener is process-wide and installed by `FabricHost`, under `RNL_ENABLE_IMAGES` — the definition only
exists when the swap above happened. It is cleared in `~FabricHost` so a decode that lands after a host is gone
damages nothing.

A headless run has no run loop to notice that damage, so `BundleRunner` settles the decode queue with
`waitForPendingImageDecodes` **before every read of the scene**, not before the paint: the completion is what
hands the nodes their pixels, so a scene read first would carry none. Settling also makes an image golden
deterministic — without it the same bundle would produce a picture that depends on how fast a codec ran.

#### What settled means (#296)

Settled is **not** "the codec is done". `PendingImageDecodes` in `ImageContent.h` counts a decode from the moment
`requestImageDecode` queues it to the moment the worker has called every completion *and* the decode listener,
and `waitForPendingImageDecodes` waits for that count to reach zero. Both ends of that interval are the fix for a
regeneration that came out different on a loaded machine:

- **The publish end.** The pipeline used to clear an `isDecoding` flag inside the same lock that took the
  completion list, and only signal after publishing. A settle entering in between found its predicate already
  true and returned without blocking, so the golden was rasterised with the pixels cached but attached to no
  node, and the tile came out blank. Widening that window to 5 ms turns `aspect-ratio.png` into two further
  distinct PNG files — one blank tile at 3966 bytes, both blank at 3312, against the correct 4752 — which is
  what #296 saw twice on `scroll-first-frame.png` and once on `aspect-ratio.png` at natural width.
- **The request end.** Counting from the request rather than from the worker picking the URI up is what makes a
  decode asked for by a *later* commit than the one a runner waited for still hold the settle open.
- **The registration end.** Registering a URI and counting it are two writes, and a wait that read the count
  between them would see a zero the registration had already invalidated. `waitUntilSettled` therefore takes the
  pipeline's own mutex — the one `requestImageDecode` registers under — and releases it again before it blocks,
  so a request in flight when a settle begins is ordered before that settle rather than raced against it. It is
  released first because the worker needs that same mutex to publish, which makes this the one path that holds
  the two in sequence rather than nested; the order between them is the same one `requestImageDecode` nests them
  in, pipeline's before counter's.

`PendingImageDecodesTest` in `packages/core/tests/ImageTest.cpp` holds the contract: a decode published after the
commit is visible the instant the settle returns, a requested decode times its budget out rather than settling,
a second request after a settle reopens it, and a request still inside its registration's critical section when a
settle begins is counted rather than missed. With the fix, twenty consecutive `RNL_UPDATE_GOLDENS=1`
regenerations under twenty-way CPU load produced byte-identical output for all 38 goldens, the four with images
(`aspect-ratio.png`, `image.png`, `animated-image.png`, `scroll-first-frame.png`) included.

#### The settle also drains JavaScript (#301)

Settling the decode queue is not settling the picture: `ImageManager::requestImage` attaches a minimal load
observer — `ImageLoadEventObserver` in `RetainedScene.cpp`, the one slice of issue #15 (Image events) this fix
needs — that fires `ImageEventEmitter::onLoad` from `didReceiveImage`, on the decode worker thread, the instant a
source's request completes. `onLoad` reaches JavaScript through the same `EventDispatcher` every other event
does, and this platform's `EventBeat` is induced rather than ambient (see *Frame clock*): nothing delivers a
queued event until `induceEventBeat` says a frame happened, headless or not. A settle that only waits on
`PendingImageDecodes` can therefore return, and a runner can read the scene, before an `onLoad` handler that
changes a prop has even been told its image loaded, let alone before the commit that handler makes has landed.

`BundleRunner`'s `finishFabricRun` closes that window with `settleImageDecodesAndJavaScript` in
`ImageContent.h`/`.cpp`: settle the decode queue, then induce the event beat and run `runUntilQuiescent` — the
same timer drain #240 added — and check `takeFrame().damage` for a commit that drain produced; if one landed,
settle and drain again, since that commit could itself have requested a decode. The loop is bounded by
`kMaximumJavaScriptSettleIterations` so a handler that never quiets down is a reported give-up rather than a
hang. The two steps are injected as callables specifically so `ImageJavaScriptSettleTest` in
`packages/core/tests/ImageTest.cpp` can hold the loop's contract — a fake `drainJavaScript` standing in for an
`onLoad` handler that commits — without Hermes or Skia, inside the coverage gate; `BundleRunner.cpp` itself links
both and is proven by the golden below instead.

`image-onload.js` is the fixture: an `<Image>` whose `onLoad` clones itself with a `tintColor`, committing the
tint the moment the handler runs. Before this fix, thirty consecutive `hello_react --golden` runs of it produced
two distinct PNG files — the untinted first commit, on the runs where `onLoad`'s event never reached JavaScript before
teardown drained it away, and the tinted second commit on the rest — a flake rate representative of #296's own
history rather than a rare corner. With the fix, thirty direct runs and twenty separate
`RNL_UPDATE_GOLDENS=1` regenerations through the golden harness all produced the same `image-onload.png` byte for
byte.

### The cache

`ImageCache` is a least-recently-used cache keyed by source URI, bounded at **64 MiB of decoded pixels**. The
bound is bytes rather than entries because the cost of a decoded image is its pixels and two sources can differ by
three orders of magnitude in area. An insert past the capacity evicts from the least recently used end until the
total fits, and an entry that alone exceeds the capacity is not cached at all, so one oversized image cannot flush
everything else out on its way to being evicted itself. Both a hit and an insert make an entry most recently used.

Refusing an entry is not refusing the picture. The decode listener carries its frames to the scene whether or not
the cache took them, so a source too large for the capacity — an animation whose frames sum past it, most
plausibly — still paints, and is simply decoded again the next time a node mounts it from cold. See *Damage,
because a decode is not a mutation*.

The value is a `std::shared_ptr<void>`, which is what keeps `ImageContent.cpp` free of Skia and therefore inside
the coverage gate; it is the same type erasure upstream's own `ImageResponse` uses, for the same reason. An
evicted image stays alive as long as a node is still drawing it, because every such node holds the same pointer —
see the pipeline diagram above. `ImageTest.cpp` states the whole of that lifetime, including a fifty-screen
mount-and-unmount loop that ends with as many bitmaps alive as the cache has entries, and no more.

### Sources

| Source | Handled how |
| --- | --- |
| `data:<type>;base64,<payload>` | Decoded in `ImageContent.cpp`, then handed to Skia as an `SkData`. Only base64 is accepted, which is the only form React Native's tooling emits. |
| `file:///absolute/path` | The scheme is stripped and the rest is a path. |
| `/absolute/path` | A path already. |
| `relative/path.png` | Resolved against `RNL_BUNDLED_ASSET_DIR`, an absolute path baked in at configure time pointing at `packages/core/assets`. |
| `http://`, `https://` | Downloaded, then decoded like a `data:` URI (#79). |
| Any other scheme | Unsupported. One line on stderr, no decode, nothing painted. |

A remote source is downloaded on a `CurlHttpClient` the pipeline creates for the first one, the same client
`fetch` uses, with redirects followed and the body buffered whole. The download runs on that client's thread and
the decode worker only sees the finished bytes, so a slow server never holds up the local decodes queued behind
it. A transfer error or a status other than 2xx fails the source, which reaches `onError`. That includes a
404 whose body happens to be an image. That is what makes `<Image source={require(...)}>` work
from a `dev=true` bundle, where Metro serves each asset at an `http://` URL. `RemoteImageTest` proves a download,
a 404 and a stalled server against a loopback server (`tests/LoopbackHttpServer.h`). The `dev-image` e2e scenario
loads an asset from a real Metro and swaps it with a Fast Refresh edit. There is no HTTP cache yet: a source the
decoded-image cache evicted is downloaded again. A download that takes longer than 60 seconds (NSURLRequest's
default) fails. A source's `headers` are not sent, and the client's cookie jar is its own rather than `fetch`'s,
so an image behind a session cookie or an `Authorization` header fails with its HTTP status.

`RNL_BUNDLED_ASSET_DIR` is the same placeholder `RNL_BUNDLED_FONT_DIR` is, for the same reason: there is no asset
packaging, and inventing one before the CLI exists is the kind of scaffolding the Prime Directive rejects. Real
asset packaging belongs with M3.

`ImagePixels.cpp` holds the decoders. PNG, JPEG and GIF use Skia's own codecs, compiled into `libskia.a` with libpng,
zlib and libjpeg-turbo, and passed to `SkCodec::MakeFromData` as an explicit list so the supported set is visible in
the source. The archive has no WebP codec, so WebP uses the system's libwebp (#1059): `libwebp` on Arch, `libwebp-dev`
to build and `libwebp7` to run on Debian and Ubuntu.

`decodeImagePixels` is the one function for everything that needs plain pixels: encoded bytes in, width, height and
RGBA8 out, straight or premultiplied, from any thread. Image files are untrusted input. A picture that declares more
than 128 Mi pixels (512 MiB decoded) is refused before its pixels are allocated, for `<Image>` too, and a WebP that is
broken or cut short decodes to nothing. WebP colour profiles are ignored: the pixels are drawn as sRGB. The `image-webp`
golden shows lossless and lossy WebP next to the PNG they were made from, then a 4x2 picture with transparency, whose
invisible orange pixel must not tint its neighbours. `cwebp` made the first two assets from `rnl-test-image.png`
(`-lossless -exact -m 6` and `-q 60 -m 6`).

### Props implemented

| Prop | How it is implemented |
| --- | --- |
| `source` | The first — or best-fitting — entry of `ImageProps.sources`, chosen by `ImageShadowNode` and read back off `ImageState`. |
| `resizeMode` | `cover`, `contain`, `stretch`, `center` and `repeat` are `imagePlacement` in `ImageContent.cpp`: a destination rectangle from the frame and the decoded size. `none` maps onto `center`, because both draw at the natural size. |
| `tintColor` | `SkColorFilters::Blend` with `SkBlendMode::kSrcIn`, so the image becomes a silhouette in that colour. The inherited opacity is folded into the tint's own alpha. |
| `opacity` and every `<View>` paint prop | `ImageProps` derives from `ViewProps`, so backgrounds, borders, radii, transforms and clips are exactly *View props fidelity*. The image is drawn after the background and before the border, because React Native draws borders inside the frame and therefore over the content. |
| `borderRadius` | The image is clipped to the same rounded rectangle the background is filled with, so `cover` overflow and rounded corners are cut by one clip. |
| `blurRadius` | `SkImageFilters::Blur` on the same paint the decoded pixels draw with, sigma `blurRadius / 2` — the CSS-to-Gaussian conversion *Shadows (#67)* already documents for `SceneShadow`, applied here to an `<Image>`'s own pixels instead of its box shadow. |
| `capInsets` | `SkCanvas::drawImageNine` — nine-slice. See *`capInsets`: nine-slice* below. |
| `defaultSource`, `loadingIndicatorSource` | One slot, drawn until the real source decodes. See *`defaultSource` and `loadingIndicatorSource`* below. |

`repeat` is the one mode that is not a single `drawImageRect`: the placement rectangle is the first tile, and a
repeating shader anchored at it fills the frame.

`blurRadius` blurs the decoded pixels, still or animated, and nothing else: it is an `SkImageFilter` on
`paintImage`'s paint, so the canvas clip that already cuts the unblurred image to the node's border box cuts the
blurred one identically — the blur never reaches past the frame, and the node damages nothing more for having one.
`blurRadius: 0` sets no filter at all, the same `nullptr`-for-zero rule `toBlur` uses for shadows, so it is the
plain image, byte-identical to before this prop was implemented.

### `capInsets`: nine-slice (#258)

`capInsets` is React Native's nine-patch: four edges cut from the decoded image that are never scaled, and a
centre region between them that alone stretches to fill whatever the frame does not fill. `hasCapInsets` and
`capInsetsCenter` in `ImageContent.cpp` are the whole of the geometry, deliberately kept Skia-free so they stay
inside the coverage gate: `capInsetsCenter` takes the decoded image's own size and the `capInsets` edge insets and
returns the centre rectangle in the image's own pixel space, clamping each pair of opposing insets so neither can
claim more than the image has on its axis — a `capInsets` larger than the image shrinks the centre to zero rather
than going negative. `ScenePainter.cpp`'s `paintImage` rounds that rectangle to an `SkIRect` and calls
`SkCanvas::drawImageNine`, which does the actual stretching.

Nine-slice takes priority over `resizeMode` whenever `capInsets` is non-zero on any edge — the same precedence
iOS' `resizableImage` gives a capped image — because `resizeMode` has nothing left to place once the four edges
and the centre are each stretched to fill their own share of the frame. `tintColor`, `blurRadius` and the
inherited opacity apply to a nine-sliced image exactly as they do to a placed one: they are the same `SkPaint`,
only the draw call changes.

### `defaultSource` and `loadingIndicatorSource` (#258)

The two are one slot on this platform: whichever is configured is resolved and decoded exactly like the real
source, and drawn in its place for as long as the real source has not decoded — `defaultSource` wins when both
are set, because it is the one of the two most apps configure as an always-there placeholder rather than as a
loading affordance specifically. Neither has its own affordance (a spinner, a fade): the placeholder is simply a
second decoded source a node can draw, keyed by its own URI on the same cache and the same pipeline the real
source uses.

`ImageState` only ever carries the source `ImageShadowNode` chose from `source`, so `ImageManager::requestImage`
never sees a placeholder and never requests its decode. `RetainedScene::readImageContent` does instead, through
`RetainedScene::setPlaceholderImageDecodeRequester` — a second injected function beside
`setDecodedImageProvider`, wired by `FabricHost` to `requestImageDecode` directly because `FabricHost.cpp` is
already on the Skia side of the boundary `ImageDecoder.h`'s split exists for. A placeholder already in the cache
needs no request; one that is not gets asked for on every mount or update where the real source still has not
decoded, and `requestImageDecode`'s own in-flight guard is what keeps that from queuing the same decode twice.

`RetainedScene::damageImageSource` matches a decode's URI against a node's real source and its placeholder
independently, because the two decode on their own schedules: the real source completing after the placeholder
replaces `frames` and stops the placeholder being drawn without either decode having to know about the other, and
the reverse — the placeholder decoding while the real source is still pending — only touches `placeholderFrames`.

### Animated GIF (#257)

An animated source is decoded whole. `SkCodec::getFrameCount` above one sends the decode down
`decodeAnimatedImage`, which composes every frame into its own `SkImage` and reads the per-frame durations and the
loop count off `SkCodec::getFrameInfo` and `getRepetitionCount`. GIF is the one animated format this build has:
`SkGifDecoder` is in `libskia.a`, over the decoder Skia vendors. Animated WebP is not decoded, and APNG is not in Skia.

A source is therefore one cache entry with N frames, accounted for the bytes of all of them, and a node drawing it
holds every frame for as long as it draws it — the lifetime rule of #108 with N bitmaps instead of one. Composing
the frames is Skia's own recipe: a GIF frame is decoded into the pixels of the frame it depends on, so the buffer
is carried forward and `SkCodec::Options::fPriorFrame` names it whenever the dependency is the frame immediately
before, which is the common case and the one that keeps the decode linear. A frame that fails to decode ends the
animation there rather than failing the source, which is what a browser does with a truncated GIF.

**Which frame is on screen is a function of elapsed wall-clock time and the durations in the file, and of nothing
else.** That is the whole schedule, and it is `animatedImageFrameIndex` in `ImageContent.cpp`, inside the coverage
gate:

```text
elapsed ≥ total × (repetitionCount + 1), and the count is not "forever"  → the last frame, held
otherwise                                                               → the frame whose duration
                                                                          contains elapsed mod total
```

`repetitionCount` is Skia's: the number of plays *after* the first, so `0` plays once and `-1`
(`kAnimatedImageRepeatsForever`) never stops. Nothing in this counts display refreshes, which is deliberate:
core[#33039](https://github.com/facebook/react-native/issues/33039) is a GIF running at twice its speed on a
120 Hz device because the next frame was scheduled on the next vsync rather than when its duration elapsed. Here a
120 Hz display asks twice as often and sees the same frames go by at the same instants; `ImageTest.cpp` states
that as the two rates producing one sequence.

`RetainedScene::advanceImageAnimations` is the per-frame side. It walks the nodes once, adds the frame's
milliseconds to each animated `<Image>`'s own elapsed time, and damages the ones whose frame index changed —
`clippedPrimitiveBounds`, the node's **own** primitive cut by the clips it inherits, so a looping GIF repaints its
own rectangle per frame and nothing else (#12). Deliberately not `subtreeExtent`, which every mutation uses: that
is the union over the node *and its descendants*, so an `<Image>` with children would damage a rectangle covering
them too, and the union would be an odd thing to repaint for a bitmap that changed inside its own box. `LinuxMountingManager::advanceImageAnimations` takes the scene mutex
around it and flags pending damage, which is the fourth signal *Frame clock* already lists reaching
`hasPendingWork`; `WindowSession::deliverInput` calls it once per frame beside the caret blink, and
`BundleRunner`'s `--animated-image` mode calls it a fixed number of times at a fixed 60 Hz step so a golden of a
GIF is reproducible.

**A clipped-out animation does not run.** If `clippedPrimitiveBounds` finds nothing left of the node — an
`overflow: hidden` ancestor has cut it away entirely — the advance skips it: no elapsed time accumulates, so no
frame is scheduled and nothing is damaged, and the first advance after it is visible again resumes from the frame
it paused on rather than from wherever the wall clock would have carried it. It is the same rectangle the damage
uses, and for the same reason it is the node's own: an image scrolled off screen whose child happens to stay
inside the clip is still an image nobody can see, and a subtree extent would have kept it decoding frames
forever. An update that does not change the source keeps its place
for the same reason: `<Image>` props change for reasons that have nothing to do with the source, and a GIF that
restarted on every re-render would be core#46810 in a different disguise.

`resizeMode`, `tintColor`, `borderRadius` and the rest are untouched by any of this. The frame index only chooses
which `SkImage` `SceneImageContent::pixels` carries; every frame then goes through the same `paintImage` a still
image does, which is what keeps core[#42132](https://github.com/facebook/react-native/issues/42132) — a GIF drawn
wrong under `resizeMode: repeat` — from having a place to happen.

The fixture is `packages/core/assets/rnl-test-animation.gif`, written by
`packages/core/scripts/make-test-animation.ts` (`bun run --filter @react-native-linux/core assets:test-animation`): an
8x6 GIF89a of four frames, a hundred milliseconds each, looping forever, whose four quadrants rotate through the
same palette the still asset uses. It is 241 bytes because its pixels are literal LZW codes separated by clear
codes rather than compressed, which is a thirty-line encoder with no dictionary to get wrong. The golden is
`packages/core/goldens/animated-image.png` from `test-bundles/animated-image.js`, rendered after twenty 60 Hz
frames — 333 ms, which the four 100 ms frames put on the last of them, and the rotation makes which one that is
readable at a glance.

### Fidelity limits

Each is deliberate, and each is a thing to fix rather than a thing to argue about:

- **No `http` or `https` image sources.** `fetch` and `XMLHttpRequest` work (see *Networking (#79)*), but
  `<Image>` does not load through that client yet. A remote source is not a decode that failed; it is a decode that
  was never attempted. `source.headers` is one instance of this rather than a separate gap: upstream's own
  `fromRawValue<ImageSource>` already parses it onto `ImageSource::headers`, but nothing passes it to a fetch, so it
  is read and never used. Owned by #79's remote-image slice, not tracked as its own deviation.
- **Animated GIF only.** See *Animated GIF (#257)*. Animated WebP fails to decode, and APNG, which
  is not in Skia, decodes to its first frame at best.
- **No `srcSet` or scale selection.** `ImageShadowNode` picks the best area fit among several sources and we paint
  what it picked, but nothing here reasons about `scale` or a device pixel ratio, because there is no fractional
  scale support yet either.
- **No `objectFit`.** It is a style-only TypeScript type in this React Native pin with no runtime prop behind it
  on any platform — `ImageProps.cpp` parses no `objectFit` key, so there is nothing upstream to alias. Reading it
  would need a raw-prop channel `ImageProps` does not expose short of forking the non-stub `ImageProps.cpp`/`.h` —
  a materially bigger and differently-reviewed change than the source-swap convention this file uses for actual
  stubs like `ImageManager.cpp` — or building the whole tree with `RN_SERIALIZABLE_STATE`, which would put
  `folly::dynamic` serialization on every `Props` object on every commit for the sake of one alias prop. Filed as
  #69 rather than decided here, so a props-plumbing change gets its own review.
- **`onLoad` fires; `onLoadStart`, `onLoadEnd`, `onError` and `onProgress` do not.** The `ImageResponseObserverCoordinator`
  upstream builds for every request **is** completed or failed by the decoder, so the state is truthful and these
  events are a matter of emitting them from an observer rather than of plumbing. `onLoad` is wired — see *The
  settle also drains JavaScript (#301)* — because the golden proof for that issue needed a real handler to race
  against; the rest stay unobserved until issue #15 (Image events) gives them the same treatment.
- **The image fills the border box, not the padding box.** iOS and Android inset the content by padding; here
  `padding` on an `<Image>` moves nothing.
- **`overlayColor`, `fadeDuration` and `progressiveRenderingEnabled` are ignored.** `capInsets`, `defaultSource`
  and `loadingIndicatorSource` are implemented; see *`capInsets`: nine-slice (#258)* and *`defaultSource` and
  `loadingIndicatorSource` (#258)*.
- **A failed decode is not retried and not remembered.** The next commit that changes the source requests it
  again; nothing polls. A `defaultSource` or `loadingIndicatorSource` therefore stays on screen for a source that
  keeps failing, which is the correct picture rather than a stale one: nothing else was ever going to replace it.
- **The cache has no hit-rate probe**, for the same reason the text measure cache has none: there is nowhere to
  report a number to until #20.

## ScrollView

Issue #16, milestone M1. ADR-0001 already records this one as an accepted risk — *"ScrollView physics fidelity is
hand-written and will feel wrong for a long time"* — because React Native's scrolling semantics are `UIScrollView`
semantics and a GPU canvas gets nothing free from a scrolled-window widget. This is the first slice of it: the two
axes, the clip, wheel and touchpad input, the deceleration curve, and `onScroll`. The deferrals are at the end and
each names what it would take.

Upstream owns more of this than any other component so far. `ScrollViewShadowNode` lays children out relative to
the ScrollView and never moves them; the scroll position lives in `ScrollViewState::contentOffset`, which
`getContentOriginOffset` already subtracts for hit testing and view culling; and `ScrollViewEventEmitter` already
has every event. **There is no cross-platform scrolling**: every platform is expected to move that number itself
and emit those events from it, which is exactly what `RCTScrollViewComponentView` does on iOS from
`scrollViewDidScroll`. So the platform contribution is three pieces and nothing else.

### The pipeline, end to end

```text
wl_pointer.axis / axis_discrete / axis_stop
  → WaylandSeat                    queued raw, with the last pointer position attached
  → InputQueue                     deltas summed per axis; the axis event behind a notch dropped
  → FabricHost::dispatchInput      the frame is split: scroll here, pointer there
  → ScrollController::route        findNodeAtPoint, then the deepest ScrollView above the hit node
  → ScrollController::advance      one frame of ScrollPhysics per axis, per ScrollView
      ├─ LinuxMountingManager::setScrollOffset   contentOffset into the scene, for this frame's picture
      ├─ ConcreteState::updateState        contentOffset back into the shadow tree
      └─ ScrollViewEventEmitter            onScroll, onMomentumScrollBegin, onMomentumScrollEnd
  → UIManagerAnimationBackend::trigger  an Animated.event value bound to contentOffset, applied in this frame
                                        — see *Event-driven Animated (#131)*
  → FabricHost::induceEventBeat    both of those flush on the JavaScript thread together
  → commit                         JavaScript and layout learn the offset; the scene keeps its own
  → SceneSnapshot                  children composed from the frame origin minus contentOffset, clipped
```

### The physics, and what the constants mean

`ScrollPhysics.{h,cpp}` is pure arithmetic over doubles — no React types, no Skia, no threads — which is what puts
it inside the coverage gate. Everything that can be numerically wrong lives there.

| Constant | Value | Where it comes from |
| --- | --- | --- |
| `kDecelerationRateNormal` | `0.998` | `UIScrollViewDecelerationRateNormal`. `processDecelerationRate.linux.ts` resolves `"normal"` to it, and `"fast"` to `0.99`, because upstream names no rate for Linux (#1012); `BaseScrollViewProps::decelerationRate` carries it unchanged, so the prop is read rather than remapped. |
| `kDecelerationRateFast` | `0.99` | `UIScrollViewDecelerationRateFast`, the same way. |
| `kWheelNotchDistance` | `40.0` points | Ours. A notch has no distance on iOS because iOS has no wheel. |
| `kWheelEaseMilliseconds` | `200.0` ms | Chromium's `kInverseDelta` duration, which its wheel uses, for up to 120 pixels. |
| `kMinimumMomentumTravel` | `0.5` points | Ours. When less than half a point of travel is left, the glide ends. |

**The rate is per millisecond, not per frame.** Momentum at `v` points per millisecond is at `v * rate^t` after `t`
milliseconds, and one frame advances by `v * (rate^dt - 1) / ln(rate)` — the exact integral over the frame rather
than a rectangle of it. Two things follow, and both are asserted in `ScrollTest.cpp` rather than claimed here:

- **The distance is frame-rate independent.** A 120 Hz window and a 60 Hz one travel the same distance for the
  same flick, and a dropped frame changes when the content arrives rather than where it stops.
- **The per-frame factors at 60 Hz are `0.998^16.667 = 0.967184` and `0.99^16.667 = 0.845771`.** Those are the
  numbers to compare against a per-frame implementation elsewhere; they are not what this code stores.

Three consequences of that shape are worth stating because they are why it is this short:

- **`velocityForTravel(distance, rate)` is the inverse of the momentum integral.** It aims a glide at a snap point
  or at the destination of an animated `scrollTo`.
- **The stop threshold costs frames, not distance.** When under half a point of travel remains, the remainder is
  applied in that same step and the velocity is zeroed, so a fling always covers the full analytic distance of its
  velocity. That is what makes a scrolled golden reproducible: the settled offset is `notches × 40` and not
  `notches × 40` minus whatever the threshold happened to swallow.
- **`decelerationRate` values the curve is undefined at are clamped, not rejected.** React Native accepts `0`
  ("stop the moment the finger lifts") and `1` ("never stop"), and both divide by `ln(rate)`. They resolve to
  `0.5` and `0.9999` per millisecond, which are the two ends of the range where the integral is finite.

**A wheel notch does not go through that curve** (#1031): at `0.998` its 40 points took 2.2 seconds. It eases to a
target instead, in 200 ms whatever `decelerationRate` says, on the cubic from the current offset and velocity to the
target at rest. That is Chromium's behaviour; GTK 4 jumps.

- Another notch moves the target by 40 points, keeps the velocity and takes 200 ms again, so *n* notches travel
  *n* × 40 points and one down and one up end where they began. The ease is shorter when the content already moves
  too fast to stop at the target without overshooting it.
- A finger takes over at once, a `scrollTo` replaces the ease, and a notch ends a fling 40 points further on, or
  stops it and goes 40 points back. A `maintainVisibleContentPosition` correction moves the target with the content,
  and every frame clamps it to the content that is mounted.
- Snapping waits for the ease to end, so notches add up past the middle of a page. It starts in that same frame, so
  the ease and the snap are one momentum bracket.

`packages/core/e2e/scroll-wheel-notch.json` is the proof: one notch, three in quick succession and one back on a list
at the `normal` rate each rest where they should and in under a second.

**A press during a glide reaches the row under it** (#1104). On a phone a finger stops the glide, so React Native's
`ScrollView` keeps that press for itself until 16 ms after the glide. Here a press does not stop the glide, and the
click was lost. The Linux bundle drops that check, and scroll events carry `responderIgnoreScroll`, as on Android, so
content that moves under a held press does not end it. A wheel turn during the press still does (#244).
`packages/core/e2e/press-during-glide.json` clicks during a glide and right after its end, holds a press past the end,
drags off the row and turns the wheel under a held press. Its `-120hz` twin repeats the two clicks.

A touchpad does not go through the momentum curve either while the fingers are down: `wl_pointer.axis`
deltas move the content one-to-one, and the velocity they imply over their frame is tracked so that the
`axis_stop` that follows starts the fling from it. A frame in which the fingers were still therefore flings
nothing, which is correct, and it relies on libinput sending `axis_stop` in the same display frame as the last
delta — which it does, since it emits it immediately after the fingers lift.

`axis_source` is bound and ignored. `axis_discrete` is what a wheel sends and `axis_stop` is what a finger sends,
and those two already are the whole distinction, so consulting a third event would add a state machine and no
information. The one thing the queue does need to know is that a `wl_pointer` frame carrying a notch sends
`axis_discrete` **and** an `axis` measuring the same notch in units nobody standardises, so a continuous delta
directly behind a discrete one on the same axis is dropped as the duplicate it is.

### Routing, and why it is not the pointer's target

`ScrollController::route` asks the retained scene what is under the pointer and then walks up the committed shadow
tree: `ShadowNodeFamily::getAncestors` returns the path from the root down as (parent, child index) pairs, and the
first enabled `ScrollViewShadowNode` found walking that path backwards whose content overflows it on the event's axis
by a point or more is what scrolls. So a wide code block in a chat reply takes a sideways gesture and leaves a vertical
one to the chat (#840). Overflow decides, not the offset: a ScrollView at its end stop keeps the wheel. When nothing on
the path can scroll on that axis, the gesture does nothing. When a commit that is not mounted yet has already replaced
the view on screen, the committed tree is hit-tested instead, so the gesture is not lost.

Drift that `ScrollAxisLock` filters out is dropped before this walk, so it cannot begin a drag on the view that
scrolls the other way. `TextInputController` filters with a lock of its own, so a field ignores the same drift.

`FabricHost::dispatchInput` hands the whole frame to both routers, and each ignores what the other owns: the
scroll controller routes scroll events only, and the input dispatcher hit-tests everything except a scroll, which
it gives to `PointerRouter::cancelPressForScroll` and to nothing else (#244, *A scroll cancels the press it
started under*). Nothing is hit-tested twice, because a scroll never reaches the dispatcher's hit test. Both read the
retained scene: the committed tree places scrolled content where JavaScript last heard it was, so a wheel answered from
it would reach a view the screen has already scrolled away while JavaScript is busy (#1029).

### Programmatic scrolling (#109)

`scrollTo(x, y, animated)` and `scrollToEnd(animated)` arrive as `dispatchCommand`, which fills a queue on the
JavaScript thread under the mounting mutex. **`FabricHost::advanceScroll` drains that queue at the top of every
frame**, before the physics runs, so a command committed since the last frame is applied by this one rather than
by the one after it. Nothing drained it before this issue: the queue was filled and never read.

What a command turns into is `scrollToDestination` in `ScrollPhysics.h`, which is arithmetic and therefore inside
the coverage gate:

- **A `scrollTo` to the offset the content is already at is not a scroll.** It produces no work, so nothing moves,
  so the cadence emits nothing — no `onScroll` and no momentum bracket. That is the rule
  [core#34327](https://github.com/facebook/react-native/issues/34327) landed after a library built on Paper's
  behaviour looped forever on iOS Fabric, and it needs no special case here: the cadence emits on movement.
- **The destination is clamped before it is returned**, not after the event is sent, which is the other half —
  [core#41034](https://github.com/facebook/react-native/issues/41034) is a fast scroll to the top reporting
  negative offsets to JavaScript. A target that clamps onto the current offset is therefore also no work.
- **An animated scroll reuses the deceleration curve** rather than introducing a second motion model: the velocity
  whose curve travels exactly the remaining distance is what `velocityForTravel` already answers for a snap
  point, so an animated `scrollTo` is a flick aimed at a known destination and its bracket is the ordinary
  momentum bracket.
- **A command takes the gesture's place.** Accepting one clears the finger and the release recorded for that
  ScrollView along with the settle frame the release would arm, because a `scrollTo` states where the content
  should be: without that, an unanimated command issued between a release and the frame after it would have its
  offset applied and then snapped straight off again by a settle that outlived the gesture it belonged to.
- **The destination is pending until the next frame consumes it.** `advanceTarget` reads the offset it is going to
  compare against before it advances, so an offset written straight into the state would already *be* the previous
  offset and would emit no `onScroll` for a scroll that did move.

`packages/core/test-bundles/scroll-to.js` is the trace, and each command is issued from the previous one's
`onScroll` because the event beat is the only frame boundary a bundle can see:

```text
scroll-to: asking for 120     scroll-to: topScroll at 0,120
scroll-to: asking for -400    scroll-to: topScroll at 0,0
scroll-to: asking for 0       (nothing)
```

The no-op is deliberately last: nothing can be scheduled from its event because there is not going to be one, so
**the run ending in silence is the assertion**. `kHeadlessFrameCount` is five rather than three for it — a command
issued from a frame's event is applied by the frame after it — and every extra frame is empty for a static
fixture, so no golden moved.

### Snapping, and the settle target (#239)

`snapToInterval`, `snapToOffsets`, `snapToAlignment`, `snapToStart`, `snapToEnd`, `pagingEnabled` and
`disableIntervalMomentum` are not seven behaviours. They are one number — where a flick comes to rest — and
`settleTargetOffset` in `ScrollPhysics.h` is that number, which is why they land together and why they land inside
the coverage gate:

```cpp
double settleTargetOffset(const ScrollAxisState& axis, double decelerationRate, double contentLength,
                          double viewportLength, const ScrollSnapConfiguration& snapping);
```

react-native-windows has three open issues for these props — [rnw#13150](https://github.com/microsoft/react-native-windows/issues/13150),
[rnw#13144](https://github.com/microsoft/react-native-windows/issues/13144) and
[rnw#13793](https://github.com/microsoft/react-native-windows/issues/13793) — because the scrolling widget it
wraps has no hook to override the landing point with. There is no widget here; the landing point is arithmetic we
already own, so snapping is a projection of it and nothing else.

The rules, in the order they apply:

- **The landing point is the whole remaining travel of the velocity, clamped first.** `offset + velocity / -ln(rate)`
  is the analytic distance the curve covers, and it is clamped into `[0, maximumScrollOffset]` *before* anything is
  projected onto it, for the same reason `scrollToDestination` clamps before it returns.
- **`disableIntervalMomentum` replaces that landing point with the current offset and makes the choice
  directional.** The target is the nearest snap point strictly *ahead* of the release in the direction the flick is
  going — `ReactScrollView.flingAndSnap`'s larger-offset/smaller-offset rule — so a release already sitting on a
  snap point advances to the next one rather than travelling nowhere at all. A release with no velocity has no
  direction and takes the nearest.
- **`snapToOffsets` wins over `snapToInterval`, which wins over `pagingEnabled`.** That is the order
  `RCTScrollView` resolves them in and the order the props are documented in: `snapToInterval` is *a more
  configurable alternative to* `pagingEnabled`, not a modifier on it, so `{pagingEnabled, snapToInterval: 100}`
  snaps by 100 and not by the viewport. `pagingEnabled` on its own is an interval of exactly one viewport,
  `Start`-aligned.
- **`snapToAlignment` is a shift, not a third code path.** An item `interval` long inside a `viewportLength`
  viewport is `Start`-aligned at `n × interval`, centred at `n × interval − (viewportLength − interval) / 2` and
  trailing-aligned at `n × interval − (viewportLength − interval)`. The nearest of those is
  `round((landing + shift) / interval)` clamped to the indices whose points are inside the scrollable range —
  arithmetic, so no candidate list is ever enumerated and a one-point interval costs what a page costs.
- **The two ends of the content are snap points too, but only when `snapToStart` and `snapToEnd` say so.** That is
  what makes the last partial page reachable. When one of them is false and the landing point is past the outermost
  configured snap point on that side, **nothing snaps at all** and the content settles where momentum put it, which
  is the documented "scroll freely between the start and the first offset".
- **With no snap point configured anywhere, the target is the landing point**, so the same function is also the
  plain answer to where an unsnapped flick stops.

**Nothing in it compares a float for equality.** That is [core#48393](https://github.com/facebook/react-native/issues/48393)
— `snapToInterval` and `snapToOffsets` doing nothing when the ScrollView's width is fractional — and a fractional
width is the *normal* case under `wp_fractional_scale_v1`, not the corner one. The table in `ScrollTest.cpp` holds
two rows for it: a 149.5-point viewport, and a 411-physical-pixel viewport at scale 1.25, which is 328.8 points and
is not a value any rounding of the viewport reproduces.

`ScrollController` wires it in at one place. A glide is **re-aimed** at its settle target by replacing its velocity
with `velocityForTravel(target − offset)`, so snapping introduces no second motion model, keeps the ordinary momentum bracket, and ends exactly on the snap point because
`kMinimumMomentumTravel` folds the last half point into the step that stops. It happens on **every** frame of the
glide rather than once at the release, and that is a fixed point rather than a repetition: the analytic landing
point of a decelerating velocity does not change as the curve is walked, so the second frame re-chooses the point
the first one aimed at.

**A release with no velocity still snaps.** `UIScrollView` pages on any release, not only on a flick, so a finger
that stops before it lifts has to align too — and a stationary release is exactly the case a velocity-gated re-aim
would miss. What distinguishes it from an idle ScrollView and from the offset an unanimated `scrollTo` just wrote
is that it is a *release*: `ScrollTarget::isSettlingFromRelease` is the single frame after the finger lifts, set
only when the props describe a snap point at all, and it is what `isScrollActive` reports so the frame clock
schedules that frame. Neither an idle ScrollView nor a `scrollTo` is ever dragged off its offset by the snap.

All seven props are read straight off `BaseScrollViewProps`, which the `cxx` platform's `ScrollViewProps` is a
typedef of — none of them needed parsing added. They are read for both axes rather than for the scrolling one:
`horizontal` is not modelled, and it does not need to be, because an axis with nothing to scroll has a single snap
point at zero, which is where it already is.

`packages/core/test-bundles/scroll-paging.js` is the picture and the trace: a 240x150 `<ScrollView pagingEnabled>`
over five 150-point pages, each carrying one more white square than the page above it, so the page a flick came to
rest on can be counted off the image.

```bash
hello_react --scroll-to packages/core/test-bundles/scroll-paging.js /tmp/rnl-paging.png 180 100 4
```

Four notches are 160 points of travel — ten points past page two. `packages/core/goldens/scroll-paging.png` is the
carousel at `contentOffset = (0, 150)`: page two filling the viewport exactly, its two markers level with the
markers of the pages above it. Without paging the same flick rests at 160 and page two sits ten points high, so the
golden is the assertion that the settle target moved and not merely that a scroll happened. The e2e scenario
`packages/core/e2e/scroll-paging.json` is the same flick through a real compositor: `rnl_inject` turns the wheel
four notches with `wheel down 4`, and the run's `topMomentumScrollEnd at 0,150` is the momentum bracket closing on
the snap point rather than on 160.

### Holding the visible content still (#240)

`maintainVisibleContentPosition={{ minIndexForVisible, autoscrollToTopThreshold }}` is what a chat log keeps its
place with when a message arrives above what the reader is looking at. Upstream parses it onto
`BaseScrollViewProps` as `ScrollViewMaintainVisibleContentPosition` — `int minIndexForVisible` and
`std::optional<int> autoscrollToTopThreshold`, so no parsing was needed here either — and then leaves every
platform to implement it, which is why
[rnw#13798](https://github.com/microsoft/react-native-windows/issues/13798) is still open for Fabric and why
[core#58186](https://github.com/facebook/react-native/issues/58186) is a one-frame jump on Android.

It is one number again, and the number is `maintainedScrollOffset` in `ScrollPhysics.h`, inside the coverage gate:

```cpp
double maintainedScrollOffset(double offset, const std::vector<ScrollChildFrame>& previousChildren,
                              const std::vector<ScrollChildFrame>& currentChildren,
                              const MaintainVisibleContentPosition& maintaining, double contentLength,
                              double viewportLength);
```

The rules, in the order they apply:

- **The anchor is chosen from the children as they were before the commit**: the first one at or after
  `minIndexForVisible` whose trailing edge is past the offset — the first one any part of which is visible — and
  the last child when none of them is. That is
  `RCTScrollViewComponentView::_prepareForMaintainVisibleScrollPosition`'s rule and the one Android's
  `MaintainVisibleScrollPositionHelper` picks. A `minIndexForVisible` past the last child is no anchor at all, and
  a negative one reads as the first child rather than as an index.
- **The anchor is found again by tag, never by index.** A prepend renumbers every index and renames nothing, so an
  index-based match would compare the anchor against whatever arrived in its place. What the anchor moved by is
  what the offset moves by, and the shift cancels: the anchor is painted exactly where it was.
- **An anchor the commit unmounted is not an anchor.** There is nothing left to hold still, so the offset stays
  where it is rather than moving by a delta measured against a different node —
  [core#42905](https://github.com/facebook/react-native/issues/42905) is that adjustment applied while a list
  header was being unmounted, leaving white space where it had been.
- **A shift of half a point or less is not a shift.** It cannot be seen, and adjusting for it would be an
  `onScroll` nobody asked for. Half a point is the threshold upstream uses, and it is also what keeps this off a
  float equality — the same reason the settle target has none.
- **`autoscrollToTopThreshold` overrides the adjustment entirely.** A reader already within that many points of the
  top is reading the top rather than a particular row, so a prepend takes them to the *new* top instead of pinning
  what used to be there. The offset it tests is the one from before the adjustment, which is what upstream
  compares, and it is consulted only once an adjustment is actually called for: a commit that moved nothing does
  not scroll a reader who was sitting forty points down to zero.
- **The result is clamped against the content the commit produced**, before it is returned, for the same reason
  `scrollToDestination` clamps before it returns.

The same function answers a *removal* from the start, which is
[core#52757](https://github.com/facebook/react-native/issues/52757): the anchor comes up by what was taken away and
the offset follows it back. Nothing about the arithmetic is directional.

**It is applied inside the mounting transaction, not on the frame after it (#292).**
`RetainedScene::maintainScrollPositions` runs at the end of `LinuxMountingManager::executeMount`, under the same
mutex the mutations took, and writes the adjusted offset straight into the scene those mutations just produced. So
the *first* scene that has the prepended children is also the first scene that has the offset for them: there is no
window between the mount and the next frame beat in which a displaced frame exists to be painted, which is what
[core#58186](https://github.com/facebook/react-native/issues/58186) is on Android. It runs after the last mutation
rather than during the loop because that is the first moment both lists exist at once — a prepend inserts into the
content view and need not touch the ScrollView node at all — and the previous children are kept on the ScrollView's
own `SceneNode`, so the record is per node rather than per scroll target and survives a ScrollView nobody has
scrolled.

Which children? Upstream's — the **content view**'s, `_contentView` on iOS and `getContentView()` on Android — and
in the mounting tree that is the ScrollView's last child, with no shape-guessing required. `<ScrollView>` renders
its content container with **`collapsable={false}`** (`Libraries/Components/ScrollView/ScrollView.js`) precisely
because a container carrying nothing but layout is one Fabric's view flattening would drop, so the container is
always mounted and the walk is one level, always. The first version of this fixture left `collapsable` off its
hand-built container, mounted a shape no real `<ScrollView>` mounts, and sent the walk hunting for the rows a level
up; the rule that came out of that was a child-count heuristic that anchored a one-row list on the row's own
children and therefore on nothing. The fixture now mounts what React Native mounts, and the heuristic is gone.

**The adjustment is a difference, not a position.** The frame thread scrolls while a mounting transaction runs, so the
controller's offset can have moved on by the time it reads the adjustment, and `MaintainedScrollOffset::correction`
is added to whatever it is by then. A mount can also land between that read and the controller's `setScrollOffset`,
with an offset that does not contain the correction yet. `LinuxMountingManager::setScrollOffset` therefore adds the
corrections still queued for that ScrollView, under the mutex the mount held.

The correction of a commit that shrinks the content already contains the clamp to the new size. So `ScrollController`
clamps to the sizes that are *mounted*, and `LinuxMountingManager::takeMountedScroll` hands them over together with the
corrections still queued for that ScrollView, under one lock. With the committed sizes, a frame between such a commit
and its mount would clamp first and then get the correction on top.

`ScrollController` computes none of it. It drains `LinuxMountingManager::takeMaintainedScrollOffsets` through
`FabricHost::advanceScroll`, sums the corrections in `pendingCorrection`, and adopts them in `advanceTarget` at
exactly the point the old computation stood: after the frame has read the offset it compares against, before the
physics. That placement is still load-bearing — writing the offset straight into the state would make it the
frame's *previous* position, and the commit that earned the adjustment would emit no `onScroll` for it. It acquires
through `acquireMaintainedNode` rather than `acquireNode`, which is the whole of the difference between an
interaction and a commit: `scrollEnabled={false}` refuses a wheel, a drag and a `scrollTo`, and refuses none of
them by returning null to a caller that is moving the content out from under a reader. A ScrollView with no target
yet gets one, because "never scrolled" is not "never moved": a prepend above a list resting at the top moves it
exactly as far as one resting anywhere else.

`packages/core/test-bundles/scroll-maintain-position.js` is the fixture: six rows in a content container, scrolled
120 points by three wheel notches, with two more rows prepended above them by a timer the fixture arms **from its
`onMomentumScrollEnd`** — so the prepend lands a known interval after the flick has come to rest rather than a
guessed one after the bundle started. Arming it from the first `onScroll` instead is what the first version did,
and it is wrong for the same reason a wall clock is: under a compositor the event beat runs every frame, so the
prepend landed mid-glide and adjusted an offset that was a different number on every run. Once the flick is at rest
the offset is 120 wherever the machine was, and the adjustment for the two 80-point rows is exactly 160 more. The
fixture's `decelerationRate` is `"fast"` for the same run: it travels the same 120 points and takes about a fifth
of the time, which is what leaves the compositor run time to see the prepend and the half second of quiet after it.

```bash
hello_react --maintain-position-golden packages/core/test-bundles/scroll-maintain-position.js /tmp/rnl-maintain-position.png 160 100 3
```

The flag is the assertion and the PNG is the by-product, as it is for `--damage-golden` and `--hit-paint-golden`.
`runFabricBundleAcrossPrepend` snapshots the scene once the wheel has settled and again with **no frame at all**
between it and the prepend — no `advanceScroll`, no beat, no drain — and every node that was on screen has to be in
the same place in both. That second snapshot is the mounting transaction's own output, which is the whole of what
#292 tightened: the earlier version took it one frame later, and so would have passed an implementation that let a
displaced frame exist and corrected it afterwards.

That comparison is `findDisplacedPrimitive` in `RetainedScene.h`, which is arithmetic over two snapshots and
therefore inside the coverage gate rather than in the golden rig:

- **Nodes are matched by tag, never by index**, because the prepend renumbered every index and renamed nothing.
- **A node the second snapshot does not paint at all is displaced**, not skipped. Content that was on screen and is
  gone has not stayed put, and a comparison that took a missing node for a matching one would pass a commit that
  replaced everything it was supposed to preserve while adding enough new nodes to satisfy the count.
- **A node whose size changed is not compared**, because it is not the same box any more. The content container
  grows by exactly what is prepended into it, so it is the one node that is supposed to move, and naming it would
  be a rule about this fixture rather than about the scene.

The four cases in `SceneTest.cpp` are those rules, including the prepend that drops a prior primitive. Around them
the golden adds the vacuity check: a second scene with no more primitives than the first prepended nothing and
proves nothing. The negative control is the same fixture with the prop taken off, and it fails with `tag 10 was at
(60, -60) before the prepend and at (60, 100) after it`.

`packages/core/goldens/scroll-maintain-position.png` is therefore the list *after* two rows arrived above it, and
the point of it is that it looks like the list before they did: the green row still cut off at the top edge of the
viewport, at `contentOffset = (0, 280)` rather than `(0, 120)`. The e2e scenario
`packages/core/e2e/scroll-maintain-position.json` is the same sequence through a real compositor, and its trace is
the ordering:

```text
maintain-position: topScroll at 0,120
maintain-position: topMomentumScrollEnd at 0,120
maintain-position: prepended two rows
maintain-position: topScroll at 0,280
maintain-position: settled at 0,280
```

Every one of those numbers is a property of the notch count rather than of the machine: three notches travel 120
points whatever the frame times were, and two 80-point rows are 160 more. The last line is printed half a second
after the adjustment was *reported*, from the newest offset the bundle was told about, so a controller that
re-applied the delta on every frame instead of on the commit that earned it would report an offset that kept
growing rather than that one.

The mount half is `LinuxMountingManagerMaintainPositionTest.cpp`, which drives real transactions rather than a
table and is in the coverage gate on both sides: the scene a prepend produces has every row that was on screen
still in its place (`findDisplacedPrimitive` again, with no frame in between) and reports the offset it moved to;
a ScrollView nobody has scrolled is adjusted the same way; `autoscrollToTopThreshold` takes the new top instead;
the prop absent adjusts nothing; **turning the prop off forgets the children it was watching**, because measuring
the first re-enabled commit against a layout from before the prop was turned off would adjust the offset by
everything that happened in between; **two prepends before the state catches up compound**, 120 to 300 to 500
rather than to 300 twice, and the state catching up retires the adopted offset so a later commit that moves the
offset for its own reasons is believed again; **a list of one row is anchored on that row**; and a `Delete` that
arrived without its `Remove` and a ScrollView with no children yet adjust nothing. The controller half is four
tests in `ScrollTest.cpp`: the mount's offset is adopted on the frame it arrives in and on no other, a ScrollView
with no target yet gets one, a `scrollEnabled={false}` ScrollView adopts it too and is still refused a wheel
afterwards, and an offset naming a node that is not a ScrollView is ignored.

**What this does not prove.** TSan was not run locally.

### The inset area is content (#241)

`contentInset` is the padding a `<ScrollView>` keeps *outside* its content and *inside* its scrollable range, which
is how a translucent header or a keyboard leaves the content reachable under it. The whole of it here is that the
range grows by the inset at each end:

```text
offset ∈ [ -inset.top , max(contentSize.height + inset.bottom - viewport.height, -inset.top) ]
```

The upper bound carries that `max` because content shorter than its viewport would otherwise put the end of the
range above its start and describe no offset at all. It is the clamp `maximumScrollOffset` applies, and the row
of the table it makes true is the last one below.

`ScrollAxisBounds` in `ScrollPhysics.h` is that range — the content, the viewport and the axis's two insets — and
it replaced the `contentLength, viewportLength` pair every function in the file used to take, so the clamp, the
drag, the deceleration, the settle target and the maintained offset all read one description of the range rather
than four copies of it. `minimumScrollOffset` and `maximumScrollOffset` are its two ends, and with a zero inset
they are `0` and `content - viewport`, which is exactly the range that file had before the prop existed.

The rules that follow, each a row of the table in `ScrollTest.cpp`:

- **The inset area scrolls.** An offset between `-inset.top` and zero is a legal resting place, so a wheel notch
  delivered while the content is at the top moves it, and momentum into either inset stops dead at the inset's
  end rather than at the content's. [core#54123](https://github.com/facebook/react-native/issues/54123) is the
  +14 regression this is the absence of: as of 0.81 scrolling *on the inset area* did nothing, because the
  scrollable rectangle had become the content box.
- **`scrollToEnd` lands on the adjusted content end**, `contentSize + inset.bottom - viewport`, because it asks
  `maximumScrollOffset` for the number and the inset is part of that number.
  [core#57522](https://github.com/facebook/react-native/issues/57522) is `scrollToEnd` ignoring
  `adjustedContentInset` on Fabric iOS and [core#47959](https://github.com/facebook/react-native/issues/47959) is
  the same arithmetic overshooting on Android.
- **Content shorter than its viewport rests inside its own leading inset**, at `-inset.top`, rather than above it:
  the maximum is never below the minimum, which is the clamp `UIScrollView` applies to the same case.
- **`snapToStart` names the start of the range, not the start of the content.** The inset end is the snap point on
  that side, so a flick into the top inset settles in it; with `snapToStart` off there is no snap point there at
  all and momentum settles where it stopped. Both it and `snapToEnd` are read off the props in
  `ScrollController::readSnapping` and reach `settleTargetOffset` through `ScrollSnapConfiguration` — the prop, not
  an internal rule — and the coverage ledger records them against #239's table.
- **The inset area hit-tests as content, for free.** The offset is applied once in `visitNode` — see *Pressing what
  a scroll moved* — so a negative offset translates the children exactly as a positive one does. A press on a
  child the inset scrolled into the viewport lands on that child, and a press in the inset margin, where no child
  is, lands on the ScrollView. `RetainedSceneScrollTest` asserts both against the same two coordinates at the
  content's own end, where each answers the other way round.

`contentOffset` needed no code at all: upstream's `ScrollViewShadowNode::initialStateData` seeds
`ScrollViewState::contentOffset` from the prop, and both the scene and the controller start from that
state — the scene at the mount and `acquireNode` to seed a target with it. So the first frame is already the
offset the prop asked for, which is what [web#1273](https://github.com/necolas/react-native-web/issues/1273) is
still open for, and `packages/core/goldens/scroll-inset.png` is the picture of it: a ScrollView with
`contentInset={{ top: 50, bottom: 30 }}` mounted at `contentOffset={{ x: 0, y: -50 }}`, resting at the top of its
top inset. Fifty points of bare panel above the first row is the inset; the same fixture at offset zero, which is
what a dropped `contentOffset` would paint, has the first row against the viewport's top edge instead.

`packages/core/e2e/scroll-inset.json` drives the other end through a real compositor: ten wheel notches are 400
points, the whole `[-50, 350]` range, so the run ends at 350 — the content's own end, 320, plus the 30 points of
inset below it — and then clicks twice, once on the last row the inset scrolled up into the viewport and once in
the inset margin under it, which is the ScrollView. Every number there is a property of the notch count and the
insets rather than of the machine, and the fixture's `decelerationRate` is the fast curve for the same reason
`scroll-maintain-position.js` uses it: 400 points on the normal curve takes longer to come to rest than the run
lasts.

**What this does not do.** `contentInsetAdjustmentBehavior` is still `Never` and nothing computes an automatic
inset, `automaticallyAdjustContentInsets` and `automaticallyAdjustKeyboardInsets` are parsed and ignored, and
`ScrollEvent::contentInset` is still emitted as zero — the range honours the prop, the event payload does not yet
report it. `scrollIndicatorInsets` remains part of the scroll-indicator deferral below.

### Pressing what a scroll moved (#98)

The cause behind [core#51763](https://github.com/facebook/react-native/issues/51763) and
[core#51290](https://github.com/facebook/react-native/issues/51290) — sticky headers and nested scrollers that
render correctly and ignore every press — is a hit path reading a frame the scroll has translated away from.
Here the offset is applied in `visitNode`, which the painter and the hit test both walk, so there is no second
frame to read; `RetainedSceneScrollTest` in `SceneTest.cpp` pins four consequences of that:

- **A press lands on a row where it is painted, not where it was laid out.** At an offset of 120 the row laid
  out 80 points down paints in the viewport's top band, and its unscrolled position is nothing but ScrollView.
- **The press follows the offset the scene holds this commit.** The controller writes a new offset back every
  frame it moves, and the same point answers differently before and after that write.
- **A horizontal scroller inside a vertical one composes both offsets**, and the innermost cell is what a press
  in it finds.
- **A child painted outside its parent's bounds is pressable there** unless the parent says `overflow: hidden`,
  in which case the clip removes it from the hit region exactly as it removes it from the paint —
  [core#34542](https://github.com/facebook/react-native/issues/34542) is the parent's bounds used as a hit gate
  although the child painted past them.

Sticky headers are the case not covered, because there is no sticky header to press: `stickyHeaderIndices` is a
*ScrollView* deferral, and a test of a header that cannot pin would prove nothing.

### The cadence contract (#45)

`VirtualizedList` windowing is written against a cadence rather than against a picture, so a renderer that gets
the picture right and the cadence wrong makes every list in the ecosystem look broken —
react-native-macos#1119 is twenty-four comments of that. `ScrollEventCadence` is that contract as arithmetic,
inside the coverage gate, and `ScrollController` does nothing with the five events but emit whichever ones it
names.

The five, in the order a frame emits them: `onScrollBeginDrag`, `onScroll`, `onScrollEndDrag`,
`onMomentumScrollBegin`, `onMomentumScrollEnd`. That order is `UIScrollView`'s on the frame that matters — the
release, where the drag's last movement is reported, then the drag ends, then the deceleration begins.

- **The throttle is a minimum interval, not a sampling rate.** `scrollEventThrottle` is milliseconds between
  `onScroll` dispatches; a frame that moved inside the interval is *folded into* the next dispatch rather than
  dropped, so the offset a list sees is always the newest one rather than a stale sample. Zero — which is what an
  unset prop resolves to — means every frame that moved, which is what `RCTScrollView` does with the same value.
- **A boundary always flushes.** The end of a drag and the end of momentum report the movement they are the end
  of whatever the throttle says, so the offset a scroll came to rest at is never the one nobody was told about.
- **Begin and end are paired, exactly once each**, and momentum brackets itself inside the drag bracket.

One consequence to know about: the animated graph is pushed on frames that dispatched an `onScroll` (see *Sync
props fast path*), and the driver listens to that event, so **a throttle throttles scroll-linked native-driver
animation with it**. An app that wants a header to track the scroll should leave `scrollEventThrottle` at 0,
which is the default and the fastest cadence this platform has.

### Threading, and the state write-back path

Everything the controller does runs on the platform frame thread, between `dispatchInput` and `induceEventBeat`.
That is not incidental: `ConcreteState::updateState` enqueues into the same `EventQueue` the event emitters
enqueue into, so the offset and the `onScroll` describing it flush together, in one beat, on the JavaScript thread.
Three upstream guarantees carry it:

- `getNewestCloneOfShadowNode` and `getAncestors` both take the shadow tree's shared lock and are
  documented as callable from any thread, and committed shadow nodes are immutable.
- `EventQueue::enqueueStateUpdate` **replaces** a queued update for the same family rather than appending, so a
  frame's worth of intermediate positions costs one commit no matter how many frames went by before the beat.
- `EventEmitter::dispatchUniqueEvent`, which is what `onScroll` uses, collapses repeated `scroll` events for one
  target the same way. The `onScroll` cadence is therefore **at most one per frame**, and one per beat when the
  JavaScript thread is behind.

**The platform's offset is authoritative, not the committed one (#1029).** Once a ScrollView is mounted, two things
move it on screen: `ScrollController`, and the `maintainVisibleContentPosition` correction of a mount. The controller
seeds its position from `ScrollViewState::contentOffset` the first time a ScrollView is scrolled — so a
`contentOffset` prop and a remembered position both survive — and owns it from then on. Every frame it hands the
offset to the scene through `LinuxMountingManager::setScrollOffset`, on the frame thread, and queues the same number
for the shadow tree. Only the second one waits for the JavaScript thread. While the picture waited for it too, a
JavaScript task of 300 ms froze a scroll for 300 ms. `updateState` is called in its transforming form rather than its
replacing one, so a commit landing mid-frame keeps its own `contentBoundingRect`.

**The offset is exact inside the controller and on whole device pixels outside it (#1043).** An app can ask for any
number, and a fractional `contentInset` puts the end of a list between two pixels. T3 Code did both and rested at 63.5,
so each border was two pale rows. `ScrollController` therefore adds up exact positions, and rounds what it hands to the
scene, the shadow tree and `onScroll` to the ScrollView's `pointScaleFactor`. JavaScript gets the rounded number, as on
iOS and Android, because a view moved by it, such as a sticky header, would otherwise be between pixels itself. It is
at most half a device pixel from what `scrollTo` asked for, and asking for the same place again does nothing. A frame in
which the rounded offset stays the same changes no picture or state and adds nothing to report, though an `onScroll` its
throttle held back can still go out, and a glide goes on through it. The scene rounds the two offsets that do not come
from the controller: the one a ScrollView mounts with, which the state keeps unrounded until the first scroll, and the
`maintainVisibleContentPosition` correction. `scroll-device-pixels` is the golden and the e2e scenario.

**A fast scroll can pass the last mounted row and show blank space**, as it does on iOS and Android. A virtualized
list mounts rows on the JavaScript thread, so while that thread is busy there are no new rows to show.

`packages/core/e2e/scroll-stall.json` is the proof: its bundle holds the JavaScript thread from the first
`onScrollBeginDrag` until after the screenshot, and the golden shows the content at its end.

The entry for a ScrollView lives as long as the ScrollView does: `getNewestCloneOfShadowNode` returning null is an
unmounted node, and that is what drops it.

### What the scene does with it

`RetainedScene` reads `contentOffset` off `ScrollViewState` when the ScrollView mounts and never again: a later commit
can only carry an older copy of the offset the scene already has. The whole of scrolling in the scene is one subtraction:
a ScrollView's children are composed from its frame origin **minus** `contentOffset`. That is the same
`-contentOffset` translation `getContentOriginOffset` applies in the shadow tree.

A ScrollView also clips unconditionally, which is `UIScrollView.clipsToBounds` and matches every other platform.
It reuses the existing `overflow: hidden` clip stack rather than adding a second clipping mechanism, so the painter
needs no ScrollView case at all — see *View props fidelity*.

Damage needs no new rule either. A state change is a `ShadowView` change, so Fabric emits an `Update` for the
ScrollView, and *Damage tracking*'s uniform rule already damages the subtree extent before and after — which for a
clipping node is bounded by its own frame. `RetainedSceneScrollTest` asserts that an offset change damages exactly
the ScrollView frame and nothing outside it.

### The proof

```bash
hello_react --fabric packages/core/test-bundles/scroll.js
hello_react --scroll-to packages/core/test-bundles/scroll.js /tmp/rnl-scroll.png 160 100 3
```

`packages/core/test-bundles/scroll.js` is a 200x150 `<ScrollView>` at (60, 60) holding six 200x70 rows spaced 80
points apart — 470 points of content, so 320 points of it can be scrolled — plus a blue marker rectangle at
(60, 240), directly below the viewport and outside it.

`--fabric` prints the scene, including the ScrollView's `contentOffset`, which is what proves the descriptor is
registered and the state reached the mounting layer. `--scroll-to` turns the wheel three notches over (160, 100),
integrates the physics at a fixed 60 Hz step until it comes to rest, and writes the PNG of where it stopped. The
fixed step is deliberate: a headless run has no compositor to pace it, and the settled position has to be a
property of the notch count rather than of how fast the machine looped. The beat is induced once at the end rather
than once per frame, because a state update replaces the previous one for the same node and only the last position
could survive the flush anyway.

Three notches is 120 points, so `packages/core/goldens/scroll.png` is the picture at `contentOffset = (0, 120)`:

1. The second row, green `#98C379`, **cut off at the top edge** of the viewport — 30 points of it, at the top.
2. Ten points of panel `#1E2430`, the gap between rows.
3. The third row, blue `#61AFEF`, whole.
4. Ten more points of panel.
5. The fourth row, amber `#E5C07B`, **cut off at the bottom edge** — 30 points of it.
6. The blue `#3366CC` marker at (60, 240), a clean 200x40 block. Content that leaked past the clip would land on
   or beside it, so this rectangle is the clip assertion.

The first row is above the viewport and the last two are below it; neither may appear anywhere. A golden at offset
zero would prove none of this, which is why the flag exists rather than a sixth `--golden` fixture.

`ScrollPhysics.cpp` is in the coverage gate at 100% line and branch, and `ScrollTest.cpp` is what holds it there:
the clamp, the two named rates' per-frame decay, the wheel notch travelling exactly its distance, 60 Hz and 120 Hz
agreeing, the stop threshold folding its remainder in, an edge stopping momentum dead, the degenerate rates, the
drag velocity, and the queue's scroll coalescing. `ScrollController.cpp` is deliberately outside it, and the split
is the same one *Unit tests and coverage* draws for `InputDispatcher.cpp`: what is left there is a `UIManager` hit
test, an ancestor walk and four upstream calls, all of which need a committed shadow tree. `--scroll-to` is the
test for those.

### Deferrals, with owners

- **Rubber-band overscroll.** Reaching either end stops the momentum dead. `UIScrollView` stretches past the edge
  with a logarithmic resistance curve and springs back, `bounces` and `alwaysBounce*` select it, and every one of
  those props is parsed and ignored here. It is a second curve and a second state, and it belongs with the issue
  that also gets `onScrollEndDrag`'s `targetContentOffset` right.
- **`onScrollEndDrag`'s `velocity` and `targetContentOffset` are zero.** The pair itself is emitted — see *The
  cadence contract* — and `settleTargetOffset` is now the number `targetContentOffset` wants, but filling the two
  fields in is an event-payload change that belongs with the rubber band's `onScrollEndDrag` work.
- **Scroll indicators, partly (#49).** A ScrollView whose content overflows an axis, and whose
  `showsVerticalScrollIndicator` / `showsHorizontalScrollIndicator` allows it, paints an overlay thumb along that
  edge: 6 points thick, 2 off the edge, the viewport's share of the content long (never under 24), and positioned
  by the offset's share of the range (`src/ScrollIndicator.cpp`, which `ScrollIndicatorTest` holds at 100%). The
  snapshot emits it after the content as a rounded bar with the ScrollView's own tag, matrix and clips, so it paints
  above the rows and needs no painter of its own. A press anywhere on its track answers the ScrollView and never
  reaches the content beneath, which is rn-macos#629. It overlays and never insets, so the content's layout does
  not change. Still not done: the fade on inactivity (it is always shown while there is somewhere to scroll),
  dragging the thumb, `scrollIndicatorInsets`, `indicatorStyle` and `persistentScrollbar`.
- **`contentInsetAdjustmentBehavior`, `automaticallyAdjustContentInsets`, `scrollAwayPaddingTop`,
  `centerContent`.** The viewport is the ScrollView's frame and the content is `contentBoundingRect.size`;
  `contentInset` extends the range on each axis — see *The inset area is content* — but no inset is ever computed
  for the application, and `ScrollEvent::contentInset` is emitted as zero.
- **`maintainVisibleContentPosition` is honoured on the frame that sees the commit, not inside it.** See *Holding
  the visible content still*: the adjustment rides that frame's beat, so a paint taken between the prepend's mount
  and that beat would still show one displaced frame. Moving it into `LinuxMountingManager::executeMount` is a
  commit hook and its own issue.
- **`scrollResponderScrollTo` and the rest of the responder API.** `scrollTo` and `scrollToEnd` execute — see
  *Programmatic scrolling* — but the legacy responder methods are not bound.
- **Whether `FlatList` windowing behaves correctly at this cadence is still untested**, because there is no
  `FlatList` in this host yet: the fixtures talk to `nativeFabricUIManager` directly, and a real `VirtualizedList`
  needs the React Native JavaScript runtime that arrives with the flagship bring-up (#24). The cadence itself is
  asserted — see below — and the bounded mounted-row count is not.
- **Zoom.** `zoomScale`, `minimumZoomScale`, `maximumZoomScale` and `pinchGestureEnabled` do nothing;
  `ScrollEvent::zoomScale` is always 1. Touchscreen pinch and rotation remain deferred (#168).
- **`horizontal`, `directionalLockEnabled` and RTL.** Both axes are always live and clamp independently, so a
  `horizontal` ScrollView works because its vertical axis has nothing to scroll rather than because the prop was
  read. Directional lock and a right-to-left origin are not modelled.
- **`axis_value120` and high-resolution wheels.** `wl_pointer` version 8 replaces `axis_discrete` with
  `axis_value120`, which reports fractional notches from a free-spinning wheel. The seat binds version 5, and
  raising that floor is a change to what a compositor must advertise rather than a change to this code — the
  controller already takes a fractional notch count.
- **Keyboard scrolling.** Page Up, Page Down, Home, End and arrow keys scroll nothing. That needs the focus model
  *Input* defers.
- **E2E scroll traces.** Issue #16 asks for scroll-position-over-time assertions under a headless compositor with
  virtual Wayland input. `--scroll-to` is the unit-level and integration-level proof and asserts the settled
  position; a trace over frames belongs with the same harness the lavapipe window golden runs under.

## Input

Issue #18, milestone M1. React receives pointer and keyboard input in the frame's batch or an early batch
(#1079). The deferrals at the end of this section name the owners of touch, gestures beyond press, focus
traversal and IME.

The pipeline is four hops, and only the first and the third are ours:

```text
wl_pointer / wl_keyboard ─▶ WaylandSeat ─▶ InputQueue ─┐        frame thread
                                                       │
                              InputDispatcher ◀────────┘
                                    │ findNodeAtPoint, PointerRouter
                                    ▼
                              TouchEventEmitter ─▶ EventQueue ─▶ EventBeat
                                                                    │ induce per delivered batch (#1079)
─────────────────────────────────────────────────────────────────── ▼ ──────────  JavaScript thread
                              PointerEventsProcessor ─▶ UIManagerBinding ─▶ RN$ event handler
```

### The primary button is also a touch (#578)

React's responder system reads only touch events, and every `Pressable`, `Touchable*` and `Text onPress` presses
through it; Pressability ignores the pointer `click` on purpose, so a press never ran twice on the platforms that
send both. Android sends touch events beside every pointer gesture, and react-native-windows synthesizes them from
the mouse. `InputDispatcher::dispatchContact` follows the same pattern.

- A primary press sends `touchStart` to the node under it.
- While the button is held, every motion sends `touchMove`, and the release sends `touchEnd`. Both go to the
  start node or its nearest surviving ancestor if it unmounts.
- A pointer leave, or a wheel that scrolls during the press, sends `touchCancel`.
- Each step's touch event follows its pointer events, the order Android's `ReactRootView` sends them in. The move
  that activates a gesture is therefore the move whose touch the gesture's root view claims (#168, see
  `packages/gesture-handler/README.md`).

A nested `<Text>` is never mounted, so the scene hit stops at its paragraph. `textTagAtPoint` then finds the `<Text>`
whose glyphs are drawn under the point, from the text the hit carries, and the events go to that one (#984). It runs on
the frame thread and keeps the last paragraph's rectangles, so a pointer moving over a paragraph lays it out once. A
point beside the glyphs belongs to the paragraph. Builds without Skia have no text layout and stop at the paragraph.

`InputEventDispatchConformanceTest` pins the sequence, the targets and the categories. The `pressable-react` e2e
runs a Metro-built application whose `Pressable` reports `press` for a click and none for a drag off it.

### The event beat, and why per-frame batching falls out of it

Upstream requires every platform to subclass `EventBeat`, because only the host knows when a frame's events are
complete: iOS induces before the main run loop sleeps, Android induces from the Choreographer. `EventQueue`
requests a beat whenever an event is enqueued, `EventBeat::induce` schedules the flush through
`RuntimeScheduler::scheduleWork`, and the queue then drains on the JavaScript thread. Until this issue, `FabricHost`
handed `SchedulerToolbox` a plain `EventBeat`, which has no way to be induced from outside — so events queued and
never left. The window was a display, not an application.

`FrameEventBeat` in `FabricHost.cpp` is the whole platform contribution: a subclass that widens the protected
`induce` to something the frame thread can call. `WindowMain` calls `WindowSession::deliverInput` once per frame,
before `takeFrame`, whether or not the compositor sent anything. That call and the early input path (#1079)
both dispatch their batch and induce. Every queued event shares the flush, including layout and JavaScript-driven
events.

`ReactCxxPlatform` ships `RunLoopObserverManager`, which reaches the same behaviour through a `RunLoopObserver`
whose `startObserving` and `stopObserving` are both empty and whose `onRender` is the induce trigger. It was read
before this was written and not adopted: there is no run loop to observe here either, so the observer buys an
indirection and no behaviour, and `RunLoopObserverManager::induce` is declared in the header with no definition in
the `.cpp`, which would be a link error the first time it was called.

Thread affinity is the base class's problem, deliberately. `induce` is called on the frame thread and the beat
callback runs on the JavaScript thread, because `scheduleWork` is what crosses over; nothing in our code touches a
`jsi::Runtime`.

### The seat

`WaylandSeat` binds `wl_seat` at version 5 and takes the pointer and the keyboard from it. Five is the floor
because `wl_pointer.frame` and the `release` requests both arrive there; a compositor that advertises less gets no
seat at all rather than a version ladder, and the window still opens with input permanently empty.

Keysyms are libxkbcommon's. The compositor sends a keymap over a file descriptor, the client `mmap`s it, compiles
it with `xkb_keymap_new_from_string`, and thereafter `xkb_state_key_get_one_sym` turns an evdev keycode — plus the
X11 keycode offset of 8 that every keymap in the wild is written against — into a keysym, and
`xkb_state_mod_name_is_active` reports Ctrl, Shift, Alt and Super after each `wl_keyboard.modifiers`. This is the
same library that `zwp_text_input_v3` compose sequences and dead keys will need in #26, so it is where the IME
work starts rather than a stopgap.

Buttons are mapped from `BTN_LEFT`/`BTN_MIDDLE`/`BTN_RIGHT` to the DOM button numbers 0, 1 and 2 at the seat, so
nothing above it knows an evdev code. Anything else the mouse has is dropped, because there is no DOM button
number for it. `wl_pointer.button` carries no coordinates, so the seat remembers the last motion position and
attaches it.

The listener structs are value-initialised and then filled member by member instead of with a designated
initialiser. `wl_pointer_listener` grows a member with every `wl_pointer` version libwayland learns — `warp`
arrived in 1.24 — and naming them all would pin this file to one libwayland release, while naming only some is
what `-Wmissing-field-initializers` exists to complain about. Everything version 5 can send is assigned; the rest
stay null and are unreachable, because the bound version is what decides which events a compositor may send.

### The queue, and what coalescing actually promises

`InputQueue` collapses **consecutive** motion events into the last one. A 1000 Hz mouse produces about seventeen
motions inside a 60 Hz frame and nine inside a 120 Hz one, and React has no use for the intermediate positions —
but it does need to know that a button went down between two of them, so a press splits the run and the positions
on either side survive independently. Contiguity is the whole rule; there is no time window and no sampling.

The queue is bounded at 256 events and counts what it drops rather than dropping silently. Coalescing is what
keeps a real device orders of magnitude below the cap, so reaching it means a stream no human produced.

`InputQueue` needs no lock. Wayland listeners run inside `wl_display_dispatch_pending`, which the frame thread
calls, and the frame thread is also what drains the queue.

### Hit testing reads the painted scene

`RetainedScene::findNodeAtPoint` walks the retained tree from the surface root and returns the deepest node
painted under the point, together with the absolute origin it was painted at. `UIManager::findNodeAtPoint` — the
same call `NativeDOM` uses for `elementFromPoint` — is the fallback for a painted tag the committed shadow tree
does not contain, and nothing else. The scene answers with a tag; the shadow tree is searched for the node that
tag names, because the event emitter lives there and only there. When nothing is hit the target is the surface
root, which is what lets the hover chain notice that the pointer left a view for the background.

Until #97 this was the other way round, and the reason it changed is *Hit-testing under animation* above: an
animation frame writes the retained scene and commits nothing, so the shadow tree's `LayoutMetrics` describe where
a moving node started rather than where it is. That section holds the decision, the algorithm and the
`measure()` policy.

Reading the shadow tree from the frame thread is allowed rather than tolerated: `ShadowTreeRegistry::visit` and
`ShadowTree::getCurrentRevision` both take a shared lock and are documented as callable from any thread, committed
shadow nodes are immutable, and `EventQueue::enqueueEvent` takes its own mutex. The scene is read under
`LinuxMountingManager`'s `sceneMutex_`, which is the mutex an animation frame's synchronous update already writes
under.

### What the platform decides, and what React decides

`PointerRouter` is a mouse state machine and nothing more: which buttons are down, which node the press started
on, and therefore whether a release is also a click. Everything else a desktop pointer implies —
`pointerEnter`, `pointerLeave` between siblings, `pointerOver`, `pointerOut`, the hover chain, pointer capture and
bubbling — is computed by upstream's `PointerEventsProcessor` when the event reaches `UIManagerBinding` on the
JavaScript thread, and the platform's job is to feed it the raw events it expects. A capture ends without a
`lostpointercapture` event when its view leaves the tree, because React Native has no document target to receive it.

`click` is the one exception. Upstream treats it as synthetic and passes it straight through without hover
processing or listener filtering, so deciding that a press and a release on the same target are a press gesture is
the platform's call. That is the event `Pressability` turns into `onPressIn`, `onPressOut` and `onPress`.

Keyboard has no cross-platform Fabric surface to target. On the `cxx` platform `ViewEventEmitter` is
`BaseViewEventEmitter`, which carries touch, pointer, layout, focus and accessibility events and no key events at
all — `react-native-macos` adds `onKeyDown` through a platform `HostPlatformViewEventEmitter`, which is the shape
this would eventually take if the vendored header were forked. Keys are dispatched as generic `keyDown`/`keyUp`
events to the **focused** node; `onFocus` and `onBlur` are the emitter's own. See *Focus and keyboard* below.

### A scroll cancels the press it started under (#244)

The rule, one sentence: **a scroll event that moved the content while a button is held gives up the press target,
so the release that follows is a `pointerUp` with no `click`.** `Pressability` therefore reports `onPressIn` and
`onPressOut` and no `onPress`, and the next press starts clean.

React's responder system already does this on touch — the scroll responder takes over from the touchable and the
press terminates — and it has no wheel path at all, because on a phone there is no wheel. On a desktop the
sequence is button down on a row, wheel or touchpad scroll, button up, and without a platform-synthesized cancel
every list on Linux is [core#48488](https://github.com/facebook/react-native/issues/48488) (a row's `onPress`
firing after a scroll) and [rnw#4614](https://github.com/microsoft/react-native-windows/issues/4614) (the row left
in its pressed style).

`PointerRouter::cancelPressForScroll` is the whole decision, and it is two lines: a scroll whose `scrollAmount` is
zero — `wl_pointer.axis_stop`, or deltas that coalesced to nothing — is not a gesture and is ignored; anything
else clears `pressedTag_`, which is the same field `pointerLeave` clears and the same field the release compares
against before it synthesizes a `click`. `FabricHost::dispatchInput` now hands the whole frame to both the scroll
controller and the input dispatcher rather than splitting it, and `InputDispatcher::dispatch` routes a scroll
event to that one call and to nothing else: no hit test, no focus transition, no caret.

Three consequences worth naming, because each is a choice:

- **The cancel is not a dispatch of its own.** The `onPressOut` arrives with the release, not with the wheel, so
  nothing here invents a `pointerCancel` React would have to be taught to route. An immediate cancel dispatch
  would have to reach the *pressed* node rather than the hit-tested one, which is dispatcher work outside the
  coverage gate for a difference only a still-held button can observe.
- **Any scroll cancels, not only a scroll of the pressed node's own `ScrollView`.** A wheel does not move the
  pointer, so the node under it is the node that was pressed; a subtree test would be state nobody can reach.
- **A press that begins after the scroll settles is untouched**, because the press is what sets the target and
  the scroll before it had nothing to clear.

`InputTest.cpp` table-tests the rule over a wheel notch in both directions, a touchpad delta, a horizontal notch,
an `axis_stop` and a coalesced-to-zero delta, asserting the release is always a `pointerUp` and is a `click` only
when the scroll moved nothing. `packages/core/e2e/press-cancelled-by-scroll.json` is the same sentence under a
compositor: the bundle's every trace line carries a running click count, so the press *after* the cancelled one
still reading `clicks=0` is the assertion that a click did not happen — something an ordered substring match
cannot say any other way. Both layers assert the pointer sequence rather than `onPressIn`/`onPressOut`/`onPress`,
because the bundles in this repository are hand-written against `nativeFabricUIManager` with no React in them and
therefore no `Pressability`; #24 and #22 boot React in the host, and #215 runs upstream's Pressability contracts
against this pipeline, which is where those three names get asserted by their own names.

### The proof

```bash
hello_react --inject-pointer packages/core/test-bundles/pressable.js 200 140
```

Headless, for the same reason `--golden` is: no GPU, no Vulkan driver, no compositor, so it runs anywhere the unit
tests do. It boots the same `FabricHost` the window boots, waits for the bundle's first commit, and then delivers
three frames through the same `InputQueue`, `InputDispatcher` and `FrameEventBeat` the window uses — seventeen
motion events in the first, a press in the second, a release in the third — inducing the beat once per frame.

`packages/core/test-bundles/pressable.js` is a `<Pressable>` with the React removed: one 200x120 view at (100, 80)
declaring the pointer props `Pressability` declares, and a `registerEventHandler` callback that prints every event
Fabric hands it. Because there is no React, the instance handle is built by hand in the shape
`PointerEventsProcessor` resolves targets through — `instanceHandle.stateNode.node` — which is React's fiber
shape.

Expected output, in order:

```text
pressable: committed surface 1
pressable: topPointerOver on box at 200,140
pressable: topPointerEnter on box at 200,140
pressable: topPointerMove on box at 200,140
pressable: topPointerDown on box at 200,140
pressable: topPointerUp on box at 200,140
pressable: topClick on box at 200,140
```

The line that carries the batching claim is the single `topPointerMove`: seventeen motion events went in and one
came out, and the sixteen that did not arrive are the acceptance criterion. The `topPointerOver` and
`topPointerEnter` lines are the hover chain, and they are evidence the pipeline reaches
`PointerEventsProcessor` rather than bypassing it — neither event was ever dispatched by this platform.

### Pointer coordinate spaces (#246)

A `PointerEvent` carries three pairs a platform fills — `clientX/Y`, `screenX/Y`, `offsetX/Y` — and only the first
two are surface-space; upstream's own `asJSIValue` aliases `pageX/Y` to `clientX/Y`, because nothing in React
Native scrolls the whole surface the way a browser scrolls a page. `clientX/Y` and `screenX/Y` are
`event.surfacePoint` verbatim: this platform has one window and no independent screen space to report. `offsetX/Y`
is the one number that is not the press point itself — it is the press point expressed in the target's own local
box, after every transform between it and the surface. The same local coordinates supply the pointer event’s
`offsetX/Y` and the responder touch’s `locationX/Y` for that target.

Filling it used to be `event.surfacePoint - targetOrigin`, where `targetOrigin` was the target's forward-mapped
absolute origin — the same origin `SceneHit` returns and the same one #97's hit-testing tests pin. That is exactly
correct for a pure translation, which is what a scrolled ancestor is too (`RetainedScene` composes scrolling as a
`-contentOffset` translation), and it is what upstream's own `PointerEventsProcessor::retargetPointerEvent` does
for the same reason, with a comment naming it a "HACK" that does not "take non-trivial transforms into account."
It is wrong for anything else: a square rotated 90 degrees about its own centre still has to report a press on
its centre as *its own* centre, and a plain vector subtraction from the rotated corner's new surface position
reports a different point.

`pointerOffsetWithinTarget` in `InputPipeline.h`/`.cpp` is the fix, and it is a pure function so the 100%-branch
coverage gate can hold every case: given the composed 2D affine a target paints with (`PointerTargetTransform`,
the same six-value shape `SceneMatrix` uses) and a frame origin, it inverts the matrix and subtracts, which is the
same inverse `RetainedScene::coversPrimitive` applies to decide whether the press hit the target at all —
independently reimplemented here, because `RetainedScene.cpp` is a different lane's coverage gate, not because
the two are expected to disagree. `PointerRouter::route` and `routeRelease` no longer take a `targetOrigin` to
subtract — they take the already-inverted `targetOffset` and hand it straight to the payload.

The impure half is reading the transform, and issue #299 is why it is not a second scene lookup. The first cut of
this fix had `InputDispatcher::transformForTag` read the matrix back off `LinuxMountingManager::snapshotScene()`
for the hit tag — a second call into `RetainedScene` that takes `sceneMutex_` on its own, separately from the
`findNodeAtPoint` call that resolved the tag a moment earlier. A commit landing between the two could hand this
event's target a different revision's matrix than the one that decided it was the target at all, and
`snapshotScene()` filters out exactly the primitives an `opacity: 0` node would not paint, so a fully transparent
*and* transformed target always missed its own matrix and fell back to an identity one.

`SceneHit` (`RetainedScene.h`/`.cpp`) carries the matrix and frame origin instead, populated inside
`hitTestNode`'s own walk — the one place that has them for the node it just matched, under the same lock and the
same tree revision the tag itself came from, whether or not that node painted anything at all. `origin` stays,
because it is its own value #97's tests already pin; `matrix` and `frameOrigin` are what
`InputDispatcher::resolveTarget` reads for `pointerOffsetWithinTarget` now, through the small `transformOfHit`
and `identityTransformAt` helpers next to it rather than a method that reaches back into the mounting manager.

`PointerTarget::transform` keeps the matrix from the down hit for local coordinates through motion and
release. The surface root and a `LayoutableShadowNode::findNodeAtPoint` fallback use the absolute layout
origin. If the pressed view unmounts, its nearest surviving ancestor also uses its absolute origin. The
scene only supplies a matrix for the hit node, so offsets after that handoff omit the ancestor’s scale
and rotation.

`InputTest.cpp`'s `PointerOffsetWithinTargetTest` table-tests `pointerOffsetWithinTarget` directly against
translated, uniformly scaled, non-uniformly scaled, rotated and singular (`scale: 0`) matrices, each one worked by
hand rather than derived from `RetainedScene`'s own arithmetic, so a mistake in one is unlikely to be the mistake
in the other. `AnimatedHitTestTest.cpp`'s `AFullyTransparentRotatedNodeStillReportsTheMatrixItPaintsWith` is
issue #299 on its own: a node with `opacity: 0` and a 90-degree rotation, asserting `SceneHit` still carries the
matrix that rotation composed by feeding it straight through `pointerOffsetWithinTarget` and checking the answer
is the box's own centre. `packages/core/test-bundles/pointer-offset.js` is the integration proof at the level
*The proof* above already trusts: a rotated box, a scaled box, a box under a translated ancestor with its own
scaled child (composition, not a chain to unwind by hand), and an opaque box that is both `opacity: 0` and
rotated, each printing `clientX/Y`, `pageX/Y` and `offsetX/Y` for a press at a surface point chosen so the correct
offset is close to a round number and a plain-subtraction bug would not be:

```bash
hello_react --inject-pointer packages/core/test-bundles/pointer-offset.js 110 140
# pointer-offset: topClick on rotated client=110,140 page=110,140 offset=40,40
```

`packages/core/e2e/pointer-offset.json` is the same three presses — the rotated box, the scaled box and the
`opacity: 0` rotated one — under a compositor's `wl_pointer`, asserting the exact `offset=` numbers by substring
the way `pressable.json` asserts a target by name.

### A node that unmounts mid-gesture (#247)

Three platforms have crashed on one shape: a gesture or a traversal holds a node the mounting layer deletes on
another thread — core#55489 (iOS, hover), core#57951 (focus traversal), core#33021 (accessibility focus). This
platform holds three things across a commit it did not choose the timing of — the pressed tag, the focused tag,
and (only on the JavaScript side, see below) the hovered node — and the rule is one sentence for each.

**Hover is not this platform's state to lose**, because it was never this platform's state to keep.
*What the platform decides, and what React decides* above is the reason: `pointerOver`, `pointerOut` and the
hover chain are upstream's `PointerEventsProcessor`, computed from the plain sequence of raw pointer calls this
platform hands it, with no memory of its own on this side. `resolveTarget` re-hit-tests the retained scene and the
shadow tree fresh on every event, so a node that unmounted is simply never hit again — the very next pointer
event, motion or otherwise, re-hits whatever is under the pointer now and upstream recomputes the chain from that,
the same as it would for a node that was still mounted but had moved out from under the pointer. Nothing here
holds a reference across the gap for there to be a race over.

**The pressed tag is the platform's state, and `PointerRouter` already forgets a dead one, by construction rather
than by checking for unmount.** `pressedTag_` is compared, never dereferenced — `PointerRouter` carries a `Tag`,
never a `ShadowNode`, so there is no pointer for a deleted node to dangle. A release is always resolved against
whatever `resolveTarget` hit-tests *now*, which cannot be the unmounted node; `routeRelease` clicks only when that
tag equals `pressedTag_`, so a press whose node is gone by the time the release arrives never clicks, and always
clears `pressedTag_`/`pressedButtons_` for the button that came up. `InputDispatcher::dispatchPointerEvent` had one
gap in delivering on that promise: it skipped calling `router_.route` at all when the freshly-resolved target had
no `TouchEventEmitter` to hand the dispatch to, which left a button's press state stuck across the event that
should have cleared it. `route` now runs for every pointer event regardless of whether today's target can receive
it — the router's own state advances unconditionally, and only the emission is conditional on there being
somewhere to send it.

**The focused tag follows the rule #37 already implemented: a commit that drops the focused node blurs it**, and
does not walk to a still-mounted ancestor — see *Traversal, and what the model owns* under *Focus and keyboard*
for why (the model deliberately holds no tree to walk). `InputDispatcher::dispatch` calls `syncFocusables` before
it looks at the frame's events, on every frame, whether or not the compositor sent anything — so a commit that
unmounts the focused node blurs it on the very next frame, never on a frame that also has to decide what a
pointer or key event does with a focus that is already gone.

**No synthesized `pointerCancel`.** Neither `PointerEventsProcessor` nor any platform in this vendored tree emits
one when a node unmounts — `topPointerCancel` exists in the type system and nowhere else — so inventing one here
would be a second, disagreeing hover/press implementation for the one case upstream chose not to cover, not a fix
for a gap upstream expects a platform to fill.

`PointerRouterTest.TheNextGestureAfterAnUnmountInterruptedReleaseStartsClean` in `InputTest.cpp` is the state half,
table-tested at 100%: a release on a tag that differs from `pressedTag_` produces `pointerUp` and no `click`, and
the press-and-release cycle right after it, against the tag the orphaned release actually landed on, still
produces a `click` — which it could not if the interrupted gesture had left anything behind.
`FocusModelTest.UnmountingTheFocusedNodeBlursIt` in `FocusTest.cpp` is the focus half, and was already the
existing rule this issue is required to keep rather than to invent.

```bash
hello_react --inject-pointer packages/core/test-bundles/unmount-mid-press.js 150 90
```

`unmount-mid-press.js` is two views stacked in normal flow, `box` over `survivor`. `box`'s own `topPointerDown`
handler arms a `setTimeout` — from the press it just observed, not from the bundle loading — that drops `box` from
the tree; the delay is real wall-clock time on the JavaScript thread, landing between the press and the release
`--inject-pointer` delivers a frame apart, which is what makes this a genuine cross-thread unmount rather than a
same-turn one that would prove nothing about the timing. `survivor` reflows up into the row `box` left. Expected
trace, in order:

```text
unmount-mid-press: committed surface 1
unmount-mid-press: topPointerEnter on box at 150,90 clicks=0
unmount-mid-press: topPointerMove on box at 150,90 clicks=0
unmount-mid-press: topFocus on box clicks=0
unmount-mid-press: topPointerDown on box at 150,90 clicks=0
unmount-mid-press: unmounted box after press
unmount-mid-press: topBlur on unknown clicks=0
unmount-mid-press: topPointerEnter on survivor at 150,90 clicks=0
unmount-mid-press: topPointerUp on survivor at 150,90 clicks=0
```

There is no `topClick` line, and the running `clicks=` count on the last line is what proves it rather than its
absence from a trace nobody can prove is exhaustive — the same device `press-cancelled-by-scroll.js` uses for the
same reason. `topBlur` arrives before the release is even resolved, because `syncFocusables` runs ahead of the
frame's events — but it arrives `on unknown` rather than `on box`, which is `UIManagerBinding::dispatchEvent`'s own
behaviour and not a gap this fix leaves: `box`'s family is no longer part of any committed revision by the time
the event queue flushes to JavaScript, so `getCurrentInstanceHandle`-style resolution fails, `instanceHandle` comes
back `jsi::Value::null()`, and `UIManagerBinding` logs "instanceHandle is null, event ... will be dropped" and
calls the registered handler with it anyway — the same thing would happen to a real `onBlur` prop on a real
component. This is upstream's own resolution rule, shared by every platform on `UIManagerBinding`, not a place a
platform can improve the target from underneath it; the mounting-side effects a real blur needs — the focus ring
leaving the node, `mountingManager_->setFocus` moving on — happen from C++ state (`FocusModel`) that never needed
the JavaScript round trip to be correct. `topPointerEnter` on `survivor` ahead of the `topPointerUp` is the hover
chain re-resolving against the release itself rather than waiting for a further move — *any* event carrying a
target lets `PointerEventsProcessor` notice the chain changed, not only a motion. `topPointerUp` lands on
`survivor`, a live node that never received a `topPointerDown` of its own — the DOM's own behaviour for a button
released over whatever is under the pointer, not a bug this fix introduces. `packages/core/e2e/unmount-mid-press.json`
is the same sequence under a compositor's real `wl_pointer` and a real timer, asserting the same five lines in
order.

### Deferrals, with owners

- **Touch and gestures.** Each `wl_touch` contact keeps its down target and last point. If a pressed child unmounts,
  its nearest surviving ancestor receives the remaining events. A cancel ends all
  active contacts without waiting for a frame. `TouchWireTest` sends Wayland messages over a socket pair.
  Cage has no virtual touchscreen, so `gesture-touchscreen` replays decoded contacts at the seat queue through
  `--inject-key-sequence` and checks gesture and responder events in the running app. A finger drag does
  not scroll a `ScrollView` yet. Lifting inside a row can accidentally fire its `onPress`, and a tap on a gliding list
  presses the row instead of stopping the list (#942). A pan ending on its starting control can still send a click or
  toggle a Switch with either mouse or touch (#946).
- **Scroll** is no longer a deferral. `wl_pointer.axis`, `axis_stop` and `axis_discrete` are queued and routed to
  a `<ScrollView>` rather than to the pointer state machine, because a wheel moves a container and a click hits a
  node. `axis_source` is still ignored, and *ScrollView* says why.
- **Key repeat** is no longer a deferral. `wl_keyboard.repeat_info` supplies the delay before the first repeat and
  the rate after it to a `KeyRepeat` in `InputPipeline.cpp`, advanced once per frame in
  `WaylandWindow::takeInputEvents`, so a held key produces `keyDown`s with `repeat` set. *Focus and keyboard* has
  the payload.
- **Focus traversal** is no longer a deferral. Tab order, the focus ring, `onFocus`/`onBlur` and Enter/Space
  activation are issues #37 and #38 and are implemented; *Focus and keyboard* below is the contract and its own
  deferral list.
- **A root instance handle** is no longer a deferral for hover. `UIManager::startEmptySurface` still gives the root
  shadow node none, so an event aimed at the root is still dropped by
  `PointerEventsProcessor::getShadowNodeFromEventTarget`; instead, `InputDispatcher` keeps the emitter of the last
  node a pointer event reached, and an event that resolves to the root is also sent through it as a
  `topPointerLeave` — upstream's "the pointer left every React view", which the processor answers with
  `pointerOut` and `pointerLeave` for the whole chain (#36, case 3; `HoverChainTest` and `e2e/hover-chain.json`).
- **IME.** `zwp_text_input_v3` is issue #26 and is implemented; see *IME* below. Pre-edit rendering is no longer
  deferred either — the field of *TextInput* draws it. What is still missing is xkbcommon compose sequences and
  dead keys, which are a keyboard concern rather than an input-method one.
- **E2E traces.** Issue #18 also asks for hover/press traces and keyboard focus order under a headless compositor
  with virtual Wayland input. `--inject-pointer` is the unit-level and integration-level proof; the compositor-level
  one is the first slice of #7 and is `bun run e2e` — see *E2E driver (#7)*. Keyboard focus order under a compositor
  is still only covered by the one Tab press `text-input.json` makes.

## Focus and keyboard

Issues #37 and #38, milestone M1. One focused node per surface, Tab traversal, a focus ring, `onFocus`/`onBlur`,
Enter and Space activation, and a written-down key payload and routing rule. Both are prerequisites for the
`<TextInput>` of #17, and both exist because React Native's cross-platform surface has neither: thirteen
react-native-macos issues over six years are what a platform that invents `focusable`, an order, a ring and
activation keys separately and then keeps them consistent by hand costs.

```text
wl_keyboard ─▶ WaylandSeat ─▶ InputQueue ─┐                                    frame thread
   domKeyName, domKeyCode                 │
                       InputDispatcher ◀──┘
                             │ syncFocusables, once per commit
                             ▼
                        FocusModel ─┬─▶ EventEmitter::dispatchEvent focus / blur ─▶ EventQueue
                                    ├─▶ EventEmitter::dispatchEvent keyDown / keyUp
                                    ├─▶ TouchEventEmitter::onClick             (Enter, Space)
                                    ├─▶ LinuxMountingManager::setFocus         (the ring, and its damage)
                                    └─▶ TextInputFocusSink::enable / disable   (#17)
```

### What makes a node focusable, and why it is `accessible`

There is no `focusable` prop to read. Android and tvOS each declare one on their own `HostPlatformViewProps`;
Linux's, from [ADR-0007](adr/0007-linux-host-platform-view-props.md), declares only `keyDownEvents`, and
`Props::rawProps` exists only under `RN_SERIALIZABLE_STATE`.

So the signal is **`accessible`**, from `AccessibilityProps`, minus **`accessibilityState.disabled`**. That is not
a workaround dressed up: `Pressable` already sets `accessible` on every control it renders, the web platform
draws the same equivalence between the interactive-and-exposed set and the tab order, and
react-native-macos#1655 is the bug filed when disabled controls stayed focusable. A `display: none` node is
skipped as well, because Yoga has already decided it is not on screen.

A link inside text is the one focusable that has no `accessible`: a `<Text>` nested in another one carries
`TextProps`, and React Native's `Text.js` sends `isPressable` with them while the text has a press handler and is
not disabled. That is the signal (#266). An outer `<Text onPress>` is a `<Paragraph>` and stays as React Native has
it: focusable only when it is `accessible`.

The set is read from the **committed shadow tree**, not from the retained scene. Both carry the tree and both
carry mount order, but only the shadow tree carries the event emitters `onFocus` and `onBlur` go through, so
reading the scene would cost a second lookup to emit anything. It is not a per-frame walk, and not a per-commit one
either, because every scroll step commits. A new root only marks the set stale and checks that the focused node is
still mounted, visible and enabled. The walk runs when something reads the set: Tab, a press, a touch, a `focus`
command, a `<Modal>` that presents or dismisses, or a focused node that failed that check.

### Traversal, and what the model owns

`FocusModel` in `src/FocusModel.cpp` is the part that can be arithmetically wrong, kept where the coverage gate
can see it — the same split `TextInputV3State` makes for composition. Its whole vocabulary is tags:

- **Order** is the caller's, and it is the pre-order walk of the committed tree, which is mount order and
  therefore already `zIndex` order because Fabric stable-sorts siblings by `getOrderIndex` before it diffs them.
- **Tab** moves forward, **Shift+Tab** backward, and both **wrap**. With nothing focused, forward starts at the
  first focusable and backward at the last, which is where a wrap from outside the list lands.
- **A click** moves focus to the deepest focusable on the path from the root to the hit node — so clicking the
  label inside a `<Pressable>` focuses the `<Pressable>` — and a click on anything else **blurs**, which is
  react-native-macos#999.
- **A commit that drops the focused node** blurs it. Focus does not walk to a neighbour: that needs a tree, and
  this class deliberately has none.
- Every transition names at most one blurred tag and one focused tag, and names neither when focus did not move,
  so `onFocus` and `onBlur` fire exactly once per change by construction rather than by a guard at the call site.

`tabIndex` is not implemented, because there is no prop to read it from; see the deferrals.

### Focus-visible, and where the ring is drawn

The ring follows the keyboard and not the pointer: Tab shows it, a click does not. That is the desktop
convention, it is CSS `:focus-visible`, and it is the difference between the two `FocusOrigin` values —
the model tracks the focused tag either way, so a click still decides where the next Tab goes.

`RetainedScene::setFocus` marks the focused primitive and `ScenePainter` strokes a 2 point ring in the platform
accent colour around that node's rounded border box. Two decisions are worth naming:

- The ring is **inside** the border box, not around it. Every damage rectangle in this renderer is a primitive's
  own transformed frame, cut by its inherited clips; an outset ring would paint outside the rectangle the scene
  damages for that node, and would need a term of its own in the damage math to stay correct through transforms
  and clips. react-native-macos#2063 is what a ring that disagrees with its own geometry looks like.
- A node that paints nothing else is **still painted for its ring**. A `<Pressable>` with no background is the
  common case, and a ring that only appeared on nodes the scene already had a reason to paint would be missing on
  exactly the controls that need it.

A link has no border box, so its paragraph is marked instead, together with the tags of the link and everything
nested in it, and the painter strokes one ring per line from `textLineRects`. Those rings are the exception to the
first rule: they stand 2 points clear of the glyphs on the left and right, and `primitiveDamageBounds` adds the same
2 points. Each line is cut to the paragraph first, so one that overflows it has no ring. A link that
`numberOfLines` cuts away entirely is still a Tab stop, with nothing to draw a ring around. Scroll-into-view uses the
same rectangles, so a link far down a long paragraph is what is revealed, not the paragraph. In an inverted list the
target is measured unmirrored, so a focusable in a row taller than the viewport is scrolled to the wrong end of it
(#1009).

Damage is therefore the old node's frame plus the new one's, and the old one is damaged before the mark moves —
a node whose only reason to be painted was the ring has no extent once the mark has left it. A focus that draws
no ring damages nothing at all: a click changes where the next Tab starts and not a single pixel.

### Focus-visible's second layer, and scroll-into-view (#248)

Issue #248 is the second layer every desktop toolkit added after shipping the first, taken as one contract instead
of the years web collected it over: the role decides which key activates, `focus()` is no longer a deferral, and
a node Tab or `focus()` reaches inside a `<ScrollView>` is revealed rather than left off-screen.

- **The role decides the activation key.** `isActivationKey` in `FocusModel.cpp` now takes the focused node's
  `accessibilityRole` alongside the key: `role="link"` activates on Enter and not on Space — Space scrolls the
  page for a link in every browser, which is web#2560 and web#2681 read as one table rather than two bugs — and
  every other role, including the empty string a `Pressable` leaves when it declares none, activates on both,
  which is the react-native-macos#1622 behaviour this narrows rather than replaces. `InputDispatcher` reads the
  role off the focused node's `ViewProps` and passes it through `FocusModel::effectiveAccessibilityRole`, which
  falls back to `toString(role)` for the `role` enum when the `accessibilityRole` string is empty — #259's
  `AccessibilityProps` constructor only ever populates that string from the literal `accessibilityRole` raw prop,
  so `role="link"` alone reached this check as the empty string until #320 closed the gap, and the two spellings
  now activate identically. A disabled control never reaches this check at all, because `isFocusableNode` already
  removed it from the focusable set.
- **A held key stays with its control (#861).** A repeated Enter clicks again only while the control that had focus when
  it went down still has it, so the key that opens a dialog does not press the dialog's first button. A repeated Space
  never clicks. Both are what browsers do, except that Space clicks on the press here and on the release there.
- **`focus()` is no longer a deferral.** A `focus` command — the shape `<View>`'s ref exposes,
  `{ preventScroll, focusVisible }` as its one argument, bare or first in the list `codegenNativeCommands` sends
  (#1071) — reaches `InputDispatcher::dispatchCommands` through the
  same `SceneCommand` queue `ScrollController::dispatchCommands` already drains; `FabricHost::advanceScroll` hands
  the frame's commands to both, exactly as `dispatchInput` splits one frame's events between the scroll and
  pointer routers. A `focus` call that names `focusVisible` explicitly gets exactly that ring state, through
  `FocusModel::focusTagWithVisibility`. One that does not follows the browsers' `:focus-visible` rule (#1066):
  the ring is drawn when the focused node shows one or the last input was a key, and not after a click or a touch
  or before any input; a `<TextInput>` always draws it. A lone Shift, Ctrl, Alt or Super press is not a key here, so
  switching windows from the keyboard draws none. react-native-windows reads the previous focus state the same way. The
  platform's own `Alert` names `focusVisible`, because Enter presses the button it focuses.
  `preventScroll: true` is the one thing that suppresses the scroll-into-view below; `blur()` and `isFocused()`
  remain deferred.
- **Scroll-into-view.** Every focus change that lands on a node inside a `<ScrollView>` reveals it, unless the
  `focus()` call that caused it asked for `preventScroll`. `computeScrollIntoViewOffset` in `FocusModel.cpp` is
  the whole of the arithmetic — one axis of `Element.scrollIntoView({block: "nearest"})`, kept where the coverage
  gate can see it: a target above or left of the viewport is revealed by scrolling exactly to its start, one below
  or right of it by scrolling exactly enough that its end lands on the viewport's far edge, a target already fully
  visible moves nothing, and a target larger than the viewport in either direction aligns to its start rather than
  its end — there is no offset that satisfies both edges, and the start is the one every browser's own
  `scrollIntoView({block: "nearest"})` picks. `InputDispatcher::scrollFocusedNodeIntoView` is the geometry around
  it — the innermost `<ScrollView>` ancestor, found through a `deepestAncestorMatching` helper shared with
  `focusableAncestorTag` rather than a second copy of `ScrollController`'s own ancestor walk, its viewport
  size, the offset the scene shows it at, and the focused node's frame relative to it, read fresh each time
  because a commit may have resized either — and it reveals the node by dispatching the **existing** `scrollTo`
  command `ScrollController::routeCommand` already applies: issue #248 adds no scroll physics of its own, it only
  ever asks for an offset that already exists to move to.

  The command this enqueues is a side effect of `InputDispatcher::dispatchCommands`, which
  `FabricHost::advanceScroll` calls *after* it has already drained the frame's command queue once for
  `ScrollController`'s own turn at it — so without a second, immediate drain, that `scrollTo` would sit queued for
  the `advanceScroll` call a frame later than the one the `focus` command arrived in. `advanceScroll` therefore
  drains the queue a second time in the same call, immediately, specifically to catch this. A headless run that
  synthesises a `focus` command and reads the scene back after too few frames is the regression proof for this:
  see `runFocusCommandedFabricBundle` and the `focus-command.png` golden below.

The golden pair is `packages/core/goldens/focus.png` — the ring, after Tab — and
`packages/core/goldens/focus-click.png` — the same first box, focused by a click at its centre instead, with no
ring at all. `hello_react --focus-click <bundle> <output.png> <x> <y>` is the second half of the rig
`--focus-tab` is the first half of; both run `packages/core/test-bundles/focus.js` and both are registered in
`goldens/fixtures.ts`. `packages/core/goldens/focus-link.png` is the ring around a link that wraps.

`packages/core/goldens/focus-command.png` is the scroll-into-view regression proof: `hello_react
--focus-command-golden <bundle> <output.png> <tag>` runs `packages/core/test-bundles/focus-scroll-list.js`, then
`FabricHost::injectFocusCommand` synthesises a `focus` `dispatchCommand` for `tag` directly, naming
`focusVisible` so that the ring shows which row took the focus — the same way
`--focus-click` synthesises the pointer events a click would have produced, rather than relying on the bundle's
own `dispatchCommand` call, which schedules a rendering update on the runtime scheduler instead of queuing
synchronously — and `runFocusCommandedFabricBundle` reads the scene back after exactly one frame.
`packages/core/e2e/focus-shift-tab-scroll.json` is the same fixture's keyboard
half under a real compositor: with nothing focused, Shift+Tab starts at the last focusable — the fixture's fifth
row, offscreen at rest — so one Shift+Tab press has to both focus it and scroll it into view.
`packages/core/e2e/focus-disabled-no-activation.json` is `focus.js`'s own disabled box, `delta`: `expectFailure`
asserts that a full traversal of the focusable set — which always skips it — never produces a `topFocus` on it,
so Enter and Space never reach a control that can never hold focus.

### The key payload, and where it diverges

`keyDown` and `keyUp` carry:

```text
{ key, code, ctrlKey, shiftKey, altKey, metaKey, repeat, isComposing }
```

`key` and `code` are DOM values, computed by `domKeyName` and `domKeyCode` in `InputPipeline.cpp` where the
coverage gate scores them, from what xkbcommon already hands the seat. `domKeyName` consults three things in
order, and the order is the whole of the rule: the named-key table first, so Tab, Enter, Escape and Backspace do
not arrive as the control characters their keysyms also produce; a single-character **keysym name** next, so
`Ctrl`+`a` is still `a` rather than the U+0001 the modified text would be; and the **text** last, which is what
turns keysyms named `slash`, `exclam` and `eacute` into `/`, `!` and `é` without a table entry each. Anything
left over is `Unidentified`, which is the DOM's own answer. `ISO_Left_Tab` — what a keymap reports for
`Shift`+`Tab` — maps to `Tab`, because the DOM says the key is `Tab` and the shift is in the modifiers.

`code` is the physical key, from the evdev keycode, so it does not move when the keymap does. Divergences from
the two platforms this is meant to match, named here rather than discovered later — react-native-macos#702 is the
issue filed when they were not:

| Field | Here | react-native-macos | react-native-windows |
| --- | --- | --- | --- |
| `key` | DOM value | DOM-ish, subset of keys (#437) | DOM value |
| `code` | DOM physical code | absent | present |
| `ctrlKey`/`shiftKey`/`altKey`/`metaKey` | present | present | present |
| `repeat` | present, `true` for a synthesized repeat | present | present |
| `isComposing` | present | absent | present (react-native-windows#5821) |
| `capsLockKey`, `numLockKey`, … | absent | present | absent |
| `nativeEvent.keyCode` | absent | absent | present |

`repeat` is `true` only for a `keyDown` this platform synthesized from `wl_keyboard.repeat_info`; the compositor's
own press and release carry `false`. `isComposing` is `true` for a key the input method is still composing, which
is how a handler tells a real Enter from the Enter that commits an IME candidate.

### Routing, and the unhandled-key policy

Key *events* go to the focused node. With nothing focused, a chord (a key with Ctrl, Alt or Meta) that a view claims
in `keyDownEvents` goes to the claiming view that is last in sibling z-order, and of two nested ones to the inner,
with its repeats and `keyUp` following to the same view. A plain key, claimed or not, stays the platform's, so a wrapper's Tab
claim does not stop the first Tab from starting focus: a window shortcut is a chord.
A view under `display: 'none'`, such as a covered stack screen, and a view behind a presented `<Modal>` get
nothing. Nothing is focused by this, and the claim stops the platform's own answer to the key as it does for a
focused view. Neither react-native-windows nor react-native-macos hands a key to a view that has no focus; Linux
does because an application's window-wide shortcuts are such a view (T3 Code's `T3KeyboardCommands`), which iOS
serves from the responder chain. Every other key pressed with nothing focused reaches **no node**, and that is a
policy rather than an omission: the surface root has no instance handle — see *Input* — so it cannot be an event
target, and on Wayland a key that reached this client is a key the compositor already routed here, so there is
nothing to escape to. react-native-macos#683 is what a platform that passes unconsumed keys back to the system
sounds like. Such a key can still **scroll**, which is a platform action and not a delivered event; see *Keyboard
scrolling* below.

The key reaches React **before** the traversal or activation it may also trigger, so a Tab is visible to the node
that had focus rather than swallowed by the platform. A key that arrives while a field is composing is delivered
the same way, with `isComposing` set, but does not reach the editor: the commit is the text, and letting the key
edit the buffer too would insert every character twice. There is no return channel from JavaScript on this path,
so a handler cannot cancel what follows; a view declares the keys it handles instead, below.

### Keys a view claims (`keyDownEvents`)

`keyDownEvents={[{ code: "Tab" }, { code: "Escape" }]}` on a `View`, a `Pressable` or a `TextInput` takes react-native-windows'
shape: the DOM `code`, `altKey`, `ctrlKey`, `metaKey` and `shiftKey`. An absent modifier must not be held. A claimed
key press is still delivered to `onKeyDown`, and then does not traverse, activate, scroll, close a `<Modal>` or go
back. The claim of the focused node, and of any ancestor up to its `<Modal>`, counts, also on a view Fabric flattens.
A focused field's editor still handles a key that only an ancestor claims. A composing key belongs to the input method
before any claim.

A claim does not stop JavaScript propagation, which react-native-windows' `View` does, and there is no TypeScript
declaration yet: it ships with the first typed consumer.

**Leaving such a view.** A claim of `Tab` alone leaves `Shift`+`Tab` and `Ctrl`+`Tab` moving the focus, and a
click elsewhere always does. A view that claims all three must give the user another way out, such as a claimed
`Escape` that its handler answers with `ref.blur()`, or it is a keyboard trap.

Enter and Space on a focused node synthesise **the same `click` the pointer path produces**, built by the same
code, with the target's own origin as the coordinates so the offset inside the target is zero. `Pressability`
therefore turns them into `onPressIn`, `onPressOut` and `onPress` with no keyboard path of its own, which is what
react-native-macos#1622 was missing.

A bare Escape that nothing consumed is the desktop's **hardware back** (#788). A focused `<TextInput>` consumes its
Escape to blur, so only an Escape that gets past it raises `hardwareBackPress`. A repeat is not back, because a
held Escape would otherwise unwind a whole navigation stack. Escape with Ctrl, Shift, Alt or Meta is not back
either. An `onKeyDown` Escape handler on a focused node that is not a text field does not suppress back, because
nothing returns from JavaScript on this path; the opt-out is #790. The frame thread hands
`hardwareBackPress` to the JavaScript thread through the runtime executor, without a payload, as Android's
`DeviceEventManagerModule` sends it. Linux bundles take upstream's `BackHandler.android.js`, the file react-native-windows also ships as its
own, so `BackHandler` and `useHardwareBack` listeners run. No `DeviceEventManager` module is registered, so
`BackHandler.exitApp()` does nothing, whether a listener-less back calls it or the app does. Android routes both
of those calls through the same `invokeDefaultBackPressHandler`, and closing the window there would close it on
every Escape that no listener handled.

### Keyboard scrolling, and what loses to a focused field (#441)

A scrollable region that cannot be scrolled from the keyboard is unusable without a mouse, and there is nothing
upstream to copy: React Native has no keyboard scrolling on any platform, no test for it on either, and
core#52833 — an iPad with a keyboard attached, the closest mobile gets to our default configuration — has been
open with no mechanism proposed.

**The arbitration rule is that a scroll key scrolls only what nothing else claimed.** `dispatchKeyEvent` already
resolves a key in a fixed order, and keyboard scrolling is appended to the end of it rather than inserted into
it: a composition in progress swallows everything, then the focused `<TextInput>`'s editor, then Tab traversal,
then Enter/Space activation of the focused node, then — and only then — `scrollByKey`. That is why Space types a
space in a field and clicks a `<Pressable>` before it ever pages a list, and why Home goes to the start of a line
rather than to the top of the list the field sits in. Page Down is the key that always scrolls, because nothing
above it in the order claims it.

A focused `<TextInput>` refuses **every** scroll key here, not only the ones its editor consumes. The editor
answers `Ignored` for Page Up and Page Down, and for the vertical arrows of a single-line field, and a field that
swallowed Home but let Page Down scroll the list out from under its own caret would be a worse contract than either
half alone.

**What a key scrolls** is the nearest `<ScrollView>` enclosing the focused node, found with the same
`deepestAncestorMatching` walk scroll-into-view uses. With nothing focused it is the surface's outermost
`<ScrollView>`, so a page of unfocusable text is readable without a mouse — the case the issue is actually about.

**How far** is `keyboardScrollIntent` and `keyboardScrollDestination` in `ScrollPhysics`, which are arithmetic and
therefore inside the coverage gate:

| Key | Step | Distance |
| --- | --- | --- |
| Page Down, Space | forward one page | `viewportLength - kKeyboardLineDistance`, never below one line |
| Page Up, Shift+Space | back one page | the same, negated |
| Home | to the start | `minimumScrollOffset` — `-contentInset.top`, not zero |
| End | to the end | `maximumScrollOffset` — where `scrollToEnd` lands |
| Arrow Down / Up | one line, vertical | `kKeyboardLineDistance` |
| Arrow Right / Left | one line, horizontal | `kKeyboardLineDistance` |

`kKeyboardLineDistance` is `kWheelNotchDistance`, so one arrow key and one wheel notch travel the same distance
and the two input paths do not disagree about what a step is. The issue asks for a line derived from the content's
line height; nothing reports one, because `LineBoxMetrics` needs an `ascent` and a `descent` no
`ScrollViewShadowNode` has and the vendored `TextLayoutManager` declares no `measureLines`. It is a stated
constant until a line box reaches the shadow tree. Shift with anything but the space bar is left alone: shift-arrow
and shift-Page Down extend a selection everywhere on the desktop.

The movement itself is **not** performed in the input path. `scrollByKey` enqueues the ordinary unanimated
`scrollTo` that `ScrollController::routeCommand` already clamps and brackets, exactly as scroll-into-view does, so
a keyboard scroll reaches `VirtualizedList` windowing as one `onScroll` at the new offset with no momentum after
it — the cadence of #45, not a third motion model — and `scrollEnabled={false}` refuses it there rather than in a
second gate here. The offset it reads is the one the last frame showed; keys arrive one per frame from the
compositor, so two aimed at one destination is not a case that occurs.

### The IME enable path

`TextInputFocusSink` in `InputPipeline.h` is the second half of the `ImeSink` seam. `ImeSink` is where a
composition lands; this is what decides whether a composition can start at all, and `zwp_text_input_v3` needs
both because `enable` is a request the client makes rather than a state the compositor infers. `TextInputClient`
implements it — `focusField`, `blurField`, `setSurroundingText`, `setCursorRectangle` and `flushTextInput` — and
`InputDispatcher` calls the first two with the content purpose of whatever field holds the caret, re-evaluated at
the end of every frame. The two setters follow the caret and are the field's to supply, and the flush is the one
place a frame's requests reach the wire; see *The session, and the two focuses that drive it* under *IME*.

`rnl_window --ime-debug` is unchanged and deliberately does **not** register the sink: it drives the same two
calls by hand, and both driving them would be two owners racing over one protocol object.

### The proof

```bash
hello_react --focus-tab packages/core/test-bundles/focus.js /tmp/rnl-focus.png 3
```

`packages/core/test-bundles/focus.js` is five views in a row: `alpha` and `beta` accessible, `gamma` with no
`accessible` at all, `delta` accessible but disabled, and `epsilon` accessible. Three Tab presses, one per frame
through the same `InputQueue` and `InputDispatcher` a window uses, and the trace is:

```text
focus: committed surface 1
focus: topFocus on alpha
focus: topKeyUp on alpha key=Tab code=Tab
focus: topKeyDown on alpha key=Tab code=Tab
focus: topBlur on alpha
focus: topFocus on beta
focus: topKeyUp on beta key=Tab code=Tab
focus: topKeyDown on beta key=Tab code=Tab
focus: topBlur on beta
focus: topFocus on epsilon
focus: topKeyUp on epsilon key=Tab code=Tab
```

Four things in there are the claims. The first press produces **no** `topKeyDown`, because nothing was focused
yet and an unfocused key is dropped — that is the unhandled-key policy, visible. Every press after it produces a
`topKeyDown` on the node that was focused *before* the traversal, which is the ordering rule: the key reaches
React before the traversal it triggers. The third `topFocus` is `epsilon` rather than `gamma`, which is the
focusable filtering — one view was never accessible and the next was disabled. And every `topBlur` is immediately
followed by exactly one `topFocus`, which is the double-emit prevention.

Adding a Space press to the same fixture adds one line, `focus: topClick on epsilon`, which is the activation
click: the same event the pointer path produces, and therefore the same `onPress` on the JavaScript side.

The golden `packages/core/goldens/focus.png` is the same run's picture: the ring on `epsilon`, the fifth view.
It is registered in `goldens/fixtures.ts` alongside the scroll fixture and regenerates with
`bun run test:golden:update`.

### Tests

`FocusModel.cpp` is in `scopedSourcePaths` at 100% line and branch, covered by `packages/core/tests/FocusTest.cpp`:
traversal order, both wraps, Shift+Tab, click-to-focus, blur-on-background, unmount-clears, reorder-across-commit,
keyboard-origin versus pointer-origin visibility, the traversal and text-component key rules, the role→key
activation table — a button role and the empty-role `Pressable` leaves activate on both Enter and Space, `link`
activates on Enter alone — and `computeScrollIntoViewOffset`'s five cases: already visible, above the viewport,
below it, exactly flush with both edges, and a target larger than the viewport.
`InputTest.cpp` covers the key naming and the activation click; `SceneTest.cpp` covers the focus mark, the ring on
a node that paints nothing else, and that a focus change damages exactly the old and the new frame.
`InputDispatcher` itself is outside the gate for the reason `TextInputClient` and `WaylandSeat` are: what is left
in it is Fabric plumbing that needs a `UIManager` and a committed tree, and `--focus-tab`, `--focus-click` and the
`focus-visible-tab-vs-click` e2e scenario are the tests for it.

### Deferrals, with owners

- **`focusable`, `tabIndex` and `nextFocus*` as props.** Linux has its own `HostPlatformViewProps`
  ([ADR-0007](adr/0007-linux-host-platform-view-props.md)), and each prop joins it with the change that reads it.
  `accessible` is what stands in for `focusable`; `tabIndex` is why traversal is mount order and only mount order.
- **Programmatic `blur()` and `isFocused()`.** react-native-macos#518 and #913. `focus()` is no longer deferred —
  see *Focus-visible's second layer* below — but `blur()` and `isFocused()` are the same `dispatchCommand`/
  JavaScript-surface story for the other half of the pair, and neither is on the M1 path.
- **Directional navigation and focus zones.** Arrow-key movement needs a geometric model of "the next control to
  the right", and focus zones need containers that trap it. Neither is on the M1 path and the Prime Directive
  says the second consumer has to exist first.
- **Accessibility focus.** The screen-reader cursor is a second focus with its own order, and there is no
  accessibility tree here at all — no AT-SPI bridge, no `accessibilityRole` mapping. A separate subsystem.
- **`preventDefault` on a key.** Fabric's event path has no return channel a platform can read synchronously, so a
  view declares its keys in `keyDownEvents` (above). `keyUpEvents` waits for a default on release to claim.
- **Key repeat** is no longer a deferral either: `KeyRepeat` synthesizes it from `wl_keyboard.repeat_info`, once
  per frame. Named in *Input* as well.
- **Keys during composition** is no longer a deferral. While a `zwp_text_input_v3` composition is active a key is
  still dispatched — to React, with `isComposing` set — but not to the editor, because text arrives as a commit and
  only as a commit, and letting the key edit the buffer too would insert every character twice. The rule, and why
  it is the one place this platform withholds a key from the field, is in *TextInput*.
- **The ring's colour.** Fixed accent, not the compositor's. Reading the system accent is an
  `org.freedesktop.portal.Settings` round trip and a theming subsystem, and there is no other themed value yet.
- **Clipped-out nodes.** A focusable scrolled out of an `overflow: hidden` ancestor is still in the tab order.
  Skipping it means asking the scene for visibility during a shadow-tree walk, which is the one place the two
  models would have to agree; it waits for a case that needs it.

## IME

Issue #26, milestone M1. Composition through `zwp_text_input_v3`, which ADR-0001 makes a prerequisite of
`<TextInput>` rather than an accessibility afterthought: most of the world's languages cannot be typed at all
without it, so a text field that has keys but no input method is a text field for English.

Nothing here draws a candidate window. On Wayland the compositor's input method owns that popup, and the only
thing a client owes it is the rectangle around the cursor to avoid — which is the single largest reason this is a
few hundred lines rather than a subsystem.

```text
zwp_text_input_v3 ─▶ TextInputClient ─▶ TextInputV3State ─▶ InputQueue ─┐   frame thread
   preedit_string                          batches until done           │
   commit_string                                                        │
   delete_surrounding_text                       InputDispatcher ◀──────┘
   done(serial)                                        │ ImeSink
                                                       ▼
                                              the focused text field (#17)
```

### Binding, and which version

`WaylandWindow` binds `zwp_text_input_manager_v3` from the registry and asks the seat for one `zwp_text_input_v3`
— the object is per seat, not per surface, because text-input focus follows the seat's keyboard focus. A
compositor that does not advertise the manager leaves `WaylandWindow::textInput` null and the window keeps
working with keys alone; that is not hypothetical, it is what a bare weston without an input method does.

The manager is bound at **version 1**. The protocol XML lives at
`$(pkg-config --variable=pkgdatadir wayland-protocols)/unstable/text-input/text-input-unstable-v3.xml` — under
`unstable/`, not `stable/`, because v3 is still an unstable protocol and its `z` prefix says so. wayland-protocols
1.49 raised the interface itself to version 2, which adds `action`, `language` and `preedit_hint` events plus
`set_available_actions`, `show_input_panel` and `hide_input_panel`. Binding version 2 would oblige us to answer
events no component exists to render, so version 1 it is; the generated listener struct still carries the version 2
members, which is exactly why `TextInputClient::makeTextInputListener` value-initialises the struct and fills it
member by member instead of using a designated initialiser. `wayland-scanner` generates the client header and the
private code into `build/<preset>/packages/core/wayland-protocols`, into `rnl_text_input`, mirroring what
`rnl_xdg_shell` already does for xdg-shell. Nothing generated is checked in.

### Everything is double-buffered, in both directions

v3 sends a composition in pieces and none of them mean anything on their own. `preedit_string`, `commit_string`
and `delete_surrounding_text` each modify pending state; `done` replaces the current state with all of it at once
and resets the pending values to initial. Applying a piece when it arrives is not a shortcut, it is a different
protocol, and it is what produces the duplicated and reordered characters that IME bug reports are made of.

`TextInputV3State` is that buffer, as a pure class with no Wayland types in it, and `applyDone` returns the
`InputEvent`s in the order the protocol's own `done` description evaluates them:

1. replace the existing pre-edit with the cursor,
2. delete the requested surrounding text,
3. insert the commit string with the cursor at its end,
4. insert the new pre-edit and place the cursor inside it.

So a batch that deletes, commits and re-composes yields `ImeDeleteSurrounding`, then `ImeCommit`, then
`ImePreedit`, and a text buffer that applies them in arrival order is correct by construction. A pre-edit that
changed only its cursor pair is still an event, because an input method moving the highlight through a candidate
is telling the field to repaint. `-1, -1` means the cursor is hidden.

Requests are double-buffered the same way: `enable`, `set_surrounding_text` and `set_cursor_rectangle` are all
pending until a `commit`, so `TextInputClient` caches what it was told and issues the three together. A text field
never has to know that `commit` exists.

Two empty values are protocol-significant rather than harmless. An empty surrounding text means "this client does
not support surrounding text", and an all-zero cursor rectangle means "this client does not know where its cursor
is" — and the protocol warns that once the empty value is applied, later attempts to change it may have no effect.
Neither is sent until there is something real to say.

### The serial, and what a mismatch means

The compositor counts our `commit` requests and sends that count back as the serial on `done`. A serial that is
not our own count means the compositor answered a state we have already replaced: the pending composition it
carries is discarded outright (#371 — applying it would type the abandonment into whatever field holds the caret
now, which is the state-not-transferred-between-fields corruption zed#52952 and #59882 describe), and the
surrounding text and the cursor rectangle we sent are treated as never having landed, going out again on the
first `done` whose serial matches. `enable` clears the gate, because the `commit` that carries an `enable`
cannot wait for a serial that only another `commit` would produce. A stale `done` leaves the applied pre-edit
in place. A matching `done` without a pre-edit or a session reset clears it.

### Focus, and what enabling costs

`enter` and `leave` follow the compositor's keyboard focus. Both invalidate every piece of state the protocol
carries, in both directions: after either one the compositor knows nothing about this text input, the pre-edit on
screen is gone, and a field that wants composition must `enable` again and re-send its state. `leave` therefore
emits an empty `ImePreedit` when a composition was on screen, so the field clears it rather than leaving a
half-composed word behind.

`enable` is refused while the text input has no focus, because the protocol says the compositor ignores every
request from a text input that has not been sent `enter`.

### The session, and the two focuses that drive it (#340)

`TextInputSession` is that policy as one state machine, and `TextInputClient` is reduced to executing what it
hands back. It is a separate class because it is the part that can be wrong in a way a picture never shows: the
session is a sequence of requests over time, and every bug in the list issue #340 is built from is a sequence,
not a frame.

**Enablement is re-evaluated, never latched.** The session requires compositor keyboard focus and a focused,
editable `<TextInput>`. Losing either disables it. Making the field read-only disables the IME while preserving
keyboard focus. If a composition is active, disabling the session queues an empty preedit. It reaches the editor
on the next frame, after this frame’s queued commands have run. `InputDispatcher` checks
`TextInputController::focusedContentPurpose` each frame because props can change on the focused field. A "show
password" toggle changes `secureTextEntry` without moving the caret. Focusing a non-field also disables the session,
preventing candidate windows over ordinary interface elements.

**The protocol has no reset request, so a field swap is `disable` then `enable`.** Each half carries its own
`commit`, because they are two transactions: the first says everything you were told belongs to a field that no
longer has the caret, the second builds the new one. Skipping it is how one field's surrounding text ends up
describing another's. The teardown also clears whatever composition was on screen, so an alt-tab or a click
elsewhere mid-composition leaves no half-composed word behind.

**A `leave` is not a blur.** The compositor taking keyboard focus away ends the session without a request — a
request from a text input that has not been sent `enter` is ignored — and leaves the field, its buffer and its
cached state exactly where they were. The first `enter` after it enables again and re-sends the surrounding text
and the cursor rectangle, which is the round trip an input method that "stops working after switching window"
never gets.

**One `commit` per frame.** Nothing reaches the wire until `flushTextInput`, which the dispatcher calls once per
frame after the frame's reconciliation, so a frame that changed the field, its text and its caret is one batch.
The surrounding text and the cursor rectangle are each compared against what was last sent — the rectangle in the
integer surface coordinates the protocol carries — so a caret that jitters below a pixel and a field that
re-measured to the same numbers generate no traffic at all.

**`set_content_type` comes from the field's props.** `secureTextEntry` is the password purpose plus the
`hidden_text` and `sensitive_data` hints, which is what keeps a password out of an input method's history;
`keyboardType` maps to the closest purpose the protocol names — `email-address` to `email`, `url` to `url`,
`phone-pad` and `name-phone-pad` to `phone`, `number-pad` to `digits`, `numeric` and `decimal-pad` to `number`,
and everything else to `normal`. `keyboardType` is a `TextInputProps` string on this platform for that one reason:
a desktop has no on-screen keyboard whose layout it could change.

Not in it: suppressing the cursor rectangle while an xkb compose sequence is in flight, which needs the
`xkb_compose_state` the *Deferrals* list still owns under #39. There is no compose state to ask.

### Keys during composition

While a composition is active the compositor may still send `wl_keyboard.key` events, and the rule for React is
that **key events are not text**. Text arrives only as `ImeCommit`. A `keyDown` that arrives during a pre-edit is
either a key the input method did not consume or one the compositor chose to forward, and a `<TextInput>` that
inserts characters from key events as well as from commits will double every character the moment an input method
is running. The platform does not filter those keys — with fcitx5 under a wlroots compositor the keyboard grab
means most of them never arrive in the first place, and second-guessing which ones did would be a filter that
disagrees with the compositor.

### How `<TextInput>` plugs in

`ImeSink` in `InputPipeline.h` is the contract: `onImePreedit`, `onImeCommit`, `onImeDeleteSurrounding`.
`TextInputController` implements it, and `InputDispatcher` routes composition events straight to it — they are the
one input that is not hit-tested, because the target is whatever holds the text cursor rather than whatever is
under the pointer. A composition that arrives with no field focused is dropped rather than queued.

The controller is also what gives `TextInputClient::setSurroundingText` and
`setCursorRectangle(x, y, width, height)` real values: the text around the caret and the caret's rectangle in
surface-local coordinates, so the candidate window lands beside the caret instead of on top of it. Both are sent
for the focused field on every frame its caret moves. See *TextInput*.

### The proof, without a `<TextInput>`

```bash
./build/dev/bin/rnl_window --ime-debug
```

`--ime-debug` enables the text input on the window itself as soon as the compositor gives it focus, reports a stub
surrounding text and a fixed 2x24 caret rectangle at (64, 64), and prints every composition batch. It composes
with `--fabric` and `--screenshot`; on a compositor with no text-input manager it says so on stderr and carries on.

With fcitx5 running and its input method switched to Pinyin, focusing the window and typing `nihao` then space
prints:

```text
[rnl-ime] enabled on the focused surface
[rnl-ime] preedit "n" cursor 1..1
[rnl-ime] preedit "ni" cursor 2..2
[rnl-ime] preedit "niha" cursor 4..4
[rnl-ime] preedit "nihao" cursor 5..5
[rnl-ime] commit "你好"
[rnl-ime] preedit "" cursor 0..0
```

The last two lines are the whole claim: the commit and the pre-edit that ends the composition arrive in one
`done` batch and in that order, and the empty pre-edit is what tells a field to remove the composing run. The
exact pre-edit strings are the input method's business — fcitx5's Pinyin engine shows the typed letters, Anthy
and Hangul engines show composed syllables instead — so the shape of the sequence is the assertion, not the
strings.

### Manual checklist, Hyprland with fcitx5

`fcitx5` is not a build dependency and CI never installs it; this is a developer-machine check. On Arch:
`sudo pacman -S --needed fcitx5 fcitx5-configtool fcitx5-chinese-addons`, then run `fcitx5` with
`fcitx5 --replace -d`. It needs no `GTK_IM_MODULE` or `QT_IM_MODULE` for this: those environment variables are for
toolkit clients, and a Wayland text-input client is reached through the compositor.

1. `bun run --filter @react-native-linux/core run:window:ime` opens the usual placeholder window and, once the
   compositor focuses it, prints `[rnl-ime] enabled on the focused surface`. Nothing else is printed while typing
   with the input method off.
2. Switch to Pinyin with fcitx5's toggle (`SUPER SPACE` on stock Omarchy) and type `nihao`. The candidate window
   appears **beside the caret rectangle**, near (64, 64) in the window rather than at the window's corner or the
   pointer, and each letter prints a `preedit` line.
3. Press space. One `commit` line with the composed characters, immediately followed by an empty `preedit` line.
   No further output until the next composition.
4. Press escape mid-composition. The pre-edit is abandoned with an empty `preedit` line and no commit.
5. Click another window and come back. Focus loss prints an empty `preedit` line if a composition was open, and
   the return prints `enabled on the focused surface` again — that is `enter` invalidating all state and the
   client re-enabling, which is the sequence a compositor is entitled to require.
6. Switch the input method back off and type ASCII. Nothing is printed, because plain keys are not composition;
   they arrive as `keyDown`/`keyUp` and go to the pointer's node. See *Input*.
7. `./build/dev/bin/rnl_window --ime-debug --fabric packages/core/test-bundles/fabric-view.js` behaves the same
   with a bundle loaded, and the bundle's own output is unaffected.
8. On a compositor without the manager — `weston --backend=headless` is one —
   `[rnl-window] the compositor does not advertise zwp_text_input_manager_v3` goes to stderr and the window still
   opens and still closes cleanly.

### The compositor and input-method matrix

The client half of this is uniform; the half that draws the candidate window is not.

| Compositor | `text-input-v3` | `input-method-v2` | What that means here |
| --- | --- | --- | --- |
| Hyprland, sway, wlroots | yes | yes | fcitx5 runs as the input method and draws its own popup. The reference configuration for this checklist. |
| KDE / kwin | yes | yes | Same, and kwin also ships its own virtual keyboard path. |
| GNOME / mutter | yes | **no** | Composition works, but fcitx5 cannot render a candidate window without the `kimpanel` shell extension. That is a GNOME limitation, not something a client can fix. |

ibus is the other common input method and speaks `input_method_v1` on Wayland, so under wlroots compositors it
effectively only serves XWayland clients; fcitx5 is the one to test against. None of this changes what this client
sends — it is the same protocol either way — which is the argument for having implemented v3 and nothing else.

### Tests

`TextInputV3State` and `TextInputSession` are pure classes for exactly one reason: they are the parts that can be
arithmetically wrong, so they belong where the coverage gate can see them. Both are in `scopedSourcePaths` at
100% line and branch.

`packages/core/tests/ImeTest.cpp` covers the composition buffer — the batching order, the last-preedit-wins rule,
the cursor-pair change, the composition-ending empty pre-edit and the reset that takes a half-composed word off
the screen. `packages/core/tests/TextInputSessionTest.cpp` covers the session over the interleavings the reports
in #340 describe: neither focus alone enables it, both together do with the field's content type, a field focused
and then the window losing keyboard focus, a `leave` mid-composition and the `enter` that rebuilds the session
without the field losing its buffer, a compositor that sends `leave` before the app blurs, two fields swapped in
one frame, a content type toggled under the caret, state that did not change not being sent again, the two empty
values the protocol reads as "never", a stale serial and a compositor that never answers with a matching one. The
`keyboardType`-to-purpose table is checked case by case in the same file, against the function in
`InputPipeline.cpp`.

`TextInputClient.cpp` is outside that scope for the same reason `WaylandSeat.cpp` is: what is left in it is
protocol plumbing that needs a compositor, and `--ime-debug` is the test for it.

The session's transitions are observable without a compositor, because `InputDispatcher` writes one trace line
per change — `[rnl-ime] field focused purpose=email`, `[rnl-ime] field blurred` — and `TextInputClient` writes
the session lifecycle's own, `[rnl-ime] session enabled` and `[rnl-ime] session disabled`, which are the two
transitions no field change explains: a re-enable after a keyboard leave and enter. `hello_react --type
packages/core/test-bundles/text-input-session.js /tmp/rnl-session.png "{Tab}{Tab}{Tab}"` prints them for a
fixture of one field and one focusable node that is not a field, and the `text-input-session` e2e scenario asserts
the same three lines across a Tab into the field, a click on the button and a Tab back.

The composition e2e is `text-input-compose`, driven by `rnl_window --inject-key-sequence`: the key-sequence
grammar `parseKeySequence` already speaks, paced one token per interval across the frame loop. Pacing starts at
the bundle's first commit rather than at window creation, because a token that lands before the tree exists, such
as a Tab with no field to focus, is lost (#631). Where the
compositor advertises `zwp_text_input_manager_v3`, `{Preedit:...}` and `{Commit:...}` route through the session —
the same `preedit_string`/`commit_string`+`done` pair the wire carries, so the teardown and the serial gating are
exercised and not only the editor the run lands in — and `{SessionLeave}`/`{SessionEnter}` replay the keyboard
leave and enter a compositor with one window cannot be made to produce. Where it does not — cage advertises no
text-input manager — a composition token falls back to the editor-level events, which is that delivery minus the
session, and the session traces do not appear; the session lifecycle stays the unit gate's below.

The scenario walks a committed composition into field A, a focus change to field B, a clean composition and
commit in B, then a second composition in B — asserting the ordered traces and the two committed texts, with
nothing of B's landing in A. The walk commits before the focus change because it must: while a composition is
open, every key belongs to the input method (#54's routing rule), so a Tab mid-composition is dropped on every
compositor, not just this one. The abandoned-composition walk — a run still composing when the caret leaves — is
the controller unit gate above and the `{SessionLeave}`/`{SessionEnter}` pair where a text-input manager exists.

What still needs a real compositor is the wire decode under live traffic, which `ImeTest` covers with recorded
sequences, and the compositor-side half of the protocol — being the input method rather than talking to one,
`input-method-v2` — which stays the *Deferrals* below.

### Deferrals, with owners

- **Pre-edit rendering** is no longer deferred: the field of *TextInput* draws the composing run as an underlined
  span and places the caret from the cursor pair `ImePreedit` carries. What is still absent is a *styled* pre-edit
  — version 2's `preedit_hint` would let an input method mark part of a run differently, and there is one style
  here for the whole of it.
- **`input-method-v2`.** The compositor side of the protocol — being the input method rather than talking to one
  — is what a virtual-IME e2e test and any in-process candidate window would need. It is not on the M1 path and
  the Prime Directive says a second protocol implementation waits for a second reason to exist.
- **`text-input-unstable-v1` and XIM.** Neither is implemented and neither is planned. v1 is the GTK-era protocol
  that v3 replaced, and XIM is X11's, which reaches this platform only through XWayland — which this platform
  does not use. ADR-0001's Wayland-only decision is what makes that a closed question rather than an open one.
- **Content hints beyond the two.** `set_content_type` carries `keyboardType` and `secureTextEntry` since #340;
  `autoCapitalize` and `autoComplete` would add hints rather than a purpose and land with the props that need
  them.
- **`set_text_change_cause`.** The client must tell the input method when the text changed for a reason other
  than composition. That needs a text buffer that can change for another reason, which is #17.
- **Compose sequences and dead keys.** `xkb_compose_state` turns `dead_acute` + `e` into `é` without any input
  method running. It is xkbcommon's, it belongs beside the keymap in `WaylandSeat`, and it is a keyboard feature
  that composition does not supply.
- **Version 2.** `preedit_hint` would let an input method style parts of a pre-edit, and `language` would let a
  field follow the input method's language. Both need a rendering field first.

## TextInput

Issue #17, milestone M1, with the parity matrix of #53 and the key and focus contract of #54 as its acceptance.
This is the component ADR-0001 says is not "working" without IME, and it is six pieces: a component descriptor
that upstream does not ship, a pure editing model, a controller that reconciles that model with React, caret and
selection geometry from the same paragraph the text is drawn with, the painting of all of it, and the key routing
that decides who gets a keystroke.

`react-native-macos` has 79 `TextInput` issues and the only component-specific label in the repository. That list
is this section's specification: macOS inherits `NSTextView` and only has to reconcile with it, and we inherit
nothing — the buffer, the selection model, the caret geometry, the scroll offset, the paste normalisation and the
secure masking are all ours to get wrong.

### The component, and why the descriptor is ours

`ReactCommon/react/renderer/components/textinput` ships the shared half of the component — `BaseTextInputProps`,
`BaseTextInputShadowNode`, `TextInputState` and `TextInputEventEmitter` — and **no `platform/cxx` directory**.
Its own `CMakeLists.txt` globs `*.cpp platform/android/**/*.cpp` unconditionally and puts `platform/android/` on
the public include path; unlike `rrc_view` and `react_renderer_textlayoutmanager` it calls no
`react_native_android_selector`, so there is no platform slot to swap a source into and nothing to swap into it.
The source-list edit that replaced the `TextLayoutManager` and `ImageManager` stubs therefore does not apply.

The other half of the same pattern does. `packages/core/CMakeLists.txt` adds **our own target**, `rnl_textinput`,
over the two vendored translation units we want — `BaseTextInputProps.cpp` and `TextInputEventEmitter.cpp` — and
`src/TextInputComponent.h` defines `TextInputProps`, `TextInputShadowNode` and `TextInputComponentDescriptor` on
top of the base classes. No vendored file is edited, the Android props, shadow node and `MapBuffer` state are
never compiled, and the configure fails loudly with a named error if those two sources ever move.

`TextInputProps` adds exactly three props to the shared base, because upstream keeps them on its platform props:
`secureTextEntry` (iOS carries it inside `TextInputTraits`, Android on `AndroidTextInputProps`), `caretHidden` and
`selectTextOnFocus`. The descriptor constructs the `TextLayoutManager`, exactly as iOS' does, so a field and a
`<Paragraph>` measure through one implementation of SkParagraph.

### The pipeline, end to end

```text
wl_keyboard / zwp_text_input_v3 ─▶ InputQueue ─┐                                    frame thread
                                               │
                            InputDispatcher ◀──┘
                                  │ focused node, key routing, composition
                                  ▼
                          TextInputController ──▶ EditorModel          the buffer, pure, gated at 100%
                                  │                    │
                                  │                    └─▶ TextSegments   ICU graphemes and words
                                  ├──▶ ConcreteState<TextInputState>::updateState   → Yoga → the scene
                                  ├──▶ TextInputEventEmitter    onChange, onSelectionChange, onKeyPress, onSubmitEditing
                                  ├──▶ LinuxMountingManager::setEditorState        text, caret, selection, composing run
                                  └──▶ TextInputFocusSink       enable, surrounding text, cursor rectangle
                                                       │
                          RetainedScene ◀──────────────┘
                                  │ SceneEditorContent on the primitive
                                  ▼
                          ScenePainter::paintEditor    selection, text, underline, caret
```

The split between `EditorModel` and `TextInputController` is the one this codebase makes everywhere.
`EditorModel.cpp` is pure — no React types, no Skia, no Wayland — and is inside the 100% line-and-branch coverage
gate; `TextInputController.cpp` is a `UIManager` lookup, a state write, four emitter calls and a scene mark, none
of which exists without a committed shadow tree, and `--type` is the test for it.

### The text lives in three places, and that is the contract

React Native's controlled-value contract is not a convention here, it is the reason three copies of the same
string exist and the direction of travel between them:

| Where | What it is | Who writes it |
| --- | --- | --- |
| `EditorModel` | the buffer the user is editing, plus the event count of the last edit | the platform |
| `TextInputState.attributedStringBox` | what Yoga measures, and what is displayed until the field was published once — the **masked** string for a secure field | the platform, after every edit |
| `TextInputState.reactTreeAttributedString` | what React believes the value is, built from `props.text` | upstream's `BaseTextInputShadowNode::updateStateIfNeeded` |

The scene does not wait for the second copy. `publish` hands it the text together with the caret, the selection and
the composing run, all from one revision of the `EditorModel`, so the frame that answers a key press shows the letter
even while JavaScript is busy (#1006). From then on the scene draws only what was published: a commit that carries the
text of an earlier key cannot bring it back, and a value or a style from React is drawn once the next frame's
`publish` has taken it over, focused or not. A commit that mounts between that `publish` and the paint therefore
shows the old text for this one frame. The state update itself stays asynchronous. Committing it on the frame
thread was measured and rejected, because it competes with JavaScript's commits.

While an edit is unanswered, the published text has the field's own style, so nested `<Text>` spans lose their colour
until React answers; #694 fixes it.

The rule, and both halves of it are load-bearing:

**A value from React is adopted only when `reactTreeAttributedString` changed *and* the `mostRecentEventCount` it
arrived with equals the buffer's.**

The count is the lower of the state's and the `mostRecentEventCount` prop. `writeState` puts the field's own count into
the state and leaves React's text there, so the state's alone would pass a value any number of keys old whenever a state
write came between the commit and the frame that reads it. A hidden field is not laid out, so its state keeps the text
of an older commit, and the prop's alone would pass that. One known limit, shared with iOS: a value made of nested
`<Text>` that a parent commits again, unchanged, to decline a key is not taken, while a string value arrives by the
`setTextAndSelection` command.

- Without the *changed* test, an uncontrolled field is emptied on every re-render: `TextInput.js` sends
  `text: ''` for a field with no `value`, and echoes the event count faithfully, so the counts match and an
  unconditional adopt would delete what the user typed.
- Without the *count* test, a render that is one keystroke behind wins: React re-renders with `value` as it was
  two frames ago, the buffer is replaced, and the caret jumps backwards mid-word. That is
  react-native-macos#2127, and #2066 is the same machinery failing in the other direction.

When an update is ignored the platform writes its own buffer back into the state on the same frame, so the
picture never shows a value React proposed and the platform rejected. `EditorModel::reconcileProps` owns the
count half and is unit-tested against both; `TextInputController::reconcile` owns the changed half.

`mostRecentEventCount` is incremented by an edit and by a pre-edit that changes the buffer, which is how iOS and
Android count marked text. An edit that leaves the buffer as it was, such as committing the pre-edit already shown,
moves nothing, as on Android, so it raises no `onChange` of its own. Edits that move the count but leave the buffer
where it was by the end of a frame, such as a pre-edit and its cancellation, still raise one with the unchanged
text: it is the only event that hands JavaScript the count, and without it every later `value` would be stale. A controlled field echoes each pre-edit back as its `value`: the echo of the current one
equals the buffer and changes nothing, and a late echo of an earlier one carries an old count and is dropped, so
neither ends the composition.

### The editing model

`EditorModel` is byte offsets and nothing else, and every offset it produces is on a grapheme boundary by
construction: the public mutators clamp what they are given, so a caret that would split a UTF-8 sequence or a
combining mark cannot be produced from outside.

| Operation | Rule |
| --- | --- |
| Insert | replaces the selection, or the composing run when one is open — which is why a commit needs no method of its own. |
| Backspace / Delete | remove the selection when there is one, otherwise one **grapheme cluster**, and are a no-op at the ends. react-native-macos#480 is a crash on the second of those. |
| Left / Right | one grapheme; with a selection and no Shift they collapse it to the edge they point at. |
| Ctrl+Left / Ctrl+Right | the start of the previous word and the end of the next, skipping the whitespace run — a boundary list alone would stop inside it. |
| Home / End | the line's own ends, which is the whole buffer for a single-line field. |
| Shift + any of them | moves the caret and leaves the anchor, so the selection grows from where it started. |
| `maxLength` | counted in **UTF-16 code units**, as iOS and Android count it, so an emoji costs two. An insertion is truncated to what fits; one that truncates to nothing is refused rather than deleting the selection. |
| Newlines in a single-line field | collapsed to spaces on the way in, so a multi-line paste cannot put a break in a line that has no way to show it — react-native-macos#2303. |

Grapheme and word boundaries come from ICU, through the same `SkUnicode` instance the paragraph builder uses:
`segmentText` in `TextPipeline.cpp` calls `computeCodeUnitFlags` for grapheme starts and `getUtf8Words` for word
boundaries. `EditorModel` takes them as an injected `TextSegmenter` rather than calling Skia itself, which is what
keeps it in a coverage gate whose binary links no Skia at all. Without one it falls back to
`segmentUtf8CodePoints`, a deliberate subset: every grapheme boundary is also a code-point boundary, so a caret
driven by the fallback never lands inside a UTF-8 sequence — it only fails to treat a combining sequence as one
step. That is the same Skia-off degradation the text pipeline already has rather than a second Unicode
implementation to keep in sync.

### secureTextEntry, and where the masking happens

The editor keeps the unmasked buffer. `EditorModel::displayText` replaces each grapheme cluster with U+2022.
`displayOffsetForByte` and `byteForDisplayOffset` translate offsets. The controller publishes the masked string
in `TextInputState`. Before that asynchronous update arrives, retained-scene masking protects drawn text and both
automation tree dumps. When a mounted field turns secure, the scene's editor state still holds the plain text it was
published with until the next frame's `publish`; it is masked wherever it is read. Upstream Yoga measurement during
that interval is tracked separately in #877.

Every mounted field gets a buffer. On each commit `InputDispatcher` compares the tree with the last one it processed,
skips the subtrees they share, and hands every new or changed `TextInput` node to the controller, so a field that is
never focused still publishes its masked string on the first frame. The headless render paths dispatch one empty input frame before reading the scene for
the same reason — a frame is not only what the compositor sent, it is also where fields publish.
react-native-macos#423 is the bug this arrangement is shaped around.

### Caret and selection geometry

Every rectangle comes from `measureEditorGeometry` in `TextPipeline.cpp`, beside `layoutParagraph` and through it,
so the caret is measured against the paragraph that is drawn. A second layout of the same string would eventually
disagree with the first, and a caret in the wrong place is the most visible bug a text field has —
react-native-macos#1395, #1921 and #2127 are three of them.

- The **caret** is a one-point-wide rectangle taking its height from the glyph after it, so it follows the line
  rather than a constant; at the end of the text the glyph before it supplies the line and the caret sits on its
  trailing edge. Only an empty field invents a height, and only then.
- The **selection** is `getRectsForRange` with `RectHeightStyle::kMax`, so the rectangles of one line share a
  height and a selection across a line break is two boxes rather than a ragged one. That is case 5 of the parity
  matrix and `text-input-multiline-selection.png` is the picture of it: two Tabs reach the wrapped field and
  Ctrl+A selects all 106 characters, so the first line is highlighted to its full width and the second stops
  where the text does.
- The **composing run** is the same call, drawn as a one-point underline along the bottom of each box.
- Offsets crossing into Skia are **UTF-16 indices** into the displayed string, because that is the index space
  SkParagraph's public API speaks. `utf16LengthOfUtf8` and `utf8OffsetForUtf16Index` are the two conversions, and
  they live in `EditorModel.h` because they are arithmetic and arithmetic belongs where the gate can see it.

The declarations are in `src/TextGeometry.h`, which links no Skia, and the definitions are in `TextPipeline.cpp`,
which does. Call sites are guarded by `RNL_ENABLE_TEXT_GEOMETRY`, defined only when the Skia build is on; without
it a paragraph already measures as zero, so a field has no geometry to ask about and the caret still moves by
grapheme because that half is arithmetic.

**The caret height is asserted, not assumed** (#53, case 4). Every `--type` run proves, for each field in the
scene, that the caret is as tall as the line its own midpoint lands in — the same proof the text goldens run for
the paragraph box, extended to the field. `text-input.js` carries four fields that exist only for it: 12, 24 and
40 point, and a 40 point `lineHeight` on a 16 point font. Their measurements are the assertion:

```text
tag 13 caret 16.34 on a 16 point line     tag 15 caret 54.48 on a 54 point line
tag 14 caret 32.69 on a 33 point line     tag 16 caret 40    on a 40 point line
```

The tolerance is one point, because the caret is the line's exact height and the line metric is a rounded one. A
caret that took a constant height — react-native-macos#1395 — would be wrong by tens of points at the fourth
field and by a fraction at the first, so one font size can never carry the others.

**Scrolling is the caret dragging the window**, on whichever axis the field is a window on.
`followedScrollOffset` in `EditorModel.h` is that rule and is the same function for both: the offset moves only
far enough to bring the caret back inside the content box and is clamped to `[0, content - box]`, so a caret in
the middle of the text leaves the window exactly where the last edit left it, and content that fits scrolls to
zero. A single-line field is a window on one long line and scrolls horizontally; a multiline field wraps instead,
so it never scrolls horizontally and scrolls **vertically** when its lines outgrow the box —
react-native-macos#2905 is that feature missing. The painter clips to the content box and translates by both
offsets, and the click-to-caret hit test adds both back, so a press lands on the glyph it looks like it lands on
in a scrolled field.

`text-input-multiline-scroll.png` is the picture: a value four lines long in a box two lines tall, with the caret
at its end, so the last two lines are what is drawn. The rule itself is `FollowedScrollOffsetTest` in
`EditorTest.cpp`, inside the 100% gate.

### Inner scrolling (#256)

A fixed-height multiline field is a `<ScrollView>` with a paragraph and a caret in it, and the two ways its
window moves are deliberately different rules:

- **The caret drags the window.** That is `followedScrollOffset`, above, and it runs on a frame whose caret
  moved and only then. Typing past the bottom, Enter at the last visible line, Home, End and a click all move
  the caret, so all of them bring the window with them.
- **The wheel moves the window and leaves the caret alone.** There is nothing to follow, so the whole of that
  rule is `clampedScrollOffset` — `[0, contentHeight - boxHeight]`, the same clamp `followedScrollOffset` ends
  with, which is why they are one function and not two ranges that can drift apart.

Following on **every** frame instead of only the ones whose caret moved is what makes a wheeled field snap
straight back to a caret nobody touched, which reads as a field that refuses to scroll at all. `publish`
therefore remembers the caret it last dragged the window to, and a frame that finds it unchanged clamps the
offset the wheel left rather than following. The clamp still runs on that frame, so a controlled value replaced
by a shorter one pulls the window back to the new end of its content instead of leaving it past it.

**Which of the two scrollables the wheel reaches is decided once, in `ScrollController::scrollViewUnderPointer`.**
A multiline `<TextInput>` whose lines outgrow it is the deepest scrollable there, so the wheel is the field's and the
enclosing `<ScrollView>` does not also move — the tug-of-war in
[core#49226](https://github.com/facebook/react-native/issues/49226). That is the same deepest-wins rule two
nested ScrollViews already follow rather than a second rule for fields, and it has the same consequence: **there
is no chaining at the end stops.** A field already at the bottom of its content swallows further notches instead
of handing them to its ancestor, exactly as an inner ScrollView does. Moving the pointer off the field scrolls
the ancestor again.

**`scrollEnabled` is what makes a field one of these, and it is routing only.** It is not on upstream's
`BaseTextInputProps` — iOS carries it in `TextInputTraits` and Android on `AndroidTextInputProps`, both under a
`platform/` directory this platform does not compile — so it is on our `TextInputProps` beside `secureTextEntry`,
and it defaults to true. `TextInputController::canScroll` is the one answer both routing sites use, because
`ScrollController` declining to claim the wheel and `TextInputController` claiming it have to agree exactly. It is
`isScrollableField` and lines that outgrow the box by at least a point, as last published. A field with
`scrollEnabled={false}`, an empty one or one whose text fits is not a scrollable, so the walk continues past it and
the wheel scrolls the page (#840).

The issue that asked for this proposed that `scrollEnabled={false}` should make the field **grow** instead. It
does not, here: a field's height is `onContentSizeChange` and auto-grow, which **#114 owns**, and a field with no
fixed height already grows whatever this prop says. Making the prop mean "grow" as well would be a second growth
path beside #114's, disagreeing with it the first time either changed. So the prop decides who gets the wheel and
nothing else.

**`editable` is deliberately not part of the predicate.** A read-only field still scrolls, on every platform that
has one — [core#35388](https://github.com/facebook/react-native/issues/35388) is the bug filed when `multiline`
with `editable={false}` did not scroll at all.

Two smaller decisions fall out of the field being a few lines tall rather than a page:

- **A notch moves it whole, on the next frame, with no deceleration.** `kWheelNotchDistance` is shared with
  `ScrollView`, so one turn of the wheel covers the same distance over a field and over the page it sits on; what
  is not shared is the ease: a few lines are too short a way to need one.
- **Only the vertical axis.** A multiline field wraps rather than scrolling horizontally, so a shift-wheel or a
  touchpad's second axis has nothing to move here and is left to the ancestor.

`onScroll` is emitted from the field's own `TextInputEventEmitter` whenever that offset changed, last in the
frame's order — after `onChange`, `onContentSizeChange` and `onSelectionChange` — because the window is a
consequence of all three: the text changes, the size it measures to changes, the caret is placed against that
size, and only then does the window have somewhere it has to be. `contentOffset` on the metrics is that window,
which is the number `onScroll` reports.

`text-input-inner-scroll.js` is the fixture: a five-line field holding fifteen lines, inside a `<ScrollView>`
with a 900-point sibling under it so the outer viewport is real too. `text-input-inner-scroll-bottom.png` and
`text-input-inner-scroll-top.png` are its two ends, reached with `{Ctrl+A}{Right}` and `{Ctrl+A}{Left}` — a
collapse to one end of the selection, because the vertical caret motion that would be the obvious way there is
still #17's deferral. The e2e scenario of the same name is the wheel half, which `--type` cannot express: it
wheels up past the top, back down past the bottom, and then moves the pointer off the field and wheels again, so
the trace reads `topScroll on inner`, `offsetY=0`, `topScroll on inner`, `topScroll on list` in that order —
the field clamping at both ends and the ancestor moving only once the pointer left the field.

The arithmetic half is `ClampedScrollOffsetTest` beside `FollowedScrollOffsetTest` in `EditorTest.cpp`, inside
the 100% gate: a wheel inside the content, a wheel past either end, content that fits, and content that shrank
under a window already past its new end. The routing half is `ScrollControllerTest` — the wheel over a field that can
scroll, over one that cannot, beside the field, and a horizontal one over it — and the `scroll-axis-routing` and
`scroll-axis-routing-modal` scenarios, and the prop table itself is
`ScrollEnabledDefaultsToTrueAndIsWhatMakesAFieldAWindowOnItsOwnContent` in `TextInputControllerTest.cpp`, which
covers the default, the explicit `false`, a single-line field and the read-only one.

The e2e trace asserts the **last offset that moved**, not every notch, because a clamp that does not move emits
nothing: `onScroll` fires when and only when the offset changed, so wheeling further into an end stop is
correctly silent and a scenario that expected a line there would be asserting the opposite of the contract.

### The placeholder (#255)

The placeholder is a second paragraph, not a second widget: `readEditorContent` in `RetainedScene.cpp` builds it
by taking `getEffectiveTextAttributes` off the field's own props — the same call that resolves the value's font,
weight, letter spacing and alignment — and substituting only `foregroundColor`, and only when `placeholderTextColor`
is meaningful. Every other native text field gets one piece of this wrong (react/core#50137, #45853 ignore the
custom font; #42589 ignores `letterSpacing`), and every one of them shares the same fix: stop building the
placeholder from a second set of defaults.

Two consequences fall out of building it this way rather than being asserted separately:

- **The caret of an untouched field indexes the placeholder's own first glyph, because there is nothing else for
  it to index.** `node.text` is the placeholder's `AttributedString` for the whole time the value is empty, and
  `measureEditorGeometry` runs on `node.text` — there is no second, hypothetical "empty value" paragraph the
  caret could be measured against instead. Caret index 0 of the placeholder's paragraph *is* the placeholder's
  first glyph, under `textAlign: 'left'`, `'center'` and `'right'` alike, which is what fixes react/core#41105 and
  #38528 (caret misplaced against an empty value, and wrong under `textAlign="center"`) as a consequence of the
  representation rather than as a special case for either bug.
- **The placeholder is a hint, not a name.** `isPlaceholder` is `value.isEmpty()`, recomputed whenever the
  field is published, so the placeholder disappears the instant the buffer holds one grapheme and
  returns the instant the last one is deleted — nothing remembers having shown it before. `RetainedSceneTextInputTest`
  in `SceneTest.cpp` — inside the 100% gate `RetainedScene.cpp` is scoped to — proves the font/weight/letter-spacing/
  alignment match, the caret-indexes-the-first-glyph claim, the appear/disappear transition, and that a multiline
  placeholder shares the field's own `ParagraphAttributes` object rather than a copy, so it wraps under the same
  `maximumNumberOfLines` and break strategy the value would.

`text-input-placeholder.js` carries the pixel proof the gate cannot: left, centre and right `textAlign`, all bold,
italic and letter-spaced, plus a multiline field whose placeholder is long enough to wrap. `--type` always spends
its first Tab reaching the fixture's own first field, so `text-input-placeholder-left.png` needs no explicit
press, `text-input-placeholder-center.png` is one more and `text-input-placeholder-right.png` two more — one
golden per alignment, each with its own field focused and its caret pictured at the placeholder's own leading
edge. `text-input-placeholder-typed.png` is the other half of the claim: one character typed into the left field,
the placeholder gone, and the caret that indexed the placeholder's first glyph now sitting after the glyph that
replaced it.

Not done here: whether the *AT-SPI* tree exposes the placeholder as a `placeholder-text` attribute rather than the
accessible name is #216's e2e proof, not this one's.

### The caret blink

Frame-driven, not timer-driven: `FabricHost::advanceCaretBlink` is called once per frame from the window loop,
flips the phase every 600 ms, and every flip goes through `RetainedScene::setEditorState`, which damages that one
field's frame and nothing else. There is no timer in the frame path and ADR-0001 says there will not be one.

A window that loses activation hides the caret and stops the blink, as Chromium does, so it can sleep (#711). When it
is active again, the caret starts visible with a full interval. A compositor that never activates the window leaves the
caret blinking.

A headless run **never advances it**, so the caret in a golden is always in its visible phase and a checked-in
picture is reproducible. Any edit or caret move also resets the phase to visible, which is what makes a caret
stay solid while a key is held down.

### Key routing, and every decision this makes

`InputDispatcher` asks the focused field before it applies the traversal and activation rules, and the field
answers with one of three things: the key was ignored, it was consumed, or it was consumed and focus should
leave. The numbered decisions issue #54 asks to be written down:

1. **Tab always traverses**, in a multiline field as well as a single-line one. A field that inserted a tab would
   be a field with no keyboard way out, and there is no `blurOnSubmit` equivalent for Tab to opt out with.
2. **Enter always fires `onSubmitEditing`** and is never swallowed — react-native-macos#1082. What it does
   besides that is `submitBehavior`, through upstream's own `getNonDefaultSubmitBehavior`: `newline` (the
   multiline default) inserts a line break, `blurAndSubmit` (the single-line default) submits and blurs, and
   `submit` — which is what `blurOnSubmit={false}` compiles to — submits and keeps focus. `onEndEditing` follows
   `onSubmitEditing` in all three of the submitting cases. One exception, as GTK inserts a line break whatever is held
   and react-native-macos submits on a bare Return only: in a multiline field that submits, a Return held with Shift,
   Alt or Meta inserts a line break and submits nothing.
3. **Escape blurs.** It is the other keyboard way out, and a field that swallowed both Escape and Enter would be
   a trap.
4. **Ctrl+C, Ctrl+X, Ctrl+V and Ctrl+A reach the field and never the application** — react-native-macos#2075 —
   and `disableKeyboardShortcuts` turns all four off. Ctrl+Left and Ctrl+Right are word motion rather than
   shortcuts. **Ctrl+Z is deliberately not consumed**: there is no undo stack, and swallowing a key that does
   nothing would make undo look implemented and broken rather than absent.
5. **Space types a space**, because it is a character key and the field consumes it before the activation rule
   sees it. On a `<Pressable>` the same key still activates, for the same reason: nothing consumed it first.
6. **A click outside blurs the field and emits `onBlur` once**, which is the focus model's existing rule and
   react-native-macos#999. A click inside places the caret at the glyph nearest the pointer, and a drag from
   there extends the selection.
7. **While a composition is active a key reaches React but not the editor.** It is dispatched with `isComposing`
   set, so a handler can tell a real Enter from the Enter that commits an IME candidate (react-native-windows#5821),
   but the editor ignores it: text arrives as a commit and only as a commit, so a field that also inserted the key
   events an input method leaves behind would double every composed character. That is the react-native-macos#683
   and #2312 ordering rule, and it is the one place this platform withholds a key from the field.

A read-only or non-`editable` field still selects and copies; only the mutating branches are gated.

### The events

Through upstream's `TextInputEventEmitter`, so the payloads are the ones `TextInput.js` already parses:

| Event | When | Payload |
| --- | --- | --- |
| `change` | the event count differs from the last reported count. As on iOS and Android, setting a value from the app raises no `change` event | the **unmasked** text, the selection, the event count |
| `selectionChange` | the selection differs from what was last reported | the same shape |
| `keyPress` | before the edit a key makes | the key, as upstream's own mapping of the text — an empty string is `Backspace`, a line feed is `Enter` |
| `submitEditing`, `endEditing` | Enter, per the table above | text and event count |

`onChangeText` has no C++ event of its own on any platform: `TextInput.js` derives it from `change`, which is why
`change` is emitted before `selectionChange` — a selection that arrived first would describe a string React has
not been told about yet.

`focus` and `blur` are the focus model's, dispatched by `InputDispatcher` through `EventEmitter` as they are
for every other focusable node. They carry no text or selection, which is a divergence from iOS and is listed as
a deferral below rather than fixed by emitting a second event with the same name.

Pending changes are published **per delivered batch**, the frame's or an early one (#1079). A subsequent key
press or blur can also publish a pending edit within the batch so its handler sees the updated text.

### Content size, and auto-grow (#114)

A field's content size is the size its displayed text measures to at the width the field laid out with —
`measureEditorGeometry`'s `contentWidth` and `contentHeight`, the same measurement the caret comes from — and
`publish` records it on the field every frame. It is what `onContentSizeChange` reports, and the event fires
when and only when that size differs from the last one reported, the first frame a field exists included, which
is the iOS rule and the one [core#52854](https://github.com/facebook/react-native/issues/52854) says Fabric lost.
Without text geometry the size is the container, which is what the metrics carried before.

The order for one keystroke is fixed and is the whole of the contract
[core#46813](https://github.com/facebook/react-native/issues/46813) asks for: the buffer takes the key, the
paragraph is re-measured, the state is written so Yoga relays out, the caret is placed against the new
measurement, and then `onChange`, `onContentSizeChange` and `onSelectionChange` are emitted in that order —
`onContentSizeChange` between the two because it is a consequence of the text and a selection is measured
against the size it reports. `text-input-grow.js` prints that trace, and the e2e scenario of the same name asserts
it under a compositor.

**Why an uncontrolled field never grew.** `BaseTextInputShadowNode::attributedStringBoxToMeasure` consults the
state's string only when the state is "meaningful": a revision past the initial one *and* a font-size multiplier
on its `reactTreeAttributedString` equal to the layout's. `updateStateIfNeeded` is what writes that multiplier,
on the first layout — but it skips a field whose React-tree text is empty, because
`AttributedString::appendFragment` drops an empty fragment and the fresh string is then content-equal to the
empty one the state starts with. The multiplier stays NaN, NaN compares unequal to everything, and every layout
after that measures the placeholder no matter what the state says. That is
[core#54570](https://github.com/facebook/react-native/issues/54570), and it lives in the shared header, not in
a platform. The fix here is `TextInputShadowNode::initialStateData`: the initial state carries the effective text
attributes with the multiplier the root's default `LayoutContext` measures with, so the first platform-side
edit — which advances the revision — is what the next layout measures. `TextInputControllerTest` asserts the
initial state; `text-input-grow-first.png` and `text-input-grow-after.png` are the field one line tall with its
placeholder and three lines tall after `one{Enter}two{Enter}three`, with the sibling below it standing wherever
the field's bottom edge is.

**A rejected edit reverts on the frame after the parent answers it (item 4).** `EditorModel::reconcileProps`
already adopts a `value` exactly when its echoed event count matches the buffer's, whatever the text —
`ARejectedEditWithAMatchingEventCountRevertsWithoutMovingTheCount` in `EditorTest.cpp` pins that down in
isolation: the revert does not move the count again, and the caret clamps to the reconciled text's own end.
`TextInputController::reconcile` was checked for the matching bug and turned out to already be correct: no
production change was needed here, and one was tried and reverted — see below. `text-input-reject.js` is the
controller-level proof, through a real committed shadow tree: a digits-only field's parent strips a keystroke it
does not accept, and the trace shows the buffer fall back to what the parent actually approved (`"123"`, not the
mount value `"12"` and not the rejected `"123x"`) on the very next reconciliation, with the event count held
still across the revert — reverting is answering the edit, not making a second one.

A same-text reject — a parent that declines an edit by re-committing *exactly* the value it already had, rather
than a sanitized one — is not provable here, and not because nothing was tried. Upstream's own
`BaseTextInputShadowNode::updateStateIfNeeded` compares the *content* of the incoming attributed string against
what is already in state and skips the write entirely when they are equal, `mostRecentEventCount` included: a
parent that answers with the unchanged value produces no observable change in `TextInputState` at all, by
upstream's own design, whatever event count it echoes. A `reconcile` that reacted to the event count alone
(tried and reverted — it treated `TextInputController::writeState`'s own write, which also advances
`mostRecentEventCount`, as if it were a fresh answer from React one frame later, and reverted a live edit that
was never rejected by anyone) is not a fix for this; it is a different bug wearing the shape of one. The
sanitizing case above is the general, observable form of "the parent declines what was typed": the corrected
value is a real answer to `reactTreeAttributedString`, and there is no upstream gate standing between it and
`reconcile`.

**A fixed-height field's first line does not move once the run settles (item 5, core#54304).** The general
first-frame proof of issue #46 covers a node's own frame, matrix and clips, and that alone is not enough for a
`<TextInput>`: the paragraph inside a field can settle somewhere different while the field's own box holds
still, which none of those three would show. `haveSameEditorGeometry` in `GoldenRenderer.cpp` is the addition —
for a primitive carrying both `SceneTextContent` and `SceneEditorContent` it compares three things between the
first and settled snapshots: `measureEditorGeometry`'s `contentWidth`/`contentHeight`, `measureParagraphMetrics`'s
first-line height, and `restingFirstLineTop` — the same dimensions and the same line count do not rule out the
paragraph resting at a different vertical position inside an unchanged box, which is exactly the gap between "the
same size" and "the same place."

`restingFirstLineTop` answers where a field's first line would rest, not by reading the caret rectangle
`TextInputController::publish` writes: an unfocused field's caret and scroll offset are published through that
side channel (`SceneEditorState`), which has not run at all by the time the *first* snapshot is taken, so reading
it compares a real, settled position against an unpublished default of zero regardless of whether the paragraph
itself moved. Instead it recomputes the position a fresh mount rests at — the caret at the end of the committed
text, and `followedScrollOffset` from a resting offset of zero, exactly `TextInputField::scrollOffsetY`'s own
default — from the attributed string, paragraph attributes and content box every snapshot already carries. Doing
that identically on both snapshots is what makes the comparison side-channel-independent: two snapshots of the
same committed text and box always rest at the same computed position, so a real shift can only come from the
text or the box actually differing, which the earlier dimension checks already catch, or from a mistake in this
calculation itself — verified by deliberately adding a constant offset to one side and confirming the run fails
with `tag 10 rested its first line at -0 points from the content box's top on the first frame and 9001 once
settled`, then removing the offset and confirming a clean pass.

`text-input-first-frame.js` is the fixture — a fixed-height multiline field four lines deep in a box four lines
tall, with a marker below it standing wherever a first-line shift would have reached — and it was checked against
a real regression, not only against itself: a throwaway fixture that commits a short value first and clones in
the fixture's own long value from a `setTimeout` (`scroll-first-frame.js`'s own async-settle pattern) fails with
`tag 10 measured 39.6x22 of content on the first frame and 339.1x66 once settled`, and passes once the two
commits carry the same text.

**A `<TextInput>` and a `<Text>` holding the same string in the same style have the same height (item 6).**
This does not hold against a field given an explicit height of its own — several fixtures style a field taller
or shorter than its text on purpose, to prove the caret and the scrolling rules — so it cannot be asserted for
every field in every fixture. `doesEveryTextInputAgreeWithACompanionText` in `GoldenRenderer.cpp` instead scans
the scene for a `<TextInput>`/`<Text>` pair holding the same text and compares their committed heights, matching
on the string rather than the whole attributed string: a field and a `<Text>` build their fragments through
different code paths with different incidental attributes (a `parentShadowView`, a text-alignment default) that
do not bear on height, and asking for those to agree too would make the proof about the fixture rather than
about the layout. `text-input-text-height.js` is the fixture: a `multiline` field and a `<Text>` with the same
string, the same style and no explicit height, so each one's box height is exactly its own measurement —
`multiline` matters because a single-line field measures unwrapped and scrolls, which is not the same question
as a `<Text>`'s wrapped height. Every other fixture's fields have no `<Text>` with the same words, so the check
is a silent no-op for them.

### The proof

```bash
hello_react --type packages/core/test-bundles/text-input.js /tmp/rnl-typing.png "Hello{Left}{Left}X"
```

`packages/core/test-bundles/text-input.js` is three fields in tab order: a plain single-line one with a border, a
radius and a placeholder, a `secureTextEntry` one that already has a value, and a multiline one whose value wraps.
One Tab focuses the first, so everything after it is typed there. The trace begins:

```text
text-input: committed surface 1
text-input: topFocus on plain
text-input: topKeyUp on plain key=Tab
text-input: topKeyDown on plain key=H
text-input: topKeyPress on plain key=H eventCount=0
text-input: topChange on plain text="H" selection=1..1 eventCount=1
text-input: topSelectionChange on plain text="H" selection=1..1 eventCount=1
```

Four things in there are the claims. The first Tab produces **no** `topKeyDown`, because nothing was focused yet
and an unfocused key is dropped — the unhandled-key policy, unchanged. `topKeyPress` carries the event count
*before* the edit and `topChange` the count after it, which is the reconciliation counter moving. The two arrow
presses in the middle of the sequence produce a `topSelectionChange` and no `topChange`, because moving a caret
is not an edit. And `X` lands between the two `l`s, so the run ends with `text="HelXlo"`.

On an editable field, `onKeyPress` reports text characters (including Space), `Backspace`, `Enter`,
`ArrowLeft`, `ArrowRight`, `ArrowUp`, `ArrowDown` and `Escape`. Linux follows React Native for Web for
arrows and Escape. The iOS and Android text fields omit those keys. Each press or repeat reaches JavaScript
before the resulting selection or blur event. A modal takes Escape before it reaches the field.

The notation is `parseKeySequence` in `InputPipeline.cpp`, which is inside the coverage gate: every character is
itself, `{Left}` `{Right}` `{Home}` `{End}` `{Backspace}` `{Delete}` `{Enter}` `{Escape}` `{Tab}` name a key,
`{Shift+Left}` and `{Ctrl+A}` add modifiers. `{DeleteSurrounding}` deletes one byte before the caret.
`{Preedit:nih}` and `{Commit:你好}` inject the composition events an input method would have sent — which is
what lets a headless run exercise the IME path with no compositor and no input method installed. Every event
is delivered on its own frame. Cage has no input method, so `{Preedit:}` explicitly ends an injected composition.

Two goldens are registered in `goldens/fixtures.ts`, both from that one fixture:

- `text-input-typing.png`, from `"Hello{Left}{Left}X"`. The first field reads `HelXlo` with the caret between
  `X` and `l`; the second shows seven bullets and no trace of its value; the third shows its value wrapped onto
  several lines. The first field's border and radius are drawn, which is react-native-macos#2738, and its
  18-point text is drawn in the field's own style, which is #447.
- `text-input-selection.png`, from `"Hello world{Ctrl+A}"`. The same picture with `Hello world` in the first
  field, every character of it behind a translucent selection rectangle, and the caret at the end of it.

### Tests

`EditorModel.cpp` and `Clipboard.cpp` are in `scopedSourcePaths` at 100% line and branch, covered by
`packages/core/tests/EditorTest.cpp`: insertion and deletion at the caret, grapheme-aware motion with and without
a segmenter, word motion including the whitespace-only case, selection extension and collapse, replace-selection,
`maxLength` in UTF-16 code units, single-line newline collapsing, secure masking and both offset conversions,
pre-edit apply/replace/end, commit, `delete_surrounding_text` including the boundary snap, and every
`mostRecentEventCount` reconciliation rule. The crash cases from react-native-macos#480, #486, #432 and #2270 are
regression tests named after what they do rather than after their issue numbers.

`InputPipeline.cpp` gains the key-sequence parser and `isTextKey`, both inside the same gate.
`TextInputController.cpp` and `TextInputComponent.cpp` are outside it for the reason `ScrollController.cpp` is:
what is left in them needs a `UIManager` and a committed tree, and `--type` is the test.

### Deferrals, with owners

- **The primary selection.** Ctrl+C, Ctrl+X and Ctrl+V move text through `src/Clipboard.cpp`, which
  `WaylandClipboard` keeps in step with the system selection (*Clipboard (#60)*), and JavaScript reaches the same
  clipboard through `RNCClipboard` (`getString`, `setString`, `hasString`; #23). Middle-click paste of the
  primary selection is still #60's.
- **Undo and redo.** No stack, and Ctrl+Z is deliberately left unconsumed so the absence is visible.
- **Visual lines for Home and End.** They go to the ends of the line between line breaks, not of the wrapped row
  (#1092). Up and Down do move by row: `moveByLine` asks the laid-out paragraph, and `EditorModel` keeps the
  column over shorter rows until something else moves the caret.
- **Bidi caret placement.** The paragraph direction is hardcoded left-to-right, as *Text* already records, so a
  caret in a right-to-left run is placed by visual order and not by logical order. It lands with
  `writingDirection`.
- **Autocorrect, spellcheck and text prediction.** No dictionary service, no underline model, no suggestion UI.
  `autoCorrect` and `spellCheck` are accepted and ignored.
- **Selection handles and the context menu.** Both are touch and mouse affordances with their own hit testing;
  neither is on the M1 path and the Prime Directive says the second consumer has to exist first.
- **Text shadows on a field.** The same deferral *Text* already records for `<Text>`.
- **`onFocus` and `onBlur` payloads.** They arrive through `EventEmitter` with no text or selection in them,
  because emitting a second event of the same name from `TextInputEventEmitter` would double them.
- **`selectTextOnFocus`, `autoFocus` and programmatic `focus()`/`blur()`/`clear()`.** The first two are parsed
  and not acted on, and the third arrives as a Fabric command through `IMountingManager::dispatchCommand`, which
  queues it but executes nothing — the same deferral *Focus and keyboard* records.
- **`set_content_type` and `set_text_change_cause`.** `keyboardType`, `autoCapitalize`, `secureTextEntry` and
  `autoComplete` map onto the content hints `zwp_text_input_v3` carries, and the protocol asks a client to say
  when its text changed for a reason other than composition. Both are small and both need an input method to
  test against, so they wait for the fcitx5 checklist to grow a field to type into.
- **Two paragraph layouts per field per frame.** The painter measures the geometry and then paints, and both
  build the paragraph. SkParagraph's shaped-run cache absorbs the repeat; removing it means a paragraph type
  crossing the Skia-free header boundary, and it belongs with the frame-time work in #20.
- **Auto-sized secure fields.** After the controller publishes the masked string, Yoga uses the width of the
  bullets to size a field with no explicit width. Earlier measurements can still use the unmasked value (#877).

## Switch (#261)

`<Switch>` is drawn from the scene: a pill filling the node's frame, and a circular thumb inset from it by
`kSwitchThumbInset` on every side. `packages/core/src/SwitchContent.h` holds both — `switchGeometry` returns the
track as a `SceneRoundedBox` built by `roundedBorderBox`, so the pill goes through the one corner clamp of issue
#99 rather than around it, and returns the thumb as a centre and a radius. `ScenePainter` calls it and draws two
shapes; it computes nothing, which is what keeps the geometry inside the coverage gate.

The component is ours only in part. `SwitchNativeComponent.js` is declared `interfaceOnly`, so codegen stops at
`SwitchProps` and `SwitchEventEmitter` and every platform writes the shadow node itself — `AppleSwitchShadowNode`
is the same seven lines with `RCTSwitchSize()` where `src/SwitchComponent.h` has `kSwitchSize`. It is a
`LeafYogaNode` and a `MeasurableYogaNode` measuring 51x31, which is `UISwitch`'s own size and the box
react-native-windows reports too. It has to measure: `Switch.js` gives the control `alignSelf: flex-start` and no
width of its own, and a switch that measures at nothing renders as nothing, which is react-native-macos#1699.

### The props, and which names this platform takes

`Switch.js` branches on `Platform.OS === 'android'`. This platform is not Android, so it takes the other branch,
which sends `value`, `disabled`, `tintColor` (`trackColor.false`), `onTintColor` (`trackColor.true`) and
`thumbTintColor` (`thumbColor`). The same generated props class also carries `thumbColor`, `trackColorForFalse`
and `trackColorForTrue` — the Android branch's names for the same three values — and the scene deliberately does
not read them: two names for one value is two answers to one question. They are `deviating` in
`docs/prop-coverage.json` for that reason.

`ios_backgroundColor` is not a native prop at all. `Switch.js` folds it into `style.backgroundColor` with
`borderRadius: 16`, so it arrives as the ordinary view background every node already paints, underneath a track
that covers the whole frame and hides it. Nothing platform-specific implements it and nothing needs to; it is not
in the ledger because it is not a prop any props class declares.

The colours a switch falls back to are iOS' dark-appearance `UISwitch`: `#39393D` off, `#34C759` on, a white
thumb. A `disabled` switch draws all three at half alpha, multiplied by whatever opacity it inherited — iOS dims
and keeps the app's colours, react-native-windows drops them for a fourth palette, and dimming is the one that
still lets an app recognise its own switch.

### The toggle, and why nothing moves until React says so

A press emits `onChange` carrying `!props.value` and the node's tag, and changes no pixel. The control is fully
controlled: react-native-windows' `SwitchComponentView::toggle` sends exactly this and makes its `setValue`
command an explicit no-op, and iOS de-dupes against `props.value`. So a `<Switch>` whose `onValueChange` ignores
the press stays where it was, by construction rather than by a correction.

`InputDispatcher::emitSwitchChange` is the one emission, and both the pointer path and the activation path call
it, so Space and Enter on a focused switch are the same toggle a click is rather than a keyboard path of their
own. A `<Switch>` is focusable because it is a control: `Switch.js` sets `accessibilityRole` and never
`accessible`, so the prop `isFocusableNode` otherwise reads is false on every switch React Native renders, and
`disabled` takes focusability back out — the same rule `accessibilityState.disabled` applies to everything else.
The ring is the ordinary focus ring, drawn inside the border box.

### The travel

`SceneSwitchContent::thumbProgress` is zero at the off end and one at the on end, and it is scene state rather
than a prop, because React commits a boolean. A node mounting for the first time starts at the end its value
names — a screen that opens with a switch on shows it on — and an update keeps the position its thumb has
reached, so the commit React makes in reply to `onValueChange` starts the travel rather than finishing it.

`RetainedScene::advanceControlAnimations` moves it by `frameMilliseconds / kSwitchToggleMilliseconds` per frame,
which is 150 ms end to end: react-native-windows animates its thumb for 167 ms and Android's `SwitchCompat` for
250 ms, and this sits between them. It is elapsed time rather than a step per frame, so a 120 Hz display and a
60 Hz one move the thumb the same distance in the same interval — the rule `animatedImageFrameIndex` already
sets for a GIF. The track colour is mixed between the off and the on colour in the same proportion, so one
gesture is one animation rather than a slide and a separate colour switch.

Damage is the switch's own extent cut by the clips it inherits, so a toggle repaints one control. A switch an
ancestor's `overflow: hidden` has clipped away keeps travelling and damages nothing: its target is a committed
prop, and a thumb that had to catch up on the frame it was revealed would jump.

### The proof

- `packages/core/tests/SwitchTest.cpp` — the geometry, the travel and the scene content, all inside the 100 %
  gate: the pill, the thumb at both ends and halfway, a frame too narrow to hold the thumb its height would give
  it, a frame too small to hold an inset thumb at all, the wall-clock schedule, the colour mix, the
  mount-at-the-end rule, the dimming, the damage rectangle and the clipped-away case.
- `switch.png` — off, on, disabled off, disabled on, `trackColor`/`thumbColor` at both ends, and the controlled
  toggle at rest.
- `switch-mid-toggle.png` — the same fixture five frames after a click on that seventh tile, which is 83 ms of
  the 150 ms travel and the only picture that proves the travel is animated rather than instant.
- `switch-toggled.png` — twelve frames after the same click, which is 200 ms and therefore past the end of it.

  `--clicked-frame <bundle> <out> <x> <y> <frames>` is the flag both go through: a click and then a named number
  of frames, because the thumb only starts moving once React has committed the value the press asked for, and no
  existing flag draws a frame after that commit. It runs the click through `deliverClickFrames` and exits through
  `finishFabricRun`, so it settles and reports `hasSettled` exactly as every other golden runner does.
- `packages/core/e2e/switch.json` — a real click under the compositor, asserting the `topChange` payload, the
  reply the bundle commits, and a screenshot crop of the toggled switch.

  Its crop is compared against `switch-toggled.png` and not against the mid-animation one, because the scenario
  screenshots half a second after its click and the thumb has arrived by then. Two goldens of one control at two
  instants is the point; naming them a letter apart, or pointing the compositor's picture at the raster proof of
  a different instant, is how a blessed screenshot silently pins the wrong frame.

## ActivityIndicator (#261)

`<ActivityIndicator>` is a stroked arc: three quarters of a circle with round caps, rotating once per second.
`packages/core/src/ActivityIndicatorContent.h` holds the arithmetic — `activityIndicatorPhase` turns elapsed
milliseconds into a fraction of a revolution and `activityIndicatorGeometry` turns that plus the frame into the
box, the stroke and the two angles Skia's `drawArc` wants.

Nothing here is ours except the drawing. `ActivityIndicatorViewNativeComponent.js` is not `interfaceOnly`, so
codegen produced the props, the shadow node and the descriptor, and `FabricHost` registers upstream's
`ActivityIndicatorViewComponentDescriptor` unchanged. There is no measurement either: `ActivityIndicator.js`
turns `size` into a 20-point or 36-point style box before the props ever reach C++.

`size` therefore picks the stroke width and not the box — 2 points for `small`, 3 for `large`, which is close to
what react-native-windows' scaled Lottie art works out to (1.875 and 3.375). A frame-proportional stroke would be
the prop applied twice and would thin to nothing on a box an app sized itself; `UIActivityIndicatorView` keeps a
line width per style for the same reason. `color` defaults to `#999999`, which is the one default
`ActivityIndicator.js` actually writes down — it applies it on iOS and leaves the prop null everywhere else, and
this platform has no theme service to ask, the same deferral the focus ring's colour carries.

`animating` is what stops the clock. A stopped indicator accumulates no elapsed time, asks for no frame and
damages nothing, and keeps the angle it stopped at, so `animating` going false and true again resumes the arc
rather than snapping it to the top. `hidesWhenStopped` then decides whether the frozen arc is drawn at all.
react-native-windows hides the ring but leaves it spinning in that state; stopping the clock is both cheaper and
what the prop says. An indicator an ancestor has clipped away is stopped by the same rule an animated `<Image>`
is, and its elapsed time is likewise where it paused.

Damage is the indicator's own box, so a spinner in a corner of a screen repaints that corner and nothing else —
which is the whole point of a partial-redraw renderer having a spinner at all.

### The proof

- `packages/core/tests/ActivityIndicatorTest.cpp` — the phase, the wrap, the centring, both stroke widths, a
  frame with no room for a stroked circle, the visibility rule, the props, the advance, the stop-and-resume and
  the clipped-away case.
- `activity-indicator.png` — `small` and `large` animating, a custom colour, stopped and hidden, and stopped and
  held, each over a panel so an invisible tile is still visibly a tile.

## Modal (#794)

`<Modal>` draws inside the window's own surface, on an overlay layer of the retained scene
([ADR-0005](adr/0005-modal-and-alert-draw-in-the-window-surface.md)). This is its first slice: the component and
the scene. Focus, Escape and the wheel are the input slice's, and animations come later.

**Component.** `Modal.js` runs unmodified over upstream's shadow node, props, state and event emitter
(`rrc_modal`). The descriptor is ours, in `packages/core/src/ModalHostComponent.h`, because upstream's is `final`
and its `cxx` initial state is 0x0, which lays the first frame out at zero size (react-native#50442). Its
`createInitialState` reads the surface size from the `DimensionsSource` that `Dimensions.get` answers from, which
`FabricHost` puts into the `ContextContainer`. `adopt` is upstream's. A resize configures the `DimensionsSource` first, and `FabricHost::setSurfaceSize`
then calls `resizePresentedModals`, which gives every open modal the new size through an immediate state update,
so a modal follows a window resize in the same frame. The walk is skipped when no overlay is presented. A modal
created before the configure but committed after the walk is caught at its mount: `LinuxMountingManager` compares
an inserted `ModalHostView`'s state with the `DimensionsSource` and asks for the difference at the next beat.

**Scene.** `insertChild` of a `ModalHostView` appends it to its surface's overlay list, ahead of any overlay
already nested inside it, because Fabric inserts a new subtree's children before the subtree itself. `removeChild`
and `deleteNode` take it out in the same transaction, so a modal removed by a commit is out of the hit path in
that commit, however fast the next one follows (react-native#50152). The node stays its parent's child, but the
parent's walk skips it. `snapshot` paints each surface's tree and then its overlays in list order. Each overlay
walk starts at the surface origin with an identity matrix, full opacity and no clip, so no ancestor's transform,
opacity, `overflow` or `zIndex` reaches it. `findNodeAtPoint` asks only the topmost overlay. A point that misses
its children lands on the overlay itself, the backdrop, and never on anything beneath it. Damage stays the
subtree extent, so a modal with a backdrop damages the whole surface and a transparent one only what it paints.

`transparent` and `backdropColor` need nothing here: `Modal.js` turns them into the container's
`backgroundColor`. Every `presentationStyle` covers the surface, and `animationType` paints as `none`.

**Input (#795).** Every input rule reads the topmost overlay from the same list the hit test does, through
`LinuxMountingManager::topmostOverlayTag`, and finds its node in the committed tree.

- *Focus trap.* `InputDispatcher::collectFocusables` still walks the whole tree, and every mounted field still
  reaches `TextInputController::adoptField`, so a draft beneath a modal keeps its buffer. Only the tags
  handed to `FocusModel::setFocusableTags` are filtered to the overlay's subtree. The dispatcher re-reads them when
  the topmost overlay changes, and on demand after a commit. A dismissal can be committed before it is mounted, so for a
  moment the scene still presents an overlay the committed tree no longer holds. The dispatcher then keeps its
  last settled state until the mount, so a nested dismissal restores one level rather than all of them.
- *Initial focus and restore.* `FocusModel` keeps a stack of presented overlays and their invokers. An overlay it
  has not seen moves focus to its first focusable with the ring state the invoker had, as `<dialog>.showModal()`
  does. A dismissal pops every overlay above the new topmost one and returns focus to the lowest popped invoker
  if it is still focusable. `onShow`'s `ref.focus()` and `autoFocus` arrive as commands, which drain after the
  present, so they win.
- *Hidden screens.* A native stack covers a screen with `display: none`, so its focused node is blurred. The
  dispatcher remembers it and focuses it again, ring included and without scrolling, once it is shown and nothing
  else holds focus, as iOS restores a screen's first responder. A `blur()` forgets it, and so does being shown
  while something else is focused. A `focus()` on a hidden node does nothing.
- *Escape.* A bare Escape press goes to the focused node as a `keyDown` and then fires the topmost overlay's
  `onRequestClose`. It is not a hardware back press, and a field inside the modal keeps focus, as Android's
  dialog consumes back. During a composition it does neither, and between a dismissal's commit and its mount it
  goes nowhere. The compositor's close request still closes the window.
- *Scrolling.* `ScrollController::scrollViewUnderPointer` hit-tests from the topmost overlay, offset by its layout
  origin, because it paints at the surface origin. `keyboardScrollTarget` and the scroll-into-view of a focus
  change look for a `<ScrollView>` only inside the overlay. A modal declared inside the page's `<ScrollView>`
  never scrolls it. Between a dismissal's commit and its mount, the wheel scrolls nothing.
- *Presses and `onShow`.* Presenting cancels a touch in progress beneath; an overlay uncovered by a dismissal is
  not presenting. A `ModalHostView` is queued for `onShow` when it is created, not inserted, because Fabric moves a
  reordered or reparented node with a remove and an insert. `LinuxMountingManager::takeShownOverlays` hands out
  the ones a taken frame painted, and the window calls it only after a frame is submitted. A failed draw leaves
  them for the next one, and a modal deleted before then is dropped.

The accessibility projection of an open modal is #804's.

### The proof

- `packages/core/tests/ModalOverlayTest.cpp` — paint and hit order from the surface origin under a clipped,
  transformed, translucent, low-`zIndex` parent; the backdrop answering a missed point; stacking, removal and
  nesting; damage in surface coordinates; a present and remove in one transaction and across commits; the
  first-commit size from `DimensionsSource`; and the resize.
- `modal-backdrop.png` and `modal-scrim.png` — an opaque modal with a `backdropColor`, then a transparent one whose
  child `View` is the scrim, both declared inside that parent.
- `modal-scrim-press` — a click on the scrim over a list of `Pressable` rows presses nothing, and a click on the
  card presses the card.
- `modal-scrim-over-list-120hz` — the same scrim over the list scrolling every frame, held to the 120 Hz budget.
- `packages/core/tests/ModalFocusTest.cpp` and `FocusTest.cpp` — the trap over focusable tags only, a draft
  beneath that survives, initial focus and an application focus winning over it, nested restore, Escape as the
  topmost `onRequestClose` and never during a composition, the touch cancel, the key and wheel scroll scope,
  the gap between a dismissal's commit and its mount, and `onShow` once per modal after a submitted frame.
- `modal-focus-keyboard` — a real `<Modal>` opened with Space: Tab and Shift+Tab cycle inside it, Escape fires
  `onRequestClose` and no back press, focus returns to the invoker, and the draft beneath keeps its text.
- `modal-focus-held-key` — Enter and Space, held after they opened that modal, press nothing inside it; the next Space
  presses its first control once.
- `modal-focus-wheel` — the wheel over the modal's list scrolls it and never the page it is declared in.

## Golden images

The rig has two halves. `hello_react --golden` produces a PNG; a Vitest spec compares it against a checked-in one.

```text
hello_react --golden <bundle> <output.png> [width height]
hello_react --damage-golden <bundle> <output.png> [width height]
```

The default size is 800x600, the same constraint the headless Fabric surface uses. The run is the ordinary headless
one — boot the bridgeless instance, boot `FabricHost`, load the bundle, wait for the JavaScript thread to go quiet —
and then it paints `runFabricBundle`'s scene snapshot through `paintScene`, the same function `rnl_window` calls per
frame, into a surface from `SkSurfaces::Raster` at `kRGBA_8888_SkColorType` and `kPremul_SkAlphaType`. The pixels are
encoded with `SkPngEncoder::Encode(SkWStream*, const SkPixmap&, const Options&)` into an `SkFILEWStream`.

### Why the render is offscreen, and what that defers

The gospel calls for lavapipe under a headless Wayland compositor, and issue #6's acceptance criteria say so. This
slice does not do that, deliberately:

- The rig has to run where screen capture is permission-gated. On the Omarchy/Hyprland development machine
  `grim`/`wlr-screencopy` is gated, so a full-window capture is not available at all.
- `SkSurfaces::Raster` needs no GPU, no ICD, no compositor and no display, so the rig runs unchanged in a CI
  container with nothing graphical installed. That is the Prime Directive answer: the minimal thing that makes
  rendering observable.
- The cost is honest and bounded. A raster golden proves the scene, the geometry and the paint code path. It does
  **not** prove `SkiaVulkanRenderer`: swapchain wrapping, image layout transitions, semaphore handling, colour
  space through the WSI, or `wl_surface` presentation. Every one of those is what the lavapipe plus
  `weston --backend=headless` rig covers; it landed separately, as issue #33. See *Window goldens*.

### Link impact on hello_react

`libskia.a` is a static archive, so the linker pulls only the objects the golden path references. Nothing in
`ScenePainter.cpp` or `GoldenRenderer.cpp` names `GrDirectContext`, `GrBackendRenderTargets` or any `vk*` entry
point, so no Ganesh or Vulkan object is pulled and `hello_react` needs no Vulkan loader. libpng and zlib are
compiled **into** the archive (`png_create_write_struct` and `deflate` are defined there, not undefined), so PNG
encoding adds no system dependency either. The new link inputs are freetype and fontconfig, which Skia's font ports
reference and which `rnl_window` already required, and libwebp; they are what `RNL_ENABLE_SKIA` checks for alongside
the archive itself.

`rnl_scene_painter` still carries `SK_GANESH;SK_VULKAN;SK_RELEASE`, unchanged from what the window target used to
set. Those are header-layout switches against a prebuilt archive, not feature switches for this build: dropping
`SK_VULKAN` for the golden path would compile the shared painter against a different ABI than `rnl_window` does.
The reason `SK_RELEASE` is mandatory even in the Debug preset is item 2 of the window fix ledger below.

### The comparison, and why the tolerance is zero

`packages/core/goldens/png-diff.ts` compares two decoded RGBA buffers channel by channel and reports the first
differing pixel by coordinate. `packages/core/goldens/png-diff.spec.ts` covers it; it needs no binary and runs
everywhere. Decoding is `pngjs`, a maintained dependency-free PNG codec, added to `@react-native-linux/core`'s
devDependencies through the workspace catalog.

The gospel's perceptual threshold exists because GPU rasterisation and font hinting vary between drivers. Skia's
raster backend does not: one Skia build given one scene produces the same bytes on every machine, so the threshold
here is exact equality. A tolerance would only hide a real regression. The lavapipe window golden has its own
comparator with its own stated thresholds, `packages/core/goldens/perceptual-diff.ts`, rather than a loosened
version of this one; see *Window goldens*.

### The workflow

`packages/core/goldens/golden.spec.ts` runs under the ordinary `bun run test`. It builds nothing. When
`build/dev/bin/hello_react` is absent it prints why and skips, so a checkout without a C++ build stays green.

Regenerating is explicit and never happens as a side effect of a normal run:

```bash
cmake --build build/dev --target hello_react
bun run test:golden:update   # RNL_UPDATE_GOLDENS=1, writes packages/core/goldens/*.png
bun run test:golden          # compares; must pass immediately afterwards
```

**A regenerated golden is reviewed like code.** Open the PNG, confirm it is the picture the change intended, and
say in the pull request why it changed. A golden that is updated because "the test failed" is a deleted test. When
a golden is missing and `RNL_UPDATE_GOLDENS` is unset the spec fails and names the regeneration command rather than
silently creating a baseline.

The first fixture is `packages/core/test-bundles/fabric-view.js` to `packages/core/goldens/fabric-view.png`: the
dark `#14161A` background with one flat blue `#3366CC` rectangle, 120x80, its top-left corner at (24, 24) — the
frame `hello_react --fabric` prints for `View #4`, rasterised instead of dumped.

The second is `packages/core/test-bundles/view-props.js` to `packages/core/goldens/view-props.png`, the fixture for
*View props fidelity* above. Every element is positioned absolutely so the picture is fixed, and each one isolates
one prop group. Left to right, top to bottom, on the same `#14161A` background:

1. (40, 40) 160x120 blue `#3366CC` with a 40 px radius on the **top-left and bottom-right corners only** — the
   other two stay square.
2. (230, 40) 160x120 dark `#1E2430` with a uniform 10 px amber `#E5C07B` border and a 24 px radius on all corners.
   The border is drawn inside the frame, so the tile is still exactly 160x120.
3. (420, 40) 160x120 dark `#1E2430` with four different borders: 6 px red `#E06C75` left, 12 px green `#98C379`
   top, 18 px blue `#61AFEF` right, 24 px purple `#C678DD` bottom, meeting on the diagonal at each corner.
4. (610, 70) 150x60 cyan `#56B6C2` asking for a 200 px radius. The corner-overlap clamp reduces it to 30 px, so
   this must render as a **perfect pill**, not a lozenge and not a rounded rectangle with visible flat corners.
5. (40, 200) 200x140 red `#E06C75` at `opacity: 0.5`, containing a 140x80 white block at `opacity: 0.5` inset 30 px
   from its top-left. The white block therefore paints at an effective 0.25 alpha.
6. (280, 200) 200x140 dark `#1E2430`, 28 px radius, `overflow: hidden`, containing a 300x220 green `#98C379` child
   offset 60 px down and right. The green must stop exactly on the parent's rounded edge, leaving a dark L-shaped
   band along the top and left.
7. (520, 200) 160x110 blue `#61AFEF`, 12 px radius, rotated -15° and scaled 1.15 **about its own centre**.
8. (40, 380) 340x200 slate `#1A1F2B` panel holding three overlapping 150x150 squares declared red, green, blue in
   that order and carrying `zIndex` 3, 1, 2. The stack must read green at the bottom, blue in the middle, **red on
   top**. A renderer that ignored `zIndex` would put blue on top instead, which is what makes this element a test.

The third is `packages/core/test-bundles/text.js` to `packages/core/goldens/text.png`, the fixture for *Text*
above. It needs `bun run --filter @react-native-linux/core vendor:fonts` to have run; without the vendored faces the
paragraphs are shaped with whatever fontconfig finds and the comparison fails, which is the correct outcome. Every
string is ASCII so that nothing falls through to a system font. On the same `#14161A` background, top to bottom:

1. (40, 32) a 32 px bold white `#F2F4F8` heading, `Text renders on Linux`, on one line.
2. (40, 96) a 300 px wide `#1E2430` panel with 12 px padding holding a 16 px, 24 px line-height paragraph that
   **wraps onto several lines**. Its fragments are white, bold amber `#E5C07B`, white, italic green `#98C379`,
   white — proving per-fragment attributes survive the flattening into one `AttributedString`, and that a bold or
   italic run inside a line does not restart the line box.
3. (380, 96) a 380 px wide panel holding a 16 px muted `#9AA4B2` paragraph with `numberOfLines: 1`, which must be
   **cut on the first line and end in a `…`** rather than wrapping or being clipped mid-glyph.
4. (40, 300) and (40, 340) two 20 px sky `#61AFEF` lines in a 720 px wide box, one `textAlign: center` and one
   `textAlign: right`. Their left edges must differ from each other and from every other line in the picture.
5. (40, 396) an 18 px white line with `letterSpacing: 6`, visibly tracked out.
6. (40, 440) an 18 px amber line with `textDecorationLine: underline`.

The heading and the two aligned lines carry no `backgroundColor` and no border, so they also prove the scene's
visibility rule: a node that paints only text is still emitted as a primitive.

The fourth is `packages/core/test-bundles/image.js` to `packages/core/goldens/image.png`, the fixture for *Image*
above. It needs `bun run --filter @react-native-linux/core assets:test-image` to have produced
`packages/core/assets/rnl-test-image.png`; that file is checked in, so the command is only needed when the asset
itself changes. The asset is a 64x48 PNG with a 2 px light `#F2F4F8` border, four quadrants — red `#E06C75` top
left, green `#98C379` top right, blue `#61AFEF` bottom left, amber `#E5C07B` bottom right — and an 8x8 dark
`#14161A` square in the middle. Its 4:3 aspect is what makes `cover` and `contain` produce visibly different
rectangles inside the fixture's 130x120 tiles.

Every tile is 130x120 on a `#1E2430` panel, so whatever the image does not cover reads as panel. On the same
`#14161A` background, left to right, top to bottom:

1. (30, 40) `cover`. The image scales 2.5x to 160x120, fills the tile top to bottom, and is **cropped left and
   right**: no panel is visible and the light border survives only along the top and bottom edges.
2. (182, 40) `contain`. The image scales 2.03x to 130x97.5 and is centred, leaving a **panel band above and
   below** and the whole light border intact.
3. (334, 40) `stretch`. The image fills all 130x120 with its aspect ratio distorted; the centre square is a
   rectangle.
4. (486, 40) `center`. The image is drawn at its natural 64x48 in the middle of the tile, surrounded by panel on
   all four sides.
5. (638, 40) `repeat`. The image tiles from the tile's **top-left corner** at natural size: two full columns and
   two full rows, then a partial third of each cut off by the frame.
6. (30, 200) the `data:` URI at `stretch`: a 4x4 image of four colour quadrants blown up to 130x120 with the
   bilinear filtering iOS and Android also apply, so the tile reads as the four colours blending into each
   other across a soft cross, not as four hard-edged rectangles.
7. (182, 200) the same `data:` URI at `repeat`: the 4x4 tile repeated, which reads as a fine regular checker.
8. (334, 200) `cover` with `borderRadius: 28`. Same picture as tile 1, with **all four corners cut away** to the
   panel-free background.
9. (486, 200) `cover` with `borderRadius: 20` and an 8 px uniform amber `#E5C07B` border, which is drawn **over**
   the image and inside the frame, so the tile is still exactly 130x120.
10. (638, 200) `cover` at `opacity: 0.4`, so the whole tile is the same picture as tile 1 blended toward the
    background.
11. (30, 360) `contain` with `tintColor` sky `#61AFEF`. The image becomes a flat sky-blue silhouette of itself:
    every opaque pixel is the same colour, so the quadrants and the centre square disappear and only the shape
    and the letterboxing remain.
12. (182, 360) an `https://` source. **Nothing but the panel**, because there is no networking stack; the run
    prints one `[image] unsupported source` line to stderr, which is the graceful-degradation path being proved
    rather than a failure.

The fifth is `packages/core/test-bundles/scroll.js` to `packages/core/goldens/scroll.png`, and it is the one
fixture that is not rendered by `--golden`: a `<ScrollView>` at rest at zero would prove nothing that a `<View>`
with `overflow: hidden` does not already prove, so it is rendered by `--scroll-to` after three wheel notches over
(160, 100). The picture, the geometry behind it and why the marker rectangle is the clip assertion are all in
*ScrollView*.

The sixth is `packages/core/test-bundles/focus.js` to `packages/core/goldens/focus.png`, and it is not rendered by
`--golden` for the same reason: a focus ring only exists after a traversal, so it is rendered by `--focus-tab`
after three Tab presses. Five views in a row, the ring on the fifth, because the third declared no `accessible`
and the fourth is disabled — the picture is the traversal order and the focusable filtering at once. See
*Focus and keyboard*.

The seventh and eighth are `packages/core/test-bundles/text-input.js` to
`packages/core/goldens/text-input-typing.png` and `packages/core/goldens/text-input-selection.png`, rendered by
`--type` for the same reason again: a caret, a selection and a composing underline only exist after something has
been typed. One fixture, two sequences. Both pictures show the same three fields — a bordered single-line one, a
`secureTextEntry` one showing seven bullets and no trace of its value, and a multiline one whose value wraps —
and differ in the first field: `HelXlo` with the caret between `X` and `l` in one, `Hello world` entirely behind a
selection rectangle in the other. See *TextInput*.

The ninth is `packages/core/test-bundles/gradient.js` to `packages/core/goldens/gradient.png`, the fixture for
*Gradients* above. Nothing in it needs a vendored asset or font. On the same `#14161A` background:

1. (40, 40) 220x160, 28 px radius, `linear-gradient(45deg, red #E06C75, blue #3366CC)`. The ramp runs toward the
   **top right**, because CSS 0° is up and angles turn clockwise; the two corners it does not point at are the
   pure endpoint colours, and the rounded corners cut the ramp rather than the ramp stopping short of them.
2. (300, 40) 220x160, 28 px radius, a `to bottom right` **corner keyword** with three explicitly positioned stops:
   red at 0%, green `#98C379` at 35%, blue at 100%. The green band therefore sits nearer the top-left corner than
   the middle, which is what makes the explicit percentages visible rather than decorative.
3. (40, 240) 220x160, 24 px radius, a **circle** `farthest-corner` radial from white `#FFFFFF` to slate `#1A1F2B`,
   centred. It must read as a circle in a wider-than-tall box — concentric rings, not an oval — with the corners
   at the far end of the ramp.
4. (300, 240) 220x160, 24 px radius, an **ellipse** `farthest-corner` radial positioned at 30% 30%, amber
   `#E5C07B` to green at 55% to panel `#1E2430`. The rings are elliptical and their centre is up and to the left,
   so the bottom-right corner is the farthest point and the darkest.
5. (560, 40) a 200x360 amber `#E5C07B` panel, 20 px radius, holding a 160x320 child inset 20 px with 16 px radius,
   `opacity: 0.5`, and a `180deg` white-to-slate gradient. The child is the opacity assertion: the gradient is
   half-transparent over amber, so the top reads as pale amber and the bottom as a muted brown, and neither end is
   the flat white or flat slate a renderer that dropped the opacity would draw.

The tenth is `packages/core/test-bundles/rounded-box.js` to `packages/core/goldens/rounded-box.png`, issue #99's
fixture: four cards, each one a place where two of the consumers listed in *One rounded box* meet on the same arc.
If any of them computed its own rounded rect the arcs would separate and this image would change.

1. (60, 60) 320x240 dark `#1E2430`, 96 px radius, 16 px amber `#E5C07B` ring, `overflow: hidden`, holding a
   400x300 blue `#61AFEF` child offset (40, 120). The child stops at the border ring's inner edge.
2. (440, 60) 320x240, 96 px radius, a `to bottom right` gradient and a 16 px blue ring. The gradient must stop on
   exactly the arc a solid fill would have.
3. (60, 360) 320x180 cyan `#56B6C2` asking for a 200 px radius with a 24 px purple `#C678DD` ring. The clamp makes
   it a pill; the ring's inner edge is the same pill inset by 24 on both axes, which is the CSS inner-radius rule
   at its maximum.
4. (440, 360) 320x180 dark, the same clamped pill, `overflow: hidden`, holding a red `#E06C75` child the size of
   the whole box. Every pixel of the child's square corners is cut, so the picture is the parent's pill in the
   child's colour inside the parent's amber ring.

The eleventh is `packages/core/test-bundles/border-matrix.js` to `packages/core/goldens/border-matrix.png`, issue
#100's, in five rows:

1. **Uniform** — square and rounded rings, one side's width alone on a rounded box
   ([core#37954](https://github.com/facebook/react-native/issues/37954)), a translucent ring over an opaque fill
   ([core#39286](https://github.com/facebook/react-native/issues/39286)), and a translucent ring on a rounded box
   ([core#49606](https://github.com/facebook/react-native/issues/49606)).
2. **Per side, three scales** — the same four-colour tile at 1x, 1.5x and 2x. This is the seam row: a seam is a
   scale-dependent artifact, so one scale would not find it.
3. **Transparent and unset** — a transparent top beside three opaque sides, square and rounded, which must leave
   the other three intact ([core#34722](https://github.com/facebook/react-native/issues/34722)); then the two
   tiles that draw no border at all, an unset colour and an explicitly transparent one, which are the same value
   in upstream's type and therefore the same picture; then a zero width beside a set one.
4. **Hairlines** — 0.25, 0.5, 0.75 and 1 point uniform, and 0.4 on a rounded box. At this rig's point scale every
   one of them is promoted to one device pixel and every one of them is visible
   ([core#58054](https://github.com/facebook/react-native/issues/58054)).
5. **Large radius** — a clamped pill with a ring, per-side widths and per-side colours at a 40 px radius, and a
   circle, so the mitres meet on an arc rather than on a straight edge.

The twelfth is `packages/core/test-bundles/animated-image.js` to `packages/core/goldens/animated-image.png`,
issue #257's, and it is rendered by `--animated-image <bundle> <output.png> <frames>` rather than by `--golden`:
a GIF at rest on its first frame proves nothing a still image does not. Twenty 60 Hz frames is 333 ms, which the
four 100 ms frames of `packages/core/assets/rnl-test-animation.gif` put on the **last** one — quadrants amber, red,
green, blue clockwise from the top left, one rotation short of where the file starts.

Every tile is 130x120 on a `#1E2430` panel, and the same five `resizeMode` values run across the top row so that a
per-frame image is seen going through the same placement a still one does. Then, left to right on the second row:
`cover` with `borderRadius: 28`, `contain` with `tintColor` sky `#61AFEF` (a flat silhouette, so the rotation
disappears and only the letterboxing remains), `cover` at `opacity: 0.4`, and last **an empty panel** — an
`<Image>` laid out entirely outside its `overflow: hidden` parent. That tile is the pause: the animation behind it
schedules no frame and damages nothing for as long as it is clipped away.

### The partial-redraw equivalence proof

The last fixture is different in kind: `--damage-golden` is issue #12's acceptance criterion — "partial redraw
equals full redraw" — turned into an assertion, and the PNG is a by-product.

`packages/core/test-bundles/damage.js` commits twice. The first commit is an ordinary frame. A `setTimeout`
callback then commits a second tree, so it arrives as its own mounting transaction rather than as a second tree in
the same commit, and it does three things at once: it moves and recolours one view, it unmounts another, and it
leaves a third untouched.

`renderDamageGolden` paints the first commit's scene in full onto **two** raster surfaces, then paints the second
commit's scene over one of them in full and over the other clipped to the damage the scene accumulated — the same
`paintScene` call the window makes, minus the swapchain. The two surfaces are compared pixel by pixel in C++ and a
single mismatch fails the run with its coordinate. Only then is the **damage-clipped** surface written, so the
checked-in golden is the partial redraw rather than a full one that happens to match it.

Under-damage and over-damage both fail, and each of the fixture's three elements is there to catch one way of
being wrong:

- The **moved** view fails the comparison if the position it left is not damaged: its old green rectangle would
  survive the partial redraw and not the full one.
- The **unmounted** view fails it if a delete does not damage the node's old extent.
- The **untouched** view proves the clip is doing something: it is outside every damage rectangle, so its pixels in
  the damage-clipped surface come from the first frame and have to match what the full redraw painted from scratch.

There is no C++ equivalent of "the damage was suspiciously large", and there does not need to be — an oversized
damage region is a wasted repaint, not a wrong picture, and the merge policy is unit-tested where it lives.

The run is timing-sensitive in one place and fails loudly rather than silently there: the host has to observe the
first commit before the timer fires the second one, which it does by polling the scene after loading the bundle.
If it ever missed that window, the second commit's damage would already have been taken and discarded, and the run
exits 1 with `the bundle produced no damage after its first commit` instead of writing a golden that proves
nothing. The bundle's one-second delay is the margin.

The expected picture, on the same `#14161A` background, is the second frame:

1. (60, 50) 180x130 blue `#3366CC` — the untouched view, unchanged from the first frame.
2. (420, 260) 140x100 amber `#E5C07B` — the moved view, which was green `#98C379` at (300, 200) in the first frame.
3. Nothing at (300, 200) and nothing at (600, 80): the moved view's old position and the unmounted view's
   rectangle are both damaged, cleared, and left as background.

### The measured-paragraph proof (#41)

`--text-fit-golden` is the same idea applied to text, and it is the answer to issue #41 that this architecture
admits.

The deep half of that issue cannot fail here by construction: measurement and painting call **one**
`layoutParagraph`, so they cannot shape a string differently, and the scene carries the `AttributedString` and
`ParagraphAttributes` from `ParagraphState` to the painter untouched. What they can differ in is the **width they
are called with**. `TextLayoutManager::measure` is given Yoga's constraint and answers with
`ceil(getLongestLine())` by `ceil(getHeight())`; Yoga then assigns a frame from that answer; and the painter lays
the same string out again at the content box inside that frame. A paragraph that re-wraps at the second width
overflows the box that was measured for it, which is react-native-macos#2857 — the phantom content size that a
window resize "fixes" by forcing a re-measure.

So for every text node in the scene the run lays the paragraph out at the width the painter uses and fails when
it is taller or wider than the box, with one point of slack for Yoga's rounding:

```text
[golden] tag 3 was given a 300x20 box and paints 3 lines of 294.96x66
```

It then measures the same string through `TextLayoutManager` twice. The second call is a cache hit, so the pair
is the cache cross-check the issue asks for — a measure cache that could answer differently from the paragraph
behind it is the other half of the same bug — and the answer is compared against the paragraph that was painted.

`measureParagraphMetrics` in `TextGeometry.h` is what makes the paint side observable: line count, per-line width
and height, the longest line and the total. It is declared beside the caret and hit-test geometry for the same
reason they are there — the definitions live with `layoutParagraph`, so nothing measures a second paragraph to
ask a question about the first.

**Three more properties of the measure path** ride on the same run (#111), because a fixture is where a real
`AttributedString` with real fonts and real fragments comes from, and a table of strings is not:

- **A paragraph shrinks to its longest line.** Measured against a constraint far wider than the text, the answer
  is the width the glyphs occupy rather than the constraint —
  [core#54571](https://github.com/facebook/react-native/issues/54571) is multi-line `<Text>` that stopped being
  able to.
- **An empty paragraph has no width.** The same attributed string with its fragments removed measures zero, which
  is [core#55468](https://github.com/facebook/react-native/issues/55468) the right way round.
- **The cache key includes the paragraph attributes.** A paragraph that wraps onto more than one line must measure
  strictly shorter when it is limited to one; a cache keyed on less than it depends on answers with the height it
  already had. Verified as a check that can fail: removing the limit makes it report `tag 11 measured 98 points
  tall over 4 lines and 98 limited to one`.

**The precondition, and it is a real one.** A box smaller than its own text is a legitimate thing for an author to
write — an explicit `height` on a `<Text>` overflows on every platform — and this proof cannot tell that apart
from a paragraph that re-wrapped. So it runs on the fixtures whose text boxes are auto-sized, which today is
`text.js` and `text-metrics.js`, and a fixture that deliberately constrains a paragraph belongs on plain
`--golden`.

`--text-fit-golden` replaces `--golden` for those two rather than adding a golden of its own: the picture is the
same picture, and it is now written only if the paragraph in it fits the box it was measured into.

### The first-frame proof (#46)

react-native-macos [#2857](https://github.com/microsoft/react-native-macos/issues/2857) is a large `<Text>` in a
`ScrollView` producing "massive vertical and horizontal overflow on the first render", repaired by resizing the
window. The shape is always a content size derived from a measurement that was not yet final and never
recomputed, and it is the shape this stack is *more* exposed to, not less: the first frame runs before the
fractional scale is known and before an image has decoded.

Two things make it not happen here, and both are stated rather than hoped for:

- **The content size is the committed layout.** Upstream's `ScrollViewShadowNode::layout` recomputes
  `contentBoundingRect` from its children's committed frames on *every* layout and writes it into
  `ScrollViewState` in the same commit, and `ScrollController::advance` reads it back off the newest clone every
  frame. There is no cached content size anywhere on this side to go stale.
- **A resting offset is re-clamped every frame.** `decelerateAxis` with zero velocity clamps the offset it already
  has against the content it now has, so content that shrinks below the offset pulls the offset down with it in the
  same frame and the movement emits an `onScroll`. `AnOffsetAtRestFollowsContentThatShrankBelowIt` and its two
  neighbours in `ScrollTest.cpp` are that rule, inside the gate.

`--first-frame-golden` is the bug as one assertion. `runFabricBundleAcrossFrames` snapshots the scene at the
first commit **with image decodes still in flight** — `waitForFirstCommit` is told not to settle them, unlike the
damage proof, which wants the first frame with its pixels attached — and again once everything that settles late
has settled: timers drained, decodes finished, the headless frames run. Every primitive's **frame, matrix and clip
frames** have to be equal between the two. Settling before the first snapshot would make the "first" scene the
settled one and the comparison test nothing. Pixels are deliberately not compared: an image that decoded between the snapshots is supposed to appear, and
the layout under it is what must not move. The negative control is `damage.js`, whose second commit unmounts a
view, and it fails with `the first frame painted 3 primitives and the settled one 2`.

`scroll-first-frame.js` is the fixture: one ScrollView holding a paragraph that wraps onto many lines, a column
of images whose decodes finish after the mount, and a nested ScrollView, over a marker directly below the
viewport that any first-frame overflow would have landed on.

Not covered: the window-rig capture of frame 1 and frame 60 needs the compositor and belongs with the e2e work.
`maintainVisibleContentPosition` is the same class of bug across a *pair of commits* rather than across a pair of
frames, and it has its own flag for it — see *Holding the visible content still* under *ScrollView*.

### The hit-versus-paint agreement proof (#35)

`--hit-paint-golden` is the second fixture of that kind: issue #35's acceptance criterion — "the node reported as
the pointer target at a point is the node whose pixels are visible at that point" — turned into an assertion, with
the PNG as a by-product.

The trick that makes it a proof rather than a restatement is the fixture. Every node in
`packages/core/test-bundles/hit-paint.js` paints a colour no other node paints, so **a pixel names the node that
painted it**; the run samples the *live* scene's `findNodeAtPoint` over a grid of the same surface, which is the
same answer the input dispatcher would get; and the two are compared. Neither side is derived from the other: one
is Skia's rasteriser, the other is `RetainedScene`'s tree walk.

Three rules keep the comparison honest:

- **Samples are taken at pixel centres.** A pixel's colour describes the area around its centre, so `(x + 0.5,
  y + 0.5)` is the point whose hit answer that colour can be compared against. At an axis-aligned edge the
  distinction does not show; on a rotated edge it is the whole disagreement, because the corner of a fully painted
  pixel can sit outside the shape that painted it.
- **A blended pixel is skipped.** An anti-aliased edge is a mixture of two nodes' colours, and "the node visible
  here" has no answer there.
- **Too few comparable samples fails the run.** Without that floor — three quarters of the grid — a fixture that
  blended everything would pass by skipping everything.

A mismatch names the point, the colour and both tags: `at (312, 208) the picture is #61AFEF, which is tag 7, and
the press lands on tag 5`.

The fixture is seven cases, each one a way the picture and the click come apart in the `react-native-macos`
reports that motivated the issue: two overlapping siblings; the same pair with `zIndex` reversing them
(rn-macos#1842); a child translated out of its slot (rn-macos#2147); the same square rotated about `center`, `top
left` and `bottom right` (rn-macos#2361); a scaled square; a child under a rounded `overflow: hidden` parent; and
nested transformed ancestors, which have to compose rather than last-wins. `packages/core/e2e/hit-paint.json`
drives four of them through a compositor's `wl_pointer` and asserts the target by name.

**What it found.** Two disagreements, both real and both fixed rather than tolerated:

1. **Containment is half-open on the right and the bottom.** A box at x = 30 that is 150 wide paints the columns
   30 to 179 and leaves 180 to whatever is behind it, but `Rect::containsPoint` — which upstream's hit test uses —
   closes both intervals, so a press at 180 landed on a node that had painted nothing there.
   `roundedBoxContainsPoint` is half-open on those two edges now.
2. **The sampling correspondence above**, which is a property of the proof rather than of the renderer, and is
   documented here so the next person does not rediscover it as a false positive.

## Release bytecode parity (#82)

A release build runs `hermesc -O` bytecode rather than the source a development build runs, and
react-native-windows' record (#10255's white screen, #11952's `Array.prototype.flat()` that broke in release only)
is what happens when nothing compares the two. `hello_react` already runs a `.hbc` file: Hermes recognises the
bytecode magic in the same `evaluateJavaScript` path. Three gates hold the two configurations to one behaviour:

- `golden images from release bytecode` in `goldens/golden.spec.ts` compiles every golden fixture with the tree's own
  `build/dev/bin/hermesc -O` and asserts it against the same checked-in golden, with the same tolerance.
- CI's native job runs `hello.js` and `test-bundles/engine-conformance.js` (one line per language feature) from source
  and from bytecode and fails on any difference in their output.
- A bytecode file whose version is not the runtime's must fail with a readable error, and it does: Hermes reports
  `Wrong bytecode version. Expected <n> but got <m>` as a fatal JavaScript error, exit status 1, and CI asserts
  that text against a header it corrupts on purpose.

Not yet: a Metro production bundle (there is no Metro build here yet, #22), and symbolication of a bytecode stack
through its source map.

## Window goldens

The raster rig above proves the scene and the paint code path on the CPU. This one proves the half it cannot
reach: `SkiaVulkanRenderer` wrapping swapchain images as `SkSurface`s, the image layout transitions, the acquire
and render semaphores, the format the WSI negotiated, and `vkQueuePresentKHR` actually committing a `wl_surface`.
It is issue #33, and it is the gospel's "lavapipe software Vulkan + headless Wayland compositor" clause taken
literally. Three parts: a screenshot mode in the binary, a compositor rig, and a comparator that is not the raster
one.

```text
rnl_window [--fabric <bundle>] --screenshot <output.png> [--frames N]
```

`--frames` defaults to 60, which under a 60 Hz headless output is about a second — long enough for the bundle to
load, mount and settle before the frame that is captured. Without `--screenshot` the frame count is ignored and
the window runs until it is closed, exactly as before.

### The readback

The capture is a mode of `drawFrame`, not a separate pass over an image that has already been presented, and that
is a correctness point rather than a convenience. Between `vkAcquireNextImageKHR` and `vkQueuePresentKHR` the
application owns the image and knows its layout; afterwards it owns neither, and re-acquiring returns whichever
image is free rather than the one just shown. `captureNextFrame` therefore arms a path that runs after Skia's
`flush`/`submit` and before the present request:

1. A host-visible, host-coherent `VkBuffer` of `width * height * 4` bytes, from the first memory type that accepts
   the buffer and carries both properties.
2. A transient command pool and one primary command buffer.
3. A barrier from `VK_IMAGE_LAYOUT_PRESENT_SRC_KHR` to `VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL`, with
   `VK_PIPELINE_STAGE_ALL_COMMANDS_BIT` as the source stage. `PRESENT_SRC_KHR` is the layout Skia was asked for
   through the `MutableTextureState` on the flush, so it is the layout the image is in. The barrier's first
   synchronisation scope covers everything already submitted to this queue, which is what orders the copy after
   Skia's rendering without adding a second semaphore to the frame.
4. `vkCmdCopyImageToBuffer` with `bufferRowLength` and `bufferImageHeight` left at zero, so the rows are tightly
   packed and the stride is `width * 4`.
5. A barrier back to `PRESENT_SRC_KHR`, restoring exactly the layout Skia recorded, so both the present that
   follows and Skia's own tracking stay valid.
6. Submit with a fence, wait on the fence, map the memory.

A pending capture also suppresses the idle path in *Damage tracking*, so the captured frame is always painted and
always submitted through Skia. Two things follow. The picture is a **full repaint** when the acquired image owed
nothing, because an empty list is what `paintScene` treats as no clip at all, so such a screenshot does not depend on
the partial-redraw arithmetic, which the raster `--damage-golden` rig proves separately.
And the readback is ordered after real submitted work, which is what the `ALL_COMMANDS` barrier above needs; an
empty submission would give it nothing to order against.

Format handling is explicit. The swapchain is whichever of `VK_FORMAT_B8G8R8A8_UNORM` or `VK_FORMAT_R8G8B8A8_UNORM`
the surface offered — B8G8R8A8 wins the preference loop, so in practice the mapped bytes are BGRA. The mapped
memory is wrapped in an `SkPixmap` carrying the swapchain's own `SkColorType`, and `SkPixmap::readPixels` converts
it into a second `kRGBA_8888_SkColorType` pixmap that `SkPngEncoder` writes. The swizzle is therefore Skia's
conversion rather than a hand-rolled byte shuffle, and the golden does not depend on which format the surface
happened to offer. `kTopLeft_GrSurfaceOrigin` is what the surfaces are wrapped with and image row 0 is the top row,
so nothing is flipped.

A failure at any step throws, and `WindowMain` turns that into a `[rnl-window]` line and exit 1. If a frame
rebuilds the swapchain instead of painting — a resize, or `VK_ERROR_OUT_OF_DATE_KHR` — the request stays pending
and the next frame takes it, so a compositor that reconfigures the window during startup delays the capture
instead of losing it.

### The compositor rig

`scripts/window-golden.ts` is the rig, and it renders; it does not compare. It creates a private
`XDG_RUNTIME_DIR` under `TMPDIR`, starts

```text
weston --backend=headless --no-config --socket=<private> --width=800 --height=600 --idle-time=0
```

with `DISPLAY`, `WAYLAND_DISPLAY`, `VK_ICD_FILENAMES` and `VK_DRIVER_FILES` stripped from the inherited
environment, waits for the socket to appear in that directory, then runs `rnl_window --fabric <bundle>
--screenshot <out> --frames 60` once per fixture with `WAYLAND_DISPLAY` and `XDG_RUNTIME_DIR` pointed at the
private compositor and `VK_ICD_FILENAMES` pinned to the lavapipe manifest it found under
`/usr/share/vulkan/icd.d` or `/etc/vulkan/icd.d`. Then it kills weston and removes the directory.

The compositor's own renderer is irrelevant, which is worth stating because it is the reason this rig is cheap:
the golden's pixels come out of the swapchain image, not out of anything weston composited, so weston only has to
accept and release buffers. Mesa's Wayland WSI uses `wl_shm` for lavapipe, since there is no DRM device to import
a dma-buf from, and every compositor advertises `wl_shm`.

Only weston is supported *by this rig*. `cage` and `sway` were considered and rejected for it rather than
deferred: cage launches a client instead of offering a socket, which is a different shape. The e2e driver of #7
does run under cage, because weston can inject no input at all — see *E2E driver (#7)* for the evidence — and the
two rigs stay on the compositor each one's job needs.

The script exits **2**, with the reason on stderr, when `build/dev/bin/rnl_window`, `weston` or the lavapipe ICD is
missing. That is what keeps a checkout without a graphics stack green, and it is one detection path rather than one
in the script and another in the spec.

### The comparator, and why zero tolerance is wrong here

`packages/core/goldens/perceptual-diff.ts` is a second comparator beside `png-diff.ts`, not a loosened version of
it. The raster goldens compare byte for byte because Skia's raster backend given one scene produces the same bytes
on every machine. A window golden is a function of the Mesa version the distribution ships, of which swapchain
format the surface offered, and of a GPU rasteriser whose antialiasing coverage is not the raster backend's. The
Arch development machine and the Ubuntu 24.04 runner do not ship the same Mesa, and pinning a byte would pin the
driver rather than the renderer.

Two thresholds, doing two different jobs:

| Threshold | Value | What it catches |
| --- | --- | --- |
| `MAX_CHANNEL_DELTA` | 8 of 255 | What counts as a differing pixel at all. A wrong colour, a swizzled channel order, a black frame or a stale buffer moves whole channels, not three percent of one. |
| `MAX_DIFFERING_PIXEL_FRACTION` | 1% | How much of the image may differ. 1% of 800x600 is 4800 pixels: more than the antialiased perimeter of every shape in both fixtures together, and far less than the smallest shape in them, so a moved, missing or unpainted element still fails. |

The division of labour is deliberate. Geometry to the pixel is the raster rig's job, and it already asserts it with
zero tolerance on the same two bundles. This rig's job is that the same scene survives the swapchain path at all.

### The fixtures and the workflow

`packages/core/test-bundles/fabric-view.js` and `view-props.js`, the same two bundles the raster rig uses, to
`packages/core/goldens/window-fabric-view.png` and `window-view-props.png`. They are separate files from the raster
goldens on purpose: the pictures describe the same scene but not the same bytes, and a shared file would force one
of the two rigs to accept the other's rasteriser. `text.js` is not a window fixture yet — the GPU glyph atlas is a
third rasterisation path and deserves its own thresholds rather than a share of these.

A third fixture takes no bundle at all: `window-first-frame.png` is the placeholder frame captured at
`--frames 1`, which is the assertion that the first buffer this client attaches is the one the compositor shows.
See *Surface commit ordering (#328)* for why it has to be the placeholder rather than a bundle, and why one frame
rather than sixty.

The comparison lives in `golden.spec.ts`, which runs the rig once at collection time — one compositor for all
fixtures, because starting one per image would cost more than the renders do — and skips the whole block with the
rig's own message when it exits 2.

```bash
cmake --build build/dev --target rnl_window
bun run test:golden:window:update   # renders straight into packages/core/goldens
bun run test:golden:window          # compares; must pass immediately afterwards
```

The review rule from *Golden images* applies unchanged: a regenerated golden is read as code, and one updated
because the test failed is a deleted test. When a window golden is missing the spec fails and names
`bun run test:golden:window:update` rather than creating a baseline.

### The CI job

`window` is its own job on `ubuntu-24.04`, not a fourth entry in the `native` matrix. The reason is that
`native (dev)` proves the opposite property — that a configure with no Wayland and no Vulkan loader prints
`rnl_window is disabled, missing: ...` and carries on — so installing the graphics stack there would delete a
test. On top of the native apt list it adds `libwayland-dev` and `wayland-protocols` for the xdg-shell client,
`libxkbcommon-dev` for the keymap, `libvulkan-dev` for the loader and headers, `mesa-vulkan-drivers` for the
lavapipe ICD, and `weston`. It vendors React Native, Skia and the fonts from the same caches the native job uses,
builds `--target rnl_window` — which is also the assertion that the window half configured, since a skipped target
fails as an unknown target rather than silently — and runs `bun run test:golden:window`.

That last step also greps its own output for `skipping window goldens` and fails if it finds it. The spec skips
when weston, lavapipe or the binary is missing, which is what keeps a laptop green and what would otherwise let an
incomplete apt list pass CI without rendering anything. As with the raster job, the assertion that the rig did not
skip is the assertion that it ran.

The `window` job compiles C++ with `-O2 -g` and keeps Debug assertions enabled, while the native `dev`, ASan and
TSan jobs keep platform C++ unoptimized. It restores and saves ccache entries under
`rnl-ccache-ubuntu-24.04-clang-18-window-o2-` because its compiler flags differ from `dev`.

On failure the rendered PNG files are uploaded as the `window-goldens` artifact, which is also how the first pair
of goldens is produced on a machine without weston: let the job fail on the missing goldens, download the artifact,
review it, commit it.

## E2E driver (#7)

Issue #7, milestone M1. A real bundle under a real compositor, driven by virtual Wayland input, asserted on the
event trace it prints, on the `wp_presentation` frame times it reports and on the picture it captured. The first
slice was the compositor rig, the injector and the trace; the second added the frame-timing probe, the perf gate
and the screenshot comparison — see *Frame timing* and *Screenshots*. What is still missing is named at the end.

### The compositor decision, and the evidence for it

The e2e rig runs under **cage**, not under the weston the window goldens use. weston cannot inject input at all on
a machine that installed it from a distribution package:

- weston's only injection surface is its own `weston-test` protocol (`protocol/weston-test.xml`), implemented by
  the `weston-test.so` plugin in `tests/`, which upstream builds with `install: false`. Ubuntu 24.04's `weston`
  package ships ten plugins under `/usr/lib/x86_64-linux-gnu/weston/` and none of them is that one.
- weston implements neither `zwlr_virtual_pointer_manager_v1` nor `zwp_virtual_keyboard_manager_v1`, and neither
  protocol is part of wayland-protocols, so nothing under `/usr/share/wayland-protocols` describes them either.

cage is a wlroots kiosk compositor: one window, always focused, no configuration. Ubuntu 24.04 ships
`cage 0.1.5+20240127`, whose `cage.c` creates both `wlr_virtual_keyboard_manager_v1` and
`wlr_virtual_pointer_manager_v1` and attaches every device they create to its seat, and its wlroots backend runs
headless through `WLR_BACKENDS=headless` with no DRM device and no seat of its own. sway would work too and was
not chosen: it needs a configuration file and a window manager's worth of behaviour between the injector and the
surface, where cage fullscreens exactly one client so injected output coordinates are the surface's coordinates.

Two compositors in one repository is a cost, and it is paid deliberately: the window golden rig needs a socket to
connect a client to, which weston offers and cage does not, and this rig needs input injection, which cage offers
and weston does not. Neither rig can do the other's job today.

The virtual devices only exist while `rnl_inject` is connected. Attaching them is also what makes cage advertise
`wl_seat` pointer and keyboard capabilities, so the window under test binds `wl_pointer` and `wl_keyboard` in the
middle of its run — `WaylandSeat::updateCapabilities` already handles that, and wlroots sends a fresh keymap and,
for the focused client, a `wl_keyboard.enter` when the resource is created.

### The injector

`packages/core/src/InputInjector.cpp` builds `rnl_inject`, a Wayland client with no window: it binds
`zwlr_virtual_pointer_manager_v1`, `zwp_virtual_keyboard_manager_v1`, `wl_seat` and `wl_output`, creates one
virtual pointer and one virtual keyboard on the seat, uploads a pinned `us` keymap through a `memfd`, and then
executes a script from a file argument or from stdin. Neither protocol XML is in wayland-protocols and Ubuntu has
no `wlr-protocols` package, so both files are vendored under `packages/core/protocols/` from wlroots 0.17.4 — the
wlroots cage links against — and `wayland-scanner` generates `rnl_virtual_input` from them the way `rnl_xdg_shell`
is generated from `xdg-shell.xml`.

The script is one command per line, `#` comments ignored:

```text
move <x> <y>                 # absolute, in output pixels
click <x> <y>                # move, then a left press and release
button left|middle|right press|release
wheel up|down <notches>      # one vertical axis_discrete carrying the signed notch count
pan <dx> <dy>                # one frame of continuous two-axis `axis`, in surface points; larger axis first
pan_stop                     # `axis_stop` on both axes, ending the gesture
key <keysym> press|release   # an xkb keysym name, for example Tab or Return
type <text>                  # ASCII, shifted characters send the shift modifier
sleep <milliseconds>
```

`wl_output`'s current mode is what the absolute motion's extents are, so a coordinate in the script is a pixel on
the output; cage gives its single client the whole output, so it is also a pixel in the surface. Keysyms are
resolved against the uploaded keymap by walking it — `xkb_keymap_key_get_syms_by_level` for every keycode and
level — rather than against a table of characters, which is what makes `type` and `key` the same lookup, and the
evdev keycode both protocols carry is the keymap's keycode minus the X11 offset of 8 that *Input* describes.

### Window control (#430)

The injector cannot drive a resize, a window state or an output scale, and no amount of work on it would change
that: `rnl_inject` owns no window and binds no xdg-shell, so it has nothing to send a `configure` about, and cage
is a kiosk compositor that sizes its only client to the output and answers neither `set_maximized` nor
`set_fullscreen`. Maestro has no resize primitive either, for the different reason that mobile has no resizable
window, so there is no corpus to copy from — every upstream flow under `packages/rn-tester/.maestro/` was read and
none of them resizes, changes orientation, or opens a second window.

So the primitive lives in the window, alongside `--inject-key-sequence`, which exists for the same reason: cage
runs no input method either. `--inject-window-sequence` takes brace-delimited tokens, parsed by
`parseWindowControlSequence` in `WindowControlSequence.cpp` and paced one per 100 ms across the frame loop, each
one replaying an `xdg_toplevel.configure` through `WaylandWindow::injectConfigure` — the *same* body the wire's
own configure runs, so there is no second path to drift:

```text
{800x600}                    one configure at that extent
{Drag:800x600:1000x600:5}    five configures interpolated inclusively between the two extents
{Maximized} {Unmaximized}    the state bit, set or cleared, at whatever extent is current
{Fullscreen} {Unfullscreen}
{Tiled} {Untiled}            all four tiled edges at once, per isEffectivelyTiled's rule
{Activated} {Deactivated}    activation, which every sequence starts without (#765)
{Suspended} {Resumed}        the compositor hiding the window and showing it again
{Maximized:1280x800}         any state token may carry the extent that state arrives with
```

A drag carries `resizing` on every configure but its last, which is what a compositor does across an interactive
resize and what makes the end of a drag distinguishable from its middle. Each applied step prints one
`[rnl-geometry] configure <w>x<h> maximized=<n> fullscreen=<n> tiled=<n> resizing=<n> activated=<n> suspended=<n>`
line, deliberately *not*
tagged `[rnl-window]`: `ERROR_TRACE_PATTERNS` in `scripts/e2e/trace-grading.ts` treats every line with that tag as
a fault, so an informational line has to carry a different one. The step is applied at the top of the frame loop,
before `takePendingResize`, so the configure a frame replays is the configure that frame relayouts, paints and
presents — which is what makes "one layout pass and one paint per configure" an assertion the trace can carry at
all (#42, #432, #433, #435).

`packages/core/e2e/window-control.json` is the scenario: a tree whose rows are 50 % and 100 % of the surface
width, driven through a configure, a five-step drag, maximize, unmaximize, fullscreen and unfullscreen, asserting
the `[rnl-geometry]` line of each and the `onLayout` the tree answers it with — and that the row returns to the
extent it started at once the states are all cleared again.

**What it does not drive, and why.** *Output scale is not drivable and no token pretends to be.* The window follows
`wp_fractional_scale_v1` through a `wp_viewport` (see *Scale*), but the scale is the compositor's to send, not a
configure's, so an injected configure has no scale to replay; proving a fractional scale end to end needs a
compositor running at one, which is #51's remaining e2e. The same holds for the wire half of the states this
primitive replays: an injected configure acknowledges no serial, because none was sent, so #218's *event*
contract is proved from the window's side only.

Of the four Maestro patterns issue #430 lists, two are already how this rig works — the driver waits on a trace
line rather than sleeping (`extendedWaitUntil`), and the automation channel is the in-app test runner whose result
the driver reads back (`platform-test-pass-count-N`). Golden comparison with a threshold is `screenshot` in the
scenario format. The fourth, `runFlow: when: platform:`, is deliberately not adopted: this harness has one
platform, so a guard that degenerates to an empty passing flow would only be a way to skip silently.

### The rig

`scripts/e2e.ts` is the driver. Per scenario it creates a private `XDG_RUNTIME_DIR`, starts

```text
cage -- rnl_window --fabric <bundle> --frames <n> --screenshot build/e2e/<scenario>/screenshot.png \
     --frame-log build/e2e/<scenario>/frames.jsonl --hold-until-stdin-closes
```

with `WLR_BACKENDS=headless`, `WLR_RENDERER=pixman`, `WLR_LIBINPUT_NO_DEVICES=1`, `XKB_DEFAULT_LAYOUT=us` and the
lavapipe ICD pinned by the same discovery `scripts/window-golden.ts` exports, waits for the wayland socket to
appear in that directory, waits for both the scenario's `ready` line and the window's first-presented-frame line
on the window's stdout (#373, below), and then injects.

**The run ends after the input (#719).** The window counts its frames from its first buffer, so a slow startup
spends frames the steps were sized for. Under load, `t3-review-diff-120hz` reached its 6,400th frame while
`rnl_inject` was still scrolling. cage exited with the window, and the injector's final roundtrip failed with
status 1 and no message. The window's stdin is a pipe the driver holds open, and `--hold-until-stdin-closes`
keeps the window past its `--frames` count until that pipe reaches end of file, then captures the next frame. The
driver closes the pipe after the injection, the Fast Refresh edit and the automation commands. A scenario's
`frames` is therefore the shortest run, not a deadline its steps race. A fast startup ends the run exactly where
it ended before, and a slow one lengthens it instead of truncating the input.

**Trace awaits (#719).** A step `await <text>` is the driver's, not `rnl_inject`'s. `rnl_inject` reads its script
from a pipe and runs each line as it arrives. `scripts/e2e/trace-await.ts` sends the steps before the await, then
waits (bounded, like the `ready` wait) until the trace shows `<text>` after the point where that stretch began,
and only then sends the rest. It replaces a sleep that guessed how long the app needs before the next input makes
sense. The injector stays the same process across the wait. A second invocation would attach a new virtual
pointer, and its first events can arrive before the window has bound the new `wl_pointer`. Splitting the script
that way lost both clicks.
`t3-review-diff`'s clicks on a header checkbox after a sideways pan used to sleep 5 s, and under load the click
still landed before the anchored header had followed the scroll, so the toggle was lost. They now await the
`scroll-settled` report the variant sends when the scroll stops: from `onMomentumScrollEnd`, or from
`onScrollEndDrag` when the release does not fling. It is held while a drag or a glide runs, which is known by then
because the platform emits one frame's scroll events in one event beat. It is sent from a later task than the one
that commits the anchored chrome at the final offset, and the platform mounts a commit when its task ends, so the
click always hits the checkbox where it is drawn. The source pan ends with a still finger, so its release never
flings. Its pans carry a 1 pt vertical drift for that reason: `pan 150 0` sends a zero vertical axis, which
wlroots forwards as `axis_stop`, and the platform releases the drag on it, so each such pan is its own flick.
`t3-review-diff-120hz` ends on an await of the visible-file report its wheel scroll produces. Under load the
JavaScript thread runs seconds behind the frames, and the window, held only until the input ends, used to capture
before the list had reported a new visible file.

**The shader cache (#704).** lavapipe compiles every shader it meets, and Mesa caches the result under
`XDG_CACHE_HOME`, which the driver points at the scenario's private directory so a bundle never writes into the
developer's cache (#676). That left every run with a cold cache: the first frames after mount compiled shaders
inside `vkQueuePresentKHR`, 86–137 ms for the first and 34–51 ms for the next in `animated-views-120hz`, so
both crossed the frame journal's 33.3 ms hang threshold and the scenario failed 14 runs in 20. `buildEnvironment`
in `scripts/headless-compositor.ts` therefore sets `MESA_SHADER_CACHE_DIR` to `build/mesa-shader-cache`, a cache
that outlives the run and is shared by the window goldens, the fresh-project smoke test and every scenario. CI
restores it in the `window` job from the newest main run with the same `mesa-vulkan-drivers` version, falling back
to any earlier version's cache, and main saves it after the e2e step. Mesa addresses each entry by a hash of the
shader, its own build and the CPU's features, so a stale entry can only miss: a restored cache never satisfies a
shader a change adds or alters, and that change still pays its compile in the run that introduces it. When no
cache is restored at all, the job first runs every hang-gated scenario once, untimed, to fill it, so the measured
pass never depends on a cache existing. `animated-stall` allows no hang at all, so the job always runs it once,
untimed, before the measured pass. What the cache hides is the compile cost of shaders that already shipped,
which is the CPU rasterizer's cost and not the renderer's.

**Keyboard-focus wait (#304).** A scenario's steps are split at the first `key`/`type` step:
`scripts/e2e/keyboard-focus.ts`'s `runKeyboardAwareInjection` sends everything before that step to `rnl_inject`,
then waits — bounded, the same style as the `ready` wait — for `[rnl-focus] keyboard entered` before sending the
rest to the same injector. A scenario with no keyboard step waits for nothing.
This replaces the fixed sleep that used to precede the first keystroke, which could race the compositor's
`wl_keyboard.enter` and lose the race under load (#304's `shadow-flicker` flake).

`WindowMain.cpp`'s `announceKeyboardFocusOnce` prints that line the first time `window.hasKeyboardFocus()` goes
true, **unconditionally** — deliberately not the `[rnl-window] keyboard enter`/`leave` toggle
`printWindowDebugTransitions` already prints, which stays gated behind `--window-debug` (#218's manual proof) and
would never fire in a scenario run. It also has to be a different tag than `[rnl-window]`: `ERROR_TRACE_PATTERNS`
in `scripts/e2e/scenario.ts` treats any `[rnl-window]` line as a fault, and an expected, successful focus arrival
is not one — reusing that tag here would fail the error gate on every keyboard scenario, not just this one.

**Pointer-bound wait (#752).** The window has no `wl_pointer` until `rnl_inject` creates its virtual pointer,
because that is what makes cage advertise the capability. The window asks for one on that `wl_seat.capabilities`,
and a button cage handles before the request reaches it goes to no client: a scenario whose first step was a
`click` lost the press and the release about one run in three, with only the `wl_pointer.enter` that wlroots sends
on the bind arriving. A run's injector therefore starts with the driver's own `await [rnl-seat] pointer bound`,
which `WindowMain.cpp`'s `announcePointerOnce` prints once the window has the pointer. `WaylandSeat` sends a
`wl_display.sync` right after `get_pointer` and reports the pointer only from that callback's `done`, which the
ordinary event loop dispatches: the compositor answers a sync only after every request before it, so the bind is
processed before any step the line releases, and the frame loop never blocks on a roundtrip.
One injector serves the whole run, because a second one would be a second virtual pointer to bind. Scenarios no
longer move the pointer before their first click, and `pressable.json` clicks as soon as the window is ready.

**Ready is the first presented frame (#373).** A bundle's `ready` line only proves the bundle mounted; it says
nothing about whether the window ever put a pixel on screen, and a driver that trusts it alone can run input, or
grade a screenshot, against a surface the compositor has not actually presented yet. `scripts/e2e/window-
readiness.ts`'s `waitForWindowReadyFailures` closes that gap the same way `runKeyboardAwareInjection` closes the keyboard
one: it waits for the bundle's `ready` line and for `[rnl-present] first frame presented` concurrently — neither
depends on the other having arrived first — before the driver runs the first input step or trusts `ready` as
sufficient, and a timeout names whichever of the two lines never appeared (or both).

`WindowMain.cpp`'s `announceFirstPresentedFrameOnce` prints that line, **unconditionally**, the first time
`WaylandWindow::hasPresentedFirstFrame()` turns true: the first `wp_presentation_feedback.presented`, or, on a
compositor that binds no `wp_presentation`, the first `wl_surface.frame` callback. That degradation is named once
too, immediately after the window connects, as `[rnl-present] no wp_presentation; degrading readiness to
wl_surface.frame` — before any frame has had a chance to present, so it never races the readiness line itself.
Same tag discipline as `[rnl-focus]`: `[rnl-present]`, not `[rnl-window]`, so the ordinary, expected first
presentation does not trip `ERROR_TRACE_PATTERNS`.

Every scenario with a keyboard step repeats `RNL_E2E_REPEAT` times (default 1, unchanged); run
`RNL_E2E_REPEAT=10 bun run e2e` to reproduce the ten-green-runs acceptance locally or in an ad hoc CI job. Each
repeat gets its own **attempt key** — `<name>` for the first, `<name>#2`, `<name>#3`... after, from
`scripts/e2e/discovery.ts`'s `planAttemptKeys` — used for both the report line and the artifact directory under
`build/e2e/`, so a later attempt's pass can never silently overwrite an earlier attempt's failing trace.

The window then runs until it exits on its own frame budget.

The event trace is the bundle's own `console.log` output: `rnl_window` has no trace format, and every fixture
bundle already prints one line per Fabric event through `registerEventHandler`. cage passes its child's stdout
through, so the trace is what the driver collects from the compositor process. Expectations are ordered
substrings — each has to appear on a line after the previous one — which is what makes them assertions about a
sequence of events rather than a set.

Every run writes `build/e2e/<scenario>/trace.log`, `screenshot.png` and `frames.jsonl`, and CI uploads that tree
**always**, not only on failure: a passing run's frame log is the baseline the next run is read against, and it is
where the picture a screenshot golden gets blessed from comes out.

### The scenarios

`packages/core/e2e/*.json`, one object per file:

```json
{
  "name": "pressable-click",
  "bundle": "pressable.js",
  "ready": "pressable: committed surface 1",
  "frames": 600,
  "steps": ["click 200 140", "sleep 500"],
  "screenshot": { "golden": "pressable-click.png", "maxDifferentPixels": 50 },
  "expect": ["pressable: topClick on box at 200,140"]
}
```

`frameBudget` and `screenshot` are both optional; a scenario without either asserts only on its trace.

`pressable.json` clicks the middle of the 200x120 view `pressable.js` places at (100, 80) and expects the
`topPointerDown`, `topPointerUp` and `topClick` lines the `--inject-pointer` proof in *Input* produces headlessly,
now produced by a compositor's `wl_pointer` instead. `text-input.json` presses Tab to focus the first field of
`text-input.js`, types `Hi`, and expects `topFocus on plain` and the two `topChange` lines — which is also the
proof that the shift modifier reaches the field, since `H` is `shift+h` on the injected keymap.

`text-input-editing.json` is the editing half of the parity matrix (#53): Tab into the field, type, select all
with Ctrl+A, copy, move to the end and paste, asserting `text="Hi"`, `selection=0..2` and `text="HiHi"` in that
order. It is the scenario that needed `rnl_inject` to be able to **hold** a modifier — `key Control_L press`
updates a mask that every key after it carries, and releasing it clears the mask — because until then the
injector only ever sent the shift a shifted character implies, and no chord was expressible at all.

`rounded-press.json` is the e2e half of issue #99. `rounded-press.js` places a 200x120 card at (100, 80) with a
60-point radius over a full-surface container, and the scenario clicks twice: (105, 85), five points inside the
frame on both axes but 77.8 from the corner's arc centre at (160, 140), and (200, 140) on the card itself. The
first click has to be reported on the container and the second on the card, so the trace is the hit result
flipping at the arc rather than at the bounding rectangle.

`scripts/e2e/scenario.ts` holds everything pure — scenario validation, the ordered-substring matcher and artifact
naming — and `scripts/e2e/scenario.spec.ts` covers it at the repository's 100% threshold. `frame-log.ts` and
`screenshot.ts` are pure in the same sense, and `grade.ts` is the file reading around them: it is the only part of
the driver that touches the filesystem and is still covered, because a temporary directory is all its tests need.
The process side stays in `scripts/e2e.ts`, uncovered by Vitest for the reason `scripts/doctor.ts` is: it is
spawns and sockets.

### Third-party components in the e2e window (#806)

A scenario that mounts a library the test harness installs, such as react-native-safe-area-context's
`SafeAreaProvider` in `safe-area-provider.json`, needs that library's component descriptors in `rnl_window`. They
come from autolinking it, as an application's build does (*Autolinking*), so the local loop is CI's `window` job:

```sh
node scripts/autolink-harness.ts build/autolinking-harness
cmake --preset dev -DCMAKE_CXX_FLAGS_DEBUG='-O2 -g' -DRNL_AUTOLINKING_CMAKE="$PWD/build/autolinking-harness/rnl_autolinking.cmake"
cmake --build --preset dev --target rnl_window rnl_inject rnl_fake_notifications rnl_fake_portal
bun run e2e
```

`scripts/autolink-harness.ts` writes the `react-native config` JSON for each library in its `HARNESS_LIBRARIES`,
read from the copy under `packages/test-harness/node_modules`, and runs `scripts/autolink.ts` on it. Its
`--dependency <library root>` prints one library's entry, which is how CI's fabric job autolinks the registry
tarballs it unpacks. A scenario that needs this sets `"harnessAutolinking": true`. `scripts/e2e.ts` reads
`build/dev/CMakeCache.txt` and refuses to start the run, with exit status 2 and both commands above, when the
window was configured without that file.

### Sound (#1060, #1061)

An app that links [react-native-audio-api 1.0.1](https://www.npmjs.com/package/react-native-audio-api/v/1.0.1) plays
through PipeWire 0.3.50 or newer and decodes AAC with fdk-aac 2.0 or newer. Other apps link neither. CMake accepts only
that package version, because [the patch](../packages/core/patches/react-native-audio-api.patch) belongs to it. Drop a
hunk when upstream stops unlocking a `Locker` twice, releases an offline context's promises before the runtime goes,
marks a render as running before its thread starts, drains the graph of a finished render, suspends a context whose
player waits for an output, cleans up a failed decoder once (1.0.3 does), rejects when a promise job throws, refuses
sound with more channels than its 32, limits the memory a file's header can claim, limits a decoded sound to 2^28
samples, keeps the decoder's own error message, or drains a file source's old frames before the audio thread reads again
after a seek and counts every seek. The first hunk in `AudioFileSourceNode.cpp` can go when an empty file source sets up
its channels. Those that turn MP3 and FLAC on, hand MP4 to our decoder and replace miniaudio's resampling stay.

CMake downloads [miniaudio 0.11.26](https://github.com/mackron/miniaudio/releases/tag/0.11.26) by checksum and uses it in
place of the package's 0.11.21, which keeps an MP3 encoder's padding in the sound.

| Sound | Result |
| --- | --- |
| WAV, MP3, FLAC | decoded |
| AAC-LC in an MP4 file (`.m4a`, `.mp4`) | decoded |
| HE-AAC in an MP4 file | decoded by the complete fdk-aac, such as Arch's. Ubuntu and Fedora ship it without HE-AAC, and the sound is then rejected. Convert it to AAC-LC |
| Ogg, HLS, AAC without a container (ADTS), xHE-AAC, encrypted or fragmented MP4 | rejected by name |

A decoded sound starts and ends where the original did, without the encoder's padding, so it loops without a gap. Every
format is resampled by the package's r8brain, which repeats the first and the last frame beyond the edges.

- Add `flac` to `resolver.assetExts` in the app's Metro config to bundle such a file, as on Android and iOS.
- A damaged AAC frame becomes silence of its length. What a damaged MP3 or FLAC gives is up to miniaudio. A file that is
  cut off ends there.
- A sound of more than 2^28 samples of all channels, 46 minutes of stereo at 48 kHz, is rejected.
- HE-AAC that is marked only inside its frames, not in the file's index, plays without its treble and without an error
  where fdk-aac has no HE-AAC.
- HE-AAC files whose encoder counts the decoder's own delay in the edit list start about 20 ms late in the sound. Apple's
  do not.
- `createFileSource` plays these files too, but its loop has a gap (#1069).
- fdk-aac's licence grants no patent rights. Whether an app that ships or uses AAC needs a patent licence is for its
  publisher to check.

- While no sound server or output is there, a started context stays `running` and its `currentTime` stands still. Sound
  returns with the output, within 5 seconds after a server restart. Everything started in between then begins together,
  and `onEnded` waits until then. `onerror` is never called.
- Starting or resuming a suspended context rejects when no server runs. The next `source.start()` or `resume()` tries
  again.
- A playing context that the app forgets keeps playing until `suspend()`, `close()` or a reload. A silent one still
  renders, so suspend it to save power.
- Recording, FFmpeg, volume, route and interruption events are missing (#1070). `AudioManager` denies
  permissions, lists no devices and reports a system volume of 1.

`AudioApiPipeWireTest` starts its own server and session bus and records what its sinks play. The `audio-api` scenario
runs the package's JavaScript and decodes one bundled file each of AAC, MP3 and FLAC. CI has Ubuntu's fdk-aac, so there
the HE-AAC tests are skipped once the rejection came. Run `AudioApiDecoderTest.cpp` with the complete library after a change to the
decoder.

`bun run --filter @react-native-linux/core assets:test-audio` makes the sounds `rnl-test-*.{m4a,mp3,flac}` on macOS.

### WebGPU canvas presentation (#924, #925)

Linking [react-native-webgpu 0.23.0](https://www.npmjs.com/package/react-native-webgpu/v/0.23.0) requires
Linux x86_64 and Skia. Only a linked build fetches the [pinned Dawn release](https://github.com/google/dawn/releases/tag/v20261023.194543)
and links its static archive. Setting `platforms.linux` to `null` in the app's dependency config opts out.
Use the `window` recipe above through the build step, then check the gate and run the Cage scenario.

```sh
grep '^set(RNL_WEBGPU_ROOT ' build/autolinking-harness/rnl_autolinking.cmake
bun run e2e --scenario webgpu-canvas
```

A standalone consumer outside the workspace generated autolinking and codegen output from an independent
copy of the installed package. The consumer has yet to be compiled or run. The `window` job runs `WebGPUAsyncTest` and
`WebGPUImageBitmapTest`. CI's sanitizer jobs build without Skia, so they exercise state tests but omit the real WebGPU
Vulkan path, both of these tests and `ImagePixelsTest`. Run those under ASan and TSan locally, with Skia enabled.

CMake applies [the patch](../packages/core/patches/react-native-webgpu.patch) to a build copy of the package's
`cpp/`. Remove the `SurfaceRegistry.h` hook when upstream exposes offscreen frame presentation and attachment.
Remove the `GPUCanvasContext.cpp` hook when upstream forwards alpha mode and colour settings.
Remove the `GPUAdapter.cpp` logging hook once Dawn logging no longer calls JSI on arbitrary threads, and its shared
memory and fence feature request when upstream requests those features on Linux.
Drop the `RuntimeContext` overload when upstream can await a future by Dawn instance alone.
Remove the `AsyncTaskHandle`, `RuntimeContext` and `GPUDevice` teardown hooks when upstream releases pending
promises, `device.lost` callbacks and undelivered worker jobs before runtime destruction and ignores late completions
after reload.
Remove the `RNWebGPU::createImageBitmap` runtime check when upstream settles that promise on the calling runtime, and give
the decode thread a lifetime of its own first.
Drop the `GPURenderPassEncoder.cpp` fix when upstream uses `std::nullptr_t` in both `setBindGroup` checks.

Skia uses shared Vulkan images when supported and CPU readback otherwise. The canvas accepts sRGB with `rgba8unorm` or
`bgra8unorm` and opaque or premultiplied alpha. Configuration rejects Display P3, HDR and devices without
`implicitDeviceSynchronization` (enabled by default). View snapshots, video playback and
native frame import report unsupported errors. `NativeBufferView` logs a warning and mounts empty.
`createImageBitmap` takes an `ArrayBuffer` or a typed array with a PNG, JPEG, GIF or WebP file and decodes it on a
worker thread with `decodeImagePixels`. It does not convert colours, and it does not pass on a colour profile. It works
on the main runtime only and throws on any other: upstream settles it through the main runtime's invoker on every
platform, and the decode thread ends with the module. It honours `premultiplyAlpha`; upstream ignores the crop, resize,
orientation and colour space options on every platform. A `Blob` is refused, because this platform has no `BlobModule`
to make one. The `webgpu-image-bitmap` scenario checks exact texture bytes and a drawn picture.
A canvas restored after hiding or suspension can remain empty until the next draw.
Renderer device loss copies each shared canvas's latest frame again, so each canvas keeps that frame's source
texture (width × height × 4 bytes) until its next draw. A frame presented before Vulkan returns can use readback
with `reason=no-vulkan-device`. A canvas that cannot share probes again after the renderer is rebuilt or on
`configure()`. After a failed allocation or import, a canvas keeps readback until the next `configure()`. Renderer loss
also makes it probe again, but only while it still has shared images to release.
The canvas destroys a presented texture once it needs it neither for copying nor for that replay. Work submitted with it
later fails with a validation error, as in a browser. Copies still running on the GPU finish first.

[Vulkan device loss](https://docs.vulkan.org/spec/latest/chapters/devsandqueues.html#devsandqueues-lost-device)
poisons the shared image's pixels even on the surviving device. Drawing directly into that image would leave
no independent pixels to replay for a canvas that draws only once.

In the [4K test on a Radeon 890M](https://github.com/react-native-linux/react-native-linux/issues/1082), copying a
compressible solid colour took a median of 1.17 ms. Before the switch to a black clear under a full-window opaque
image, clearing the window background and drawing the uncompressed shared image took 2.54 ms together. The opaque
draw used one nearest-neighbour sample per pixel, with no second draw or colour conversion. How much compression
contributed to the difference is unknown.

A Worklets worker can own the device and present every frame; the `webgpu-worker` scenario covers drawing, resizing and
a reload while its GPU work is pending. In [Bundle Mode](https://docs.swmansion.com/react-native-worklets/docs/0.13/bundleMode/setup/):

- Modules that run on the worker must not import `react-native-webgpu`, because its entry loads React Native. Capture
  `installWebGPU` and the canvas context in the worklet that starts the worker, as the scenario does.
- TypeGPU Kit 0.1 also needs both packages in the Worklets Babel plugin's options, and
  `@babel/plugin-transform-export-namespace-from` and `@babel/plugin-transform-class-static-block`:
  `importForwarding: { moduleNames: ["typegpu", "@typegpu/kit"], relativePaths: ["@typegpu/kit"] }`.
- `requestAnimationFrame` on a worker is a 16 ms timer. Kit draws at the display's rate because the UI runtime paces it.
- On a worker, `uncapturederror` and `device.lost` arrive with the next awaited operation, as
  [upstream documents](https://github.com/wcandillon/react-native-webgpu/blob/06599f992c76dcf3f7b07ee787fc5f3f6d81d7d2/packages/webgpu/src/install.ts).

For a canvas presenting once per `requestAnimationFrame` tick, Linux limits unfinished frames to two (#1081).
The presenting runtime defers frame callbacks when two frames are unfinished or a queued copy cannot start.
Once the copy can start and only one frame remains, a worker can present again even if the JavaScript thread
has yet to run the queued retry. When a new frame replaces one that waits for its copy, the replaced draw
is no longer counted, so three draws can be unfinished until it completes.

Callbacks stay ordered and cancellable. Input and timers on the main and worker runtimes keep running.
UI timers use `requestAnimationFrame` and wait with it. Deferring UI frame callbacks also slows Reanimated animations
such as `withTiming`, `withSpring` and `useFrameCallback`. Presenting on a worker avoids slowing the UI runtime.
This limit does not cover synchronous bursts, submissions outside frame callbacks or independent GPU work.
The pacing probe counts submissions awaiting `onSubmittedWorkDone` callbacks. Its peak can exceed two
because the frame thread can take a shared image before the runtime handles the completion callback.
The scenarios print these numbers and do not check them; `WebGPUReadbackTest`, `WebGPUAsyncTest` and
`metro-worklets.spec.ts` guard the limit.

The JavaScript frame queue checks the count natively. On Worklets, Linux Metro adapts the UI scheduler and
checks the presenting runtime before a worker delivers a frame. Metro identifies the worker adapters by
source hash alone. The reference files are `react-native-worklets` 0.13.1
`src/runLoop/workletRuntime/requestAnimationFramePolyfill.ts` and `@typegpu/kit` 0.1.0 `dist/native/relay.js`.
Metro warns once per file with a different hash and leaves it unchanged. It also warns and leaves the Worklets
0.14 UI scheduler unchanged. Without `requestAnimationFrame` on a worker, Kit delivers callbacks without deferral.

Readback can stall JavaScript for the duration of GPU work. The thread waiting for the buffer map can hold
[Dawn's `mFencesInFlight` lock during `vkWaitForFences`](https://github.com/google/dawn/blob/1716e88cc9e58398fab5d4473f7f2e858667b677/src/dawn/native/vulkan/QueueVk.cpp#L451-L471).
A [queue submission](https://github.com/google/dawn/blob/1716e88cc9e58398fab5d4473f7f2e858667b677/src/dawn/native/vulkan/QueueVk.cpp#L330-L333)
on the JS thread needs that same lock. Shared images skip the buffer map but still submit on the JS thread.
The frame loop polls even on idle ticks. It skips a poll if the producer holds the device lock.
[Skia waits at `FRAGMENT_SHADER | TRANSFER`](https://github.com/rust-skia/skia/blob/c9c3c5a91e9d74181a2ca34de81d78fef9b4d2b6/src/gpu/ganesh/vk/GrVkCommandBuffer.cpp#L646-L657), so the renderer explicitly waits at `ALL_COMMANDS` to acquire image ownership.

Lavapipe CI checks the readback reason and reload golden. Import/export, fence handoff, layouts, shared pixels and loss with live slots require hardware.
For sharing code or Dawn/Skia pin changes, bundle the `webgpu-canvas.tsx` scene and run it on a Radeon GPU. `RADV_ICD` names
Mesa's RADV manifest: `radeon_icd.json` on Ubuntu and Arch Linux, `radeon_icd.x86_64.json` on Fedora.

```sh
RADV_ICD=/usr/share/vulkan/icd.d/radeon_icd.json
WEBGPU_BUNDLE="$PWD/build/webgpu-canvas.js"
(cd packages/test-harness && node scripts/bundle.ts "$WEBGPU_BUNDLE" test-bundles/webgpu-canvas.tsx)
VK_DRIVER_FILES="$RADV_ICD" VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation VK_LAYER_VALIDATE_SYNC=1 \
  build/dev/bin/rnl_window --fabric "$WEBGPU_BUNDLE" --frames 600 --frame-log frames.jsonl --screenshot canvas.png >gate.log 2>&1
grep -F '[WebGPU] route=shared' gate.log && ! grep -F '[WebGPU] route=readback' gate.log
```

Check validation output and the three canvases against the golden.
The repository has no trigger for a loss after the first shared frame: `--window-debug` loses the device before one is
published. The recorded runs preloaded a local shim that returned `VK_ERROR_DEVICE_LOST` from `vkAcquireNextImageKHR`
once a chosen number of shared frames had been published. Such a run logs `route=readback` while Vulkan is gone, so skip
the no-readback check for it. See #918 for the remaining hardware runs.

### Fast Refresh (#81)

A scenario with a `fastRefresh` block runs its window on a `dev=true` bundle from a watching Metro instead of a bundle
file: `bundle` names an entry under `packages/test-harness` (Metro's project root), and `scripts/e2e-processes.ts`
starts `packages/test-harness/scripts/serve.ts --watch`, requests the bundle once so the window's fetch is not the
cold build, and hands the window its URL. The window host starts HMR itself (#79), so the bundle opens Metro's `/hot`
socket. Once the scenario's `ready` line appears the driver rewrites `fastRefresh.file` in place (`find` to
`replace`), waits for the `fastRefresh.expect` trace line the edited module prints when Fast Refresh runs it again,
and reports `fast refresh: edit-to-visible <ms>` against `maxEditToVisibleMs`. The file is put back only after the
window has closed, so its last-frame screenshot shows the refreshed render. `packages/test-harness/e2e/fast-refresh.json`
edits `test-bundles/fast-refresh-app.tsx`, a module that exports only its component and so is a refresh boundary;
an edit to a module that is not one asks for a full reload. Metro watches only when asked: the Metro goldens start
it unwatched.

A reload is `DevSettings.reload`/`reloadWithReason`, which `LinuxDevSettingsModule` answers by raising a flag rather
than acting: an instance cannot tear itself down from its own JavaScript thread. The window loop checks the flag at
the top of each frame, destroys the `WindowSession` and starts a new one from the same bundle at the current size,
and prints `[rnl-reload] reloaded <bundle>`; the old instance is gone before the new one exists. HMRClient asks for
one when an edit reaches a module that is not a refresh boundary, which is how `packages/test-harness/e2e/reload.json`
drives it: it edits `test-bundles/reload-title.ts`, a constants-only module, and requires the bundle to run again
with the new value.

**The reload leak gate (#76).** A reload is the window's second instance, and a lifetime bug only shows up on the
second instance. Between destroying the old session and starting the new one, the loop prints
`[rnl-teardown] gpu-resources=<n> gpu-bytes=<b> vk-images=<i> vk-semaphores=<s>`: `SkiaVulkanRenderer::purgeAndMeasureRetainedResources` waits
for submitted GPU work, so no frame in flight still holds anything, purges every resource Skia's cache holds
unlocked, and counts what is left, so a texture an unloaded instance still
references survives and shows up. That is the still-reachable leak ASan cannot see. The Vulkan counts cover the current swapchain images
and semaphores the renderer created and has neither destroyed nor handed to Skia, so losing a handle without
destroying it raises the count. Skia's internal pipeline caches are outside these counters.
`packages/core/e2e/teardown-reload.json`
runs `test-bundles/teardown-reload.js`, which paints an image, a paragraph and a view whose `opacity` a
native-driven animation loops forever, and reloads itself through `DevSettings.reload` until it has run as four
instances. Every teardown therefore stops a running animation. Instance 1 also
reloads with a composition open: the scenario's `--inject-key-sequence {Tab}{Preedit:ni}` focuses its text field and
sends a pre-edit that is never committed, and the trace has to show `teardown: composing "ni"` before the first probe. Instance 1 reloads after everything is drawn, so the first probe
already holds every one-time GPU allocation; reloading it before its first draw makes the first probe 0 and fails
the gate. Every later instance reloads as soon as it commits, racing a cold decode. The race usually leaves the
decode in flight, but the probe doesn't record whether it did. The decoded-image cache is process-wide and keyed by
URI, so each instance names the same asset through a different number of `./` segments. It keeps its instance number in AsyncStorage, under the
fresh `XDG_DATA_HOME` the driver gives every run. The scenario sets `steadyAcrossReloads`, which runs the window
under `WAYLAND_DEBUG=client`. `scripts/e2e/reload-counters.ts` replays that request log, which arrives in write order
with the probe line (#512), and counts the live client-created objects at each probe: a `new id` adds one, and a
`destroy`/`release` request or a `wl_display.delete_id` removes it. Every probe must then match the first one's
line and object counts. `wl_callback` and `wp_presentation_feedback` are not counted, because how many are in
flight at a probe depends on frame timing, not on what the unload left. The headless half of the same gate is
`InstanceTeardownLeakTest`: threads, the fault log and the retained scene across repeated Fabric instances.

### Frame timing

ADR-0001 decision 3 names three mechanisms and this is the one that **measures**. `wl_surface.frame` throttles and
its timestamp has an undefined base. `wp_presentation_feedback` is
purely retrospective and reports when a content update actually turned into light. A frame time is therefore the
delta between two consecutive `presented` timestamps, and nothing in this rig reads a wall clock.

`presentation-time.xml` is stable and ships in wayland-protocols, so unlike the two virtual-input protocols it
needs no vendoring: `packages/core/CMakeLists.txt` runs `wayland-scanner` over
`${RNL_WAYLAND_PROTOCOLS_DIR}/stable/presentation-time/presentation-time.xml` into `rnl_presentation_time`, exactly
as it does for `xdg-shell` and `text-input-unstable-v3`, and its absence joins `RNL_WINDOW_MISSING` rather than
failing the configure. `WaylandWindow` binds `wp_presentation` at `min(advertised, 2)` — decision 3 wants version
2 because Hyprland zeroes the refresh hint for version 1 clients under VRR, and a compositor stuck at 1 still
binds. One protocol quirk is load-bearing and is the only thing a comment marks in `WaylandWindow`: the generated
header declares a *function* named `wp_presentation_feedback`, which hides the struct of the same name in C++, so
the type has to be spelled `struct wp_presentation_feedback` wherever it is named.

`requestPresentationFeedback` sits beside `requestFrameCallback` inside `SkiaVulkanRenderer::drawFrame`, before
the present request, because `vkQueuePresentKHR` is what commits the surface and the feedback request has to
attach to the same pending content update. Both `presented` and `discarded` are destructor events, so each handler
destroys its own proxy. `presented` records `{seq, presented ns, refresh ns, flags}`; `discarded` counts, and both append to the ordered
`takePresentationEvents` stream the frame journal drains. `clock_id` is retained rather than dropped: `FrameTiming`
only ever subtracts two presentation timestamps, but the journal compares one against a `steady_clock` dirty edge
— see *Frame journal*.

The arithmetic is `FrameTiming` (`packages/core/src/FrameTiming.{h,cpp}`), a pure class in the shape of
`FrameClock`: no Wayland, no clock reads, every value passed in, and therefore under the 100% line-and-branch C++
gate through `packages/core/tests/FrameTimingTest.cpp` and `scripts/cpp-coverage.ts`. Percentiles are **nearest
rank** — the sample at `ceil(fraction * count)`, one-based, no interpolation — so every number reported is a frame
time that actually happened. Intervals live in a ring of the last 4096 samples, because a long-running window must
not grow a vector for the life of the process.

`rnl_window --frame-log <path>` writes it as JSON Lines. One record per presented frame:

```json
{"seq":41,"presentedNs":1016000000,"refreshNs":16666666,"flags":1,"frameNs":16000000}
```

`frameNs` is the delta to the previous presented frame and is **absent on the first one**, because there is
nothing to measure it from. It is also absent after an idle tick, which presents nothing and starts a new run. So a
picture that JavaScript or a worker delivers one refresh late in the middle of an animation leaves no long interval
in the log (#995). The last line is the summary:

```json
{"summary":true,"frames":240,"discarded":0,"p50Ns":16000000,"p95Ns":16600000,"maxNs":31000000}
```

`frames` counts `presented` events, `discarded` counts `discarded` ones, and the three percentiles are over the
intervals, of which there is one fewer than there are frames. A compositor that advertises no `wp_presentation`
global at all is not an error: the window runs unchanged and the log is one summary line with `"frames":0` and
`"unsupported":true`. cage is wlroots, and wlroots creates `wlr_presentation` — but the headless backend's
`presented` timestamps come from its own software frame timer rather than from a vblank, so expect `flags` of 0
and a refresh hint that is the headless output's nominal mode. **This has not been observed running**: no cage and
no lavapipe exist on the machine this was written on, so the fallback path is reasoned about, not exercised. If it
turns out cage advertises nothing, `findFrameBudgetFailures` in `scripts/e2e/frame-log.ts` is the one place that
decides whether that is a failure or a skip, and today it is a failure with the reason named.

The gate is `frameBudget` on a scenario: `p95Ms` is the ceiling and `minFrames` is how many frames must have been
presented for that percentile to mean anything, so a run that presented four frames cannot pass by accident. The
driver reports both reasons at once rather than hiding the second behind the first, and prints the whole summary
as a note on every run, budget or not, so the numbers are tracked rather than only gated.

`animated-views.json` is the perf scenario: `animated-views.js` for 240 frames at `{"p95Ms": 17.5, "minFrames": 60}`.
**17.5 ms, not the gospel's 8.33 ms, and deliberately so.** A headless lavapipe rig composited by pixman under
cage is not going to hold a 120 Hz budget, and a gate that fails on the runner rather than on the renderer is a
gate nobody will keep. The floor under weston's and cage's 60 Hz pacing is the presentation interval itself,
16.67 ms; 17.5 ms leaves headroom for that pacing's own jitter without weakening the proof, because a genuinely
dropped frame still reads roughly double the interval, around 33 ms, and clears the gate by a wide margin either
way. 17.5 ms is the CI regression gate; the 8.33 ms number in the testing gospel is a **real hardware** budget and
is measured on real hardware, not here.

**At 120 Hz (#20).** A scenario may name `"outputRefreshHz"`, in whole hertz. cage takes no mode flag and wlroots'
headless output starts at 60 Hz, but cage implements wlr-output-management, so `resolveCompositorChild` in
`scripts/e2e/drive.ts` starts the window behind `wlr-randr`, which gives the output a 1280x720 custom mode at that
rate before the window connects. It takes two calls, `--off` and then `--on --custom-mode`. The cage that noble
ships (0.1.5+20240127, on wlroots 0.17) aborts with `wlr_scene_output_layout_add_output: Assertion
'solo->scene_output != so' failed` when a configuration re-enables an output that is already in its layout, and
disabling the output first takes it out of the layout. CI installs `wlr-randr` beside cage. When a requested
scenario names a rate and `wlr-randr` is not on `PATH`, the driver exits 2, like any other missing rig piece.

`animated-views-120hz.json` is the 120 Hz gate: `animated-views.js`, 32 views animating through the native driver,
for 480 frames at `{"p50Ms": 8.5, "p95Ms": 12.5, "minFrames": 240, "maxHangs": 1}`. The headless output is not a
vblank, and its intervals are not a grid. wlroots 0.17 re-arms the headless frame timer, a whole number of
milliseconds (8 ms at 120 Hz), only on an output commit, and a client buffer that lands while the output is idle is
presented as soon as it lands. So a client that keeps up presents every 8 ms plus cage's composite, and a client
that does not presents at its own frame cost: a slow client reads 10 or 13 ms, not 16, and its p95 can stay under
12.5 ms. The median is what moves, so `p50Ms` is the bound that catches it, and `p95Ms` only bounds the tail.
Measured locally (#654), with a temporary busy-wait at the top of `SkiaVulkanRenderer::drawFrame` standing in for a
slower client, at load averages of 9 to 21 on 24 cores:

| Client | p50 | p95 |
| --- | --- | --- |
| unmodified, 19 runs | 8.02–8.13 ms | 8.50–13.98 ms |
| +5 ms per frame, 2 runs | 8.29–9.72 ms | 9.96–13.52 ms |
| +6 ms per frame, 2 runs | 9.37–10.33 ms | 10.91–12.66 ms |
| +7 ms per frame, 2 runs | 10.28–10.39 ms | 11.62–12.01 ms |
| +10 ms per frame, 6 runs | 13.15–14.19 ms | 14.57–15.87 ms |
| unmodified at cage's 60 Hz | | 16.52 ms |

8.5 ms sits 0.37 ms above the worst clean median and 4.65 ms under the best +10 ms one, and it fails every +6 ms
run, which is a client presenting at about 107 fps or slower. The p95 bound alone passed +7 ms, a client at about
97 fps. The same 10 ms of busy work in the bundle's JavaScript, in a `requestAnimationFrame` loop, changes nothing
(p50 8.03–8.05 ms, p95 8.68–8.96 ms over 4 runs), because native-driver animation does not wait for the JavaScript
thread. The tail is sensitive to host load in a way the median is not. One clean run in 19 failed `p95Ms` and
`maxHangs` at a load average of 21, and at a load of 66 a clean run read p50 10.20 ms and p95 19.03 ms. The 60 Hz
scenarios share that sensitivity. What the gate proves is that on a 120 Hz headless output the renderer presents
at least half its frames within 8.5 ms and 95 % within 12.5 ms, with at most one hang. It does not prove that
every frame lands on a vblank, and it measures nothing under 8.33 ms, since an output frame here is 8 ms plus a composite. 120 fps on real
hardware is still open on #20.

`t3-review-diff-120hz.json` (#685) scrolls T3 Code's review diff, 5,098 lines in 42 files with token patches
arriving as the visible range moves, through `nativeReviewDiffSurface.linux.ts`: React Native rows in a `FlatList`.
Every frame of a run is measured, startup included, and the window runs at least its frame count and never ends
before the injector has (#719, above). The scenario therefore spends its
frames on scrolling: 6,400 frames, of which 1,050 to 2,450 are startup (the bundle, the first mount of 5,307 rows,
the first token patch; the high end at a load average of 34), about 3,100 (half the run) are 231 wheel notches
played four times in four orders after one sideways pan across the highlighted first screen and back, and the rest
is a tail that only absorbs a slower startup. It gates
`{"p50Ms": 9.5, "p95Ms": 12.5, "minFrames": 3070, "maxHangs": 20}` on the Debug build CI runs; the
floor is explained below. The hang count
covers the whole run, but p50 and p95 are ranked over the window's last 4,096 intervals (`FrameTiming`'s and
`FrameJournal`'s `kDefaultSampleCapacity`), frames 2,305 to 6,400 of this run: after a startup of 2,450 frames they
hold every scroll step and the tail, and after one of 1,050 the first 1,250 or so scroll frames, the sideways pan
and the first wheel notches among them, fall before the sample and the tail is more than half of it. The
percentiles are therefore partial-run numbers: an early scroll frame over budget fails the gate only if it is long
enough to count as a hang. Five runs on
this repository's shared 24-core host at load averages of 7 to 18 read p50 8.44–8.93 ms, p95 9.23–11.12 ms and 8
to 12 hangs, with the scroll steps 48–53 % of each run, so the budget is 0.6 ms over the worst median, 1.4 ms over
the worst p95 and 8 hangs over the worst count. The tail follows host load and the median does not: five runs at
18 to 30 read p95 9.53–14.92 ms and 13 to 25 hangs, and three failed. CI's runner has no neighbours; the
scenario's first version read p95 8.62 ms with 1 hang there. The hangs are the first mount, the first token
patch, rows mounting during the scroll and late patches repainting rows. With the sideways pan added, three runs
at load averages of 11 to 12 read p50 8.46–8.57 ms, p95 9.03–9.37 ms and 7 to 13 hangs.

`minFrames` counts presented frames. Since #985 only a change is presented, so the count stands in for the pictures
that differ, without comparing them. Before, about twice as many frames were presented as pictures changed. Until
#1044 a scroll reached the screen only once JavaScript had applied it, so JavaScript limited the number of pictures
and the number followed the runner: 1,637 to 2,938 a run in CI. #1044 moves the scroll without waiting for JavaScript.
The run of the commit before it presented 1,961 frames, its own 3,971, and the next 12 green runs of main 3,489 to
3,671. The floor is 88 % of 3,489, the slowest of them (c987c8df). It lies above 2,938, the most a scroll that waits
for JavaScript drew.

**On a real GPU (#1008).** A Release `rnl_window` of 4e444f17 with minified bytecode, on a Radeon 890M in a headless
cage, presented 120.5 and 122.2 new pictures per second over the 29.7 s of wheel scrolling, two runs at load averages
of 3.5 to 5.2. That is 96.7 and 98.1 % of the 124.6 refreshes per second that `animated-views-120hz` reached in the
same rig. The gaps between them were p50 8.25 and 8.14 ms, p95 8.62 and 8.41 ms. In both runs 99.9 % of them round to
one refresh, an estimate that finds single missed refreshes but not a steady shortfall. T3 Code itself was not
measured.

With optimized Hermes, unoptimized C++ exceeded the 12.5 ms p95 budget on four-core CI runners (12.95 and
14.12 ms), so the window job uses `-O2 -g`, which measured 9.75, 9.95 and 10.71 ms p95 on four local CPUs.

**What it proves:** Debug with optimized C++ and Hermes scrolls this list on a 120 Hz output with the variant's per-row work
(rows mounting and unmounting, monospace text, the anchored gutter and headers), and a change that adds work to
every scrolled frame fails it. Native-driven `Animated` transforms on every mounted row for the anchored chrome
read p50 37.8 ms and p95 121 ms over the scroll steps. The variant keeps the list's x offset in a small store
that only the anchored views subscribe to, so a sideways pan re-renders the gutter and header wrappers and none of
the code or its token runs, and a vertical scroll re-renders nothing. Two right-and-left pans over the highlighted
first screen, measured from the first frame that answered a pan to the last, took 452–453 frames with the store
against 623–664 when every row re-rendered from React state, and the slowest pan reached the screen after 1.5–1.6 s
against 2.9–3.4 s (two runs each, load 12 to 16, Debug), the backlog of a Debug JavaScript thread re-rendering
every row per scroll event. In an earlier Release `rnl_window` measurement (first commit 0.28 s, a patch
every 25 ms), the scenario as first written, in a proportional face and without the anchored chrome, read p95
17–44 ms with 16 to 89 hangs, while `animated-views-120hz` passed beside it at p95 8.9 ms. Mounted once, with
every row colored and nothing committed during the scroll, each wheel notch still painted for 13.7 ms (p50) on
lavapipe. After #872 simplified damage clips and reused laid-out paragraphs, the Release review diff measured
8.69 ms p95, but no 120 Hz gate requires fully highlighted rows throughout the scroll.

The variant reads `codeFontWeight`, `lineNumberFontWeight` and `hunkFontWeight` as `T3ReviewDiffView` does, and
draws code, line numbers and hunk headers in fontconfig's `monospace`, which is DejaVu Sans Mono on Ubuntu 24.04,
where fontconfig's own configuration prefers it, so the `t3-review-diff` golden depends on that answer. A sideways
scroll moves the `FlatList` itself: this platform scrolls both axes of any ScrollView whose content is wider than
it, as iOS does, and a horizontal ScrollView around the list would never receive a sideways pan, because a scroll
goes to the innermost ScrollView under the pointer. The content is as wide as the longest line or hunk header in monospace cells,
counted as wcwidth does (an East Asian Wide or Fullwidth code point is two cells, a surrogate pair one code point),
plus the chrome, capped at `contentWidth`, as `contentWidthsByFileId` measures it on iOS; SourceFileSurface's
32,000 and ReviewCommentCard's 2,800 now mean the longest line instead. `styleJson`'s `wordWrap` is not read:
lines never wrap, tracked on #712. The golden is the review diff scrolled to its right edge and back to the top,
headers and gutter still in place and `file-1` marked viewed by a click on its translated checkbox, above a source
file mid pull-to-refresh, whose `refreshing` draws a 2-point bar along the top, panned sideways and then reloaded
under a new `contentResetKey`: list, header and gutter all back at x 0. No CJK face ships in the CI image, so the
wide-character rule is proved by the unit test rather than the golden. A click on a line or a header path after a
sideways pan scrolls the list back to x 0 or 10: pointer focus reveals the pressed control by its untransformed
layout box (#715), so the scenario presses the checkboxes, which stay inside the viewport.

The recipe for the real-hardware number is the same bundle on a 120 Hz output under Hyprland. **It has never been
run.** Its measurement is tracked on #20.

```sh
build/dev/bin/rnl_window --fabric packages/core/test-bundles/animated-views.js --frames 1200 \
  --screenshot build/demo-120hz.png --frame-log build/demo-120hz.jsonl
```

The last line of the log is the summary, and `refreshNs` on each record is the compositor's own refresh hint.

### Frame journal (#345)

`FrameTiming`'s p95 and #124's native-driver frame cost are both gates on the platform's own pacing. Neither is
the number zed#26900 and zed#13203 are about: "at least four frames", or "two frames", between a pointer moving
and the picture that answers it — GPUI's `PresentedFrame::dirty_to_present_duration()`, the span from the first
invalidation a frame is answering to the moment that frame was presented, not from the start of its own paint.

`FrameJournal` (`packages/core/src/FrameJournal.{h,cpp}`) is that metric, pure in the shape of `FrameClock` and
`FrameTiming`: no clock reads, no Wayland, every timestamp a nanosecond count the caller supplies. The first
`recordDamage` sets `dirtyAt`. Further invalidations before submission increment the count without moving `dirtyAt`.
`recordPaintStart`/`recordPaintEnd` bracket the paint span of whichever frame closes the interval, and
are no-ops with no interval open, because a frame that changes nothing must not invent a dirty edge.
`recordDrawOutcome` saves the dirty interval under the feedback ID only when the draw committed a buffer.
`vkQueuePresentKHR` commits on `VK_SUCCESS` or `VK_SUBOPTIMAL_KHR`. A failed present leaves the interval open
for the retry even though the renderer already requested feedback.
`recordFeedback` closes only the matching interval and ignores unknown IDs.
A discard drops that interval and its input without recording a sample.

**The hang rule has two independent triggers**, matching GPUI's `crates/gpui/src/profiler/hang.rs`: a paint whose
own span reached a threshold, or a total dirty-to-present that reached a second, larger threshold — "many small
pieces of work can drop a frame as thoroughly as one long stall". Both compare with `>=`, so a span landing
exactly on its threshold is a hang and the documented word "reached" is the one the code implements. Either flags
the closed frame `isHang`, and a frame with no paint span recorded can still hang on the total trigger alone. `WindowSession` constructs its
journal with a nominal 16.666 ms (60 Hz) as the paint threshold and twice that, two vsync intervals, as the total
threshold — the same 16.7 ms this section's CI regression budget already uses, for the same reason: a real
per-output refresh-rate-driven threshold needs the refresh hint `wp_presentation` reports, which `WindowSession`
does not have because it knows nothing about Wayland. Reading that hint into the threshold is a follow-up.

**Where the timestamps come from**, given `WindowSession` owns the journal but not the Wayland connection:
`takeFrame` marks the dirty edge, at the tick's own time, when the frame it hands over has damage. A tick without
damage presents nothing, so it opens no interval. `WindowMain` brackets the actual
Skia work with `recordPaintStart`/`recordPaintEnd` inside the paint callback it already passes `drawFrame` — not
`drawFrame`'s own swapchain bookkeeping and not the present call after it, because neither is the work
`paintScene` is answering the frame's damage with. For `--frame-log`, `WindowMain` drains
`WaylandWindow::takePresentationEvents()` in delivery order. Each presentation or discard carries the ID of
its own feedback object. `FrameTiming` keeps its cumulative `frames` and `discarded` counters.

**The clock domains are converted rather than assumed.** `wp_presentation.clock_id` names the clock the
compositor's timestamps are in, and the journal's dirty edges come from `std::chrono::steady_clock`, so
`WaylandWindow` now retains that clock id and `WindowMain` samples both clocks once per drained batch and applies
the offset to every timestamp in it. `presentationClockOffsetNanoseconds` and `toSteadyClockNanoseconds`
(FrameJournal.h) are the pure, table-tested rule: the offset is zero when the compositor's clock is
`CLOCK_MONOTONIC` — which `steady_clock` is under both libstdc++ and libc++, and which is what every compositor
this runs under reports — and zero when no `clock_id` event has arrived or the named clock cannot be sampled,
because there is then nothing to convert against. Only that short-circuit was previously relied on, silently.

**The log.** Each presented frame's `FrameTiming` line is followed, when it closed an open interval, by the
journal's own line for the same event:

```json
{"journal":true,"dirtyToPresentNs":11000000,"paintNs":3000000,"inputEvents":2,"hang":false}
```

`paintNs` is absent when no paint span was recorded for that interval. `inputEvents` is absent when no input was
charged to that interval. `hang` is always present. Both input paths record each batch before dispatch.
Every `recordDamage` adds pending events to the interval's `inputEvents` and keeps the earliest event time.
An unrelated animation can consume the pending input tag, so `inputToPresentNs` can end before the frame that
shows the JavaScript response. A retry without new damage leaves pending input for the next invalidation because the
picture still answers only the earlier damage. A discard drops only the input charged to that interval. The run ends
with the journal's own summary line, beside `FrameTiming`'s:

```json
{"journalSummary":true,"frames":238,"hangs":1,"p50Ns":11000000,"p95Ns":15000000,"maxNs":33000000}
```

`frames` counts closed intervals — idle-boundary presents are not among them — and the percentiles are nearest
rank over the last 4096 closed intervals, exactly as `FrameTiming`'s own. The two summaries are separate JSON
objects rather than merged into one, because they are computed by independent pure classes: `FrameJournal` knows
nothing about `wp_presentation`, and giving it FrameTiming's knowledge, or the reverse, to save two keystrokes in
a log line would be the coupling the Prime Directive asks not to add.

**The gate.** `frameBudget.maxHangs` on a scenario is the ceiling, and `null` — the default — opts a scenario out
rather than defaulting to a number nobody measured. What it counts includes the **first frame after mount**: the
short scenarios measure two journalled frames and one hang, 50–73 ms of dirty-to-present, because the first
picture a bundle produces genuinely takes that long to reach the screen. That is real latency and is left in the
count, so a `maxHangs` calibrated from a CI run has to have room for it. `scripts/e2e/frame-log.ts` fails closed
on a malformed summary — an unparsable line, or one whose fields are not all non-negative safe integers, reads as
no summary rather than as a summary of zeroes, because zeroes and a negative `hangs` alike would pass
`maxHangs: 0` on a run that measured nothing; the grader's `describeFrameJournal` note prints the journal's
numbers on every run that has one, budget or not, exactly as `FrameTiming`'s note does. `scripts/e2e/frame-log.ts`
holds `parseFrameJournalSummary` and `findFrameHangFailures` pure and tested at the repository's 100% threshold;
`grade.ts` is the file reading around them. `animated-views.json` sets `"maxHangs": 1`, calibrated from what CI
actually measured under cage and lavapipe across two runs of #345's PR: the short scenarios reported the first frame after mount as a hang at 50-73 ms. The 1 is headroom
for exactly that first-frame-after-mount hang; a second hang in a 240-frame run is a regression.

**The trace.** A scenario's `"inputTrace": true` turns the journal's input tag into a gate (#345's e2e half): the
run's frame log must carry at least one journal record naming the input its presented frame answered, which is
the trace from the injector's pointer event to the light it reached. `switch.json` sets it, on the controlled
toggle — the fixture whose press changes no pixel by itself and whose committed reply is exactly the frame that
answers the input; a bundle whose input handlers only log produces no damage at all, and the gate correctly
refuses to pretend a frame answered. The gate fails
closed — a log without the journal's summary is the same failure a missing `FrameTiming` summary is, and a
journal that closed no input-answering frame means the injection never reached light.

**Settling (#42).** `frameBudget.maxJournalledFrames` caps the journalled frames, the ones that painted damage.
`resize-settle.json` sets it to 12. The window sequence is the first configure plus a 10-step drag, 11 configures
that each paint exactly once, and the bundle's first commit is the twelfth. Locally that commit shares the first
configure's frame, giving 11; on CI it painted a frame of its own. Then the window sits for about 500 frames that
must paint nothing. A window that
repaints with nothing to answer, a self-triggering layout or a caret-style loop, fails this by hundreds of frames.
The fixture is `resize-settle.js`: six 6-point paragraphs, wrapped and ellipsised, three of them at half the window.
The unit half is `ResizeTextCostTest`, under *The cache*.

**Round trip (#433).** `resize-round-trip.json` drags the window 800 → 500 → 800 over the core#58294 shape: a
wrapped `flex: 1` Text in a row and a content-sized card around another. Through `onLayout`, the bundle records
four layouts the first time the surface is 800 wide: the row, its text, the card and its text. The run must:

- log that the layout changed during the drag, which proves the fixture is sensitive to width;
- log that every later 800-wide layout equals the recorded one;
- paint at most one frame per configure (`maxJournalledFrames: 14`, 13 configures plus the first commit).

The unit tier is `LayoutWidthRoundTripTest` (#464).

**onLayout under a drag (#435).** `onlayout-drag.json` drags 800 → 500 over three boxes. `half` takes half the
window, `fixed` never changes, and `feedback`'s height is derived from `half`'s reported width and committed from
inside its onLayout handler. That is the feedback case, a layout event that causes another commit. The run must
log `half`'s and `feedback`'s values at each width once. The bundle rejects a second onLayout carrying a frame its
node already reported, and any onLayout from `fixed` after its first. `maxJournalledFrames: 16` bounds the feedback
at two painted frames per configure and proves nothing paints after the drag. The run journals 14. The unit tier is
#472's.

### Screenshots

The driver now compares as well as captures, which is a deliberate departure from the split *Window goldens* makes
between `scripts/window-golden.ts` and `golden.spec.ts`. Two constraints forced it. `pngjs` lives in
`packages/core` and the root workspace had none, so `pngjs` and `@types/pngjs` are now root devDependencies —
there is no way to decode a PNG from a root script without one. And oxlint's `import/no-relative-parent-imports`
forbids a root script reaching into a package, so `compareImagesPerceptually` is **not** importable from
`scripts/e2e`; `scripts/e2e/screenshot.ts` carries its own comparator instead.

That comparator keeps the window goldens' `MAX_CHANNEL_DELTA` of 8 — a lavapipe frame's antialiasing coverage is a
function of the Mesa version, not of the renderer — and replaces their 1%-of-the-frame budget with the absolute
`maxDifferentPixels` the scenario declares. At cage's output size 1% is thousands of pixels, which would let a
whole widget move; 50 is a handful of antialiased edges and nothing else.

Blessing a golden:

1. Add `"screenshot": {"golden": "<name>.png", "maxDifferentPixels": 50}` to the scenario. A golden that does not
   exist yet is a **note, not a failure** — the driver prints the path it would have compared against and the path
   of the picture to bless — so the run that produces the first artifact stays green.
2. Take the picture the note names from that run's `e2e` CI artifact, which is why the upload is `if: always()`:
   `screenshot.png` for a scenario with no `screenshot.crop`, or `screenshot-cropped.png` — already the golden's
   size — for one that has it.
3. Commit it as `packages/core/e2e/goldens/<name>.png` and review the picture in the PR diff, exactly as the
   window goldens are reviewed.

`pressable-click.png` was wired this way and skipped for exactly as long as nobody blessed it — the expectation
was declared, the file did not exist, and the screenshot half of the driver therefore asserted nothing. It is
committed now, at cage's own output size of **1280x720** rather than the 800x600 the window goldens use, taken
from CI run 33779667104's artifact. What made it blessable rather than a flake waiting to happen is that the same
picture came out of two independent runs **byte for byte**: 0 differing pixels between 33779667104 and
33778339030, against a tolerance of 50.

**Cropping a golden to the element under test** (#234) keeps an unrelated change elsewhere on the page from
invalidating one: `screenshot.crop` on a scenario names `{left, top, width, height}` in the captured surface's own
pixels, `cropImage` in `scripts/e2e/screenshot.ts` narrows the capture to that rectangle before `grade.ts` compares
it, and the golden itself is stored **already cropped** to the same rectangle rather than at cage's full output
size. Addressing the rectangle by a node's `testID` instead of naming it in the scenario needs #216's tree dump —
the lookup `InputDispatcher` already does by tag would still have to be exposed to the driver — and is out of
scope here; the scenario spells out the rectangle directly until that exists. `pressable.json` names a crop around
its card, `{"left": 90, "top": 70, "width": 220, "height": 140}`, and `pressable-click.png` is re-blessed at that
220x140 size, cropped from the 1280x720 picture with the same `cropImage` function rather than a second cage run.

When a scenario declares a crop, `grade.ts` writes the cropped picture beside the full capture as
`screenshot-cropped.png` in the same artifact directory, on every run, not only a failing one — the full
`screenshot.png` is untouched, so it still exists for debugging the rest of the page. The blessing note names
whichever file the comparison actually used, so blessing procedure step 2 above already points at the right one:
`screenshot-cropped.png` for a cropped scenario, already at the golden's size, rather than a full-surface capture
someone would otherwise have to crop by hand before committing it.

### Running it

Install the [E2E dependencies](#prerequisites) and [build the harness window and helpers](#third-party-components-in-the-e2e-window-806).
To select one scenario, run `bun run e2e --scenario pressable-click` or `bun run e2e --scenario animated-frames`.

A trailing `--scenario` with no name after it is an argument error rather than "every scenario": running the
whole suite is the most expensive thing a mistyped targeted invocation could do. So is a name no scenario has, which
would otherwise run nothing and read as a pass (#731).

The driver exits **2** if a required binary, compositor or lavapipe is missing. CI treats that as a failure
and uploads `build/e2e` as an artifact.

### The error gate (#233)

RNW calls `verifyNoErrorLogs()` in `afterEach` of every e2e file; ours is `describeTraceFailures` in
`scripts/e2e/scenario.ts`, stacked onto the ordered-substring assertions it already made. A scenario fails by
default when its trace contains a line matching one of `ERROR_TRACE_PATTERNS` — `[js-error]` (an uncaught JS
error's own report from `JsErrorReporter`, fatal or not) and the bracketed component tags `[bundle-runner]`,
`[image]`, `[text]` and `[rnl-window]` that `rnl_window`'s own C++ diagnostics use when they hit a fault. A
scenario opts out with `"allowErrors": true` when it knowingly logs one.

What this narrow definition does **not** catch: a raw `console.error` or `console.warn` call. The trace
`scripts/e2e.ts` captures is stdout and stderr merged into one string with no record of which stream a line came
from. `ConsoleBinding` prints `console.warn` with no prefix, so nothing tells it apart from `console.log`. It prefixes
`console.error` with `[console.error]` (#798), but only the T3 Code fixture grades that tag so far: it fails on any
such line, because React reports an uncaught render error only there. #803 makes every scenario fail on it unless the
scenario opts out. Closing that gap needs the `ListErrors` channel below, which replaces this trace-substring mechanism for
the scenarios that open it; the scenario field survives that change even though its grading source does not. A
scenario that sets `"automation": { "listErrorsMustBeEmpty": true }` is graded on what the runtime reported
rather than on what the trace printed, and one that does not is still graded by the grep.

`packages/core/e2e/throws.json` is the negative control the gate needs proof against: it runs `throws.js`, which
`console.log`s its own readiness line and then throws during bundle evaluation, producing a `[js-error] fatal`
line the gate is expected to catch. Because failing is the correct outcome for this scenario, it sets
`"expectFailure": true` — `resolveExpectedOutcome` inverts the run's failures for exactly this case, so the
scenario itself passes when grading it produces at least one failure, and fails if grading ever produces none.

### The automation channel (#214)

Virtual input covers *events in*; nothing covered *state out*. react-native-windows' answer is an in-app
automation channel, and it is their dominant assertion surface: `DumpVisualTree`, `ListErrors`,
`CreateScreenshot` and `HangForTesting` bound by the app in
`packages/e2e-test-app-fabric/windows/RNTesterApp-Fabric/RNTesterApp-Fabric.cpp`, plus `TestModule.markTestPassed`
for the headless logic tests in `vnext/Desktop.IntegrationTests/RNTesterHeadlessTests.cpp`. Ours is the same five
capabilities, plus the `DumpAccessibilityTree` of the subsection below, and nothing else — under the names in
the table below, where theirs is the only `CreateScreenshot` in this section and the command this platform
answers to is `TakeScreenshot`.

**The protocol.** `rnl_window --automation` binds an `AF_UNIX` `SOCK_STREAM` socket at
`$XDG_RUNTIME_DIR/rnl-automation-<pid>.sock` and prints `[rnl-automation] listening on <path>` to the trace,
which is how the driver — which knows the compositor's process id and not the window's — finds it. One
line-delimited JSON request per line, one response per line, in order:

| Request | Response `result` |
| --- | --- |
| `{"command":"ListErrors"}` | `{"errors":[{"source":"javascript"\|"image"\|"text"\|"rnl-window","message":"…"}]}` |
| `{"command":"DumpVisualTree"}` | `{"roots":[{"tag","componentName","frame","testID","accessibilityLabel","text","children"}]}` |
| `{"command":"DumpAccessibilityTree"}` | `{"nodes":[{"tag","role","name","hint","state","value","labelledBy","children"}]}` |
| `{"command":"TakeScreenshot","path":"…"}` | `{"path":"…"}` |
| `{"command":"HangForTesting","milliseconds":N}` | `{"milliseconds":N}`, after the block |
| `{"command":"MarkTestPassed"}` | `{"passed":true\|false}` |
| `{"command":"DescribeRenderer"}` | `{"rung":"preferred-vulkan"\|…\|"raster","reason":"…"}`; see *The renderer ladder (#368)* |

A success is `{"ok":true,"command":"…","result":{…}}` and a refusal is `{"ok":false,"error":"…"}`. It is not
JSON-RPC: react-native-windows needs the id-and-batching half because its channel is multiplexed over TCP with a
JavaScript client library, and ours is one driver talking to one window over a socket only that pair can see, so
a request is answered by the next line and nothing has to correlate them. The channel is off unless the flag is
passed, so a shipped window never listens.

**Where each half lives.** `packages/core/src/AutomationProtocol.{h,cpp}` is the whole format — the framing
(`AutomationLineBuffer` and its size cap), parsing a request, serialising a response, turning the scene into
JSON — and is pure, so all of it is in the 100% coverage gate.
`packages/core/src/AutomationServer.{h,cpp}` is the socket and nothing else: non-blocking accept, one client at a
time, `MSG_NOSIGNAL` on the write so a driver that timed out and closed cannot take the window down with it. The
dispatch is in `WindowMain.cpp`'s frame loop, because `TakeScreenshot` has to be deferred — the picture only
exists after the next present, so the request is armed on one iteration and answered on a later one. A pending
capture now also forces a draw, so a static scene under a compositor that withholds frame callbacks cannot leave
the request unanswered.

**`ListErrors` is structured, not grepped.** `AutomationErrorLog` is a process-wide mutex-guarded list that the
JavaScript error handler and the native fault sites — `ImagePipeline`, `TextPipeline`, `WindowMain` — write into
through `reportNativeError`, which also prints the `[source] message` line the trace has always carried. A global
because those sites are reached through upstream interfaces carrying no place to hang a per-window object, and
there is exactly one window per process.

**`DumpVisualTree` reports the mounted tree**, which is what `RetainedScene` holds, copied out under the mounting
manager's mutex exactly as a frame is. `SceneNode` gained `testId` and `accessibilityLabel` for it; they are the
only props the scene keeps that paint nothing, and they are there because a tree snapshot has to name a node the
way the bundle named it rather than the way Fabric numbered it. Note that view flattening applies: a subtree
Fabric flattened arrives as siblings with composed frames, which is the tree the platform actually mounted and
therefore the right thing to assert on.

**The scenario side.** A scenario gains an optional block, and having one is what passes `--automation`:

```json
"automation": {
  "listErrorsMustBeEmpty": true,
  "markTestPassed": true,
  "visualTreeSnapshot": "automation-tree.json"
}
```

`visualTreeSnapshot` names a file under the package's `e2e/goldens` — a relative path with no `..` segment,
rejected at parse and checked again for containment after it is resolved, because a scenario file must not be
able to read and report an arbitrary file off the machine. It is compared key-order-independently against the
**children of the surface root** rather than the roots themselves: the surface root's frame is the headless
compositor's output size, a property of the rig rather than of the bundle. The observed tree is always written to
`build/e2e/<scenario>/automation-tree.json` so a mismatch can be diffed and a missing snapshot blessed.
`TakeScreenshot` and `HangForTesting` are exercised on every scenario that opens the channel rather than by flags
of their own: neither asserts anything about the app, they assert that the channel reaches the renderer and that
a wedged JavaScript thread shows up as a timeout instead of as a wrong answer — the driver asks for a 1500 ms
hang with a 300 ms deadline and passes only if that deadline is what ended the request. A refusal
(`{"ok":false,"error":…}`), a malformed line or a dead socket are each an explicit failure with `timedOut: false`;
only an aborted deadline sets the timeout flag, so "no answer" never stands in for a hang.

The socket file is `chmod`ed to `0600` between `bind` and `listen`, so it cannot be reached by another account
in the window before it starts accepting. `XDG_RUNTIME_DIR` is already 0700 and makes that redundant; the `/tmp`
fallback under a permissive umask is where it matters, and setting the mode explicitly is the only thing that
covers it, because a permissive umask is exactly the case the fallback is reached in.

A request is capped at **64 KiB** (`kMaxRequestBytes`), counted across whatever the client has sent that does
not yet end in a newline. A real request is a few dozen bytes, so the cap is only ever reached by something that
is not speaking this protocol — and without it, a client that connects and never sends a newline grows the
window's buffer for as long as it runs. Crossing it drops the whole pending buffer and the client, after sending
one `{"ok":false,…}` line saying so: a driver that reads its answer learns more from a refusal than from a
connection that simply ended.

A response goes out whole. The client socket is nonblocking, so a `DumpVisualTree` of a real tree can exceed the
send buffer and arrive in pieces; `sendResponse` advances past each partial write and waits for writability on a
full buffer, because a line delivered without its terminator is indistinguishable to the driver from no line at
all. Only a real error, or a driver that stops reading for two seconds, counts as a lost driver.

Two scenarios prove it. `automation-channel.json` runs `automation.js`, whose nodes are all absolutely positioned
so the snapshot is size-independent, and which calls `globalThis.__rnlMarkTestPassed()`; it asserts all three
fields plus the two always-on commands. `automation-errors.json` is the negative control for `ListErrors`: it
runs `throws.js` with `"allowErrors": true`, which switches the trace grep off, so the only failure the run can
produce is `ListErrors` reporting the uncaught error — and `"expectFailure": true` inverts it, so the scenario
passes only when the channel actually reported it.

### The accessibility tree as an assertion surface (#216)

react-native-windows' e2e suite is 21 serialised tree snapshots against 6 PNG goldens, and the reason is not that
pictures are expensive: a role, a name, a state or a node that silently stopped being exposed at all changes no
pixel a perceptual threshold would catch. `DumpAccessibilityTree` is the same command for us, and it exists
*before* the AT-SPI bridge (#27) rather than after it, because the surface is what makes the bridge testable.

**What it answers.** `{"nodes":[...]}` — the accessibility projection of the same committed tree
`DumpVisualTree` reports, in reading order, computed by `describeAccessibilityTree` in `AutomationProtocol.cpp`
and therefore inside the 100% coverage gate. It carries no geometry at all, so nothing in it depends on the rig's
output size. `SceneNode` gained a `SceneAccessibility` of upstream's own `AccessibilityProps` fields, unrenamed —
renaming them is exactly what react-native-macos had to reconcile in rn-macos#266.

The projection is not the visual tree with extra fields. Each node is pruned, skipped or exposed:

| Props | Outcome |
| --- | --- |
| `accessibilityElementsHidden`, `importantForAccessibility: "no-hide-descendants"` | **pruned** — the node and its whole subtree are gone; React Native documents the two as the same thing |
| `importantForAccessibility: "no"` | **skipped** — the node goes, its exposed descendants take its place in reading order |
| not `accessible`, no label, resolving to no role | **skipped** — a plain box is not an element |
| `accessible`, `importantForAccessibility: "yes"`, a label, or any role | **exposed** |

An exposed node is `{"tag","role"}` plus `name`, `hint`, `state`, `value`, `labelledBy` and `children` when they
carry something. `role` is `accessibilityRole` as authored, else upstream's own `toString` of the ARIA `role`
prop, else `"text"` for a `<Paragraph>` that laid out any text, else `"none"`; `name` is `accessibilityLabel`
falling back to that same paragraph text — which is rn-macos#428, a labelled image being present rather than
absent. `state` reports only the members that are set, with `checked` as `"unchecked"`/`"checked"`/`"mixed"`.
`labelledBy` resolves each `nativeID` in `accessibilityLabelledBy` to the tag carrying it, in tag order so a
reused `nativeID` resolves the same way on every run, and drops the names nothing carries: a raw name that
resolves to nothing is not a relation and would not be diffable. The full `accessibilityRole` enumeration against
AT-SPI's own roles is #61's, and it is graded against this surface.

**The scenario side.** `"automation": {"accessibilityTreeSnapshot": "<name>.json"}` names a file under the
package's `e2e/snapshots`, which is a directory of its own next to `e2e/goldens`: a picture is blessed by copying
bytes no reviewer can read, and a tree snapshot is read in the pull request diff like code. Both comparisons now
go through one `compareSnapshot`, which writes the observed tree to `build/e2e/<scenario>/accessibility-tree.json`
— already the exact bytes the snapshot has to become, so blessing is a copy — and reports a mismatch by the path
to it: `the tree[0].children[1].role: "button" where the snapshot has "none"` is a finding, and two hundred lines
of JSON is a chore.

`accessibility-tree.json` proves it in CI. Its fixture has one node per rule above, and every node carries a
`testID` or a `nativeID` for a reason worth knowing: neither `accessibilityRole` nor a label nor a value forms a
view, so Fabric flattens a node carrying only those away before the mounting layer ever sees it. The mounted tree
is also shallower than the fixture, because only a node that forms a *stacking context* — `accessible` and
`importantForAccessibility` do, a background colour and a `testID` do not — keeps its children under it.

### Accessibility state and value updates (#264)

#61 mapped `accessibilityState`/`accessibilityValue` onto the projection at mount. The upstream bugs #264 is
filed against — core#56296, core#45300, core#45096 — are all about the *update*: a prop change has to reach a
screen reader as `object:state-changed:<state>` or `object:property-change:accessible-value` on the bus, with
the node's identity unchanged, or a toggle never announces. The AT-SPI bridge that would put an event on the bus
is #27's and does not exist yet, so this is graded on two things that exist before it and that the bridge will
sit on top of: the projection reflecting the new state on the same tag, and a channel command exposing which
tags changed.

**The projection already proves the first half.** `RetainedScene::updateNode` overwrites `SceneNode::accessibility`
from the `Update` mutation's `ShadowView` in place — same map key, same tag — exactly as it overwrites every
other paint prop; nothing about accessibility state is special-cased. `describeAccessibilityTree` run before and
after an `Update` shows the old and new state on the identical `"tag"`, with no `Remove`/`Insert` in between,
because Fabric only emits `Remove`/`Insert`/`Delete`/`Create` around a node when its position or identity
actually changes.

**`LinuxMountingManager` records the second half.** Its `executeMount`'s `Update` case now diffs the mutation's
old and new `AccessibilityState`/`AccessibilityValue` — both carry `operator==` upstream — before calling
`RetainedScene::updateNode`, which is when the old value is still there to compare against. A real difference in
either half appends one `AccessibilityChange{tag, stateChanged, valueChanged}` to a per-surface queue;
`takeAccessibilityChanges` drains it, the same exchange-and-clear contract `takeCommands` has. A `Create`, a
`Delete`, or an `Update` that only touches layout or paint records nothing — the table `LinuxMountingManagerAccessibilityChangesTest.cpp`
holds is changed-state, changed-value, changed-both, unchanged, no-`ViewProps`, unknown-tag, and a
`Delete`-then-`Create` remount proven *not* to be mistaken for a same-node update.

**`ListAccessibilityChanges` is the channel side.** `{"changes":[{"tag","testID","state","value"}]}`, computed by
`describeAccessibilityChanges` in `AutomationProtocol.cpp` and so inside the 100% coverage gate: `testID` is
resolved off the current scene the same way `DumpVisualTree` names a node, and `state`/`value` are each omitted
when that half did not change, matching `describeAccessibilityState`'s carries-something convention rather than
writing `false` out. Drained per call, like `ListErrors`' log is read but never like it is cleared elsewhere —
nothing but this command consumes the queue.

**The scenario side.** `"automation": {"accessibilityChanges": [{"testID": "toggle", "state": true}]}` names the
changes a scenario expects to have accumulated by the time the channel is asked, matched against
`ListAccessibilityChanges`' answer by `testID` rather than by tag, because a bundle author writes the former and
Fabric numbers the latter. `packages/core/test-bundles`' fixture for this mounts a switch and flips its
`accessibilityState.checked` off a `setTimeout`, which is what turns the mount's own `Create` into the `Update`
the channel counts — grading happens after the timer has had time to fire.

### What is still outstanding

- **A structured event trace.** Today the trace is the fixture's `console.log` output, which means a scenario can
  only assert on what its bundle happens to print. A `--trace` flag on `rnl_window` emitting typed lines is what
  would let a scenario assert on events no fixture was written to report.
- **Deterministic capture.** The window captures at a fixed frame number, so a scenario sizes `frames` to cover
  its own injection. Capturing on demand — a signal, or a step in the script — would remove the budget entirely.
- **One comparator, not two.** `scripts/e2e/screenshot.ts` and `packages/core/goldens/perceptual-diff.ts` now
  carry the same per-channel tolerance for the same reason, because oxlint forbids the root script importing the
  package one. Moving the shared half into a package both can depend on is the fix, and it is not worth a package
  for one function yet.
- **The 8.33 ms budget.** `animated-views-120hz.json` gates the renderer staying inside a 120 Hz headless output's
  8 ms frame timer, but that rig's output frames are 8 ms plus a composite, so the gospel's own number needs real
  hardware and a place to record the result over time; neither exists yet.

## Unit tests and coverage

The `test`, `asan-tests` and `tsan-tests` presets configure [GoogleTest](../packages/core/tests/CMakeLists.txt)
without Hermes or Skia. They need vendored React Native and the [test prerequisites](#prerequisites).
The `test` preset builds `rnl_core_tests` and the separate allocation-cost binary. Use Clang for LLVM coverage.

**This tier cannot see text size (#457).** Without Skia there is no `TextPipeline.cpp`, so the `TextLayoutManager`
linked here is upstream's `platform/cxx` stub, which measures every paragraph to its layout constraints' minimum —
0x0 unconstrained — whatever its text. A contract that depends on a paragraph's intrinsic size belongs to the golden
or e2e tiers; `TextLayoutManagerStubTest` asserts the stub's answer so the day this tier measures text for real is a
failing test rather than a surprise. Two suites work around it knowingly: `LayoutWidthRoundTripTest` drives a Yoga
measure function of its own in place of a `Paragraph`, and `NestedTextFragmentTest` asserts on the attributed string
a `Paragraph` builds, never on its size.

`scripts/cpp-coverage.ts` is the gate: it runs `rnl_core_tests` with `LLVM_PROFILE_FILE` pointed at
`build/test/coverage`, merges the raw profile with `llvm-profdata merge -sparse`, exports it as lcov with
`llvm-cov export --format=lcov`, and grades line and branch coverage per file against `scopedSourcePaths` in [the coverage script](../scripts/cpp-coverage.ts).
Every file in that list must reach 100% for both measures.

`InputDispatcher.cpp`, `WaylandSeat.cpp`, `TextInputClient.cpp` and `TextInputController.cpp` are the input
sources deliberately left outside that scope, and the split between them and `InputPipeline.cpp`,
`FocusModel.cpp`, `TextInputV3State.cpp` and `EditorModel.cpp` is
what makes the scope honest rather than convenient: everything that
can be arithmetically wrong — motion coalescing, the queue bound, the buttons bitmask, the press-to-click state
machine, offset points, modifier flags, the key-name and key-code tables, the key-sequence notation, the
traversal order and its wraps,
the `done` batching, ordering and serial rules of `zwp_text_input_v3`, and the whole of the text buffer, its
selection, its composition range and its `mostRecentEventCount` reconciliation — lives in those four where the
gate sees it. What is left in
`InputDispatcher.cpp` is a scene hit test, a shadow-tree lookup by tag and a switch over five emitter calls — the
geometry it used to own now lives in `RetainedScene::findNodeAtPoint`, which the gate does see — what is
left in `WaylandSeat.cpp` is protocol plumbing that needs a compositor, what is left in `TextInputClient.cpp`
is requests and listeners that need one too, and what is left in `TextInputController.cpp` is a shadow-node
lookup, a state write and four emitter calls. `--inject-pointer`, `--focus-tab`, `--ime-debug` and `--type` are
the tests for those four.

`ImageContent.cpp` is inside it, and the split between it and `ImagePipeline.cpp` is what makes the image scope
honest: everything that can be arithmetically wrong — base64 decoding, source-scheme resolution, the five
`resizeMode` placements, the LRU order and the byte-bounded eviction — lives in `ImageContent.cpp` where the gate
sees it, and what is left in `ImagePipeline.cpp` and `ImageManager.cpp` is a Skia codec call, a worker thread and
upstream's request type. Those two are also outside the `test` configure entirely, because the ImageManager swap
is conditional on Skia; the image golden is what tests them. The scene half of images is inside the gate:
extraction from `ImageState`, the `resizeMode` mapping, the opacity fold into the tint and the decode-completion
damage all live in `RetainedScene.cpp` and `LinuxMountingManager.cpp` and are covered by `RetainedSceneImageTest`.

`ScrollPhysics.cpp` is inside it and `ScrollController.cpp` is outside it, and that split is the same one again:
the deceleration integral, the wheel ease, the clamp, the stop threshold and the drag velocity are pure
arithmetic over doubles with no React types in them at all, and what is left in the controller is a `UIManager`
hit test, an ancestor walk, a state update and three emitter calls — none of which exists without a committed
shadow tree. `--scroll-to` is the test for that half. The scene half of scrolling is inside the gate: the
`contentOffset` read off `ScrollViewState`, the translation of the children, the unconditional clip and the damage
all live in `RetainedScene.cpp` and are covered by `RetainedSceneScrollTest`.

`TextPipeline.cpp` and `TextLayoutManager.cpp` are outside that scope for the same reason, and one stronger one:
they are the only two sources that are not even compiled in the `test` configure, because the stub swap is
conditional on Skia. Their correctness is visible as layout — a wrong measurement moves every line in the picture
— so the text golden is what tests them, and `packages/core/tests` never links Skia. The scene half of text is
inside the gate: extraction from `ParagraphState`, the opacity fold into fragment colours, the visibility rule and
the damage all live in `RetainedScene.cpp` and are covered by `RetainedSceneTextTest`.

`ScenePainter.cpp` is deliberately **not** in that scope. It could be: a `SkSurfaces::Raster` surface needs no GPU,
no Vulkan driver and no compositor, exactly as `hello_react --golden` proves. The cost is what rules it out — the
`unit` CI job today needs neither Hermes nor Skia and so skips both the vendored 93 MB Skia archive and the
freetype/fontconfig prerequisites, and linking `libskia.a` into `rnl_core_tests` would put all of that back into
the one job that is currently cheap. The answer instead is the split described in *View props fidelity*: every
number that could be wrong is computed in `RetainedScene.cpp`, where the gate does see it, and what is left in the
painter is Skia geometry that a golden image is a better test of than an assertion on a pixel would be. If the
painter ever grows logic that is not a draw call, that logic belongs in the scene, not in a new coverage entry.

Damage tracking tests that rule rather than breaking it. Every rectangle is computed in `RetainedScene.cpp` — the
transform mapping, the clip intersection, the subtree union, the merge policy — and what `clipToDamage` adds in the
painter is `SkRect::roundOut` plus a one-pixel outset, which is Skia's own pixel-coverage rule and cannot be
expressed in a Skia-free translation unit. The proof it is right is `--damage-golden`, which fails on a single
differing pixel; that is a stronger statement about pixel rounding than a line-coverage percentage would be.

The gate honors `// COV_EXCL: <reason>` markers per AGENTS.md — a marked line is dropped from both
the line and the branch count, and a marker with no reason after the colon fails the script outright. `LLVM_COV`
and `LLVM_PROFDATA` name the binaries to run and default to unversioned `llvm-cov`/`llvm-profdata`, which is what a
recent Arch `llvm` package puts on `PATH`; Ubuntu's `llvm-18` package installs only the versioned
`llvm-cov-18`/`llvm-profdata-18`, so CI sets both env vars.

```bash
cmake --preset test
cmake --build --preset test
ctest --preset test
node scripts/cpp-coverage.ts
```

or, from the root, the single script that chains all four steps:

```bash
bun run test:native
```

`ctest --preset test` and `scripts/cpp-coverage.ts` both run every `TEST` in `rnl_core_tests`: the former for
per-test pass/fail reporting through CTest, the latter to produce the coverage-instrumented run the gate grades.
Both runs are deterministic and side-effect-free, so running the suite twice costs time, not correctness.

`AllocationCostTest.cpp` is not one of them: it replaces the process's global `operator new`/`delete`
(`AllocationProbe.h`) to count allocations, and that replacement collides with `libclang_rt.{asan,tsan}_cxx`'s own
allocator interposition at link time (#407). It is its own binary, `rnl_core_allocation_cost_tests`, built from
the same `RNL_CORE_SCENE_SOURCES` list `rnl_core_tests` compiles, and `packages/core/tests/CMakeLists.txt` does
not configure it at all when `CMAKE_CXX_FLAGS` carries `-fsanitize` — the `test` preset builds it alongside
`rnl_core_tests`, and the sanitizer presets below do not build it, full stop, rather than filtering it out of a
`ctest` run that would fail to link. The sources it measures — `LinuxAnimationChoreographer.cpp`,
`LinuxMountingManager.cpp`, `RetainedScene.cpp` — are still compiled into `rnl_core_tests` itself, so they are
still exercised, just not for their allocation counts, under `asan` and `tsan`.

`asan-tests` and `tsan-tests` are two more configure, build and test presets: each inherits the sanitizer flags
of `asan` or `tsan` and adds `RNL_BUILD_TESTS=ON`, in its own build directory (`build/asan-tests`,
`build/tsan-tests`) so it does not collide with the Hermes-linked configure the `asan`/`tsan` presets already
run in CI. The `native (asan)` and `native (tsan)` matrix entries configure, build and `ctest` both: the ordinary
sanitizer preset for `hello_react` and `rnl_core_hermes_tests`, and the matching `-tests` preset for
`rnl_core_tests`. That is what makes Engineering Rule 6's "covered by a TSan-clean test" claim about
`RetainedScene` and `LinuxMountingManager` — 1,700-odd cases — checked by CI rather than by whichever agent ran
it locally last.

```bash
cmake --preset asan-tests
cmake --build --preset asan-tests
ctest --preset asan-tests
```

or `tsan-tests` for the ThreadSanitizer build. Both presets carry the same 300-second per-test `execution.timeout`
as `asan`, `tsan` and `dev`.

**Keymaps and touch in the unit tier (#487, #168).** `rnl_core_tests` links `libxkbcommon`, `libwayland-client`
and `libwayland-server`. The touch fixture runs both endpoints over a socket pair without a desktop session.
`KeymapLayoutTest` compiles a US and a French AZERTY keymap and presses evdev `KEY_Q` under each: `key` is `"q"`
and `"a"`, `code` is `"KeyQ"` both times, as a browser reports it. The case needs a real `xkb_state` but no
compositor, so it lives here rather than in the window job; the unit, native and window jobs install
`libxkbcommon-dev`, whose runtime brings the xkeyboard-config data the keymaps compile from.

### Upstream itests through Fantom (#210, #423)

`node packages/test-harness/scripts/fantom.ts` runs upstream React Native's own `*-itest.js` files, unmodified, the
way upstream does: through Fantom's in-runtime `describe`/`it`/`expect` (`private/react-native-fantom/runtime`, a
sparse clone of the vendored tag in `build/fantom-source`), bundled by Metro for `linux` with the itest taken from
the vendored tree and everything else from the one installed `react-native`, and run in `hello_react --fantom`.
Results come back through `NativeFantomCxx.reportTestSuiteResultsJSON`, in a small module in
`TurboModuleRegistry.cpp`; upstream's `NativeCPUTime` is registered beside it. `packages/core/fantom-expectations.json`
is the corpus: every suite it names runs, every failure it lists names the issue that owns it, and a new failure, a
listed failure that passes, or a listed one that goes unreported fails the run. The first batch is #423's: 17 suites,
270 passing assertions. #115 added `ReactNativeElement-itest.js`; its two TextInput cases are listed under #577.

#421 added the layer where this platform's hit-test result becomes a DOM event, which is the only statement of what
the Wayland input path must produce. It consists of `renderer/core`'s `EventDispatching`, `EventTargetDispatching`
and `ResponderEventTarget`, and of `dom/events`' `Event`, `EventTarget`, `EventHandlerAttributes` and `CustomEvent`.
All 52 `dom/events` cases pass. Seven of `EventDispatching`'s 11 cases pass. The other four assert React's event
priority under the suite's `@fantom_flags fixMappingOfEventPrioritiesBetweenFabricAndReact:true`. The runner does
not apply pragmas yet, so those four are listed under #424; with the flag on, all 11 pass.
`EventTargetDispatching` and `ResponderEventTarget` are `describe.skip` whenever `isOSS` is set, because the OSS React
renderer has not been synced with what they test. Their 68 cases report pending here, exactly as in upstream's own
OSS run, and they start running on the React Native bump that drops the skip.

`Fantom.NativeEventCategory` is a Flow `enum`, so the harness's `.babelrc` names `babel-plugin-transform-flow-enums`
ahead of the preset, as upstream's root and RNTester `.babelrc` files do. Inside `@react-native/babel-preset` the Flow
type stripper visits the declaration first and deletes an `export enum` outright, which leaves the export undefined.

The run takes its binary from `build/$RNL_PRESET/bin/hello_react`, `dev` by default. `RNL_PRESET=asan` or
`RNL_PRESET=tsan` runs the corpus against a sanitizer build, as upstream's `FANTOM_ENABLE_ASAN` and
`FANTOM_ENABLE_TSAN` do; both passed the first batch's 17 suites locally. A sanitizer report on the binary's standard error fails
the suite it came from, even after the suite has reported, because LeakSanitizer reports only at exit. CI runs
the corpus in its dev entry only. EventTimingAPI-itest's "durationThreshold option works when used with `type`"
asserts that a click with no added delay finishes in under 50 ms of wall clock, and both sanitizer builds exceed
that on CI's runners.

`--fantom` is `--fabric` with upstream's tester threading. `ReactHost` is built over a `StubMessageQueue` instead of
a JavaScript thread of its own. That is a queue with no thread, flushed by the thread that owns the host, so the
runtime runs on the main thread, and `NativeFantomCxx.flushMessageQueue` is that flush, run re-entrantly from
inside the JavaScript call. `Fantom.runTask` and the work loop stand on it, as they do upstream. Every other host
keeps its real JavaScript thread; the queue is a constructor argument nothing else passes.

The bundle only registers the suite. `hello_react` calls `$$RunTests$$` once the bundle has evaluated, directly on
the runtime, as upstream's tester does. A suite run from inside a scheduler task, the bundle's own evaluation
included, never sees a fired timer's callback or a PerformanceObserver notification: each becomes a scheduler task
of its own, and the work loop's flush runs it in a nested event loop under the task the suite is still in.

Fantom's timer mock (`setTimerMockEnabled`, `advanceTimers`, `runAllTimers`, `getPendingTimerCount`) is a mode of
`HostTimerRegistry` with upstream `FantomTimerRegistry`'s semantics. While it is on, a new timer waits on a virtual
clock and fires only when advanced: earliest due first, then the one created first, a recurring one re-armed each
time. The mock's timers never count as pending work, so a mock left installed cannot hold a run open.
`forceHighResTimeStamp` pins `HighResTimeStamp::now()` process-wide through upstream's own debug-build hook, and an
optimised build throws upstream's message for it.

`Fantom.createRoot`'s surfaces are `FabricHost::startAdditionalSurface` and `stopAdditionalSurface`, upstream's own
`SurfaceManager` on the host's scheduler. Ids start at 11 and step by 10, as in upstream's tester, clear of the host's
own surface 1. Each surface's root goes into the retained scene, so its tree mounts there; nothing paints it.
The viewport offset `createRoot` is given goes into the surface's layout context, as upstream's tester applies it.
`root.getRenderedOutput()` is `getRenderedOutput`: the surface's current shadow tree, flattened into a
`StubViewTree` by upstream's `buildStubViewTreeWithoutUsingDifferentiator`, rendered by `FantomRenderOutput.cpp`,
a port of the tester's `RenderOutput`.
`NativeIntersectionObserver` and `NativeMutationObserver` are registered whatever the feature flags say, as upstream's
C++ host (`ReactCxxTurboModuleProvider`) registers them. `Fantom.dispatchNativeEvent` is `enqueueNativeEvent`, which
dispatches on the node's own event emitter, and `flushEventQueue`, which induces the host's event beat. An event
whose handler updates React state is reported once that update mounts, through the mount reporting above.

### The Hermes-linked binary (#228)

`rnl_core_tests` is Hermes-free by construction, so the upstream suites that construct a real
`facebook::jsi::Runtime` cannot be in it. `packages/core/tests/hermes` is the second binary,
`rnl_core_hermes_tests`, and it lives in the default configure — the one that has Hermes — instead. It exists
in the `dev`, `asan` and `tsan` presets, which share that configure, so the three `native` matrix entries build
it and run it through `ctest --preset "$RNL_PRESET"`, and the sanitizer entries are what put upstream's own JSI
and runtime suites under ASan+UBSan and TSan. There is no coverage gate on it: every source in it but one is
upstream's, and grading upstream's line coverage would measure upstream, not us.

```bash
cmake --preset dev
cmake --build build/dev --target rnl_core_hermes_tests
ctest --preset dev
```

**The module type surface (#85).** rn-tester's `NativeCxxModuleExample` is upstream's C++ TurboModule over the
whole module type surface: int, string and memberless enums, unions, nested and recursive objects, maps, sets,
ArrayBuffers, host objects, callbacks, subscriptions, promises, event emitters and device events. Its spec,
implementation and GoogleTest suite are outside the sparse checkout, so `tests/hermes/CMakeLists.txt` downloads
the four files at the vendored tag, pinned by SHA-256; a React Native bump fails at configure until the hashes are
re-read. `scripts/codegen-spec.ts` turns the spec into `AppSpecsJSI.h` at build time, so the generated
bindings always come from the pinned `@react-native/codegen`. Upstream's suite calls the C++ methods directly;
`CxxModuleTypeSurfaceTest` calls every method from JavaScript, so each type crosses JSI in both directions under
ASan and TSan. It leaves out two ArrayBuffer methods that settle on a detached thread, which
`TestCallInvoker`'s unsynchronised queue cannot host, and three that `react_native_assert`, which aborts by design.

The `dev`, `asan` and `tsan` test presets set `execution.timeout` to 300 seconds, which is a diagnosis tool
rather than a budget: every case in either binary finishes in under two seconds in every configure, so a test
that reaches five minutes has hung, and the point of the timeout is that `ctest` then names it and fails in five
minutes instead of the job dying at its two-hour limit with nothing to read. #384 is why the number is there.

GoogleTest reaches that configure by not being a subdirectory of it. Hermes' bundled llvh owns the `gtest` and
`gtest_main` target names (hazard 3 below), and llvh's copy is not a substitute for the pinned one either: it
predates `MOCK_METHOD`'s variadic form and `INSTANTIATE_TEST_SUITE_P`, which `ReactInstanceTest` and
`RuntimeSchedulerTest` respectively use, so linking it would mean editing the upstream files, which is the one
thing these suites exist to avoid. The same pinned googletest commit `rnl_core_tests` fetches is therefore
fetched again with `SOURCE_SUBDIR` naming a directory googletest does not have — CMake's documented way to
populate a tree without calling `add_subdirectory()` on it — and `gtest-all.cc` and `gmock-all.cc` are compiled
into `rnl_hermes_googletest`, a target name nothing else owns. gmock is built here and not in `rnl_core_tests`
because `ReactInstanceTest` and `RuntimeExecutorShutdownTest` are the first suites that need it.

The one source of ours in the binary is `HermesRuntimeFactory.cpp`: it defines the
`facebook::jsi::runtimeGenerators()` that `jsi/jsi/test/testlib.h` declares and does not define, returning one
factory that makes a Hermes runtime. That is the same shape as react-native-windows'
`vnext/ReactCommon.UnitTests/JsiRuntimeGenerators.cpp`, the only other place upstream's JSI conformance suite
has been run against Hermes outside Meta. Everything else compiles unmodified from its upstream path — link,
don't copy — so a version bump re-runs it at the new SHA:

| File, under `ReactCommon/` | Cases |
| --- | --- |
| `jsi/jsi/test/testlib.cpp` | 50 |
| `react/bridging/tests/{Bridging,Class}Test.cpp` | 32 |
| `react/renderer/core/tests/{EventQueueProcessor,EventTarget,RawProps,RawValue}Test*.cpp` | 24 |
| `react/renderer/runtimescheduler/tests/RuntimeSchedulerTest.cpp` | 68 |
| `react/renderer/scheduler/tests/SchedulerDelegateInvalidationTest.cpp` | 7 |
| `react/runtime/tests/cxx/{ReactInstance,RuntimeExecutorShutdown}Test.cpp` | 30 |

211 cases are in the sources, all of section B's E2 list, and no upstream file is left out of the source list.
Three qualifications on what that number means when the suite runs. The `TEST_FILTER` in
`packages/core/tests/hermes/CMakeLists.txt` keeps five cases out of every configure (the two parameterised
scheduler cases count twice each), so `dev` and `asan` discover 206. One case reports itself skipped at runtime:
`ReactInstanceTest.testRegistersRuntimeSchedulerAsEventLoopControl` is guarded by a feature flag upstream ships
off, so `ctest` counts it as not run rather than as passed, and 205 execute. And the TSan configure keeps two
more cases out, so it discovers 204 and executes 203.

The five are vendored failures, none reachable from anything this platform calls, and per AGENTS.md a filter
naming a case is not a suppression file; there is none in this repository.

- `UseModernRuntimeScheduler/RuntimeSchedulerTest.immediateTaskYieldsToSynchronousAccess` and its sibling
  `normalTaskYieldsToSynchronousAccess` (#395) — each starts a real thread that requests synchronous access and
  lines it up with the scheduler's yield check by sleeping, so on a loaded runner whichever side wins decides
  what the stub queue holds at the assertion; the first surfaced on the run that added the #393 filter and the
  second on #401, each after passing every other run that day.

- `BridgingTest.highResTimeStampTest` (#393) — round-trips `HighResTimeStamp::now()` through `toJs`, a double of
  milliseconds, and back through `fromDOMHighResTimeStamp`, which converts with `static_cast<int64_t>(units * 1e6)`
  and therefore truncates. Whenever `(ns / 1e6) * 1e6` lands a hair below the integer it started from, the last
  nanosecond is lost: the run that surfaced it had a 268 s uptime, and about one timestamp in five fails at that
  magnitude. A `std::llround` upstream would fix it; until then the case is a coin toss on every preset.

- `Runtimes/JSITest.SetRuntimeData` (#383) — a lock-order inversion, `M0 => M1 => M0`, between the
  process-global JSI runtime-data mutex in `ReactCommon/jsi/jsi/jsi.cpp`, which `Runtime::setRuntimeDataImpl`
  holds across a JS property store, and Hermes' HadesGC mutex, which `HadesGC::finalizeAll` holds while
  finalizing the host object that store installed.
- `Runtimes/JSITest.JSErrorStackOverflowHandling` (#384) — the case recurses through a host function that
  re-enters JS, so the native stack grows with the JS one. Under TSan the frames are large enough that the real
  stack blows before Hermes' native-stack guard fires; the process wedges on ThreadSanitizer's own
  `stack-overflow` DEADLYSIGNAL instead of exiting, and hangs until the timeout rather than failing.

Two arrangements the file lists do not show. `BridgingTest.h` includes `<ReactCommon/TestCallInvoker.h>`, a
fixture upstream keeps in `callinvoker/ReactCommon/tests/`, which no include root can spell that way; a
configure-time symlink in the build tree gives the directory the name the header expects, so the header stays
unedited and follows upstream on a bump. And the binary links `rnl_react_core` rather than
`RNL_REACT_COMMON_TARGETS` alone, because the TextLayoutManager and ImageManager swaps put our
`TextPipeline.cpp` and `ImagePipeline.cpp` inside two of those upstream object libraries and the rest of what
they call lives in `rnl_react_core`.

`ctest`, not the binary, is the gate, and for one suite that is load-bearing:
`SchedulerDelegateInvalidationTest.Sanity_LambdaRunsOnNextTickWhenDelegateAlive` overrides a feature flag, so it
throws `Feature flags were accessed before being overridden` in a single-process run of the whole binary once an
earlier suite has read that flag, and passes in the one-process-per-case run `gtest_discover_tests` registers.
That is the same upstream limitation the `react/featureflags` exclusion names above, and running the binary
directly is a debugging convenience rather than a supported invocation.

### The Fantom-style headless runner (#210)

`FantomTester` is upstream's Fantom tester (`private/react-native-fantom/tester`) reduced to what this platform
already has: a real Hermes runtime, bridgeless, a real Fabric surface, and no window. It is compiled into
`rnl_core_hermes_tests` — the only binary in the build that both links Hermes and is not a window — so a
GoogleTest case can boot a bundle, commit a tree, and assert on the tree, in a plain container with no
compositor, no GPU and no golden image. Every other layer this repository has for renderer behaviour needs the
headless Wayland rig; this one needs a shell.

The tester is `ReactHost` plus `FabricHost` at a caller-chosen surface size, which is exactly what
`BundleRunner` starts for a headless run, and nothing else. What it adds over `BundleRunner` is the shape of
upstream's `Fantom.runTask`: a task is a script evaluated in the one runtime the tester owns, and tasks compose,
so a case can commit, assert, mutate and assert again rather than running a bundle to completion and reading
the corpse. `runTask` returns once the script, the event beat it induced and every timer either armed have run,
which is what makes the assertion after it read a settled tree without a sleep.

`renderMountTree` (`packages/core/src/MountTreeText.cpp`) is our `RenderOutput`: the committed scene as one
deterministic string, one element per mounted node, named `rn-` plus the lower-cased component name and
carrying the frame Yoga computed for it.

```text
<rn-rootview layoutMetrics-frame="{x:0,y:0,width:400,height:300}">
  <rn-view layoutMetrics-frame="{x:20,y:20,width:360,height:260}" testID="panel">
    <rn-scrollview layoutMetrics-frame="{x:10,y:140,width:120,height:100}" testID="scroll">
      <rn-view layoutMetrics-frame="{x:0,y:0,width:120,height:400}" testID="content" />
    </rn-scrollview>
  </rn-view>
</rn-rootview>
```

It is a golden with no pixels: a failure names the node and the number that moved instead of a rectangle of
changed pixels, and there is no rasterizer, no font and no tolerance in the loop. It is a pure function over
`SceneNodes`, so it lives in `rnl_core_tests` under the coverage gate as well, where its own suite asserts the
formatting rules the mount tests then rely on.

`FantomTesterTest` mounts one node per M1 component — `View`, `Text` as the `Paragraph` its `RawText` flattens
into, `Image`, `ScrollView`, `TextInput`, and the `View` a `Pressable` is at the mounting layer — and asserts
the whole tree inline. The panel carries `collapsable: false`, because a `View` with only a `testID` forms a
view but not a stacking context and Fabric hoists such a node's children to the nearest ancestor that is one;
that is upstream's view flattening, and the prop is how React Native itself opts out of it.

Two constraints the code states rather than works around. Frames in the fixtures are authored absolutely, so
what the tree proves is the mount rather than the measurement of a font the container may not have. And the
tester holds the platform's feature-flag overrides in an RAII member rather than resetting them in its
destructor: `ReactHost`'s constructor installs them and upstream throws on a second `override` in a process, so
without the reset a binary could hold one tester for its whole life — and a `FabricHost` that throws while it is
being constructed never runs the destructor, which is why the reset is a member's rather than a line's.

The ASan and TSan switches upstream spells `FANTOM_ENABLE_ASAN` and `FANTOM_ENABLE_TSAN` are the `asan` and
`tsan` presets here, which sanitize the whole build including this binary; there is no per-target switch and no
reason for one.

Upstream's `*-itest.js` corpus does not run against this tester; it runs in `hello_react --fantom`, under
*Upstream itests through Fantom*.

## Seeded interleaving (#346)

TSan finds data races and every other suite here asserts one interleaving. Neither finds a *logical* race — a
promise resolved between a commit and a mount, an animation frame arriving between a scroll event and its
settle. `packages/core/src/SeededTestScheduler.{h,cpp}` makes the interleaving an input instead of an accident,
copying the four decisions `crates/scheduler/src/test_scheduler.rs` in `zed-industries/zed` made
(`docs/research/gpui-zed-2026-09-06.md`, section E20):

- **The ready order is seeded.** `run` takes its next task from the ready queue by seeded choice rather than by
  queue position, so one seed is one reproducible interleaving and a hundred seeds are a hundred of them.
- **The virtual clock jumps.** `scheduleAfter` never sleeps: with nothing ready, `run` moves `now()` to the
  earliest deadline and releases every timer due at it. A test with a five-second timer costs no wall clock, and
  real time is unreachable by construction rather than by discipline.
- **Timeouts are counted in ticks.** `scheduleAfterSeededTicks(maximumTicks, task)` resolves after a seeded
  number of executed tasks and returns that number, so a timeout-versus-completion race is decided by the seed
  instead of by how loaded the machine is.
- **Parking is forbidden.** `beginWait("promise-resolution")` declares work the run may not finish without. A
  wait nothing completes is not a hang here: `run` drains and returns
  `forbidden parking: seed 9 drained after 1 ticks with unfinished waits: promise-resolution`, naming the seed
  and every wait, which is the report a `PENDING_TRACES` backtrace exists to approximate.

The scheduler is single-threaded by construction — task bodies run on the thread that constructed it — which is
what makes an interleaving a property of the seed rather than of the operating system's scheduler. Code under
test keeps its own threads; the scheduler orders the calls made into it.

`runSeededIterations(testFilter, body)` is the loop around it. The starting seed is `SEED` and the count is
`ITERATIONS`, both read from the environment and both falling back to a default (0 and 100) when unset or
unparsable. It stops at the first seed for which `body` returns false and hands back that seed with the line
that replays it:

```text
failing seed: 1003 — replay with: SEED=1003 ITERATIONS=1 ctest --preset test -R SeededTestSchedulerTest
```

so a hundred-seed failure names the one interleaving to debug instead of the hundred that were tried. The
replay line is asserted by `SeededTestSchedulerTest.AFailingIterationReportsItsSeedAndTheCommandThatReplaysIt`
rather than eyeballed, because a wrong replay instruction is worse than none.

`SeededTestScheduler.cpp` is compiled only into `rnl_core_tests`, never into `rnl_react_core`; it sits in
`src/` and in the `scripts/cpp-coverage.ts` scope list because the executor deciding what a hundred other tests
prove has to meet the same 100% line-and-branch gate they do.

`packages/core/tests/SeededInterleavingTest.cpp` is the first consumer: #212's timer-seam contract — a deleted
timer never fires and `HostTimerRegistry` always reaches idle — re-run over a hundred seeded orders of its own
operations instead of the single hand-written order `ThreadingConformanceTest.cpp` asserts. The seed decides
which timers recur, how long each delay is, and the order the creations and the cancellations are issued in.

**TSan.** Both suites are TSan-clean, but not through `ctest --preset tsan`: `AllocationCostTest.cpp` defines
the global `operator new`/`operator delete` that `AllocationProbe.h` counts with, and those collide with
`libclang_rt.tsan_cxx`'s own definitions at link time, so the whole test binary does not link under the `tsan`
preset on any platform. Until that suite is separated into its own target, the sanitizer run for these tests is
the same link with that one object dropped:

```bash
cmake --preset tsan -DRNL_BUILD_TESTS=ON
cmake --build build/tsan --target rnl_core_tests
cd build/tsan && ninja -t commands bin/rnl_core_tests | tail -1 \
  | sed 's#packages/core/tests/CMakeFiles/rnl_core_tests.dir/AllocationCostTest.cpp.o##; s#bin/rnl_core_tests#bin/rnl_core_tests_tsan#g' \
  | bash
ITERATIONS=500 ./bin/rnl_core_tests_tsan --gtest_filter='Seeded*'
```


## Continuous integration

`.github/workflows/ci.yml` runs on every pull request and on every push to `main`, under
`permissions: contents: read` and a `cancel-in-progress` concurrency group. Every action is pinned by commit SHA
with the version in a trailing comment; Renovate keeps those SHAs fresh through `helpers:pinGitHubActionDigests`.

See the [workflow](../.github/workflows/ci.yml) for the job matrix and [Contributing](../CONTRIBUTING.md#checks)
for local checks. The native matrix runs with `fail-fast: false` so a sanitizer failure cannot hide the
headless result. Sanitizer failures block merge.

### What the native job actually does

Vendoring is the three pinned scripts, unchanged from local use: `node scripts/vendor-react-native.ts` always,
and `node scripts/vendor-skia.ts` plus `node scripts/vendor-fonts.ts` only for the `dev` entry. The sanitizer entries configure with
`-DRNL_ENABLE_SKIA=OFF`, which drops the painter, the window and the golden path in one flag. That is deliberate:
the pinned Skia archive is an uninstrumented release build, so linking it into a sanitized binary buys shadow-memory
noise and no coverage.

`RNL_ENABLE_WINDOW` is left at its default `ON` even though no runner has Wayland or a Vulkan loader. Configure has
to print `rnl_window is disabled, missing: ...` and continue; CI is where that graceful-degradation path is proved,
so turning the option off explicitly would delete the test.

Only `--target hello_react` and `--target rnl_core_hermes_tests` are built. Building `all` would additionally
build Hermes' CLI tool suite — `hermes`, `hvm`, `hbcdump` and the rest — none of which anything here runs.
`hermesc` is still built, because `InternalBytecode` depends on it.

The `asan` and `tsan` entries additionally configure, build and `ctest` the matching `-tests` preset —
`asan-tests` or `tsan-tests` — which is `RNL_BUILD_TESTS=ON` under the same sanitizer flags, in its own build
directory so it never shares a configure with the Hermes-linked targets above. That is what puts `rnl_core_tests`,
and the `RetainedScene`/`LinuxMountingManager` sources it compiles directly, under ASan+UBSan and TSan (#407); the
`dev` entry has no such step; `rnl_core_allocation_cost_tests` is not among the targets it builds, because
`packages/core/tests/CMakeLists.txt` does not configure that target at all under a sanitizer. See *Unit tests and
coverage*.

The acceptance step is the documented checklist turned into assertions, and it runs identically in all three
entries:

1. `hello_react` with no argument prints `react-native-linux: hermes alive`.
2. `hello_react packages/core/test-bundles/hello.js` exits 0 and prints the timer, nested-timer and done lines, so
   the `PlatformTimerRegistry` feeding `TimerManager` is proved, not just bundle evaluation.
3. `hello_react packages/core/test-bundles/throws.js` exits **1** and prints a `[js-error] fatal` block.
4. `hello_react --fabric packages/core/test-bundles/fabric-view.js` prints the committed-surface line and the exact
   `View #4 frame=(24.00, 24.00, 120.00, 80.00) backgroundColor=rgba(51, 102, 204, 1)` line, so the Yoga output and
   the flattened-parent origin are pinned, not merely the fact that a commit happened.

A fifth acceptance step runs on the `dev` entry alone: `hello_react --fabric packages/core/test-bundles/text.js`
must print a `Paragraph` line carrying the heading's text, which proves the descriptors are registered and that
`ParagraphState` reached the scene. It is `dev`-only because the sanitizer entries build the upstream stub, where
every paragraph measures as zero.

`bun run test:golden` then runs on the `dev` entry only. It is not a smoke test: `golden.spec.ts` skips itself when the
binary is missing, so the assertion that it does *not* skip is what proves the Skia half configured at all, and the
comparison is exact-equality against the checked-in PNG.

### Sanitizer policy

The sanitizer options are set as job environment and are deliberately loud: `detect_leaks=1` for ASan,
`halt_on_error=1` with `print_stacktrace=1` for UBSan, `halt_on_error=1` for TSan, each pointed at
`/usr/lib/llvm-18/bin/llvm-symbolizer` so frames are symbolized. There is no suppression file anywhere in this
repository, and per AGENTS.md there must never be one without an issue link in it. A leak or a race found by these
jobs is a bug to fix or an issue to file, never a line to add to a suppression list.

`vm.mmap_rnd_bits` is lowered to 28 before anything else runs. The sanitizer runtimes map fixed shadow regions and
abort with `unexpected memory mapping` when the kernel hands out more ASLR entropy than compiler-rt was built for;
28 is Ubuntu 24.04's own default, so the step is a no-op on a healthy runner and insurance on a changed one.

### Caches, and what is deliberately not cached

| Cache | Path | Key | Size |
| --- | --- | --- | --- |
| Vendored React Native | `third_party/react-native` | `rnl-vendor-react-native-ubuntu-24.04-<hash of scripts/vendor.lock.json + scripts/vendor-react-native.ts + scripts/react-native-*.patch>` | ~18 MB |
| Vendored Skia | `third_party/skia` | `rnl-vendor-skia-ubuntu-24.04-<hash of scripts/skia.lock.json + scripts/vendor-skia.ts>` | ~93 MB |
| Vendored fonts | `packages/core/fonts` | `rnl-vendor-fonts-ubuntu-24.04-<hash of scripts/fonts.lock.json + scripts/vendor-fonts.ts + scripts/vendor-fonts/>` | ~13 MB |
| ccache | `.ccache` | `rnl-ccache-ubuntu-24.04-clang-18-<preset>-<hash of the CMake files and both lock files>-<run id>` | 2 GB ceiling per preset |
| Bun install cache | `~/.bun/install/cache` | `bun-<os>-<hash of bun.lock>`, saved only from `main` | small |

The three vendor caches are keyed on the lock file **and** the script that reads it, plus React Native's patch,
because a change to any of them can change the tree. Both keys are content-deterministic, so the plain `actions/cache` action is used and a miss saves
automatically; both vendor scripts are no-ops on a hit, since they compare the restored `.vendor-stamp.json`
against the lock, and React Native's also against the patch's hash.

ccache is split: `actions/cache/restore` on every event, `actions/cache/save` only on a push to `main`. A per-preset
ccache is up to 2 GB and the repository-wide GitHub cache ceiling is 10 GB, so letting every pull request save its
own copy would evict the warm entry every other pull request reads. Pull requests therefore warm from `main` and
never pay the storage. The primary key carries the run id so it never hits, which is what makes the save
unconditional on `main`; the two `restore-keys` prefixes fall back first to the same toolchain inputs and then to
the preset alone. `max_size = 2G` and `compression = true` are written into `ccache.conf` before every build, so a
restored config cannot drift.

`build/<preset>/_deps` is **not** cached, and that is a decision rather than an omission. Installing `libboost-dev`
and `libgoogle-glog-dev` removes the two expensive FetchContent entries outright — Boost alone was a 145 MB download
expanding to 888 MB — and what remains is a shallow Hermes clone plus the folly and fast_float tarballs, roughly two
minutes of network. Caching that would cost ~300 MB of the 10 GB ceiling per preset and compete directly with
ccache, which is worth an order of magnitude more, and FetchContent's stamp reuse across a restored tree is fragile
in a way ccache's is not. Compiling those dependencies, which is the part that actually costs time, is covered by
ccache.

Cold start works with every cache empty; that is the 120-minute budget. A cold `native` entry is roughly 60–90
minutes, almost all of it Hermes plus the ReactCommon closure. With a warm ccache from `main` and both vendor trees
restored, expect 10–20 minutes, dominated by linking and by apt. Any pull request that edits `CMakePresets.json`,
either `CMakeLists.txt` or either lock file falls back to the preset-only restore key and pays a partial recompile;
one that changes the React Native pin pays a full one.

Disk is managed, not assumed. `build/dev` is about 4.5 GB and a sanitized build is larger, so the job first removes
the runner's unused Android, GHC and CodeQL toolchains — about 25 GB — and reports `df -h /` before the build and
`df -h /` plus `du -sh build/<preset>` after it, so a slow slide toward exhaustion shows up in the log before it
shows up as a mystery failure.

## Dependencies, and how they differ from Meta's

`private/react-native-fantom/tester/CMakeLists.txt` is the canonical template for a C++ React Native host. It pulls
`boost`, `glog`, `double-conversion`, `fast_float`, `fmt`, `folly`, `gflags`, `nlohmann_json` and OpenSSL, all
downloaded into an NDK staging directory by Gradle's `prepareNative3pDependencies`. This build needs a subset,
because it stops at the `ReactInstance` rather than the full fantom host:

| Dependency | Here | Why |
| --- | --- | --- |
| boost | system headers, else classic source archive at 1.83.0 | React Native's own boost target is include-only and its Gradle task extracts only `boost/**/*.hpp`, so no compiled Boost library is ever linked. Hermes vendors its own Boost.Context separately. |
| glog | system, else built from source at 0.7.1 | RN's 0.3.5 pin has no standalone CMake build — Gradle generates its `config.h` and substitutes tokens into the `.h.in` headers. glog 0.7.1's own CMake defines the target name ReactCommon links, `glog`, so it drops straight in with `WITH_GFLAGS=OFF`, `WITH_GTEST=OFF`, `WITH_UNWIND=none`. |
| double-conversion, fmt | system | Distribution versions satisfy folly and ReactCommon. |
| fast_float | FetchContent at RN's pin | No Ubuntu package. |
| folly | FetchContent at RN's pin, RN's subset source list | ReactCommon compiles every TU with `-DFOLLY_NO_CONFIG=1`, which is ABI-incompatible with a distribution folly built against `folly-config.h`. |
| gflags | not used | Only fantom's own CLI needs it. |
| nlohmann_json | not used | The host uses `CurlHttpClient` and `BeastWebSocketClient`. |
| OpenSSL 3 | system | `OpenSSL::Crypto` supplies digests and random bytes. `BeastWebSocketClient` uses `OpenSSL::SSL` for TLS. |

Two flags fantom sets are deliberately dropped, because fantom targets the NDK and libc++ while this targets glibc
and libstdc++: `FOLLY_USE_LIBCPP` (folly would include libc++'s `<__config>`) and `FOLLY_HAVE_XSI_STRERROR_R`
(glibc's `strerror_r` is the GNU variant and returns `char*`).

### Idle pacing (#335)

ADR-0001's pacing obligation has two halves: hit the compositor's deadline when there is something to show
(#20), and stop when there is not. The second half lives in the fallback: `FrameClock::fallbackInterval` decides
how long `waitForRedraw` waits when the compositor is not pacing the window — a deactivated window stretches the
interval to three display periods, an occluded one to eight, and an active one keeps the display's own period.
A serious or critical thermal state raises the interval to at least one 60 Hz frame, the minimum frame interval of
GPUI's thermal gate: a hot machine stops polling a 120 Hz display at its full rate, and never wakes an inactive or
occluded window sooner than it would when cool. The thermal state follows the OS thermal-pressure semantics of
Android and macOS, which tell throttling apart from shutdown: a zone is critical at its `critical` trip, where
Linux shuts the machine down, and serious from its lowest `passive` or `hot` trip, where the kernel starts
throttling, or from 0.9 of the critical trip for a zone that has no other. The worst zone wins. A
`ThermalSampler` thread owned by the window loop walks the `thermal_zone*` entries of `/sys/class/thermal` (the
directory also holds `cooling_device*`) once a second and publishes the state as an atomic the frame loop reads,
because some drivers stall a sensor read for longer than a frame; it reads a zone's trip types before its
temperature, so a zone without a relevant trip costs no sensor read. `RNL_THERMAL_ROOT` replaces that directory,
and the headless rig's `buildEnvironment` points it at one with no zones unless the caller exports it, so a hot CI
runner grades the same intervals as a cool one (#774).

`FrameClock::windowActivity` picks the activity from the toplevel state (#770): a window the compositor has
suspended (`xdg_toplevel`'s `suspended`, xdg-shell v6 — a hidden workspace, a minimized window) is occluded
whatever its activation, and any other window is active or inactive by its activation. A configure that changes the
toplevel state ends `waitForRedraw`, so a resumed window does not wait out the occluded interval before it paints.
`--frame-log` writes `{"fallbackNs":…,"activity":"occluded","atNs":…}` each time the activity changes. The
`app-state` scenario's `occludedFallback` check reads the activity sequence (another, occluded, another) and requires
the record after the occluded one inside half of the occluded wait. It runs at a 20 Hz output, so that wait (eight
periods, 400 ms or more) dwarfs the 100 ms step interval, and `--inject-window-sequence` applies a state-changing
step mid-wait, where a compositor's configure would arrive.

An idle window that is *also* clean already does nothing: the fallback draws only when the session reports
pending work, so an occluded window with no animation stops presenting entirely (see *Frame clock*). Still open
on #335: the clean-window re-present (presenting the last frame without repainting needs the renderer to hold
it — swapchain images do not survive a present), the e2e deactivation scenario, and the idle GPU-time ceiling —
the last two share the container-matrix rig.

### The resource resolver (#361)

Everything the running process finds on disk goes through one ordered search (`packages/core/src/ResourceResolver.{h,cpp}`,
pure and at the 100% gate): the `RNL_RESOURCE_ROOT` override — the harness's and a developer's; when set it is
the *only* source searched, and a resource it lacks fails rather than falling through, because a silently
ignored override is a harness testing the wrong tree — then the portable-bundle root (a `portable.marker` file
beside the executable), then the installed prefix (`<resolved executable>/../share/react-native-linux`, with
every symlink followed — the tauri `restart` shape), then the build tree, only while the development marker
(the CMakeLists beside the vendored fonts) is there. A resource missing from every source throws
`ResourceNotFoundError` naming the resource and every directory searched — the #314 rule, generalised.

The first consumer is the font directory: the three `SkFontMgr_New_Custom_Directory` call sites now ask
`ResourceResolver::runtimeFontDirectory(RNL_BUNDLED_FONT_DIR)` instead of using the baked build-tree path
directly, so an installed binary finds its fonts under the install prefix and a build-tree binary keeps
resolving the vendored ones. Writable locations are the XDG base directories (`writableDirectory`): an absolute
`$XDG_*_HOME` wins, a relative one is ignored as the specification requires, and the default under `$HOME` is
returned whether or not it exists yet — creating it is the consumer's job at first write. The storage module of
#23 is the consumer that rule was written for.

Still open on the issue: the clean-container e2e that launches the installed package from `/usr/bin` and asserts
the same golden the build-tree e2e runs — it shares the container-matrix decision with #349, #356 and #357.

### The runtime dependency floor (#357)

What the shipped binary demands of the machine it lands on is read off the ELF, not hand-maintained: `readelf -V
-d` on the built binary names the required symbol versions (`.gnu.version_r`) and the `DT_NEEDED` set
(`.dynamic`), and `packages/cli/src/dependency-floor.ts` turns that into the floor — the `GLIBC_*`/`GLIBCXX_*`/
`CXXABI_*` maxima per family, and every needed library resolved to a host package per target distribution. It is
pure over the tool's text output, so the fixture in its spec is the same text `readelf` prints, at 100%.
`libc.so.6` and `libm.so.6` resolve to one `libc6`; Hermes, JSI, double-conversion and fmt are payload the package
ships, at whatever soname version the host linked, and are not dependencies; anything else fails by name — `namcap` reads a `PKGBUILD`,
not a binary, and a missing `Depends` entry is a `dlopen` failure on a user's machine, not a build error.

The constraints spell differently per format: the `.deb` `Depends:` value constrains `libc6 (>= glibc-floor)`
and `libstdc++6 (>= epoch)` — the GLIBCXX floor mapped through the libstdc++ ABI timeline's anchors, failing by
name on an unmapped version; the `CXXABI` floor rides along (one library ships both families, GLIBCXX is the
finer-grained epoch, and the lock records both). The PKGBUILD's `depends` carries `glibc>=floor` plus bare
names — a rolling release has no meaningful per-symbol epoch.

`bun run dependency-floor:check` recomputes the floor from `build/dev/bin/rnl_window` and compares it against the
checked-in `packages/cli/dependency-floor.lock.json`; `--update` rewrites the lock. The lock is the review
artifact: a toolchain bump that silently raises the floor shows up as a reviewed diff, not as a user report.
The `window` job runs the check on the binary it builds, so a change that links a new library updates the table and
the lock in the same pull request. The floor is set by the build host and cannot be lowered afterwards — the machine
that builds release artifacts must be the oldest distribution support is claimed for. Sonames are exact, so a lock
holds for one distribution: it names it, Ubuntu 24.04, and carries only that distribution's dependency list. A build
host with a new ICU or OpenSSL soname needs a table row before `--update`. To rewrite the lock, build `rnl_window` as
the `window` job does, with `libstdc++-14-dev` installed as on its runner, and run
`bun run dependency-floor:check --update`. Still open on the issue: the per-distribution clean-container install-and-launch gate, which
shares the container-matrix decision with #349 and #356's e2e.

## Known hazards

1. **`HERMES_ENABLE_TOOLS=ON` is mandatory** even though no CLI is shipped. Hermes precompiles `InternalBytecode`
   with its own `hermesc` during the build and Ninja fails with a missing-rule error when tools are off.
2. **libstdc++ include hygiene.** Hermes' CDP and llvh sources assume `<string>`, `<memory>`, `<vector>`,
   `<cstdint>`, `<cstring>` arrive transitively, which stopped being true with libstdc++ 13. The build force-includes
   them for the duration of Hermes' `add_subdirectory` and restores `CMAKE_CXX_FLAGS` afterwards. Upstream has no
   Linux CI job with `HERMES_ENABLE_DEBUGGER=ON`, so this keeps recurring; adding one is the cheapest useful
   upstream contribution this project can make.
3. **gtest collides with Hermes' llvh.** `external/llvh/CMakeLists.txt` adds `utils/unittest` unconditionally, which
   defines the `gtest` and `gtest_main` target names. `HERMES_ENABLE_TEST_SUITE=OFF` does not prevent that — the
   option gates Hermes' own test suite, not llvh's unconditional `add_subdirectory` — so an upstream googletest
   `FetchContent` in the same configure as Hermes fails with "target gtest already defined" at Hermes'
   `add_subdirectory`, regardless of fetch order. It still bites, and there are two resolutions because there
   are two test binaries. For the Hermes-free one, the `test` CMake preset: `RNL_BUILD_TESTS` builds
   ReactCommon's `jsi` directly instead of taking the Hermes branch, so Hermes and its vendored llvh are never
   added to that configure and GoogleTest owns the `gtest` name. For `rnl_core_hermes_tests`, which has to be in
   a Hermes configure, googletest is populated with `SOURCE_SUBDIR` naming a directory it does not have, so its
   `CMakeLists.txt` is never added and its sources are compiled under target names of ours. llvh's own `gtest`
   stands in for neither: it predates `MOCK_METHOD`'s variadic form and `INSTANTIATE_TEST_SUITE_P`, both of
   which the upstream suites use. See *Unit tests and coverage*.
4. **`jsi` is defined twice upstream.** Hermes builds a `jsi` target and so does ReactCommon. `JSI_DIR` points
   Hermes at React Native's `ReactCommon/jsi`, so exactly one `jsi` target exists; the build then appends
   `JSIDynamic.cpp` and `jsilib-posix.cpp`, which Hermes' own CMakeLists does not compile but ReactCommon needs.
   `HERMES_BUILD_SHARED_JSI=ON` keeps that single `jsi` a shared library so `hermesvm` and the executable resolve
   the same definition.
5. **ReactCommon compiles with `-Werror`.** Every ReactCommon target here gets `-Wno-error` appended, rather than
   carrying a patch for each distribution compiler that introduces a new warning.
6. **CMake 4 and old `cmake_minimum_required`.** Hermes' vendored Boost.Context declares `VERSION 3.5...3.16`.
   If a future CMake refuses it, configure with `-DCMAKE_POLICY_VERSION_MINIMUM=3.5`.
7. **A Debug configure builds a slow-debug VM.** Hermes compiles at the configure's build type, and in Debug it also
   defines `HERMES_SLOW_DEBUG`, which verifies the heap on every collection. Together they ran T3 Code's development
   bundle about 30 times slower: `"main"` at 90–120 s instead of 3.1 s, and the commit that holds its first screen
   took over 20 s of one JavaScript task, so the screen mounted a minute after the first commit and `e2e:t3code`
   screenshotted an empty provider (#814). The Hermes branch sets `HERMES_SLOW_DEBUG=OFF` and appends `-O2` to
   `CMAKE_C_FLAGS` and `CMAKE_CXX_FLAGS` for Hermes' `add_subdirectory` only, as Hermes' own CI configures it, saving
   and restoring both as hazard 2 does; a Release configure's `-O3` still follows it. Hermes' `assert`s stay on in
   Debug, because they follow `NDEBUG`. `HermesBuildTest` fails while `HermesInternal.getRuntimeProperties().Build`
   answers `SlowDebug`. Without the slow-debug checks but at `-O0`, `"main"` took 22.3 s.
8. **Hermes' collector asserts on a reference that another thread just released** (#1099). JSI lets any thread release
   a reference, and Hermes' finalizer thread does so for the functions a host object keeps. The collector checks that
   the reference is in use, then asserts it again, so a release in between aborts a build with assertions. Without
   them it is harmless: only the JavaScript thread, which is the one visiting, reuses a released slot.
   [The patch](../packages/core/patches/hermes.patch) removes the second check, and a configure stops when it no longer
   applies. Drop its weak half with a Hermes that has
   [e70834c](https://github.com/facebook/hermes/commit/e70834cefc266ed69f8c4d79234dc226b75bf8fd), and all of it once
   `HermesBuildTest` passes without it under TSan.

## First-build fix ledger (2026-09-01, clang 22, Arch)

1. ReactCommon subdirectory CMakeLists assume the parent includes `cmake-utils/react-native-flags.cmake` and `cmake-utils/internal/react-native-platform-selector.cmake`; both are now included after `REACT_COMMON_DIR` is set.
2. folly `Demangle.cpp` fails against binutils >= 2.44 `demangle.h` (`demangle_callbackref` removed); the FetchContent `PATCH_COMMAND` forces folly's supported no-libiberty path.
3. `jsinspector-modern/network/HttpUtils.h` misses `<cstdint>` under libstdc++ 16; a directory-wide `-include cstdint` covers the class of problem.
4. `HERMES_ENABLE_RTTI=ON` is required: llvh otherwise builds without RTTI and every RTTI-enabled consumer of `libhermesvm.so` fails on missing `llvh::cl::*` typeinfo.
5. `JSIDynamic.cpp`/`jsilib-posix.cpp` must not be appended to Hermes' `jsi` target — its `-fvisibility=hidden` strips their unannotated symbols; they live in the `rnl_jsidynamic` static library instead.
6. `hello_react` links `atomic`: `std::atomic<std::optional<double>>` in `ReactNativeFeatureFlagsAccessor` needs `__atomic_load_16`/`__atomic_store_16` on x86-64 glibc.

## Window fix ledger (2026-09-01, clang 22, Arch)

1. `add_compile_options(-include cstdint)`, added for hazard 3 above, is now wrapped in `$<COMPILE_LANGUAGE:CXX>`. It applied to the whole directory, and `wayland-scanner`'s generated `xdg-shell-protocol.c` is C, which cannot include a C++ header. The `SHELL:` prefix keeps the two tokens together.
2. **`SK_RELEASE` must be defined even in the Debug preset.** Skia's public headers change class layout under `SK_DEBUG`, and `SkTypes.h` infers `SK_DEBUG` from the absence of `NDEBUG`. Against a release prebuilt that is an ABI mismatch that links and then misbehaves. `SK_GANESH` and `SK_VULKAN` are set for the same parity reason.
3. Skia is reached as `#include "include/core/..."` with `third_party/skia` itself on the include path, which is how Skia expects to be included and why the header tree is vendored at its repository root rather than flattened.
4. `<vulkan/vulkan.h>` is deliberately not used. It only includes `vulkan_wayland.h` behind `VK_USE_PLATFORM_WAYLAND_KHR`, and a `#define` that must precede an include does not survive `clang-format`'s `IncludeBlocks: Regroup`. `vulkan_wayland.h` has no guard of its own, so it is included directly.
5. Skia's `tools/window/VulkanWindowContext.cpp` is the reference for the frame path but cannot be linked: it includes `src/` private headers that no prebuilt ships. The structure is copied, the code is not.
6. `VkSurfaceCapabilitiesKHR::currentExtent` is `0xFFFFFFFF` on Wayland, so the swapchain extent comes from the last `xdg_toplevel.configure` clamped to the reported min and max, never from the surface.
7. `wl_display_dispatch` cannot be used. The Vulkan WSI dispatches the same connection on its own private event queue, so the run loop uses the `wl_display_prepare_read`/`wl_display_read_events` protocol with `poll` in between.
8. **An idle frame must not present.** An early idle path hung `rnl_window --screenshot --frames 30` on hardware. An own empty `vkQueueSubmit` replaced it, but destroyed acquire semaphores that were still in use (#985). An idle frame now commits the surface without a buffer and uses no Vulkan; see *Damage tracking*.
