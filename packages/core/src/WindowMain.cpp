#include "AutomationProtocol.h"
#include "AutomationServer.h"
#include "FrameClock.h"
#include "FrameJournal.h"
#include "FrameProfiling.h"
#include "FrameTiming.h"
#include "FrameWake.h"
#include "InputPipeline.h"
#include "LinuxMountingManager.h"
#include "OutputScale.h"
#include "RendererLadder.h"
#include "ResourceResolver.h"
#include "RetainedScene.h"
#include "ScenePainter.h"
#include "SharedMemoryRasterRenderer.h"
#include "SingleInstanceActivation.h"
#ifdef RNL_ENABLE_SINGLE_INSTANCE_ACTIVATION
#include "SingleInstanceCoordinator.h"
#endif
#include "SkiaVulkanRenderer.h"
#include "StartupActivationToken.h"
#include "SurfaceCommitGate.h"
#include "TextInputClient.h"
#include "ThermalSampler.h"
#include "TitleBarPainter.h"
#include "ToplevelState.h"
#include "WaylandWindow.h"
#ifdef RNL_ENABLE_WEBGPU_SHARING
#include "WebGPUReadback.h"
#endif
#include "WindowControlSequence.h"
#include "WindowDecorations.h"
#include "WindowRenderer.h"
#include "WindowSession.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkPaint.h"
#include "include/core/SkRRect.h"
#include "include/core/SkRect.h"
#include "include/core/SkScalar.h"

#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <filesystem>
#include <folly/json/dynamic.h>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <ostream>
#include <poll.h>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {

