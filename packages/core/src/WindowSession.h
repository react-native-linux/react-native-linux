#pragma once

#ifdef RNL_ENABLE_APPEARANCE_PORTAL
#include "AppearancePortal.h"
#endif

#include "FabricHost.h"
#include "FrameClock.h"
#include "FrameJournal.h"
#include "InputPipeline.h"
#include "LinuxMountingManager.h"
#include "ReactHost.h"
#include "WaylandWindow.h"

#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace react_native_linux {

/**
 * A React Native session bound to one window: a bridgeless instance, a Fabric surface sized by the window, and
 * the bundle that drives them, kept alive for as long as the window is open.
 *
 * This is the persistent counterpart of `BundleRunner`, which runs a bundle to quiescence and exits. A window
 * outlives quiescence by definition, so the session never waits for the JavaScript thread to go quiet; it only
 * boots it, keeps it, and tears it down.
 *
 * Threading contract, per ADR-0001 decision 6: this object is constructed, used and destroyed on the platform
 * frame thread — the thread that owns the Wayland connection and the run loop. JavaScript runs on the instance's
 * own JavaScript thread, and a commit driven from JavaScript is mounted there too, when the `RuntimeScheduler`
 * drains its rendering update. The two members the frame thread calls while that is happening are `takeFrame`,
 * which copies the scene and its accumulated damage out under the mounting manager's mutex, and `resize`, which
 * commits new layout constraints through `SurfaceHandler`. That commit carries the default commit options, whose
 * `mountSynchronously` is true, so a resize relayouts and mounts on the frame thread itself. Thread affinity is
 * therefore not what keeps the scene consistent; the mounting manager's mutex is.
 *
 * `deliverInput` is the third, and is called once per frame whether or not the compositor sent anything: it
 * hit-tests and enqueues the frame's events, integrates a frame of scroll physics, and then induces the event
 * beat, which is what releases everything Fabric has queued — input, scroll-position state updates, layout
 * events, JavaScript-driven events — onto the JavaScript thread at frame cadence instead of per raw compositor
 * event. The session is where the frame clock lives, because the scroll physics is the first thing in this stack
 * that needs to know how long the last frame took.
 *
 * The same beat is what publishes `Dimensions`: `resize` records the configured extent in the host's
 * `DimensionsSource` and `deliverInput` emits at most one `didUpdateDimensions` per frame for whatever accumulated
 * there, so a compositor that sends a burst of configures during an interactive resize cannot re-render a
 * `useWindowDimensions` consumer once per event. See *Dimensions and TurboModules* in docs/cpp-toolchain.md.
 *
 * `deliverInput` pumps the appearance portal on the same beat and for the same reason (#52): the D-Bus
 * connection is polled where the frame already is, so `org.freedesktop.portal.Settings`'s `SettingChanged`
 * callback runs on the frame thread and the unsynchronised `AppearanceModel` behind `Appearance.getColorScheme()`
 * has exactly one writer. See *Appearance and PlatformColor* in docs/cpp-toolchain.md.
 *
 * `deliverInput` is also where an `I18nManager.forceRTL` or `allowRTL` reaches the surface (#72): the module only
 * records the choice in `I18nModel` on the JavaScript thread, and the frame thread takes it here and relays the
 * surface out, so the direction flips on the next frame without a reload and without the JavaScript thread ever
 * touching `FabricHost`. The persisted choice is applied the same way once before the bundle loads.
 *
 * `recordFrameTick` is a second, separate clock: `FrameClock` decides whether the *paint* — `takeFrame` plus the
 * renderer's present — happens at all this iteration, which `deliverInput`'s per-input frame timing does not need
 * to know about. See *Frame clock* in docs/cpp-toolchain.md for why the two are independent.
 *
 * `takeFrame` is where the frame journal of #345 sees its dirty edge, at the tick's own time: a tick that damaged
 * nothing presents nothing, so it opens no interval.
 * `recordPaintStart`/`recordPaintEnd` bracket the paint span `WindowMain` runs between `takeFrame` and the
 * renderer's present, and `closeJournalFrame` closes the interval once a `wp_presentation` result exists for it.
 * `deliverInput` feeds the batch's size to `FrameJournal::recordInput` before dispatching, which is what makes
 * an injected input event traceable to the presented frame that answered it: the closed frame's log line names
 * how many input events the window had received but no presented frame had yet answered when its dirty edge
 * fired. See *Frame journal* in docs/cpp-toolchain.md.
 *
 * Shutdown contract: destruction stops the surface, drains the JavaScript thread so the queued unmount runs while
 * the scheduler delegate is still alive, and only then destroys the Fabric host and the instance, in that order.
 */
class WindowSession final {
public:
    /** `applicationKey` is `--module`'s; `FabricHost::runApplication` says what an absent one runs. */
    WindowSession(const std::string& bundlePath, std::optional<std::string> applicationKey, WindowSize size,
                  double scale, const std::string& asyncStorageDatabasePath,
                  std::optional<std::string> initialActivationUrl, std::string assetsDirectory,
                  const ToplevelState& initialToplevelState);
    WindowSession(const WindowSession&) = delete;
    WindowSession(WindowSession&&) = delete;
    WindowSession& operator=(const WindowSession&) = delete;
    WindowSession& operator=(WindowSession&&) = delete;
    ~WindowSession() noexcept;

    /** `size` in logical units; `scale` is the output scale Yoga rounds frames to and `Dimensions` reports. */
    void resize(WindowSize size, double scale);

    /**
     * Registers the seat's `zwp_text_input_v3` with the focus model, so the compositor's text input is enabled
     * exactly while a text component holds focus. Null when the compositor advertises no text-input manager.
     */
    void setTextInputFocusSink(TextInputFocusSink* textInputFocusSink);
    void deliverInput(std::vector<InputEvent> events);

