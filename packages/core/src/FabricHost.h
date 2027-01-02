#pragma once

#include "I18n.h"
#include "InputDispatcher.h"
#include "InputPipeline.h"
#include "LinuxAnimationChoreographer.h"
#include "LinuxMountingManager.h"
#include "RetainedScene.h"
#include "RetriedCommitRelayout.h"
#include "ScrollController.h"

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <react/renderer/componentregistry/ComponentDescriptorProviderRegistry.h>
#include <react/renderer/graphics/Size.h>
#include <react/renderer/scheduler/Scheduler.h>
#include <react/renderer/scheduler/SchedulerDelegateImpl.h>
#include <react/renderer/scheduler/SurfaceHandler.h>
#include <react/renderer/scheduler/SurfaceManager.h>
#include <react/renderer/uimanager/UIManagerAnimationBackend.h>
#include <react/runtime/ReactInstance.h>
#include <react/utils/ContextContainer.h>

namespace react_native_linux {

class ReactHost;

/**
 * Bootstraps Fabric on top of an already initialised `ReactHost`'s bridgeless `ReactInstance`: one `Scheduler`, one
 * `SurfaceHandler` started as an empty surface, and the retained scene the resulting mounting transactions are
 * applied to. The surface is sized by the caller: headlessly that is a fixed size, and under a window it is the
 * window's size, republished through `setSurfaceSize` on every configure so Yoga relayouts against it.
 *
 * The surface is started with an empty module name, which takes `SurfaceHandler` through
 * `UIManager::startEmptySurface` instead of `AppRegistryBinding`. That is what makes a JavaScript bundle without
 * React Native's own JavaScript runtime able to drive the renderer.
 *
 * Threading contract: construction and destruction happen on the thread that owns the process run loop, before
 * the JavaScript bundle is loaded and after the JavaScript thread has been drained. Everything Fabric does in
 * between happens on the JavaScript thread. `setSurfaceSize`, `setLayoutDirection`, `takeFrame` and
 * `snapshotScene` are the members that may be called while the surface is running: the first two commit through
 * `constraintLayout` on the calling thread and, because the default commit options mount synchronously, mount there
 * as well, and the other two copy the scene — and, for `takeFrame`, its accumulated damage — out under the mounting
 * manager's mutex.
 *
 * Shutdown contract: stopSurface commits an empty tree and queues the resulting unmount onto the JavaScript
 * thread. The owner drains that thread before destroying the host, because the queued rendering update holds a
 * raw pointer to the scheduler delegate and upstream only guards it behind a feature flag that is off by default.
 *
 * Input runs on the frame thread while the surface is running. `dispatchInput` hit-tests and
 * enqueues, `advanceScroll` integrates a frame of scroll physics and writes the resulting `contentOffset` back
 * through a state update, `induceEventBeat` releases everything the queue has accumulated onto the JavaScript
 * thread. Between frames, `deliverEarlyInput` dispatches and publishes the focused field's edits before the
 * beat, leaving scrolling and the compositor's text-input flush to the frame loop.
 *
 * `CrossThreadMountingStressTest` runs this contract under TSan: commits and image decodes from their own threads
 * while the test thread makes every frame-thread call above, input included.
 *
 * Construction, destruction and every member above therefore happen on one thread — in both hosts the run loop's
 * thread is the frame thread — and a debug build holds every public member to it, the destructor included: a call
 * from any other thread fails `react_native_assert` before it touches the scene or the scheduler.
 * `ThreadAffinityTest` proves it by calling each one from a foreign thread (#77).
 */
class FabricHost final {
public:
    /**
     * `moduleName` is the `AppRegistry` key the surface runs (#22): upstream's `AppRegistryBinding` calls
     * `RN$AppRegistry.runApplication` with it once the bundle has registered it. Empty starts the empty surface the
     * bare test bundles commit into by hand.
     */
    FabricHost(ReactHost& reactHost, facebook::react::Size surfaceSize, const std::string& moduleName = {});
    FabricHost(const FabricHost&) = delete;
    FabricHost(FabricHost&&) = delete;
    FabricHost& operator=(const FabricHost&) = delete;
    FabricHost& operator=(FabricHost&&) = delete;
    ~FabricHost() noexcept;