constexpr uint32_t kInitialWidth = 800;
constexpr uint32_t kInitialHeight = 600;
constexpr uint32_t kDefaultScreenshotFrames = 60;
// The frame-pacing inputs of #335. The fallback interval is the decision `FrameClock::fallbackInterval` makes
// from the window's activity, the machine's thermal state and the display's frame period; the thermal state is
// sampled from the kernel's thermal zones once a second on `ThermalSampler`'s own thread, because a sysfs read can
// stall for longer than a frame. The period it stretches is `FrameClock::pacingPeriod` (#703): an idle
// window polls for work at the display's own rate, so a 120 Hz display is not polled at 60 Hz. The stretch
// multipliers make the deactivated fallback three periods, while an activated window whose callbacks stopped is
// re-polled every period.
constexpr std::chrono::milliseconds kThermalSampleInterval{1'000};
// The longest an idle loop sleeps (#711). Everything it waits for wakes it, so this only bounds a wake that was missed.
constexpr std::chrono::milliseconds kMaximumIdleWait{1'000};
constexpr const char* kThermalRoot = "/sys/class/thermal";

std::filesystem::path thermalRoot() {
    const char* overriddenRoot = std::getenv("RNL_THERMAL_ROOT");

    return overriddenRoot == nullptr ? kThermalRoot : overriddenRoot;
}

constexpr SkColor kCardColor = SkColorSetRGB(0x33, 0x66, 0xCC);
constexpr SkScalar kCardInset = 64.0F;
constexpr SkScalar kCardCornerRadius = 24.0F;
constexpr std::string_view kFabricFlag = "--fabric";
constexpr std::string_view kModuleFlag = "--module";
constexpr std::string_view kScreenshotFlag = "--screenshot";
constexpr std::string_view kFramesFlag = "--frames";
constexpr std::string_view kFrameLogFlag = "--frame-log";
constexpr std::string_view kHoldUntilStdinClosesFlag = "--hold-until-stdin-closes";
constexpr std::string_view kImeDebugFlag = "--ime-debug";
// --ime-debug has no shadow tree and therefore no tag; one identifier for the one field it pretends to have.
constexpr int32_t kImeDebugFieldIdentifier = 1;
constexpr std::string_view kWindowDebugFlag = "--window-debug";
constexpr std::string_view kAutomationFlag = "--automation";
constexpr std::string_view kRendererFlag = "--renderer";
constexpr std::string_view kAppIdFlag = "--app-id";
constexpr std::string_view kTitleFlag = "--title";
constexpr std::string_view kAssetsFlag = "--assets";
constexpr std::string_view kForceClientDecorationsFlag = "--force-client-decorations";
constexpr std::string_view kNoDecorationsFlag = "--no-decorations";
constexpr std::string_view kTransparentBackgroundFlag = "--transparent-background";
constexpr std::string_view kDefaultTitle = "react-native-linux";
constexpr std::string_view kDefaultApplicationIdentifier = "react-native-linux";
constexpr int kPrimaryPointerButton = 0;
constexpr int kSecondaryPointerButton = 2;
constexpr std::string_view kInjectProtocolErrorFlag = "--inject-protocol-error";
constexpr std::string_view kInjectProtocolErrorAfterFrameFlag = "--inject-protocol-error-after-frame";
constexpr std::string_view kInjectKeySequenceFlag = "--inject-key-sequence";
constexpr std::string_view kInjectWindowSequenceFlag = "--inject-window-sequence";
constexpr std::string_view kInjectRendererFailuresFlag = "--inject-renderer-failures";
constexpr std::string_view kWindowErrorSource = "rnl-window";
constexpr std::string_view kImeDebugSurroundingText = "react-native-linux";
constexpr int32_t kImeDebugCursorX = 64;
constexpr int32_t kImeDebugCursorY = 64;
constexpr int32_t kImeDebugCursorWidth = 2;
constexpr int32_t kImeDebugCursorHeight = 24;
constexpr uint64_t kNanosecondsPerSecond = 1'000'000'000;

/**
 * `--screenshot <path>` runs the ordinary loop and reads the last presented swapchain image back into a PNG, so
 * the picture it writes came through the real Vulkan and Wayland path rather than an offscreen surface.
 * `--frames` is how long the bundle is given to mount and settle before that frame is captured.
 * `--hold-until-stdin-closes` keeps the window running past that frame until standard input reaches end of file,
 * then captures the next one. The e2e driver (#719) closes that pipe once nothing more is injected, so a slow
 * startup can no longer end the run, taking cage and the injector with it, while input is still being injected.
 *
 * `--frame-log <path>` writes the `wp_presentation` measurements as JSON Lines: one record per presented frame
 * and a final summary line carrying the frame count, the discarded count and the p50, p95 and maximum frame
 * times. It is what the e2e driver's perf gate reads. See *Frame timing* in docs/cpp-toolchain.md.
 *
 * When a bundle is running, each presented frame's line is followed by the frame journal's own line for the same
 * event (#345) — the dirty-to-present latency, the paint span and the count of input events the frame answered,
 * when the frame closed an open interval — and the run ends with the journal's own summary line, beside
 * `FrameTiming`'s. See *Frame journal* in docs/cpp-toolchain.md.
 *
 * `--window-debug` is issue #218's manual proof, the same role `--ime-debug` plays for text composition: of the
 * desktop lifecycle contract's bits only activation and suspension reach JavaScript, through `AppState` (#765), so
 * this prints every transition `WaylandWindow`/`WaylandSeat` decode — maximized, fullscreen, resizing, tiled,
 * `wl_surface` enter/leave and keyboard focus included — to stdout, which is how a developer under a real
 * compositor (Hyprland, for instance, where activate/deactivate, maximize and multi-monitor `wl_surface.enter` are
 * all reachable) confirms the decode is correct end to end. See *Window host* in docs/cpp-toolchain.md.
 * It also arms one injected `VK_ERROR_OUT_OF_DATE_KHR` at the first acquire, so the swapchain recreation the
 * `VkResult` policy prescribes is exercised on every run of the flag rather than only when a compositor happens
 * to invalidate the swapchain.
 * On top of that it walks the four `SurfaceCommitFault` states, one per frame, printing the action
 * `SurfaceCommitGate` chose and the frame that presented afterwards. Each of them is a way a Wayland client ends
 * up mapped and never shown, and none has a trigger a developer can otherwise pull: no compositor withholds the
 * initial configure on request, and no driver starves an acquire to order. The proof the flag gives is that the
 * window comes back — a present after every injected state — rather than going blank. See *Surface commit
 * ordering* in docs/cpp-toolchain.md.
 *
 * `--inject-protocol-error` is #331's fault-injection hook: right after the window is up but before the first
 * frame, it acknowledges the initial configure a second time with a serial the compositor never sent, which
 * xdg-shell requires it to reject. It exists to prove that the rejection is reported through `reportNativeError`
 * — `[rnl-window] wayland protocol error: <interface>#<id> code <n> (<errno text>)` — instead of the bare "broken
 * pipe" the process used to exit with, even on the fatal-before-dispatch path: bring-up has not yet read the
 * socket, so a fatal renderer failure this early can otherwise report its own symptom (an unrecoverable
 * `VkResult`, say) before the Wayland cause is ever read — `WaylandWindow::reportPendingDisplayError` closes that
 * gap. `--inject-protocol-error-after-frame` injects the same rejection once a frame has already presented
 * instead, proving the ordinary path: `WaylandWindow::dispatchWithTimeout`'s own event loop reports it, with
 * nothing to catch. See *Window host* in docs/cpp-toolchain.md.
 *
 * `--inject-key-sequence "<sequence>"` is #340's virtual input method: `parseKeySequence`'s grammar paced one
 * token per interval across the frame loop, so a headless run composes into real fields — pre-edit, commit and
 * the `{SessionLeave}`/`{SessionEnter}` pair that replays a keyboard leave and enter. It exists because cage
 * runs no input method and cannot lose its only window's keyboard focus, which is precisely the two things the
 * composition e2e has to walk through. See *The compositor and input-method matrix* in docs/cpp-toolchain.md.
 *
 * `--inject-window-sequence "<sequence>"` is #430's window-control primitive: `parseWindowControlSequence`'s
 * grammar of replayed `xdg_toplevel.configure` events — an extent, a state array, or a drag interpolated between
 * two extents — paced one per interval across the frame loop. It exists because cage is a kiosk compositor: it
 * sizes its only window to the output and honours neither `set_maximized` nor `set_fullscreen`, so a second
 * extent and a window state are two more things no scenario can obtain from the compositor itself.
 *
 * `--inject-renderer-failures <count>` is #368's forced fallback: the first `count` rungs `bringUpRenderer`
 * attempts fail as if their bring-up had thrown, so a machine whose Vulkan works can still prove the window lands
 * on a lower rung and draws there. The renderer ladder record is neither read nor written under it, so a forced
 * fallback cannot become the next ordinary launch's starting rung. See *The renderer ladder (#368)* in
 * docs/cpp-toolchain.md.
 *
 * `--transparent-background` is #328's composite-alpha and premultiplication proof: it clears the scene to
 * `SK_ColorTRANSPARENT` instead of `kSceneBackgroundColor`, so whatever the swapchain's chosen composite alpha
 * and Skia's premultiplied output do with a real alpha channel is visible rather than hidden behind an opaque
 * clear every other run paints over it. See *Surface format and composite alpha* in docs/cpp-toolchain.md.
 *
 * `--module <key>` is the `AppRegistry` key the bundle runs (#777), the name the template's `linux` script bakes in
 * at init as Android's `getMainComponentName` does. Without it the window runs "main", the key Expo's
 * `registerRootComponent` registers, once the bundle has registered it; see `selectApplicationKey`.
 *
 * `--assets <directory>` is the application's assets directory the linux build writes (#696): `app.config` and
 * `fonts/`. Without it they are read from `assets` beside a bundle file, so a bundle a dev server serves needs it.
 */
struct WindowArguments {
    std::optional<std::string> bundlePath;
    std::optional<std::string> applicationKey;
    std::string assetsDirectory;
    std::optional<react_native_linux::RendererRung> forcedRung;
    std::optional<std::string> screenshotPath;
    std::optional<std::string> frameLogPath;
    std::string title{kDefaultTitle};
    std::string applicationIdentifier{kDefaultApplicationIdentifier};
    uint32_t frameCount{kDefaultScreenshotFrames};
    bool automation{false};
    bool holdUntilStdinCloses{false};
    bool forceClientDecorations{false};
    bool noDecorations{false};
    bool transparentBackground{false};
    bool imeDebug{false};
    bool windowDebug{false};
    bool injectProtocolError{false};
    bool injectProtocolErrorAfterFrame{false};
    std::optional<std::string> injectKeySequence;
    std::vector<react_native_linux::WindowControlStep> injectedWindowSteps;
    uint32_t injectedRendererFailures{0};
    std::string error;
};

/**
 * `--automation` opens the channel of issue #214: a line-delimited JSON socket under `XDG_RUNTIME_DIR` whose
 * path the window prints to the trace, so the e2e driver can ask what a screenshot cannot tell it — the errors
 * the runtime reported, the committed tree, and whether the bundle marked itself passed. Off unless the flag is
 * passed, so a shipped window never listens. See *The automation channel (#214)* in docs/cpp-toolchain.md.
 *
 * `pendingScreenshotPath` is why the dispatch lives in the frame loop rather than in the server: the picture
 * `TakeScreenshot` names only exists after the next present, so the request is armed on one iteration and
 * answered on a later one.
 */
struct AutomationChannel {
    std::optional<react_native_linux::AutomationServer> server;
    std::optional<std::string> pendingScreenshotPath;
    folly::dynamic rendererDescription;
};

/**
 * The virtual input method of #340's e2e. `--inject-key-sequence` takes `parseKeySequence`'s grammar — ordinary
 * keys, `{Preedit:...}` and `{Commit:...}` among them — and paces it one token per interval, so each token lands
 * in one frame. A composition token routes through the text-input session, exactly as the wire's
 * `preedit_string`/`commit_string`+`done` pair would, so the teardown and the serial gating are exercised and
 * not only the editor the run lands in; a key token's events join the frame's batch at the same entry the
 * compositor's events ride. `{SessionLeave}` and `{SessionEnter}` are the session's own wire events rather than
 * key events, replayed by hand: a compositor with one window cannot be made to take that window's keyboard
 * focus away, which is what a leave-and-enter under a real compositor is. See *The compositor and input-method
 * matrix* in docs/cpp-toolchain.md.
 */
class InjectedKeySequence final {
public:
    struct Step {
        std::vector<react_native_linux::InputEvent> events;
        std::optional<std::string> preedit;
        std::optional<std::string> commit;
        bool sessionLeave{false};
        bool sessionEnter{false};
    };

    explicit InjectedKeySequence(std::string sequence) : tokens_(react_native_linux::keySequenceTokens(sequence)) {}

    std::optional<Step> take(std::chrono::steady_clock::time_point now) {
        if (nextTokenIndex_ >= tokens_.size() || now - lastTokenTime_ < kInjectKeySequenceInterval) {
            return std::nullopt;
        }

        lastTokenTime_ = now;
        const std::string& token = tokens_[nextTokenIndex_++];

        if (token == kSessionLeaveToken) {
            return Step{.sessionLeave = true};
        }

        if (token == kSessionEnterToken) {
            return Step{.sessionEnter = true};
        }

        const std::vector<react_native_linux::InputEvent> events = react_native_linux::parseKeySequence(token);

        if (events.size() == 1 && events[0].kind == react_native_linux::InputEventKind::ImePreedit) {
            return Step{.events = events, .preedit = events[0].text};
        }

        if (events.size() == 1 && events[0].kind == react_native_linux::InputEventKind::ImeCommit) {
            return Step{.events = events, .commit = events[0].text};
        }

        return Step{.events = events};
    }

    bool isFinished() const { return nextTokenIndex_ >= tokens_.size(); }

private:
    static constexpr std::chrono::milliseconds kInjectKeySequenceInterval{200};
    static constexpr std::string_view kSessionLeaveToken = "{SessionLeave}";
    static constexpr std::string_view kSessionEnterToken = "{SessionEnter}";

    std::vector<std::string> tokens_;
    size_t nextTokenIndex_{0};
    std::chrono::steady_clock::time_point lastTokenTime_{std::chrono::steady_clock::now()};
};

/**
 * The window-control primitive of #430, paced exactly as `InjectedKeySequence` paces input: one replayed
 * `xdg_toplevel.configure` per interval across the frame loop, so each configure lands in its own frame and a
 * drag is a stream of configures rather than two discrete sizes. It exists for the same reason the key sequence
 * does — cage is a kiosk compositor, so no scenario can obtain a second extent, a maximized state or a
 * fullscreen state from the compositor itself. See *Window host* in docs/cpp-toolchain.md.
 */
class InjectedWindowSequence final {
public:
    explicit InjectedWindowSequence(std::vector<react_native_linux::WindowControlStep> steps)
        : steps_(std::move(steps)) {}

    std::optional<react_native_linux::WindowControlStep> take(std::chrono::steady_clock::time_point now) {
        if (!lastStepTime_.has_value()) {
            lastStepTime_ = now;
        }

        if (nextStepIndex_ >= steps_.size() || now - lastStepTime_.value() < kInjectWindowSequenceInterval) {
            return std::nullopt;
        }

        lastStepTime_ = now;

        return steps_[nextStepIndex_++];
    }

    bool isFinished() const { return nextStepIndex_ >= steps_.size(); }

    /**
     * When the next step falls due, if it changes the toplevel state: only those land mid-wait (#770), which is where
     * a compositor's configure arrives, so a size-only step of a drag still lands in its own frame.
     */
    std::optional<std::chrono::steady_clock::time_point>
    stateStepDue(const react_native_linux::ToplevelState& current) const {
        if (!lastStepTime_.has_value() || nextStepIndex_ >= steps_.size() || steps_[nextStepIndex_].state == current) {
            return std::nullopt;
        }

        return lastStepTime_.value() + kInjectWindowSequenceInterval;
    }

private:
    static constexpr std::chrono::milliseconds kInjectWindowSequenceInterval{100};

    std::vector<react_native_linux::WindowControlStep> steps_;
    size_t nextStepIndex_{0};
    // Armed by the first `take`, not at construction: cage answers the startup commit with a configure of its own
    // that the frame loop has not dispatched yet, and a step replayed ahead of it would be overwritten by it.
    std::optional<std::chrono::steady_clock::time_point> lastStepTime_;
};

/**
 * One sample of the clock `wp_presentation.clock_id` named, absent when there is no clock id, when it names
 * `CLOCK_MONOTONIC` — which `steady_clock` already is, so there is nothing to convert — and when the clock cannot
 * be read at all.
 */
std::optional<uint64_t> readPresentationClockNanoseconds(std::optional<uint32_t> presentationClockId) {
    if (!presentationClockId.has_value() || presentationClockId.value() == static_cast<uint32_t>(CLOCK_MONOTONIC)) {
        return std::nullopt;
    }

    timespec sample{};

    if (clock_gettime(static_cast<clockid_t>(presentationClockId.value()), &sample) != 0) {
        return std::nullopt;
    }

    return (static_cast<uint64_t>(sample.tv_sec) * kNanosecondsPerSecond) + static_cast<uint64_t>(sample.tv_nsec);
}

/**
 * Drain feedback in compositor order, matching each presentation or discard to its own request.
 *
 * The compositor's timestamps are in whatever clock `wp_presentation.clock_id` named, and the journal's dirty
 * edges come from `steady_clock`, so both clocks are sampled once per batch and the offset between them is
 * applied to every timestamp in it. See *Frame journal* in docs/cpp-toolchain.md.
 */
void writeFrameLines(std::ostream& frameLog, react_native_linux::WaylandWindow& window,
                     react_native_linux::WindowSession* session) {
    const std::vector<react_native_linux::WaylandWindow::PresentationEvent> events = window.takePresentationEvents();

    if (events.empty()) {
        return;
    }

    const int64_t clockOffsetNanoseconds = react_native_linux::presentationClockOffsetNanoseconds(
        window.presentationClockId(), readPresentationClockNanoseconds(window.presentationClockId()),
        static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()));

    for (const auto& [feedbackId, frame] : events) {
        std::optional<uint64_t> presentedNanoseconds;
        if (frame) {
            frameLog << react_native_linux::FrameTiming::formatFrameLine(*frame) << "\n";
            presentedNanoseconds =
                react_native_linux::toSteadyClockNanoseconds(frame->presentedNanoseconds, clockOffsetNanoseconds);
        }

        if (session == nullptr) {
            continue;
        }

        const auto closed = session->closeJournalFrame(feedbackId, presentedNanoseconds);

        if (closed.has_value()) {
            frameLog << react_native_linux::FrameJournal::formatClosedFrameLine(closed.value()) << "\n";
        }
    }
}

/**
 * `--ime-debug` is what proves `zwp_text_input_v3` before there is a `<TextInput>` to prove it with: it enables
 * the text input on the window itself as soon as the compositor gives it focus, reports a stub surrounding text
 * and a fixed caret rectangle so an input method has somewhere to put its candidate window, and prints every
 * composition batch. With fcitx5 running, typing CJK into the window prints the pre-edit as it is composed and
 * the commit that replaces it. See *IME* in docs/cpp-toolchain.md.
 */
class ImeDebugSink final : public react_native_linux::ImeSink {
public:
    void onImePreedit(const std::string& text, int32_t cursorBegin, int32_t cursorEnd) override {
        std::cout << "[rnl-ime] preedit \"" << text << "\" cursor " << cursorBegin << ".." << cursorEnd << std::endl;
    }

    void onImeCommit(const std::string& text) override {
        std::cout << "[rnl-ime] commit \"" << text << "\"" << std::endl;
    }

    void onImeDeleteSurrounding(uint32_t beforeLength, uint32_t afterLength) override {
        std::cout << "[rnl-ime] delete-surrounding before " << beforeLength << " after " << afterLength << std::endl;
    }
};

void enableImeDebug(react_native_linux::TextInputClient* textInput) {
    if (textInput == nullptr || !textInput->isFocused() || textInput->isEnabled()) {
        return;
    }

    const std::string surroundingText(kImeDebugSurroundingText);
    const int32_t cursor = static_cast<int32_t>(surroundingText.size());

    // Every request is cached until the flush, which is what puts the field, its content type, its text and its
    // caret on the wire as one batch.
    textInput->focusField(kImeDebugFieldIdentifier, react_native_linux::TextInputContentPurpose::Normal);
    textInput->setSurroundingText(surroundingText, cursor, cursor);
    textInput->setCursorRectangle(kImeDebugCursorX, kImeDebugCursorY, kImeDebugCursorWidth, kImeDebugCursorHeight);
    textInput->flushTextInput();

    std::cout << "[rnl-ime] enabled on the focused surface" << std::endl;
}

std::string describeMissingValue(std::string_view flag) {
    if (flag == kFabricFlag) {
        return "--fabric requires a bundle path";
    }

    if (flag == kModuleFlag) {
        return "--module requires an AppRegistry key";
    }

    if (flag == kScreenshotFlag) {
        return "--screenshot requires an output path";
    }

    if (flag == kFrameLogFlag) {
        return "--frame-log requires an output path";
    }

    if (flag == kRendererFlag) {
        return "--renderer requires one of preferred-vulkan, alternate-vulkan, software-vulkan, raster";
    }

    if (flag == kAppIdFlag) {
        return "--app-id requires an application identifier";
    }

    if (flag == kInjectKeySequenceFlag) {
        return "--inject-key-sequence requires a key sequence";
    }

    if (flag == kInjectWindowSequenceFlag) {
        return "--inject-window-sequence requires a window control sequence";
    }

    if (flag == kTitleFlag) {
        return "--title requires a window title";
    }

    if (flag == kAssetsFlag) {
        return "--assets requires the application's assets directory";
    }

    if (flag == kInjectRendererFailuresFlag) {
        return "--inject-renderer-failures requires a positive rung count";
    }

    return "--frames requires a positive frame count";
}

std::optional<uint32_t> parsePositiveCount(std::string_view value) {
    uint32_t count = 0;
    const std::from_chars_result parsed = std::from_chars(value.data(), value.data() + value.size(), count);

    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() || count == 0) {
        return std::nullopt;
    }

    return count;
}