    /**
     * The loop is about to sleep because it has nothing to do (#711). Whatever counts frame time in the next
     * `deliverInput` starts there, so it advances by one frame of `framePeriod` and not by the whole sleep; only the
     * caret blink and `scrollEventThrottle` count the sleep itself.
     */
    void recordIdleWait(std::chrono::nanoseconds framePeriod);

    /** `FabricHost::needsEveryFrame` and `FabricHost::millisecondsUntilCaretBlink`: what bounds that sleep. */
    bool needsEveryFrame() const;
    /** Whether the next frame has damage to paint, which is what an early turn (#1005) draws for. */
    bool hasSceneDamage() const;
    std::optional<double> millisecondsUntilCaretBlink() const;

    /** The desktop portal's connection, for the same sleep to wait on; -1 when there is none. */
    int appearanceDescriptor() const noexcept;

    /**
     * Feeds an activation URL to `Linking` (#363): this process's own launch `argv`, seeded once before the
     * bundle loads, or a later instance's forwarded `argv`, delivered as it arrives. See `ActivationModel`.
     */
    void deliverActivationUrl(const std::string& url);

    /**
     * Feeds the window's `xdg_toplevel` state to `AppState` (#765), once per frame; `AppStateModel` emits only when
     * the activation or the suspension actually changed. The caret follows the activation, once there has been one: a
     * compositor that never activates a window leaves its caret blinking.
     */
    void deliverToplevelState(const ToplevelState& state);

    /**
     * Runs the frame's UI work and `FabricHost::tickAnimations` before a paint. An early turn (#1005) comes here only
     * when it has damage to paint, and leaves JavaScript's `requestAnimationFrame` to the refresh. Worklet frame
     * callbacks and animations, which follow elapsed time, run in it.
     */
    void tickAnimations(std::chrono::steady_clock::time_point now, bool isEarlyTurn);

    /**
     * Feeds one `WaylandWindow::waitForRedraw` outcome to the frame clock and returns its draw decision. `source`
     * is `Callback` when `WaylandWindow::hasFrameCallbackFired` was true and `Timer` otherwise; the pending-work
     * flag `FrameClock` gates both on is computed here from the Fabric host and the React host's frame requests, so
     * the caller only has to say which frame source woke it.
     */
    FrameClock::Tick recordFrameTick(FrameClock::Source source, std::chrono::steady_clock::time_point now);

    /**
     * Delegates to `FrameClock::recordDrawOutcome` after every draw `recordFrameTick` asked for. A submitted frame
     * also fires `onShow` for the `<Modal>`s it painted first (ADR-0005); a failed one leaves them for the next.
     */
    void recordDrawOutcome(bool presented);
    SceneFrame takeFrame(std::chrono::steady_clock::time_point now);
    bool hasReportedFatalError() const;

    /** The bundle asked to be reloaded (#81); the window answers by replacing this session with a new one. */
    bool isReloadRequested() const;

    /**
     * Brackets the paint span the caller runs between `takeFrame` and the renderer's present. Both are no-ops
     * when the frame journal has no open interval, which is a frame that damaged nothing.
     */
    void recordPaintStart(std::chrono::steady_clock::time_point now);
    void recordPaintEnd(std::chrono::steady_clock::time_point now);

    /**
     * Closes the frame journal's open interval, if any, against a `wp_presentation` result. `std::nullopt` is the
     * idle-boundary outcome — nothing was dirty since the last close — not an error.
     */
    std::optional<FrameJournal::ClosedFrame> closeJournalFrame(uint64_t presentedNanoseconds);
    /** A presentation the compositor discarded: abandons the open interval so no latency reads across it. */
    void reportJournalDiscontinuity();
    FrameJournal::Summary frameJournalSummary() const;

    /**
     * The three questions the automation channel (#214) asks of a running session: the committed tree, copied
     * out under the mounting manager's mutex exactly as `takeFrame` is; a real block of the JavaScript thread;
     * and whether the bundle called `globalThis.__rnlMarkTestPassed()`. Called from the frame thread, between
     * frames. See *The automation channel* in docs/cpp-toolchain.md.
     */
    SceneNodes visualTreeNodes() const;

    /** `FabricHost::takeAccessibilityChanges`, for `ListAccessibilityChanges` (#264). */
    std::vector<AccessibilityChange> takeAccessibilityChanges();
    void blockJavaScriptThread(std::chrono::milliseconds duration);
    bool hasMarkedTestPassed() const;

    /**
     * Liveness counters for the frame clock. There is no Tracy integration yet; this is a plain getter until one
     * exists.
     */
    const FrameClock& frameClock() const noexcept;

private:
    /**
     * Applies the portal's answer before the bundle runs, so a module-scope `Appearance.getColorScheme()` already
     * sees the desktop's scheme rather than `kFallbackColorScheme` followed by a change event one frame later.
     */
    void seedColorScheme();

    /** Lays the surface out in the direction `I18nManager`'s choices last asked for, if they changed (#72). */
    void applyLayoutDirectionChange();
    double takeFrameMilliseconds();
    bool hasPendingWork() const;

    ReactHost reactHost_;
#ifdef RNL_ENABLE_APPEARANCE_PORTAL
    AppearancePortal appearancePortal_;
#endif
    std::unique_ptr<FabricHost> fabricHost_;
    std::chrono::steady_clock::time_point lastFrameTime_{std::chrono::steady_clock::now()};
    std::optional<double> idleFrameMilliseconds_;
    bool hasBeenActivated_{false};
    bool isWindowActive_{true};
    FrameClock frameClock_;
    FrameJournal frameJournal_;
    EventTimeMapper eventTimeMapper_;
};

} // namespace react_native_linux