    /**
     * `pointScaleFactor` is the output scale, so Yoga rounds every frame onto the physical pixel grid. Every open
     * `<Modal>` follows the new size in the same call (ADR-0005).
     */
    void setSurfaceSize(facebook::react::Size surfaceSize, facebook::react::Float pointScaleFactor);

    /**
     * Relays the surface out in `request`'s direction at its current size and scale (#72): `I18nManager`'s
     * `forceRTL` and `allowRTL` reach the surface through this, from the frame loop, with no bundle reload. The
     * surface starts left to right.
     */
    void setLayoutDirection(LayoutDirectionRequest request);

    /**
     * Runs the key `selectApplicationKey` picks on this host's empty surface (#777), once the bundle loaded before
     * this call has evaluated: the check needs its `AppRegistry`, so it rides the buffered runtime executor, which
     * holds it until the bundle has run. Upstream's `AppRegistryBinding::startSurface` then calls
     * `RN$AppRegistry.runApplication`, exactly as a surface started with that module name would.
     */
    void runApplication(std::optional<std::string> requestedKey);

    /** Stops this host's surface and every additional one, each committing its empty tree. */
    void stopSurface();

    /**
     * Starts an empty surface under `surfaceId` beside this host's own, for `Fantom.createRoot` in an itest run
     * (#210), through upstream's own `SurfaceManager` on this host's scheduler. Its root goes into the retained
     * scene before Fabric commits to it, so its tree mounts there like the window's; nothing paints it.
     */
    void startAdditionalSurface(facebook::react::SurfaceId surfaceId, facebook::react::Size surfaceSize,
                                facebook::react::Float pointScaleFactor, facebook::react::Point viewportOffset);

    /** Commits `surfaceId`'s tree empty and forgets the surface; one that is not running is left alone. */
    void stopAdditionalSurface(facebook::react::SurfaceId surfaceId);

    /**
     * Registers the compositor's text input, which focus enables while a text component holds it. The sink is
     * borrowed and must outlive this host; passing null is how a caller that has no text input says so.
     */
    void setTextInputFocusSink(TextInputFocusSink* textInputFocusSink);
    void dispatchInput(const std::vector<InputEvent>& events);
    void deliverEarlyInput(const std::vector<InputEvent>& events);

    /**
     * Queues a `focus` `dispatchCommand` for `tag`, the same way a `<View>` ref's `focus()` reaches
     * `InputDispatcher::dispatchCommands` — through `LinuxMountingManager`'s command queue rather than through
     * `dispatchInput`. `LinuxMountingManager::dispatchCommand` reads nothing off the `ShadowView` but its `tag`,
     * so this needs no shadow node at all: it exists for a headless run to synthesise the command a real
     * `dispatchCommand` binding would have produced, exactly as `--focus-click` synthesises the pointer events a
     * real click would have. It names `focusVisible`, so the ring shows which view took the focus.
     */
    void injectFocusCommand(facebook::react::Tag tag);

    /**
     * Finishes the frame started by `dispatchInput` and reports whether any `<ScrollView>` is still moving.
     * Runs before the frame's `induceEventBeat` so text input updates and scroll events reach React together.
     *
     * A frame that dispatched an `onScroll` also pushes the animation backend synchronously — upstream's
     * `UIManagerAnimationBackend::trigger` — before it returns, so an `Animated.event` value bound to
     * `contentOffset` is applied in the frame the scroll is applied in rather than in the one after it. This is
     * the only place that pushes it: both frame loops reach it through this call. See *Event-driven Animated* in
     * docs/cpp-toolchain.md. The two durations are those of `ScrollController::advance`.
     */
    bool advanceScroll(double frameMilliseconds, std::optional<double> elapsedMilliseconds = std::nullopt);

    /**
     * Advances the focused `<TextInput>`'s caret blink by one frame, and reports whether it changed phase. The
     * blink lives on the frame clock rather than on a timer because there is no timer in the frame path; a
     * headless run never calls it, which is what makes a caret in a golden reproducible. An inactive window hides the
     * caret and does not blink it (#711).
     */
    bool advanceCaretBlink(double frameMilliseconds, bool isWindowActive);
    std::optional<double> millisecondsUntilCaretBlink() const;