WindowArguments parseArguments(std::span<char*> arguments) {
    WindowArguments parsed;

    for (size_t index = 1; index < arguments.size(); ++index) {
        const std::string_view flag = arguments[index];

        if (flag == kImeDebugFlag) {
            parsed.imeDebug = true;

            continue;
        }

        if (flag == kWindowDebugFlag) {
            parsed.windowDebug = true;

            continue;
        }

        if (flag == kAutomationFlag) {
            parsed.automation = true;

            continue;
        }

        if (flag == kForceClientDecorationsFlag) {
            parsed.forceClientDecorations = true;

            continue;
        }

        if (flag == kInjectProtocolErrorFlag) {
            parsed.injectProtocolError = true;

            continue;
        }

        if (flag == kInjectProtocolErrorAfterFrameFlag) {
            parsed.injectProtocolErrorAfterFrame = true;

            continue;
        }

        if (flag == kNoDecorationsFlag) {
            parsed.noDecorations = true;

            continue;
        }

        if (flag == kHoldUntilStdinClosesFlag) {
            parsed.holdUntilStdinCloses = true;

            continue;
        }

        if (flag == kTransparentBackgroundFlag) {
            parsed.transparentBackground = true;

            continue;
        }

        if (flag != kFabricFlag && flag != kModuleFlag && flag != kScreenshotFlag && flag != kFramesFlag &&
            flag != kFrameLogFlag && flag != kRendererFlag && flag != kAppIdFlag && flag != kTitleFlag &&
            flag != kAssetsFlag && flag != kInjectKeySequenceFlag && flag != kInjectWindowSequenceFlag &&
            flag != kInjectRendererFailuresFlag) {
            // Not a flag at all: the desktop entry's `Exec=... %u` expansion for single-instance activation
            // (#363) hands this process a bare URL, with no `--` of its own. Nothing here consumes it — the
            // single-instance check reads the *original* argv directly, ahead of this parse — so it is not an
            // error, only not a flag this parser has anything to do with.
            if (!flag.starts_with("--")) {
                continue;
            }

            parsed.error = "unknown argument " + std::string(flag);

            return parsed;
        }

        if (index + 1 >= arguments.size()) {
            parsed.error = describeMissingValue(flag);

            return parsed;
        }

        const std::string_view value = arguments[index + 1];
        ++index;

        if (flag == kFabricFlag) {
            parsed.bundlePath = std::string(value);
        } else if (flag == kModuleFlag) {
            parsed.applicationKey = std::string(value);
        } else if (flag == kScreenshotFlag) {
            parsed.screenshotPath = std::string(value);
        } else if (flag == kFrameLogFlag) {
            parsed.frameLogPath = std::string(value);
        } else if (flag == kRendererFlag) {
            parsed.forcedRung = react_native_linux::parseRendererRung(value);

            if (!parsed.forcedRung.has_value()) {
                parsed.error = describeMissingValue(kRendererFlag);

                return parsed;
            }
        } else if (flag == kAppIdFlag) {
            // The identifier names the desktop file and the AsyncStorage directory, so it must stay one component.
            if (value.find('/') != std::string_view::npos || value == "." || value == "..") {
                parsed.error = "--app-id must be a single path component, not '" + std::string(value) + "'";

                return parsed;
            }

            parsed.applicationIdentifier = std::string(value);
        } else if (flag == kInjectKeySequenceFlag) {
            parsed.injectKeySequence = std::string(value);
        } else if (flag == kInjectWindowSequenceFlag) {
            react_native_linux::WindowControlSequence sequence = react_native_linux::parseWindowControlSequence(value);

            if (!sequence.error.empty()) {
                parsed.error = sequence.error;

                return parsed;
            }

            parsed.injectedWindowSteps = std::move(sequence.steps);
        } else if (flag == kTitleFlag) {
            parsed.title = std::string(value);
        } else if (flag == kAssetsFlag) {
            parsed.assetsDirectory = std::string(value);
        } else {
            const std::optional<uint32_t> count = parsePositiveCount(value);

            if (!count.has_value()) {
                parsed.error = describeMissingValue(flag);

                return parsed;
            }

            (flag == kInjectRendererFailuresFlag ? parsed.injectedRendererFailures : parsed.frameCount) = count.value();
        }
    }

    return parsed;
}

constexpr size_t kDiscardedInputBytes = 256;

/** True once standard input is at end of file; whatever arrives before that is read and dropped. */
bool isStandardInputClosed() {
    pollfd standardInput{.fd = STDIN_FILENO, .events = POLLIN, .revents = 0};

    if (poll(&standardInput, 1, 0) <= 0) {
        return false;
    }

    std::array<char, kDiscardedInputBytes> discarded{};

    return read(STDIN_FILENO, discarded.data(), discarded.size()) <= 0;
}

bool isCaptureFrameReached(const WindowArguments& arguments, uint32_t elapsedFrames) {
    return arguments.screenshotPath.has_value() && elapsedFrames + 1 >= arguments.frameCount &&
           (!arguments.holdUntilStdinCloses || isStandardInputClosed());
}

/**
 * Unconditional and independent of `--window-debug`: the e2e driver (#304) waits for this line before the first
 * keyboard step, so it has to survive whether or not a developer asked for the full debug trace. The tag is
 * `[rnl-focus]`, not `[rnl-window]`, because `ERROR_TRACE_PATTERNS` in `scripts/e2e/scenario.ts` treats any
 * `[rnl-window]` line as a fault — this one fires on the ordinary, expected first `wl_keyboard.enter` and must
 * not trip that gate. It prints once, because the driver only ever waits for focus to arrive, never to leave.
 */
void announceKeyboardFocusOnce(react_native_linux::WaylandWindow& window, bool& keyboardFocusAnnounced) {
    if (!keyboardFocusAnnounced && window.hasKeyboardFocus()) {
        keyboardFocusAnnounced = true;
        std::cout << "[rnl-focus] keyboard entered" << std::endl;
    }
}

/**
 * Unconditional for the same reason (#752): the e2e driver waits for this line before a scenario's first step. The
 * window binds `wl_pointer` only once the seat advertises a pointer, which under the rig is when `rnl_inject`
 * creates its virtual one, and the compositor delivers a button sent before that bind to no one. `hasPointer` turns
 * true only once the compositor has answered a sync sent after the bind, so it has processed the request before any
 * step the line releases.
 */
void announcePointerOnce(react_native_linux::WaylandWindow& window, bool& pointerAnnounced) {
    if (!pointerAnnounced && window.hasPointer()) {
        pointerAnnounced = true;
        std::cout << "[rnl-seat] pointer bound" << std::endl;
    }
}

void printWindowDebugTransitions(react_native_linux::WaylandWindow& window, bool& lastKeyboardFocus,
                                 uint32_t& lastOutputEnterCount, uint32_t& lastOutputLeaveCount) {
    if (window.takeStateChange()) {
        const react_native_linux::ToplevelState state = window.toplevelState();
        std::cout << "[rnl-window] state activated=" << state.activated << " maximized=" << state.maximized
                  << " fullscreen=" << state.fullscreen << " resizing=" << state.resizing
                  << " tiled=" << react_native_linux::isEffectivelyTiled(state) << std::endl;
    }

    const bool keyboardFocus = window.hasKeyboardFocus();

    if (keyboardFocus != lastKeyboardFocus) {
        std::cout << "[rnl-window] keyboard " << (keyboardFocus ? "enter" : "leave") << std::endl;
        lastKeyboardFocus = keyboardFocus;
    }

    const uint32_t outputEnterCount = window.outputEnterCount();
    const uint32_t outputLeaveCount = window.outputLeaveCount();

    if (outputEnterCount != lastOutputEnterCount || outputLeaveCount != lastOutputLeaveCount) {
        std::cout << "[rnl-window] surface enter=" << outputEnterCount << " leave=" << outputLeaveCount << std::endl;
        lastOutputEnterCount = outputEnterCount;
        lastOutputLeaveCount = outputLeaveCount;
    }
}

constexpr std::array<react_native_linux::SurfaceCommitFault, 4> kInjectedSurfaceCommitFaults{
    react_native_linux::SurfaceCommitFault::CommitBeforeConfigure,
    react_native_linux::SurfaceCommitFault::BufferExtentMismatch,
    react_native_linux::SurfaceCommitFault::AcquireStarvation,
    react_native_linux::SurfaceCommitFault::ContentUpdateDiscarded,
};

/**
 * One fault every other frame, so the frame between two of them is an ordinary one and its present is the proof
 * the window recovered rather than a present the fault itself happened to allow.
 */
constexpr uint32_t kFramesPerInjectedFault = 2;

