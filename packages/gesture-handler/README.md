# @react-native-linux/gesture-handler

The [upstream lock](upstream.lock.json) pins the vendored Gesture Handler sources.
Use the [overlay workflow](../../docs/ecosystem/upstream-streaming.md#commands) to update them.

## How Linux runs gestures

The library has no shared C++: its Android and Apple halves are two independent implementations of one gesture
engine. It does ship a third, in JavaScript, for the web (`src/web`): the handlers, `GestureHandlerOrchestrator`,
`InteractionManager` and velocity tracking, behind one `GestureHandlerDelegate` interface. The owner decided on #168
that Linux runs that engine, so no fourth implementation exists. Linux supplies only what the DOM supplies on web:

- `RNGestureHandlerModule.linux.ts` creates the web handlers with `GestureHandlerLinuxDelegate`, behind the module
  contract `RNGestureHandlerModule.web` answers in 3.x (`setGestureHandlerConfig`, `updateGestureHandlerConfig`,
  `configureRelations`, `detachGestureHandler`, `getModuleId`).
- `findNodeHandle.linux.ts` answers the host element, a `ReactNativeElement`, whose `getBoundingClientRect` and
  `contains` come from React Native's own DOM APIs.
- `GestureHandlerRootView.linux.tsx` captures every pointer event under the root, and `LinuxPointerRouter` hands a
  down to each attached view that contains its target, and every later event for that pointer to the views that
  took the down: the routing `setPointerCapture` gives a web view.
- `LinuxPointerEventManager` is the web pointer manager, with its offsets read from the bounding rectangle rather
  than from a computed CSS scale React Native does not have.
- `attachHandlers` passes Linux the same callback ref as web, so a `runOnJS(true)` gesture's callbacks run straight
  from the engine.

- A gesture that activates takes the pointer from React: the root view claims the responder, so a `Pressable` under
  it ends with `pressOut` and no `press`. Every gesture but a Native one holds that claim until the contacts lift and
  also stops the click and the `Switch` change of the release, as RNGH cancels the views below on Android and iOS. Clicks and toggles from the
  keyboard are unaffected. A `Tap` around a `Pressable` or `Switch` therefore takes its press too. The platform sends
  each pointer event before the touch event of the same step, so the move that activates a gesture is the move that
  takes the pointer (`gesture-pan-over-pressable`). A contact that never moved gets one `touchMove` in place before its
  `touchEnd`, which lets a `LongPress` that activated by its timer take it (`gesture-claimed-click`). A `PanResponder`
  whose `onMoveShouldSetPanResponder` always answers `true` claims on that move as well, and takes a mouse tap from
  the control inside it, as a finger's jitter already does.

Recognition therefore runs on the JavaScript thread, the trade-off the decision accepted. The builder API's worklet
callbacks (`REANIMATED_WORKLET`) are #95's; the hook API's run as described below.

3.x has two APIs, and the above is the builder one (`Gesture.Pan()` with `GestureDetector`). The hook API
(`usePanGesture`, `useNativeGesture`, …, and `ReanimatedSwipeable`, which is built on it) renders through
`HostGestureDetector`, a native component on Android and iOS. On Linux, `HostGestureDetector.linux.tsx` is the web
detector, a `display: contents` view that attaches the handlers to itself (or, for a Native gesture, to its child).
That view has no box of its own, so `GestureHandlerLinuxDelegate` marks a handler attached to its own detector view,
and `LinuxPointerRouter` bounds that view by its children, as the web engine's `getEffectiveBoundingRect` does. Any
other view keeps its own bounds, even an empty one.

A hook gesture with worklet callbacks renders through `ReanimatedNativeDetector`. On Android and iOS, Reanimated
registers its worklet handler with the native detector view. `ReanimatedNativeDetector.linux.tsx` instead schedules
each event the engine sends onto the UI runtime, flattened and named as Reanimated's web `jsListener` sends it
(`{ ...nativeEvent, eventName }`). The hooks key each gesture's last update by the event's `handlerTag`, and the
composed handler of `InterceptingGestureDetector` routes by `eventName`. The flat event is also a copy, which matters
because the engine reuses an activation's state-change event for the update after it. A SharedValue in a hook gesture's config is pushed from the UI runtime,
where Android and iOS answer with a JSI host function; `NativeProxy.linux.ts` sends that update back to the React
Native runtime, where the Linux module lives.

## Verification

The [E2E scenarios](e2e) cover [hook gestures](e2e/hook-gestures.json),
[swipeable rows](e2e/reanimated-swipeable.json), [pointer ownership](e2e/pan-over-pressable.json),
[long presses](e2e/long-press.json), [native controls](e2e/native-view.json),
[claimed clicks](e2e/claimed-click.json) and
[gesture composition](e2e/compositions.json). They use virtual Wayland input.

The [touchscreen scenario](e2e/touchscreen.json) checks cancellation, ID reuse, a single Pressable tap and
a pan over the same button. Cage has no virtual touchscreen. The window replays decoded contacts at the
same queue the `wl_touch` listener uses. [TouchWireTest](../core/tests/WaylandSeatTest.cpp) exercises
the Wayland connection separately over a socket pair.

Dragging a finger does not scroll a `ScrollView` yet. Lifting inside a row can accidentally fire its
`onPress` ([#942](https://github.com/react-native-linux/react-native-linux/issues/942)).
React Native has one responder, so cancelling a touch can also end a held mouse press.
Touchscreen pinch and rotation remain deferred. Physical touchpad and touchscreen verification, other controls,
`shouldActivateOnStart` and the flagship board remain tracked in
[#168](https://github.com/react-native-linux/react-native-linux/issues/168).

## Patches

| Patch | What it changes | Deletion trigger |
| --- | --- | --- |
| `0001-linux-platform` | Adds the Linux gesture module, delegate and pointer routing, takes the web branch of `attachHandlers` on Linux, and asks `hasDisplayContents` for a computed style only where a DOM exists | Upstream accepting a `linux` platform: the files are already in the shape of that contribution |
| `0002-linux-pointer-ownership` | Keeps an activated gesture's claim on the contacts: the Linux root view takes the responder and stops their click and `Switch` change | The same as `0001` |
| `0003-linux-native-view` | Skips the `rnghtext` attribute and the DOM lifecycle events for a Native recognizer on a Linux view | The same as `0001` |
| `0004-linux-shared-value-config` | Adds `NativeProxy.linux.ts`: the web proxy, with SharedValue config updates scheduled back onto the React Native runtime | The same as `0001` |
| `0005-linux-hook-detectors` | Adds `HostGestureDetector.linux.tsx` and `ReanimatedNativeDetector.linux.tsx` for the hook API, and bounds a detector's own `display: contents` view by its children | The same as `0001` |
| `0006-linux-batched-pointer-events` | Makes `cleanupFinishedHandlers` public, and `LinuxPointerRouter` calls it before every event, as a browser's microtask checkpoint would | Upstream resetting finished handlers synchronously, or the same as `0001` |