    /**
     * Advances every animated `<Image>` by one frame of `frameMilliseconds`, and reports whether any of them
     * changed frame. Called once per drawn frame, beside the caret blink, because a GIF's pace is its own
     * durations against wall-clock time rather than a count of vsyncs — see `RetainedScene::advanceImageAnimations`
     * and *Image* in docs/cpp-toolchain.md.
     */
    bool advanceImageAnimations(double frameMilliseconds);

    /**
     * The control half of the same tick: `RetainedScene::advanceControlAnimations`, forwarded through the
     * mounting manager's mutex. It sits beside the blink and the image schedule because all three are motion the
     * platform owns between commits, and the frame loop calls all three in one place for that reason.
     */
    bool advanceControlAnimations(double frameMilliseconds);
    void induceEventBeat();

    /**
     * Delivers one frame to the shared animation backend, or nothing when no animation is running. Called once per
     * drawn frame, after the frame's input and before `takeFrame`, so a layout-affecting animated mutation — which
     * commits and mounts synchronously on this thread — is in the scene the same frame paints. See *Animation
     * choreographer* in docs/cpp-toolchain.md.
     */
    void tickAnimations(std::chrono::steady_clock::time_point now);

    /**
     * Whether the mounting manager, the scroll controller or the animation choreographer have anything the frame
     * clock should treat as pending work: a mount that has not been painted yet, a scroll that is still being
     * dragged or gliding, or a running animation. See *Frame clock* in docs/cpp-toolchain.md.
     */
    bool hasPendingWork() const;

    /** Whether something counts frames without drawing each: an animated image, or an `onScroll` under a throttle. */
    bool needsEveryFrame() const;
    bool hasSceneDamage() const;
    SceneFrame takeFrame();

    /** Fires `onShow` for every `<Modal>` a submitted frame painted for the first time. Frame thread only. */
    void emitShownOverlays();
    SceneSnapshot snapshotScene() const;

    /**
     * The node a press at `surfacePoint` would land on, asked directly rather than through an injected pointer.
     *
     * This is what the hit-versus-paint agreement proof of issue #35 samples: the same answer the input
     * dispatcher would get, taken while the host is alive and compared against the pixels the same scene paints.
     */
    SceneHit findNodeAtPoint(facebook::react::Point surfacePoint) const;
    std::string dumpScene() const;

    /** The committed tree as the automation channel's `DumpVisualTree` reports it (#214). */
    SceneNodes visualTreeNodes() const;

    /** `LinuxMountingManager::takeAccessibilityChanges`, for `ListAccessibilityChanges` (#264). */
    std::vector<AccessibilityChange> takeAccessibilityChanges();

private:
    const std::thread::id owningThread_{std::this_thread::get_id()};
    LayoutDirectionRequest layoutDirection_;
    facebook::react::RuntimeExecutor runtimeExecutor_;
    std::shared_ptr<const facebook::react::ContextContainer> contextContainer_;
    std::shared_ptr<facebook::react::ComponentDescriptorProviderRegistry> componentDescriptorProviderRegistry_;
    std::shared_ptr<LinuxMountingManager> mountingManager_;
    std::shared_ptr<LinuxAnimationChoreographer> animationChoreographer_;
    std::weak_ptr<facebook::react::UIManagerAnimationBackend> animationBackend_;
    std::function<void()> eventBeatInducer_;
    RetriedCommitRelayout retriedCommitRelayout_;
    std::unique_ptr<facebook::react::SchedulerDelegateImpl> schedulerDelegate_;
    std::unique_ptr<facebook::react::Scheduler> scheduler_;
    std::unique_ptr<facebook::react::SurfaceManager> additionalSurfaces_;
    std::unique_ptr<InputDispatcher> inputDispatcher_;
    std::unique_ptr<ScrollController> scrollController_;
    std::unique_ptr<facebook::react::SurfaceHandler> surfaceHandler_;
};

} // namespace react_native_linux