void injectNextSurfaceCommitFault(react_native_linux::SkiaVulkanRenderer& renderer, uint32_t& injectedFaultCount) {
    if (injectedFaultCount >= kInjectedSurfaceCommitFaults.size() * kFramesPerInjectedFault) {
        return;
    }

    const uint32_t step = injectedFaultCount;

    ++injectedFaultCount;

    if (step % kFramesPerInjectedFault != 0) {
        return;
    }

    const react_native_linux::SurfaceCommitFault fault = kInjectedSurfaceCommitFaults[step / kFramesPerInjectedFault];

    renderer.injectSurfaceCommitFaultOnNextFrame(fault);
    std::cout << "[rnl-window] injecting surface-commit fault " << react_native_linux::describeSurfaceCommitFault(fault)
              << std::endl;
}

void printSurfaceCommitOutcome(const react_native_linux::SkiaVulkanRenderer& renderer, bool presented) {
    std::cout << "[rnl-window] surface-commit "
              << react_native_linux::describeSurfaceCommitAction(renderer.lastSurfaceCommitAction())
              << (presented ? " presented" : " attached nothing") << std::endl;
}

folly::dynamic answerSessionCommand(react_native_linux::AutomationCommand command,
                                    const react_native_linux::AutomationRequest& request,
                                    react_native_linux::WindowSession& session) {
    if (command == react_native_linux::AutomationCommand::DumpVisualTree) {
        return react_native_linux::describeVisualTree(session.visualTreeNodes());
    }

    if (command == react_native_linux::AutomationCommand::DumpAccessibilityTree) {
        return react_native_linux::describeAccessibilityTree(session.visualTreeNodes());
    }

    if (command == react_native_linux::AutomationCommand::ListAccessibilityChanges) {
        return react_native_linux::describeAccessibilityChanges(session.takeAccessibilityChanges());
    }

    if (command == react_native_linux::AutomationCommand::HangForTesting) {
        session.blockJavaScriptThread(std::chrono::milliseconds(request.hangMilliseconds));

        return folly::dynamic::object("milliseconds", request.hangMilliseconds);
    }

    return folly::dynamic::object("passed", session.hasMarkedTestPassed());
}

void answerAutomationRequest(AutomationChannel& automation, const react_native_linux::AutomationRequest& request,
                             react_native_linux::WindowRenderer& renderer, react_native_linux::WindowSession* session) {
    if (request.command == react_native_linux::AutomationCommand::ListErrors) {
        automation.server->sendResponse(react_native_linux::formatAutomationResponse(
            request.command, react_native_linux::describeErrors(react_native_linux::automationErrorLog().list())));

        return;
    }

    if (request.command == react_native_linux::AutomationCommand::DescribeRenderer) {
        automation.server->sendResponse(
            react_native_linux::formatAutomationResponse(request.command, automation.rendererDescription));

        return;
    }

    if (request.command == react_native_linux::AutomationCommand::TakeScreenshot) {
        renderer.captureNextFrame(request.screenshotPath);
        automation.pendingScreenshotPath = request.screenshotPath;

        return;
    }

    if (session == nullptr) {
        automation.server->sendResponse(react_native_linux::formatAutomationFailure("no bundle is running"));

        return;
    }

    automation.server->sendResponse(react_native_linux::formatAutomationResponse(
        request.command, answerSessionCommand(request.command, request, *session)));
}

/**
 * One request per frame, at most: the channel is an assertion surface rather than a data path, and answering one
 * line per iteration keeps a driver that floods it from starving the frame loop it is measuring.
 */
void serveAutomation(AutomationChannel& automation, react_native_linux::WindowRenderer& renderer,
                     react_native_linux::WindowSession* session) {
    if (automation.pendingScreenshotPath.has_value()) {
        if (renderer.hasPendingCapture()) {
            return;
        }

        automation.server->sendResponse(react_native_linux::formatAutomationResponse(
            react_native_linux::AutomationCommand::TakeScreenshot,
            folly::dynamic::object("path", automation.pendingScreenshotPath.value())));
        automation.pendingScreenshotPath.reset();
    }

    const std::optional<std::string> line = automation.server->takeRequestLine();

    if (!line.has_value()) {
        return;
    }

    const react_native_linux::AutomationRequestParse parsed = react_native_linux::parseAutomationRequest(line.value());

    if (!parsed.request.has_value()) {
        automation.server->sendResponse(react_native_linux::formatAutomationFailure(parsed.error));

        return;
    }

    answerAutomationRequest(automation, parsed.request.value(), renderer, session);
}

std::string_view decorationModeName(react_native_linux::DecorationMode mode) {
    switch (mode) {
    case react_native_linux::DecorationMode::Client:
        return "client";
    case react_native_linux::DecorationMode::Bare:
        return "bare";
    default:
        return "server";
    }
}

/**
 * Everything the drawn title bar needs that is not in `WindowDecorations`: where the content starts, whether the
 * bar has changed since it was last painted, and the two-press memory the double-click-to-maximize rule keeps.
 * Under server-side decorations `mode` stays `Server`, `content.topOffset` stays zero and none of the routing or
 * painting below does anything at all — one code path, with the bar's height as its only variable.
 */
struct WindowChrome {
    react_native_linux::DecorationMetrics metrics;
    react_native_linux::DoubleClickDetector doubleClick;
    react_native_linux::PointerCapture pointerCapture;
    react_native_linux::DecorationMode mode{react_native_linux::DecorationMode::Server};
    react_native_linux::ContentExtent content{};
    bool wasActive{false};
    bool isFullscreen{false};
    bool isRepaintNeeded{true};
};

void refreshChrome(WindowChrome& chrome, react_native_linux::WaylandWindow& window) {
    const react_native_linux::DecorationMode mode = window.decorationMode();
    const react_native_linux::WindowSize size = window.size();
    const react_native_linux::ToplevelState state = window.toplevelState();
    const react_native_linux::ContentExtent content =
        react_native_linux::contentExtentOf(mode, state.fullscreen, chrome.metrics, size.width, size.height);
    const bool isActive = state.activated;

    // `content.height` joins `content.width` here for the same reason fullscreen took a parameter of its own on
    // `contentExtentOf` (#374): entering or leaving fullscreen can drop or restore the bar's inset without the
    // window's own width or height changing, and a stale `topOffset` would shift the paint and the pointer
    // mapping out of step with what the Fabric root was actually laid out at.
    chrome.isRepaintNeeded = chrome.isRepaintNeeded || mode != chrome.mode || isActive != chrome.wasActive ||
                             content.width != chrome.content.width || content.height != chrome.content.height;

    if (mode != chrome.mode || state.fullscreen != chrome.isFullscreen) {
        chrome.pointerCapture.release();
    }

    chrome.mode = mode;
    chrome.content = content;
    chrome.wasActive = isActive;
    chrome.isFullscreen = state.fullscreen;
}

uint64_t steadyMilliseconds() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

bool carriesSurfacePoint(react_native_linux::InputEventKind kind) {
    return kind == react_native_linux::InputEventKind::TouchDown ||
           kind == react_native_linux::InputEventKind::TouchMove ||
           kind == react_native_linux::InputEventKind::PointerMotion ||
           kind == react_native_linux::InputEventKind::PointerButtonPress ||
           kind == react_native_linux::InputEventKind::PointerButtonRelease ||
           kind == react_native_linux::InputEventKind::PointerScrollContinuous ||
           kind == react_native_linux::InputEventKind::PointerScrollDiscrete ||
           kind == react_native_linux::InputEventKind::PointerScrollStop;
}

/** The trace name of a resize-gutter hit — the acceptance of #367 names the edge, so the line does too. */
std::string_view decorationHitName(react_native_linux::DecorationHit hit) {
    switch (hit) {
    case react_native_linux::DecorationHit::ResizeTop:
        return "top";
    case react_native_linux::DecorationHit::ResizeBottom:
        return "bottom";
    case react_native_linux::DecorationHit::ResizeLeft:
        return "left";
    case react_native_linux::DecorationHit::ResizeRight:
        return "right";
    case react_native_linux::DecorationHit::ResizeTopLeft:
        return "top-left";
    case react_native_linux::DecorationHit::ResizeTopRight:
        return "top-right";
    case react_native_linux::DecorationHit::ResizeBottomLeft:
        return "bottom-left";
    case react_native_linux::DecorationHit::ResizeBottomRight:
        return "bottom-right";
    default:
        return "none";
    }
}

void activateDecoration(react_native_linux::WaylandWindow& window, WindowChrome& chrome,
                        react_native_linux::DecorationHit hit) {
    if (hit == react_native_linux::DecorationHit::Close) {
        std::cout << "[rnl-decorations] close" << std::endl;
        window.requestClose();

        return;
    }

    if (hit == react_native_linux::DecorationHit::Minimize) {
        window.minimize();

        return;
    }

    if (hit == react_native_linux::DecorationHit::Maximize) {
        window.toggleMaximized();

        return;
    }

    if (hit == react_native_linux::DecorationHit::Drag) {
        if (chrome.doubleClick.recordPress(steadyMilliseconds())) {
            window.toggleMaximized();

            return;
        }

        // The e2e trace of #367: the request is what the acceptance names, and the line is how a scenario
        // proves it was sent — the compositor's own answer (a grab, or a quiet no-op on a kiosk) is invisible
        // to the client either way.
        std::cout << "[rnl-decorations] move" << std::endl;
        window.startInteractiveMove();

        return;
    }

    std::cout << "[rnl-decorations] resize " << decorationHitName(hit) << std::endl;
    window.startInteractiveResize(react_native_linux::resizeEdgeOfHit(hit));
}

/**
 * Splits one frame's events into the chrome's and the application's. A pointer event over the bar or the resize
 * gutter never reaches the scene — the compositor takes over the pointer the instant `xdg_toplevel.move` or
 * `.resize` is sent, so forwarding it as well would leave a press the application never sees released — and
 * everything below the bar is translated into the content's coordinate system, which is the same shift the paint
 * applies to the canvas.
 *
 * The hit test alone only says where an event landed, not which side owns the gesture: `chrome.pointerCapture`
 * is what makes a press that starts in the content keep reaching the content through a drag that ends on the
 * bar, and symmetrically for a press that starts on the bar, per #399.
 */
std::vector<react_native_linux::InputEvent> routeDecorationInput(react_native_linux::WaylandWindow& window,
                                                                 WindowChrome& chrome,
                                                                 std::vector<react_native_linux::InputEvent> events) {
    if (!react_native_linux::isChromeActive(chrome.mode, chrome.isFullscreen)) {
        return events;
    }

    const react_native_linux::WindowSize size = window.size();
    const bool isTiled = react_native_linux::isEffectivelyTiled(window.toplevelState());
    std::vector<react_native_linux::InputEvent> contentEvents;

    for (const react_native_linux::InputEvent& event : events) {
        if (!carriesSurfacePoint(event.kind)) {
            contentEvents.push_back(event);

            continue;
        }

        const react_native_linux::DecorationHit hit = react_native_linux::hitTestDecorations(
            chrome.metrics, size.width, size.height, isTiled, static_cast<float>(event.surfacePoint.x),
            static_cast<float>(event.surfacePoint.y));

        const bool isPrimaryPress = event.kind == react_native_linux::InputEventKind::PointerButtonPress &&
                                    event.button == kPrimaryPointerButton;
        const bool isSecondaryPress = event.kind == react_native_linux::InputEventKind::PointerButtonPress &&
                                      event.button == kSecondaryPointerButton;
        const bool isPrimaryRelease = event.kind == react_native_linux::InputEventKind::PointerButtonRelease &&
                                      event.button == kPrimaryPointerButton;
        const bool touchDown = event.kind == react_native_linux::InputEventKind::TouchDown;
        const bool routedToContent = react_native_linux::isTouchEvent(event)
                                         ? !touchDown || hit == react_native_linux::DecorationHit::Content
                                         : chrome.pointerCapture.routeToContent(hit, isPrimaryPress, isPrimaryRelease);

        if (!routedToContent) {
            if (isPrimaryPress || touchDown) {
                activateDecoration(window, chrome, hit);
            } else if (isSecondaryPress && hit == react_native_linux::DecorationHit::Drag) {
                std::cout << "[rnl-decorations] window-menu " << event.surfacePoint.x << "," << event.surfacePoint.y
                          << std::endl;
                window.showWindowMenu(static_cast<int32_t>(event.surfacePoint.x),
                                      static_cast<int32_t>(event.surfacePoint.y));
            }

            continue;
        }

        react_native_linux::InputEvent contentEvent = event;
        contentEvent.surfacePoint.y -= chrome.content.topOffset;
        contentEvents.push_back(contentEvent);
    }

    return contentEvents;
}

double outputScaleOf(const react_native_linux::WaylandWindow& window) {
    return static_cast<double>(window.preferredScale()) / react_native_linux::kFractionalScaleDenominator;
}

/**
 * Runs `paint` with the canvas scaled to the output scale and shifted below the bar, then draws the bar over it.
 * The damage the renderer accumulates is in buffer pixels, so it is scaled back to surface units and then shifted
 * into content ones on the way in — the one place, besides the canvas transform, where the coordinate systems
 * meet.
 */
void paintDecoratedFrame(SkCanvas& canvas, const WindowChrome& chrome, const react_native_linux::WaylandWindow& window,
                         const react_native_linux::SceneDamage& bufferDamage,
                         const std::function<void(SkCanvas&, const react_native_linux::SceneDamage&)>& paint) {
    const auto scale = static_cast<SkScalar>(outputScaleOf(window));
    react_native_linux::SceneDamage contentDamage = react_native_linux::scaleDamageOutward(
        bufferDamage, react_native_linux::kFractionalScaleDenominator, window.preferredScale());

    for (facebook::react::Rect& rectangle : contentDamage) {
        rectangle.origin.y -= chrome.content.topOffset;
    }

    canvas.save();
    canvas.scale(scale, scale);
    canvas.save();
    canvas.translate(0.0F, chrome.content.topOffset);
    paint(canvas, contentDamage);
    canvas.restore();

    if (react_native_linux::isChromeActive(chrome.mode, chrome.isFullscreen)) {
        react_native_linux::paintTitleBar(canvas,
                                          react_native_linux::layoutTitleBar(chrome.content.width, chrome.metrics),
                                          window.title(), chrome.wasActive);
    }

    canvas.restore();
}

void paintPlaceholderFrame(SkCanvas& canvas, react_native_linux::WindowSize size,
                           const react_native_linux::SceneDamage& /*damage*/) {
    canvas.clear(react_native_linux::kSceneBackgroundColor);

    const SkRect cardBounds = SkRect::MakeLTRB(kCardInset, kCardInset, static_cast<SkScalar>(size.width) - kCardInset,
                                               static_cast<SkScalar>(size.height) - kCardInset);

    SkPaint cardPaint;
    cardPaint.setColor(kCardColor);
    cardPaint.setAntiAlias(true);

    canvas.drawRRect(SkRRect::MakeRectXY(cardBounds, kCardCornerRadius, kCardCornerRadius), cardPaint);
}

/**
 * The ladder of #368, applied at bring-up: the rung the policy chose, then every rung below it, until one comes
 * up. A rung that throws is a rung this machine cannot use — no second device, no lavapipe installed, a driver
 * that refuses to create a context — and moving past it in the same process is what turns that into the next
 * rung instead of an exit. The persisted record is written before each attempt and cleared by the first
 * presented frame, which is how a rung that does not throw but *crashes* is caught by the next launch instead.
 * See *The renderer ladder (#368)* in docs/cpp-toolchain.md.
 */
struct RendererBringUp {
    std::unique_ptr<react_native_linux::WindowRenderer> renderer;
    react_native_linux::SkiaVulkanRenderer* vulkanRenderer{nullptr};
    react_native_linux::RendererLadderRecord record;
    std::string reason;
};

std::optional<std::string> ladderStatePath() {
    const char* stateHome = std::getenv("XDG_STATE_HOME");
    const char* home = std::getenv("HOME");

    return react_native_linux::rendererLadderStatePath(stateHome == nullptr ? "" : stateHome,
                                                       home == nullptr ? "" : home);
}

/** `$XDG_DATA_HOME/<app-id>/async-storage.sqlite`, the one file every `AsyncStorage` database lives in (#23). */
std::string asyncStorageDatabasePath(const std::string& applicationIdentifier) {
    const char* dataHome = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    const std::filesystem::path dataDirectory = react_native_linux::ResourceResolver::writableDirectory(
        dataHome == nullptr ? "" : dataHome, dataHome != nullptr, home == nullptr ? "" : home, ".local/share");

    return (dataDirectory / applicationIdentifier / "async-storage.sqlite").string();
}

std::optional<react_native_linux::RendererLadderRecord> readLadderRecord(const std::optional<std::string>& path) {
    if (!path.has_value()) {
        return std::nullopt;
    }

    std::ifstream stored(path.value());

    if (!stored.is_open()) {
        return std::nullopt;
    }

    const std::string contents((std::istreambuf_iterator<char>(stored)), std::istreambuf_iterator<char>());

    return react_native_linux::parseRendererLadderRecord(contents);
}

void writeLadderRecord(const std::optional<std::string>& path, const react_native_linux::RendererLadderRecord& record) {
    if (!path.has_value()) {
        return;
    }

    std::error_code directoryError;
    std::filesystem::create_directories(std::filesystem::path(path.value()).parent_path(), directoryError);

    if (directoryError) {
        return;
    }

    std::ofstream stored(path.value(), std::ios::trunc);

    stored << react_native_linux::formatRendererLadderRecord(record);
}

/**
 * The one first-presentation event #396 and #373 both need: `presented` is `drawFrame`'s own immediate result,
 * true on the same call whether or not the loop below ever runs, which is what lets `--screenshot --frames 1`
 * clear the crash count and print the readiness line before the process can exit without another Wayland round
 * trip; `window.hasPresentedFirstFrame()` is the compositor's own confirmation via `wp_presentation_feedback` (or
 * `wl_surface.frame` when presentation is not supported), which a longer-lived run dispatches on an earlier
 * iteration's `waitForRedraw`. Either one means this rung's first frame reached the screen, so it fires on
 * whichever comes first. The tag is `[rnl-present]`, not `[rnl-window]`, because `ERROR_TRACE_PATTERNS` in
 * `scripts/e2e/scenario.ts` treats any `[rnl-window]` line as a fault, and this one fires on the ordinary,
 * expected first presented frame. Called after the startup draw and again inside the loop, because the startup
 * draw alone can be the only frame this process ever presents.
 */
void announceFirstPresentedFrameOnce(react_native_linux::WaylandWindow& window, bool presented,
                                     bool& firstPresentedFrameAnnounced, const std::optional<std::string>& ladderPath,
                                     const react_native_linux::RendererLadderRecord& record) {
    if (!firstPresentedFrameAnnounced && (presented || window.hasPresentedFirstFrame())) {
        firstPresentedFrameAnnounced = true;
        std::cout << "[rnl-present] first frame presented" << std::endl;
        writeLadderRecord(ladderPath, react_native_linux::recordFirstPresentedFrame(record));
    }
}

RendererBringUp createRenderer(react_native_linux::WaylandWindow& window, react_native_linux::RendererRung rung,
                               bool transparentBackground) {
    if (rung == react_native_linux::RendererRung::SharedMemoryRaster) {
        return RendererBringUp{
            .renderer = std::make_unique<react_native_linux::SharedMemoryRasterRenderer>(
                window.sharedMemory(), window.surface(), window.bufferSize(), transparentBackground)};
    }

    std::unique_ptr<react_native_linux::SkiaVulkanRenderer> vulkanRenderer =
        std::make_unique<react_native_linux::SkiaVulkanRenderer>(window.display(), window.surface(),
                                                                 window.bufferSize(), rung);
    react_native_linux::SkiaVulkanRenderer* borrowed = vulkanRenderer.get();

    return RendererBringUp{.renderer = std::move(vulkanRenderer), .vulkanRenderer = borrowed};
}

RendererBringUp bringUpRenderer(react_native_linux::WaylandWindow& window, const WindowArguments& parsedArguments,
                                const std::optional<std::string>& statePath, std::string_view driverIdentity) {
    const std::optional<react_native_linux::RendererLadderRecord> persisted = readLadderRecord(statePath);
    const react_native_linux::RendererStart start =
        react_native_linux::rendererStartRung(persisted, parsedArguments.forcedRung, driverIdentity);
    std::optional<react_native_linux::RendererRung> rung = start.rung;
    std::string lastFailure;
    uint32_t injectedFailures = 0;

    if (parsedArguments.windowDebug) {
        std::cout << "[rnl-window] renderer ladder starts at " << react_native_linux::describeRendererRung(start.rung)
                  << ": " << react_native_linux::describeRendererStartReason(start.reason) << std::endl;
    }

    while (rung.has_value()) {
        const react_native_linux::RendererLadderRecord attempt =
            react_native_linux::recordRendererAttempt(persisted, rung.value(), driverIdentity);

        writeLadderRecord(statePath, attempt);

        try {
            if (injectedFailures < parsedArguments.injectedRendererFailures) {
                ++injectedFailures;
                throw std::runtime_error("injected by --inject-renderer-failures");
            }

            RendererBringUp broughtUp = createRenderer(window, rung.value(), parsedArguments.transparentBackground);

            broughtUp.record = attempt;
            broughtUp.reason = rung.value() == start.rung
                                   ? std::string(react_native_linux::describeRendererStartReason(start.reason))
                                   : "the rungs above it failed to come up; the last said: " + lastFailure;

            if (parsedArguments.windowDebug) {
                std::cout << "[rnl-window] renderer rung " << react_native_linux::describeRendererRung(rung.value())
                          << " came up on "
                          << (broughtUp.vulkanRenderer == nullptr ? std::string("wl_shm")
                                                                  : broughtUp.vulkanRenderer->driverIdentity())
                          << std::endl;
            }

            return broughtUp;
        } catch (const std::exception& error) {
            lastFailure = error.what();

            if (parsedArguments.windowDebug) {
                std::cout << "[rnl-window] renderer rung " << react_native_linux::describeRendererRung(rung.value())
                          << " failed to come up: " << lastFailure << std::endl;
            }
        }

        rung = react_native_linux::nextRendererRung(rung.value());
    }

    throw std::runtime_error("every renderer rung failed to come up; the last said: " + lastFailure);
}

} // namespace

int main(int argc, char** argv) {
    const std::span<char*> arguments(argv, static_cast<size_t>(argc));
    const WindowArguments parsedArguments = parseArguments(arguments);

    if (!parsedArguments.error.empty()) {
        std::cerr << "[rnl-window] " << parsedArguments.error << std::endl;

        return 1;
    }

    // Single-instance activation (#363), ahead of any Wayland or Vulkan bring-up: a second launch that loses the
    // name race has nothing left to do but forward its argv and cwd to whichever process holds it and exit, and
    // it has to decide that before paying for a window it is about to close.
#ifdef RNL_ENABLE_SINGLE_INSTANCE_ACTIVATION
    std::optional<react_native_linux::SingleInstanceCoordinator> singleInstanceCoordinator;
    std::optional<std::string> ownActivationUrl;
    {
        const std::vector<std::string> ownArgv(arguments.begin(), arguments.end());
        const react_native_linux::ActivationRequest ownActivation =
            react_native_linux::buildActivationRequest(ownArgv, std::filesystem::current_path().native());

        singleInstanceCoordinator.emplace(parsedArguments.applicationIdentifier, ownActivation);
        ownActivationUrl = react_native_linux::extractActivationUrl(ownActivation.argv);
    }

    if (!singleInstanceCoordinator->isPrimaryInstance()) {
        return 0;
    }
#else
    const std::optional<std::string> ownActivationUrl;
#endif

    try {
        react_native_linux::WaylandWindow window(
            react_native_linux::WindowIdentity{.title = parsedArguments.title,
                                               .applicationIdentifier = parsedArguments.applicationIdentifier,
                                               .forceClientDecorations = parsedArguments.forceClientDecorations,
                                               .noDecorations = parsedArguments.noDecorations},
            react_native_linux::WindowSize{kInitialWidth, kInitialHeight}, parsedArguments.frameLogPath.has_value());

        // A fatal failure below this line — an unrecoverable `VkResult` from the swapchain path, for instance —
        // can be the symptom of a Wayland protocol error the process has not read off the socket yet (#331):
        // draining the display before the outer catch reports the symptom is what puts the structured line on
        // the trace ahead of it. See `WaylandWindow::reportPendingDisplayError`.
        try {
            const std::optional<std::string> ladderPath =
                parsedArguments.forcedRung.has_value() || parsedArguments.injectedRendererFailures != 0
                    ? std::nullopt
                    : ladderStatePath();
            const std::string driverIdentity = react_native_linux::probeVulkanDriverIdentity();
            RendererBringUp broughtUp = bringUpRenderer(window, parsedArguments, ladderPath, driverIdentity);
            react_native_linux::WindowRenderer& renderer = *broughtUp.renderer;
            bool firstPresentedFrameAnnounced = false;
            std::optional<react_native_linux::WindowSession> session;
            WindowChrome chrome;

            refreshChrome(chrome, window);
            std::cout << "[rnl-decorations] mode=" << decorationModeName(chrome.mode)
                      << " app-id=" << parsedArguments.applicationIdentifier << " content=" << chrome.content.width
                      << "x" << chrome.content.height << std::endl;

            const auto drawPlaceholder = [&chrome, &window](SkCanvas& canvas, react_native_linux::WindowSize /*size*/,
                                                            const react_native_linux::SceneDamage& surfaceDamage) {
                paintDecoratedFrame(
                    canvas, chrome, window, surfaceDamage,
                    [&chrome](SkCanvas& contentCanvas, const react_native_linux::SceneDamage& contentDamage) {
                        paintPlaceholderFrame(
                            contentCanvas, react_native_linux::WindowSize{chrome.content.width, chrome.content.height},
                            contentDamage);
                    });
            };

            if (parsedArguments.injectProtocolError) {
                window.injectInvalidAckConfigureForTesting();
            }

            // Known as soon as the registry roundtrip in WaylandWindow's constructor completes, so the degradation is
            // named once, here, rather than inferred later from which readiness signal happened to fire first.
            if (!window.isPresentationSupported()) {
                std::cout << "[rnl-present] no wp_presentation; degrading readiness to wl_surface.frame" << std::endl;
            }

            // This is the first buffer the compositor can ever show, so `--frames 1` has to name this present rather
            // than the loop's next one: the capture is armed beforehand, exactly as the loop arms it for every later
            // frame, so a first-buffer failure that recovers on the next frame cannot pass a fixture that means to
            // check the first one. See *Surface commit ordering* in docs/cpp-toolchain.md.
            // A frame `--frames` counts is a presented one or an idle tick (#703): an idle window presents nothing, and
            // the count is how long a fixture runs rather than how much it painted.
            uint32_t elapsedFrames = 0;
            const bool isStartupCaptureFrame = isCaptureFrameReached(parsedArguments, elapsedFrames);

            if (isStartupCaptureFrame) {
                renderer.captureNextFrame(parsedArguments.screenshotPath.value());
            }

            const bool startupFramePresented = renderer.drawFrame(window, {}, drawPlaceholder);

            if (startupFramePresented) {
                ++elapsedFrames;
            }

            // The bring-up hook above proves the fatal-before-dispatch path (#331): a renderer failure that
            // happens before the client ever reads the socket. This one proves the ordinary path instead — the
            // surface is already up and a frame already presented, so the same injected error is expected to
            // reach `WaylandWindow::dispatchWithTimeout` through the normal event loop rather than through a
            // caught exception.
            if (parsedArguments.injectProtocolErrorAfterFrame) {
                window.injectInvalidAckConfigureForTesting();
            }

            announceFirstPresentedFrameOnce(window, startupFramePresented, firstPresentedFrameAnnounced, ladderPath,
                                            broughtUp.record);

            bool hasCaptured = isStartupCaptureFrame && !renderer.hasPendingCapture();

            InjectedWindowSequence injectedWindowSequence(parsedArguments.injectedWindowSteps);
            // The startup token of #336: the launcher's credential, handed back on this window's surface so the
            // shell completes its startup notification, then stripped from the environment so nothing this
            // process spawns — Metro, the CLI's tooling, a Linking.openURL handler — inherits an activation that
            // is not theirs. Read once, consumed at most once, and only when the compositor can even answer.
            static react_native_linux::StartupActivationToken startupActivationToken =
                react_native_linux::StartupActivationToken::fromEnvironment([] {
                    const char* value = std::getenv(react_native_linux::kStartupActivationTokenVariable);

                    return value == nullptr ? std::nullopt : std::optional<std::string>(value);
                }());

            const std::optional<std::string> startupToken = startupActivationToken.take();

            if (startupToken.has_value()) {
                window.completeStartupActivation(startupToken.value());
                // Stripped before anything this process spawns can inherit it — Metro, the CLI's tooling, a
                // Linking.openURL handler — each of which would otherwise claim an activation that is not
                // theirs. Unsetting is unconditional: once this window has the credential, the environment must
                // not carry a second copy of it.
                unsetenv(react_native_linux::kStartupActivationTokenVariable);
            }

            std::optional<InjectedKeySequence> injectedSequence;

            // Run once at startup and again for every reload the bundle asks for (#81): a reload is a new session from
            // the same bundle at the current size, built only after the old one is gone, so no two instances overlap.
            const auto startSession = [&]() {
                session.emplace(parsedArguments.bundlePath.value(), parsedArguments.applicationKey,
                                react_native_linux::WindowSize{chrome.content.width, chrome.content.height},
                                outputScaleOf(window), asyncStorageDatabasePath(parsedArguments.applicationIdentifier),
                                ownActivationUrl, parsedArguments.assetsDirectory, window.toplevelState());

                // --ime-debug owns the text input by hand, so focus must not also drive it: the two would race to
                // enable and disable the same object. Without that flag, focus is the only thing that touches it.
                if (!parsedArguments.imeDebug) {
                    session->setTextInputFocusSink(window.textInput());
                }
            };

            if (parsedArguments.bundlePath.has_value()) {
                startSession();
            }

            if (parsedArguments.imeDebug && window.textInput() == nullptr) {
                react_native_linux::reportNativeError(kWindowErrorSource,
                                                      "the compositor does not advertise zwp_text_input_manager_v3");
            }

            // The recreation paths of the VkResult policy have no other trigger a developer can pull: a headless
            // compositor never resizes the window, never loses the surface and never resets the GPU, so without this
            // they are only ever reached on a real desktop by closing a lid or updating a driver. One injected
            // VK_ERROR_OUT_OF_DATE_KHR at the first acquire rebuilds the swapchain, and one injected
            // VK_ERROR_DEVICE_LOST at the second rebuilds the device, the queue and the GrDirectContext and drops
            // every resource GpuResourceInvalidation.h marks device-owned. Both frames after them are full
            // repaints. See *VkResult policy* in docs/cpp-toolchain.md.
            // Vulkan-only: the raster rung has no swapchain to lose and no surface-commit state machine to fault.
            if (parsedArguments.windowDebug && broughtUp.vulkanRenderer != nullptr) {
                broughtUp.vulkanRenderer->injectSwapchainLossOnNextFrame();
                broughtUp.vulkanRenderer->injectDeviceLossOnNextFrame();
            }

            AutomationChannel automation;

            automation.rendererDescription = react_native_linux::describeRenderer(
                react_native_linux::describeRendererRung(broughtUp.record.rung), broughtUp.reason);

            if (parsedArguments.automation) {
                automation.server.emplace(react_native_linux::defaultAutomationSocketPath());

                // The trace, because that is the only channel the driver is already reading when the window starts.
                std::cout << "[rnl-automation] listening on " << automation.server->socketPath() << std::endl;
            }

            ImeDebugSink imeDebugSink;
            const auto debugIme = [&](const std::vector<react_native_linux::InputEvent>& events) {
                if (parsedArguments.imeDebug) {
                    enableImeDebug(window.textInput());

                    for (const auto& event : events) {
                        react_native_linux::deliverImeEvent(event, imeDebugSink);
                    }
                }
            };

            std::function<void(std::vector<react_native_linux::InputEvent>)> deliverEarlyInput;
            if (session.has_value()) {
                deliverEarlyInput = [&](std::vector<react_native_linux::InputEvent> events) {
                    auto content = routeDecorationInput(window, chrome, std::move(events));

                    if (!content.empty() && !window.isClosed() && !session->isReloadRequested()) {
                        debugIme(content);
                        session->deliverEarlyInput(std::move(content));
                    }
                };
            }

            const react_native_linux::ThermalSampler thermal(thermalRoot(), kThermalSampleInterval);
            std::optional<std::ofstream> frameLog;
            std::optional<react_native_linux::FrameClock::WindowActivity> loggedActivity;
            bool lastKeyboardFocus = false;
            bool keyboardFocusAnnounced = false;
            bool pointerAnnounced = false;
            uint32_t lastOutputEnterCount = 0;
            uint32_t lastOutputLeaveCount = 0;
            uint32_t injectedFaultCount = 0;
            uint64_t idleWaits = 0;
            bool hasSleptOut = false;
            std::chrono::steady_clock::time_point pacedDeadline{};

            if (parsedArguments.frameLogPath.has_value()) {
                frameLog.emplace(parsedArguments.frameLogPath.value());
            }

            const auto applyInjectedWindowStep = [&window, &injectedWindowSequence] {
                const std::optional<react_native_linux::WindowControlStep> windowStep =
                    injectedWindowSequence.take(std::chrono::steady_clock::now());

                if (!windowStep.has_value()) {
                    return;
                }

                // A zero extent is a state-only token: the window keeps the extent the compositor gave it.
                const react_native_linux::WindowControlStep resolvedStep{
                    .width = windowStep->width == 0 ? window.size().width : windowStep->width,
                    .height = windowStep->height == 0 ? window.size().height : windowStep->height,
                    .state = windowStep->state};

                window.injectConfigure(resolvedStep.width, resolvedStep.height, resolvedStep.state);
                std::cout << react_native_linux::describeWindowControlStep(resolvedStep) << std::endl;
            };

            while (!window.isClosed() && !hasCaptured) {
                // First, so a change published after any of the reads below still ends this iteration's wait (#711).
                [[maybe_unused]] const bool isWakeSignalled = react_native_linux::FrameWake::shared().drain();

                // Presentation feedback for the frames committed before this iteration arrived during the previous
                // waitForRedraw, so the drain belongs at the top of the loop rather than beside the present.
                if (frameLog.has_value()) {
                    writeFrameLines(frameLog.value(), window, session.has_value() ? &session.value() : nullptr);
                }

                // Before the pending-resize read below, so the configure this iteration replays is the one this
                // iteration relayouts, paints and presents — which is what makes "one layout pass and one paint
                // per configure" an assertion a scenario can make on the trace at all (#42, #432, #433, #435).
                applyInjectedWindowStep();

                const bool hasResized = window.takePendingResize();
                const react_native_linux::ContentExtent previousChromeContent = chrome.content;

                // The chrome first, and unconditionally: the content extent a resize hands the session is measured
                // below the bar, and the bar's own active state can change without any resize at all.
                refreshChrome(chrome, window);

                // A `zxdg_toplevel_decoration_v1.configure` can switch decoration modes with no window resize at
                // all, which moves the content extent by the bar's height without `hasResized` ever being true —
                // the session has to see that too, or its viewport stays sized for the mode it no longer has.
                const bool hasContentExtentChanged = chrome.content.width != previousChromeContent.width ||
                                                     chrome.content.height != previousChromeContent.height;

                if (hasResized) {
                    renderer.resize(window.bufferSize());
                }

                if ((hasResized || hasContentExtentChanged) && session.has_value()) {
                    session->resize(react_native_linux::WindowSize{chrome.content.width, chrome.content.height},
                                    outputScaleOf(window));
                }

                announceKeyboardFocusOnce(window, keyboardFocusAnnounced);
                announcePointerOnce(window, pointerAnnounced);

                if (parsedArguments.windowDebug) {
                    printWindowDebugTransitions(window, lastKeyboardFocus, lastOutputEnterCount, lastOutputLeaveCount);

                    if (broughtUp.vulkanRenderer != nullptr) {
                        injectNextSurfaceCommitFault(*broughtUp.vulkanRenderer, injectedFaultCount);
                    }
                }

                // The capture is armed before the frame that carries it, because the readback happens inside
                // drawFrame while the image is still owned by this process. A frame that rebuilds the swapchain
                // instead of painting leaves the request pending, so the next one takes it.
                if (automation.server.has_value()) {
                    serveAutomation(automation, renderer, session.has_value() ? &session.value() : nullptr);
                }

                // An empty commit's wait ended early (#1005): what the paced turn waits for has not come yet.
                const bool isEarlyTurn =
                    window.isAwaitingEmptyCommit() && std::chrono::steady_clock::now() < pacedDeadline;

                // Never while an automation capture is armed: the two would name the same pending path and one
                // picture would be written to the other's file.
                const bool isCaptureFrame = !isEarlyTurn && !automation.pendingScreenshotPath.has_value() &&
                                            isCaptureFrameReached(parsedArguments, elapsedFrames);

                if (isCaptureFrame) {
                    renderer.captureNextFrame(parsedArguments.screenshotPath.value());
                }

                std::vector<react_native_linux::InputEvent> frameEvents =
                    routeDecorationInput(window, chrome, window.takeInputEvents());

                // One paced token per interval, spliced into the frame's own batch. A composition token routes
                // through the text-input session where the compositor advertises one — the same delivery the
                // wire's preedit_string/commit_string+done pair would take — and falls back to the editor-level
                // events where it does not (cage advertises no manager), which is that delivery minus the
                // session. Either way the editor sees one composition, never two.
                // Paced from the bundle's first commit rather than from window creation: a token that lands before the
                // tree exists, a Tab with no field to focus, is lost. A bare surface holds only its root node.
                if (!injectedSequence.has_value() && parsedArguments.injectKeySequence.has_value() &&
                    session.has_value() && session->visualTreeNodes().size() > 1) {
                    injectedSequence.emplace(parsedArguments.injectKeySequence.value());
                }

                if (injectedSequence.has_value()) {
                    const std::optional<InjectedKeySequence::Step> step =
                        injectedSequence->take(std::chrono::steady_clock::now());

                    if (step.has_value()) {
                        react_native_linux::TextInputClient* textInput = window.textInput();
                        bool routedToSession = false;

                        if (textInput != nullptr) {
                            if (step->sessionLeave) {
                                textInput->onLeave();
                                routedToSession = true;
                            } else if (step->sessionEnter) {
                                textInput->onEnter();
                                routedToSession = true;
                            } else if (step->preedit.has_value()) {
                                textInput->compose(step->preedit.value());
                                routedToSession = true;
                            } else if (step->commit.has_value()) {
                                textInput->commitComposition(step->commit.value());
                                routedToSession = true;
                            }
                        }

                        if (!step->events.empty() && react_native_linux::isTouchEvent(step->events.front())) {
                            window.injectTouch(step->events.front());
                        } else if (!routedToSession) {
                            frameEvents.insert(frameEvents.end(), step->events.begin(), step->events.end());
                        }
                    }
                }

                debugIme(frameEvents);

                bool presented = false;
                bool skipped = false;
                bool isCanvasBusy = false;

                // Pumped once per frame, on the same beat as `AppearancePortal` (#363): a later instance's
                // forwarded activation can arrive at any time this process keeps running, not only at startup.
#ifdef RNL_ENABLE_SINGLE_INSTANCE_ACTIVATION
                if (singleInstanceCoordinator.has_value() && singleInstanceCoordinator->isPrimaryInstance()) {
                    const std::optional<std::string> activatedUrl =
                        singleInstanceCoordinator->takePendingActivationUrl();

                    if (activatedUrl.has_value()) {
                        std::cout << "[rnl-single-instance] activation received" << std::endl;

                        if (session.has_value()) {
                            session->deliverActivationUrl(activatedUrl.value());
                        }
                    }
                }
#endif

                if (session.has_value() && session->isReloadRequested()) {
                    session.reset();
#ifdef RNL_ENABLE_WEBGPU_SHARING
                    react_native_linux::pollWebGPUFrames();
#endif

                    // The next runtime can reuse a field tag from either the drained batch or the teardown queue.
                    if (react_native_linux::TextInputClient* textInput = window.textInput(); textInput != nullptr) {
                        textInput->blurField();
                        textInput->flushTextInput();
                        window.takeInputEvents();
                    }
                    frameEvents.clear();

                    // Between the unloaded instance and the next one (#76): the e2e grader requires every reload
                    // to print the same line, and counts the live Wayland objects at it from WAYLAND_DEBUG.
                    if (broughtUp.vulkanRenderer != nullptr) {
                        const react_native_linux::RetainedGpuResources retained =
                            broughtUp.vulkanRenderer->purgeAndMeasureRetainedResources();

                        std::cout << "[rnl-teardown] gpu-resources=" << retained.resourceCount
                                  << " gpu-bytes=" << retained.resourceBytes
                                  << " vk-images=" << retained.swapchainImages
                                  << " vk-semaphores=" << retained.semaphoreCount << std::endl;
                    }

                    startSession();
                    std::cout << "[rnl-reload] reloaded " << parsedArguments.bundlePath.value() << std::endl;
                }

#ifdef RNL_ENABLE_WEBGPU_SHARING
                isCanvasBusy = react_native_linux::pollWebGPUFrames();
#endif
                if (session.has_value()) {
                    session->deliverToplevelState(window.toplevelState());

                    // Input first, and unconditionally: the event beat is induced inside this call, and it is what
                    // releases everything Fabric has queued since the last frame onto the JavaScript thread.
                    session->deliverInput(std::move(frameEvents));

                    // Either frame source draws only if the session reports pending work: an occluded window with
                    // nothing left to animate stops spinning the GPU every fallback tick, and an idle visible one stops
                    // presenting on every callback (#703). See *Frame clock* in docs/cpp-toolchain.md.
                    const react_native_linux::FrameClock::Source frameSource =
                        window.hasFrameCallbackFired() ? react_native_linux::FrameClock::Source::Callback
                                                       : react_native_linux::FrameClock::Source::Timer;
                    const std::chrono::steady_clock::time_point frameTime = std::chrono::steady_clock::now();
                    const react_native_linux::FrameClock::Tick tick = session->recordFrameTick(frameSource, frameTime);
#ifndef NDEBUG
                    if (hasSleptOut && tick.shouldDraw && !isWakeSignalled &&
                        !react_native_linux::FrameWake::shared().isSignalled()) {
                        react_native_linux::reportNativeError(
                            kWindowErrorSource, "an idle wait expired with work pending: its producer never signalled");
                    }
#endif

                    // A pending capture is work in its own right: --screenshot and the automation channel's
                    // TakeScreenshot both read back a presented frame, and a static scene under a compositor that
                    // withholds frame callbacks would otherwise never present one and never answer.
                    // A discarded content update is the third reason to draw regardless of the clock: it never turned
                    // into light and is owed no frame callback, so nothing else would ever wake this window to
                    // replace it. See *Surface commit ordering* in docs/cpp-toolchain.md.
                    // A resize or a chrome change is the fourth: a new buffer extent or an activation is not Fabric
                    // damage, and an idle window would otherwise never show it.
                    // An early turn (#1005) draws only for damage in the scene, decided here once: a mount clipped away
                    // has none, and ticking for it would run worklet frame callbacks ahead of the display.
                    const bool hasWork = tick.shouldDraw && (!isEarlyTurn || session->hasSceneDamage());

                    skipped = !hasWork && !renderer.hasPendingCapture() && !window.hasContentUpdateDiscarded() &&
                              !hasResized && !chrome.isRepaintNeeded;

                    // An early turn says nothing about the display's pace. A paced one that finds the empty callback
                    // still outstanding has waited out refreshes with nothing shown, as a skipped one has.
                    if (!isEarlyTurn && (skipped || window.isAwaitingEmptyCommit())) {
                        window.skipFrame();
                    }

                    if (!skipped) {
                        // The animation backend is driven by the same instant the frame clock measured, and before
                        // the scene is taken, so a mutation this frame produces is in the snapshot it paints. A
                        // running animation is also pending work, so a fallback timeout keeps drawing it when the
                        // compositor withholds callbacks. See *Animation choreographer* in docs/cpp-toolchain.md.
                        session->tickAnimations(frameTime, isEarlyTurn);

                        // The scene and the damage that describes it have to come out of the mounting manager
                        // together, under one lock: a transaction landing between them would leave damage this scene
                        // cannot satisfy.
                        const react_native_linux::SceneFrame frame = session->takeFrame(frameTime);

                        // A chrome change — activation, a resize, the mode itself — damages the whole surface: it
                        // happens once per user gesture, and an empty damage list means nothing changed.
                        react_native_linux::SceneDamage surfaceDamage{
                            {.origin = {},
                             .size = {.width = static_cast<facebook::react::Float>(window.bufferSize().width),
                                      .height = static_cast<facebook::react::Float>(window.bufferSize().height)}}};

                        if (!chrome.isRepaintNeeded) {
                            surfaceDamage = frame.damage;

                            for (facebook::react::Rect& rectangle : surfaceDamage) {
                                rectangle.origin.y += chrome.content.topOffset;
                            }

                            surfaceDamage =
                                react_native_linux::scaleDamageOutward(surfaceDamage, window.preferredScale(),
                                                                       react_native_linux::kFractionalScaleDenominator);
                        }

                        // The paint span the frame journal (#345) times is exactly the Skia work between them: not
                        // `drawFrame`'s swapchain bookkeeping, and not the present call after it, because neither is
                        // the work `paintScene` is answering the frame's damage with.
                        presented = renderer.drawFrame(
                            window, surfaceDamage,
                            [&frame, &chrome, &window, &session,
                             &parsedArguments](SkCanvas& canvas, react_native_linux::WindowSize /*size*/,
                                               const react_native_linux::SceneDamage& imageDamage) {
                                ZoneScopedN("paint");
                                session->recordPaintStart(std::chrono::steady_clock::now());
                                paintDecoratedFrame(
                                    canvas, chrome, window, imageDamage,
                                    [&frame, &parsedArguments](SkCanvas& contentCanvas,
                                                               const react_native_linux::SceneDamage& contentDamage) {
                                        react_native_linux::paintScene(contentCanvas, frame.scene, contentDamage,
                                                                       parsedArguments.transparentBackground);
                                    });
                                session->recordPaintEnd(std::chrono::steady_clock::now());
                            });
                        session->recordDrawOutcome(presented, window.requestedFeedbackId());
                    }
                } else {
                    presented = renderer.drawFrame(window, {}, drawPlaceholder);
                }

                FrameMark;

                if (parsedArguments.windowDebug && broughtUp.vulkanRenderer != nullptr) {
                    printSurfaceCommitOutcome(*broughtUp.vulkanRenderer, presented);
                }

                announceFirstPresentedFrameOnce(window, presented, firstPresentedFrameAnnounced, ladderPath,
                                                broughtUp.record);

                // `--frames` counts the display's frames, and an early turn is no frame of its own.
                if ((presented || skipped) && !isEarlyTurn) {
                    ++elapsedFrames;
                }

                if (presented) {
                    chrome.isRepaintNeeded = false;
                }
                hasCaptured = isCaptureFrame && !renderer.hasPendingCapture();

                if (!hasCaptured) {
                    // When the compositor is not pacing this window, or an idle one armed no callback (#703), the
                    // fallback is what wakes it, so the wait is the interval the pacing decision (#335) makes from
                    // the window's activity, the machine's thermal state and the display's frame period.
                    const std::chrono::steady_clock::time_point fallbackNow = std::chrono::steady_clock::now();
                    const react_native_linux::FrameClock::WindowActivity activity =
                        react_native_linux::FrameClock::windowActivity(window.toplevelState());
                    // An early turn that painted nothing still has its callback armed (#1005).
                    const std::chrono::nanoseconds fallbackInterval = react_native_linux::FrameClock::fallbackInterval(
                        activity, thermal.state(),
                        react_native_linux::FrameClock::pacingPeriod(!skipped || isEarlyTurn,
                                                                     window.refreshInterval()));

                    if (frameLog.has_value() && loggedActivity != activity) {
                        loggedActivity = activity;
                        frameLog.value() << react_native_linux::FrameClock::formatFallbackLine(
                                                activity, fallbackInterval, fallbackNow)
                                         << "\n";
                    }

                    std::optional<react_native_linux::WaylandWindow::WaitInjection> injection;

                    if (const std::optional<std::chrono::steady_clock::time_point> due =
                            injectedWindowSequence.stateStepDue(window.toplevelState());
                        due.has_value()) {
                        injection = react_native_linux::WaylandWindow::WaitInjection{.due = due.value(),
                                                                                     .apply = applyInjectedWindowStep};
                    }

                    // What still counts frames keeps the display's rate, and so does a run that captures after a number
                    // of them, unless its driver holds it open.
                    const bool isIdle =
                        skipped && !isEarlyTurn && !isCanvasBusy && !window.isKeyHeld() &&
                        !session->needsEveryFrame() && injectedWindowSequence.isFinished() &&
                        (!parsedArguments.injectKeySequence.has_value() ||
                         (injectedSequence.has_value() && injectedSequence->isFinished())) &&
                        (!parsedArguments.screenshotPath.has_value() || parsedArguments.holdUntilStdinCloses);

                    if (!isIdle) {
                        hasSleptOut = false;

                        // A commit without a buffer has no frame on its way (#1005), so input and what is ready to
                        // paint need not wait for its callback. Any other wake still does.
                        const int frameWake = react_native_linux::FrameWake::shared().descriptor();
                        const bool isAwaitingEmptyCommit = session.has_value() && window.isAwaitingEmptyCommit();

                        // An early turn that painted nothing waits out what is left of the paced turn's wait, unless
                        // the wait is shorter now: a window shown again has a hidden one's long wait to drop.
                        const std::chrono::steady_clock::time_point due = fallbackNow + fallbackInterval;
                        pacedDeadline = isEarlyTurn && isAwaitingEmptyCommit ? std::min(pacedDeadline, due) : due;

                        const auto isReadyToPaint = [&session] {
                            react_native_linux::FrameWake::shared().drain();

                            return session->hasSceneDamage();
                        };

                        if (!window.waitForRedraw(pacedDeadline - fallbackNow, std::move(injection),
                                                  {&frameWake, isAwaitingEmptyCommit ? 1U : 0U}, isReadyToPaint,
                                                  deliverEarlyInput)) {
                            break;
                        }

                        continue;
                    }

                    const std::chrono::nanoseconds framePeriod =
                        react_native_linux::FrameClock::pacingPeriod(false, window.refreshInterval());
                    std::chrono::nanoseconds idleWait = kMaximumIdleWait;
                    std::vector<int> wakeDescriptors{react_native_linux::FrameWake::shared().descriptor(),
                                                     session->appearanceDescriptor()};

                    if (automation.server.has_value()) {
                        wakeDescriptors.push_back(automation.server->descriptor());
                    }
#ifdef RNL_ENABLE_SINGLE_INSTANCE_ACTIVATION
                    wakeDescriptors.push_back(singleInstanceCoordinator->descriptor());
#endif

                    if (parsedArguments.screenshotPath.has_value()) {
                        const uint32_t remainingFrames =
                            parsedArguments.frameCount - std::min(parsedArguments.frameCount, elapsedFrames + 1);

                        if (remainingFrames == 0) {
                            wakeDescriptors.push_back(STDIN_FILENO);
                        } else {
                            idleWait = std::min(idleWait, framePeriod * remainingFrames);
                        }
                    }

                    hasSleptOut = idleWait == kMaximumIdleWait;

                    if (const std::optional<double> untilBlink = session->millisecondsUntilCaretBlink();
                        untilBlink.has_value()) {
                        idleWait = std::min(idleWait, std::chrono::ceil<std::chrono::nanoseconds>(
                                                          std::chrono::duration<double, std::milli>(*untilBlink)));
                        hasSleptOut = false;
                    }

                    ++idleWaits;
                    session->recordIdleWait(framePeriod);

                    if (!window.waitForRedraw(idleWait, std::nullopt, wakeDescriptors)) {
                        break;
                    }

                    // `--frames` is how long a run lasts, so a sleep counts for the frames it spanned.
                    const std::chrono::nanoseconds slept = std::chrono::steady_clock::now() - fallbackNow;

                    hasSleptOut = hasSleptOut && slept >= idleWait;
                    elapsedFrames += static_cast<uint32_t>(slept / framePeriod);
                }
            }

            if (frameLog.has_value()) {
                frameLog.value() << "{\"idleWaits\":" << idleWaits << "}\n";

                react_native_linux::WindowSession* sessionPointer = session.has_value() ? &session.value() : nullptr;

                writeFrameLines(frameLog.value(), window, sessionPointer);
                frameLog.value() << react_native_linux::FrameTiming::formatSummaryLine(window.frameTimingSummary(),
                                                                                       window.isPresentationSupported())
                                 << "\n";

                if (sessionPointer != nullptr) {
                    frameLog.value() << react_native_linux::FrameJournal::formatSummaryLine(
                                            sessionPointer->frameJournalSummary())
                                     << "\n";
                }
            }

            if (parsedArguments.screenshotPath.has_value() && !hasCaptured) {
                react_native_linux::reportNativeError(
                    kWindowErrorSource, "the window closed before frame " + std::to_string(parsedArguments.frameCount) +
                                            " could be captured");

                return 1;
            }

            return session.has_value() && session->hasReportedFatalError() ? 1 : 0;
        } catch (const std::exception&) {
            window.reportPendingDisplayError();

            throw;
        }
    } catch (const std::exception& error) {
        react_native_linux::reportNativeError(kWindowErrorSource, error.what());

        return 1;
    }
}
