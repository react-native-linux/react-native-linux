#include "WaylandWindow.h"

#include "AutomationProtocol.h"
#include "WaylandDispatchDiagnostics.h"
#include "fractional-scale-v1-client-protocol.h"
#include "presentation-time-client-protocol.h"
#include "text-input-unstable-v3-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "xdg-activation-v1-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <memory>
#include <optional>
#include <poll.h>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>
#include <wayland-client.h>

namespace react_native_linux {

namespace {

constexpr uint32_t kMaximumCompositorVersion = 4;
// Version 6 adds only the `suspended` toplevel state, which `AppState` reports as `background` (#765).
constexpr uint32_t kMaximumWmBaseVersion = 6;
// Version 1 is every event and request this platform uses. wayland-protocols 1.49 added version 2 — actions,
// language reporting, pre-edit style hints and the input-panel requests — and binding it would oblige us to
// answer events that no `<TextInput>` exists to render yet. See *IME* in docs/cpp-toolchain.md.
constexpr uint32_t kMaximumTextInputManagerVersion = 1;
// ADR-0001 decision 3 binds version 2: Hyprland zeroes the refresh hint for version 1 clients while VRR is
// active. A compositor that only advertises version 1 still binds, at its own version.
constexpr uint32_t kMaximumPresentationVersion = 2;
// Version 1 is the whole of xdg-decoration: one manager request, one `set_mode`, one `configure` event. There is
// no version 2.
constexpr uint32_t kMaximumDecorationManagerVersion = 1;
constexpr uint64_t kNanosecondsPerSecond = 1'000'000'000;
constexpr uint32_t kHighWordShift = 32;
constexpr std::string_view kWaylandErrorSource = "rnl-window";
// No `xdg_surface.configure` this window sends ever carries this serial, so the compositor is guaranteed to
// reject it rather than coincidentally accept it as a stale-but-valid one.
constexpr uint32_t kInvalidAckConfigureSerial = 0xFFFFFFFF;

uint32_t presentationFeedbackId(struct wp_presentation_feedback* feedback) {
    return wl_proxy_get_id(reinterpret_cast<wl_proxy*>(feedback));
}

constexpr bool closesWaylandWindow(WaylandDispatchOutcome outcome) noexcept {
    return outcome == WaylandDispatchOutcome::ProtocolError || outcome == WaylandDispatchOutcome::DisplayError;
}

// `poll` counts whole milliseconds, which is either too early for a caret blink or too late for a 120 Hz frame.
int pollFor(std::span<pollfd> descriptors, std::chrono::nanoseconds timeout) {
    const std::chrono::seconds seconds = std::chrono::floor<std::chrono::seconds>(timeout);
    const timespec duration{.tv_sec = seconds.count(), .tv_nsec = (timeout - seconds).count()};

    return ppoll(descriptors.data(), descriptors.size(), &duration, nullptr);
}

} // namespace

const wl_registry_listener WaylandWindow::kRegistryListener{
    .global = WaylandWindow::handleRegistryGlobal,
    .global_remove = WaylandWindow::handleRegistryGlobalRemove,
};

const wl_surface_listener WaylandWindow::kSurfaceListener{
    .enter = WaylandWindow::handleSurfaceEnter,
    .leave = WaylandWindow::handleSurfaceLeave,
};

const xdg_wm_base_listener WaylandWindow::kWmBaseListener{
    .ping = WaylandWindow::handleWmBasePing,
};

const xdg_surface_listener WaylandWindow::kXdgSurfaceListener{
    .configure = WaylandWindow::handleSurfaceConfigure,
};

const xdg_toplevel_listener WaylandWindow::kToplevelListener{
    .configure = WaylandWindow::handleToplevelConfigure,
    .close = WaylandWindow::handleToplevelClose,
    .configure_bounds = WaylandWindow::handleToplevelConfigureBounds,
    .wm_capabilities = WaylandWindow::handleToplevelWmCapabilities,
};

const zxdg_toplevel_decoration_v1_listener WaylandWindow::kDecorationListener{
    .configure = WaylandWindow::handleDecorationConfigure,
};

const wl_callback_listener WaylandWindow::kFrameCallbackListener{
    .done = WaylandWindow::handleFrameDone,
};

const wp_fractional_scale_v1_listener WaylandWindow::kFractionalScaleListener{
    .preferred_scale = WaylandWindow::handlePreferredScale,
};

const wp_presentation_listener WaylandWindow::kPresentationListener{
    .clock_id = WaylandWindow::handlePresentationClockId,
};

const wp_presentation_feedback_listener WaylandWindow::kPresentationFeedbackListener{
    .sync_output = WaylandWindow::handleFeedbackSyncOutput,
    .presented = WaylandWindow::handleFeedbackPresented,
    .discarded = WaylandWindow::handleFeedbackDiscarded,
};

const wp_presentation_feedback_listener WaylandWindow::kPresentationFeedbackAfterIdleListener{
    .sync_output = WaylandWindow::handleFeedbackSyncOutput,
    .presented = WaylandWindow::handleFeedbackPresentedAfterIdle,
    .discarded = WaylandWindow::handleFeedbackDiscardedAfterIdle,
};

WaylandWindow::WaylandWindow(const WindowIdentity& identity, WindowSize initialSize, bool logFrames)
    : logFrames_(logFrames), size_(initialSize), title_(identity.title),
      forceClientDecorations_(identity.forceClientDecorations), noDecorations_(identity.noDecorations) {
    display_ = wl_display_connect(nullptr);

    if (display_ == nullptr) {
        throw std::runtime_error("wl_display_connect failed; is WAYLAND_DISPLAY set?");
    }

    wl_registry* registry = wl_display_get_registry(display_);
    wl_registry_add_listener(registry, &kRegistryListener, this);
    wl_display_roundtrip(display_);
    wl_registry_destroy(registry);

    if (compositor_ == nullptr) {
        throw std::runtime_error("compositor does not advertise wl_compositor");
    }

    if (wmBase_ == nullptr) {
        throw std::runtime_error("compositor does not advertise xdg_wm_base");
    }

    xdg_wm_base_add_listener(wmBase_, &kWmBaseListener, this);

    surface_ = wl_compositor_create_surface(compositor_);
    wl_surface_add_listener(surface_, &kSurfaceListener, this);
    xdgSurface_ = xdg_wm_base_get_xdg_surface(wmBase_, surface_);
    xdg_surface_add_listener(xdgSurface_, &kXdgSurfaceListener, this);

    toplevel_ = xdg_surface_get_toplevel(xdgSurface_);
    xdg_toplevel_add_listener(toplevel_, &kToplevelListener, this);
    xdg_toplevel_set_title(toplevel_, title_.c_str());
    // Not the title: the compositor keys window rules, the switcher and the taskbar icon on this string alone,
    // and it has to equal the installed desktop file's name. See zed#53962 and zed#33897.
    xdg_toplevel_set_app_id(toplevel_, identity.applicationIdentifier.c_str());
    negotiateDecorations();
    attachOutputScale();

    wl_surface_commit(surface_);

    // The first buffer may only be attached after the initial xdg_surface.configure has been acknowledged, so the
    // swapchain cannot be created until this roundtrip completes.
    while (!configured_ && wl_display_roundtrip(display_) != -1) {
    }

    if (!configured_) {
        throw std::runtime_error("compositor never sent the initial xdg_surface configure");
    }

    if (seat_ != nullptr && textInputManager_ != nullptr) {
        seat_->attachTextInput(textInputManager_);
    }

    if (seat_ != nullptr && dataDeviceManager_ != nullptr) {
        clipboard_ = std::make_unique<WaylandClipboard>(dataDeviceManager_, seat_->seat(), serialLedger_);
    }
}

WaylandWindow::~WaylandWindow() noexcept {
    destroyFrameCallback();

    // Before the connection goes away: releasing the pointer, the keyboard and the seat are all requests on it.
    // The seat also owns the text input, which is destroyed before the manager that created it. The clipboard's
    // data device belongs to the seat, so it goes first.
    clipboard_.reset();
    seat_.reset();

    if (dataDeviceManager_ != nullptr) {
        wl_data_device_manager_destroy(dataDeviceManager_);
    }

    if (toplevelDecoration_ != nullptr) {
        zxdg_toplevel_decoration_v1_destroy(toplevelDecoration_);
    }

    if (fractionalScale_ != nullptr) {
        wp_fractional_scale_v1_destroy(fractionalScale_);
    }

    if (viewport_ != nullptr) {
        wp_viewport_destroy(viewport_);
    }

    if (fractionalScaleManager_ != nullptr) {
        wp_fractional_scale_manager_v1_destroy(fractionalScaleManager_);
    }

    if (viewporter_ != nullptr) {
        wp_viewporter_destroy(viewporter_);
    }

    if (decorationManager_ != nullptr) {
        zxdg_decoration_manager_v1_destroy(decorationManager_);
    }

    if (textInputManager_ != nullptr) {
        zwp_text_input_manager_v3_destroy(textInputManager_);
    }

    if (presentation_ != nullptr) {
        wp_presentation_destroy(presentation_);
    }

    if (toplevel_ != nullptr) {
        xdg_toplevel_destroy(toplevel_);
    }

    if (xdgSurface_ != nullptr) {
        xdg_surface_destroy(xdgSurface_);
    }

    if (surface_ != nullptr) {
        wl_surface_destroy(surface_);
    }

    if (wmBase_ != nullptr) {
        xdg_wm_base_destroy(wmBase_);
    }

    if (sharedMemory_ != nullptr) {
        wl_shm_destroy(sharedMemory_);
    }

    if (compositor_ != nullptr) {
        wl_compositor_destroy(compositor_);
    }

    if (display_ != nullptr) {
        wl_display_disconnect(display_);
    }
}

wl_display* WaylandWindow::display() const noexcept { return display_; }

wl_surface* WaylandWindow::surface() const noexcept { return surface_; }

wl_shm* WaylandWindow::sharedMemory() const noexcept { return sharedMemory_; }

WindowSize WaylandWindow::size() const noexcept { return size_; }

uint32_t WaylandWindow::preferredScale() const noexcept { return preferredScale_; }

WindowSize WaylandWindow::bufferSize() const noexcept {
    return WindowSize{bufferExtentOf(size_.width, preferredScale_), bufferExtentOf(size_.height, preferredScale_)};
}

bool WaylandWindow::isClosed() const noexcept { return closed_; }

bool WaylandWindow::takePendingResize() noexcept {
    const bool resized = pendingResize_;
    pendingResize_ = false;

    return resized;
}

bool WaylandWindow::isConfigureAcknowledged() const noexcept { return configured_; }

bool WaylandWindow::takeContentUpdateDiscarded() noexcept {
    const bool discarded = contentUpdateDiscarded_;
    contentUpdateDiscarded_ = false;

    return discarded;
}

bool WaylandWindow::hasContentUpdateDiscarded() const noexcept { return contentUpdateDiscarded_; }

DecorationMode WaylandWindow::decorationMode() const noexcept {
    return decideDecorationMode(decorationManager_ != nullptr, forceClientDecorations_, noDecorations_,
                                configuredDecorationMode_);
}

const std::string& WaylandWindow::title() const noexcept { return title_; }

void WaylandWindow::startInteractiveMove() {
    const std::optional<uint32_t> serial = serialLedger_.requestSerial(WaylandSerialKind::InteractiveMove);

    if (seat_ == nullptr || !serial.has_value()) {
        return;
    }

    xdg_toplevel_move(toplevel_, seat_->seat(), serial.value());
}

void WaylandWindow::startInteractiveResize(uint32_t edge) {
    const std::optional<uint32_t> serial = serialLedger_.requestSerial(WaylandSerialKind::InteractiveMove);

    if (seat_ == nullptr || !serial.has_value()) {
        return;
    }

    xdg_toplevel_resize(toplevel_, seat_->seat(), serial.value(), edge);
}

void WaylandWindow::showWindowMenu(int32_t x, int32_t y) {
    const std::optional<uint32_t> serial = serialLedger_.requestSerial(WaylandSerialKind::InteractiveMove);

    if (seat_ == nullptr || !serial.has_value()) {
        return;
    }

    xdg_toplevel_show_window_menu(toplevel_, seat_->seat(), serial.value(), x, y);
}

void WaylandWindow::toggleMaximized() {
    if (toplevelState_.maximized) {
        xdg_toplevel_unset_maximized(toplevel_);

        return;
    }

    xdg_toplevel_set_maximized(toplevel_);
}

void WaylandWindow::minimize() { xdg_toplevel_set_minimized(toplevel_); }

void WaylandWindow::requestClose() noexcept { closed_ = true; }

ToplevelState WaylandWindow::toplevelState() const noexcept { return toplevelState_; }

bool WaylandWindow::takeStateChange() noexcept {
    const bool changed = pendingStateChange_;
    pendingStateChange_ = false;

    return changed;
}

uint32_t WaylandWindow::outputEnterCount() const noexcept { return outputEnterCount_; }

uint32_t WaylandWindow::outputLeaveCount() const noexcept { return outputLeaveCount_; }

bool WaylandWindow::hasKeyboardFocus() const noexcept { return seat_ != nullptr && seat_->hasKeyboardFocus(); }

bool WaylandWindow::hasPointer() const noexcept { return seat_ != nullptr && seat_->hasPointer(); }

void WaylandWindow::requestFrameCallback() {
    destroyFrameCallback();

    frameCallbackFired_ = false;
    isCallbackOfEmptyCommit_ = false;
    frameCallback_ = wl_surface_frame(surface_);
    wl_callback_add_listener(frameCallback_, &kFrameCallbackListener, this);
}

void WaylandWindow::requestPresentationFeedback() {
    if (presentation_ == nullptr) {
        return;
    }

    // Tagged per feedback rather than by resetting `FrameTiming` here: the previous frame's `presented` can still be
    // in flight when the loop skips, because a compositor sends `wl_surface.frame` before the flip that presents it.
    struct wp_presentation_feedback* feedback = wp_presentation_feedback(presentation_, surface_);
    if (logFrames_) {
        requestedFeedbackId_ = presentationFeedbackId(feedback);
    }
    wp_presentation_feedback_add_listener(
        feedback, hasSkippedFrame_ ? &kPresentationFeedbackAfterIdleListener : &kPresentationFeedbackListener, this);
    hasSkippedFrame_ = false;
}

void WaylandWindow::commitWithoutBuffer() {
    // The last frame is still on its way, and its own callback is armed. A commit now would discard its feedback.
    // An outstanding empty commit is marked by its callback, or by the loop when the callback does not come in time.
    if (frameCallback_ != nullptr) {
        hasSkippedFrame_ = hasSkippedFrame_ || !isCallbackOfEmptyCommit_;

        return;
    }

    requestFrameCallback();
    isCallbackOfEmptyCommit_ = true;
    wl_surface_commit(surface_);
}

bool WaylandWindow::isAwaitingEmptyCommit() const noexcept {
    return frameCallback_ != nullptr && isCallbackOfEmptyCommit_;
}

bool WaylandWindow::isPresentationSupported() const noexcept { return presentation_ != nullptr; }

std::vector<WaylandWindow::PresentationEvent> WaylandWindow::takePresentationEvents() {
    requestedFeedbackId_.reset();
    std::vector<PresentationEvent> taken;
    taken.swap(presentationEvents_);

    return taken;
}

FrameTiming::Summary WaylandWindow::frameTimingSummary() const { return frameTiming_.summarise(); }

std::optional<uint32_t> WaylandWindow::presentationClockId() const noexcept { return presentationClockId_; }

std::optional<std::chrono::nanoseconds> WaylandWindow::refreshInterval() const {
    const std::optional<uint64_t> refreshNanoseconds = frameTiming_.refreshNanoseconds();

    if (!refreshNanoseconds.has_value()) {
        return std::nullopt;
    }

    return std::chrono::nanoseconds(refreshNanoseconds.value());
}

bool WaylandWindow::hasPresentedFirstFrame() const noexcept { return presentedFirstFrame_; }

bool WaylandWindow::waitForRedraw(std::chrono::nanoseconds fallbackTimeout, std::optional<WaitInjection> injection,
                                  std::span<const int> wakeDescriptors, const std::function<bool()>& isWakeWanted,
                                  const std::function<void(std::vector<InputEvent>)>& deliverInput) {
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + fallbackTimeout;

    if (clipboard_ != nullptr) {
        clipboard_->publishPendingText();
    }

    const ToplevelState stateAtEntry = toplevelState_;
    const DecorationMode decorationAtEntry = decorationMode();
    const bool isWakeable = !wakeDescriptors.empty();
    bool isWoken = false;

    while (!closed_ && !isWoken && !frameCallbackFired_ && !hasInputEndingWait(isWakeable) &&
           toplevelState_ == stateAtEntry && decorationMode() == decorationAtEntry) {
        const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();

        if (injection.has_value() && now >= injection->due) {
            std::exchange(injection, std::nullopt)->apply();
            continue;
        }

        if (now >= deadline) {
            break;
        }

        if (deliverInput && !pendingResize_ && seat_ != nullptr) {
            auto events = seat_->takeDiscreteEvents();
            if (!events.empty()) {
                deliverInput(std::move(events));
                continue;
            }
        }

        const bool hasArrived = dispatchWithTimeout(
            (injection.has_value() ? std::min(deadline, injection->due) : deadline) - now, wakeDescriptors);

        isWoken = isWakeable && hasArrived && (!isWakeWanted || isWakeWanted());
    }

    return !closed_;
}

bool WaylandWindow::isKeyHeld() const noexcept { return seat_ != nullptr && seat_->isKeyHeld(); }

bool WaylandWindow::hasInputEndingWait(bool isWakeable) const noexcept {
    return (isWakeable || frameCallback_ == nullptr) && seat_ != nullptr && seat_->hasPendingEvents();
}

bool WaylandWindow::reportPendingDisplayError() {
    dispatchWithTimeout(std::chrono::nanoseconds::zero());

    return closed_;
}

bool WaylandWindow::hasFrameCallbackFired() const noexcept { return frameCallbackFired_; }

void WaylandWindow::skipFrame() noexcept {
    frameCallbackFired_ = false;
    hasSkippedFrame_ = true;
}

std::vector<InputEvent> WaylandWindow::takeInputEvents() {
    if (seat_ == nullptr) {
        return {};
    }

    // Key repeat is the client's job on Wayland (#65), so it is advanced once per frame; the synthesized
    // `keyDown`s join the compositor's own events in the same batch.
    seat_->advanceKeyRepeat();

    return seat_->takeEvents();
}

void WaylandWindow::injectTouch(const InputEvent& event) {
    if (seat_ != nullptr) {
        seat_->pushTouch(event);
    }
}

TextInputClient* WaylandWindow::textInput() const noexcept { return seat_ == nullptr ? nullptr : seat_->textInput(); }

const WaylandSerialLedger& WaylandWindow::serialLedger() const noexcept { return serialLedger_; }

void WaylandWindow::injectInvalidAckConfigureForTesting() {
    xdg_surface_ack_configure(xdgSurface_, kInvalidAckConfigureSerial);
    wl_display_flush(display_);
}

void WaylandWindow::bindGlobal(wl_registry* registry, uint32_t name, const char* interfaceName, uint32_t version) {
    if (std::strcmp(interfaceName, wl_compositor_interface.name) == 0) {
        void* bound =
            wl_registry_bind(registry, name, &wl_compositor_interface, std::min(version, kMaximumCompositorVersion));
        compositor_ = static_cast<wl_compositor*>(bound);
    } else if (std::strcmp(interfaceName, xdg_wm_base_interface.name) == 0) {
        void* bound =
            wl_registry_bind(registry, name, &xdg_wm_base_interface, std::min(version, kMaximumWmBaseVersion));
        wmBase_ = static_cast<xdg_wm_base*>(bound);
    } else if (std::strcmp(interfaceName, wl_shm_interface.name) == 0) {
        void* bound = wl_registry_bind(registry, name, &wl_shm_interface, 1);
        sharedMemory_ = static_cast<wl_shm*>(bound);
    } else if (std::strcmp(interfaceName, wl_seat_interface.name) == 0 && version >= kMinimumSeatVersion) {
        void* bound = wl_registry_bind(registry, name, &wl_seat_interface, kMinimumSeatVersion);
        seat_ = std::make_unique<WaylandSeat>(display_, static_cast<wl_seat*>(bound), serialLedger_);
    } else if (std::strcmp(interfaceName, wl_data_device_manager_interface.name) == 0) {
        // Version 1 is the whole selection protocol; what later versions add is drag-and-drop actions.
        void* bound = wl_registry_bind(registry, name, &wl_data_device_manager_interface, 1);
        dataDeviceManager_ = static_cast<wl_data_device_manager*>(bound);
    } else if (std::strcmp(interfaceName, zwp_text_input_manager_v3_interface.name) == 0) {
        void* bound = wl_registry_bind(registry, name, &zwp_text_input_manager_v3_interface,
                                       std::min(version, kMaximumTextInputManagerVersion));
        textInputManager_ = static_cast<zwp_text_input_manager_v3*>(bound);
    } else if (std::strcmp(interfaceName, xdg_activation_v1_interface.name) == 0) {
        void* bound = wl_registry_bind(registry, name, &xdg_activation_v1_interface, 1);
        activation_ = static_cast<xdg_activation_v1*>(bound);
    } else if (std::strcmp(interfaceName, zxdg_decoration_manager_v1_interface.name) == 0) {
        void* bound = wl_registry_bind(registry, name, &zxdg_decoration_manager_v1_interface,
                                       std::min(version, kMaximumDecorationManagerVersion));
        decorationManager_ = static_cast<zxdg_decoration_manager_v1*>(bound);
    } else if (std::strcmp(interfaceName, wp_presentation_interface.name) == 0) {
        void* bound = wl_registry_bind(registry, name, &wp_presentation_interface,
                                       std::min(version, kMaximumPresentationVersion));
        presentation_ = static_cast<wp_presentation*>(bound);
        wp_presentation_add_listener(presentation_, &kPresentationListener, this);
    } else if (std::strcmp(interfaceName, wp_viewporter_interface.name) == 0) {
        viewporter_ = static_cast<wp_viewporter*>(wl_registry_bind(registry, name, &wp_viewporter_interface, 1));
    } else if (std::strcmp(interfaceName, wp_fractional_scale_manager_v1_interface.name) == 0) {
        void* bound = wl_registry_bind(registry, name, &wp_fractional_scale_manager_v1_interface, 1);
        fractionalScaleManager_ = static_cast<wp_fractional_scale_manager_v1*>(bound);
    }
}

WaylandDispatchOutcome WaylandWindow::reportDispatchFailure(int result) {
    const int callErrno = errno;
    const int displayErrno = result < 0 ? wl_display_get_error(display_) : 0;
    const WaylandDispatchOutcome outcome = classifyWaylandDispatchResult(result, displayErrno, callErrno);

    if (outcome == WaylandDispatchOutcome::Continue || outcome == WaylandDispatchOutcome::Retry) {
        return outcome;
    }

    if (outcome == WaylandDispatchOutcome::ProtocolError) {
        const wl_interface* interface = nullptr;
        uint32_t objectId = 0;
        const uint32_t errorCode = wl_display_get_protocol_error(display_, &interface, &objectId);
        const WaylandProtocolErrorDetail detail{
            .interfaceName = interface != nullptr ? interface->name : "unknown",
            .objectId = objectId,
            .errorCode = errorCode,
        };

        reportNativeError(kWaylandErrorSource, formatWaylandProtocolError(detail, std::strerror(displayErrno)));
    } else {
        const int reportedErrno = displayErrno != 0 ? displayErrno : callErrno;
        reportNativeError(kWaylandErrorSource, formatWaylandDisplayError(std::strerror(reportedErrno)));
    }

    closed_ = true;

    return outcome;
}

bool WaylandWindow::dispatchWithTimeout(std::chrono::nanoseconds timeout, std::span<const int> wakeDescriptors) {
    bool hasDispatched = false;

    while (wl_display_prepare_read(display_) != 0) {
        const int dispatchedEvents = wl_display_dispatch_pending(display_);

        if (closesWaylandWindow(reportDispatchFailure(dispatchedEvents))) {
            return true;
        }

        hasDispatched = hasDispatched || dispatchedEvents > 0;
    }

    // Those events may be what the caller waits for, so it gets to look before this blocks.
    if (hasDispatched) {
        timeout = std::chrono::nanoseconds::zero();
    }

    const WaylandDispatchOutcome flushOutcome = reportDispatchFailure(wl_display_flush(display_));

    if (closesWaylandWindow(flushOutcome)) {
        wl_display_cancel_read(display_);

        return true;
    }

    // Back-pressure on the display socket (#331): room for the rest of the requests ends the wait too, and the next
    // call flushes them.
    const short displayEvents = flushOutcome == WaylandDispatchOutcome::Retry ? POLLIN | POLLOUT : POLLIN;

    // The display first, then the clipboard's pipes, so a transfer becoming ready wakes the wait as input does.
    pollDescriptors_.assign(1, pollfd{.fd = wl_display_get_fd(display_), .events = displayEvents, .revents = 0});

    if (clipboard_ != nullptr) {
        clipboard_->transfers().appendPollDescriptors(pollDescriptors_);
    }

    for (const int descriptor : wakeDescriptors) {
        pollDescriptors_.push_back(pollfd{.fd = descriptor, .events = POLLIN, .revents = 0});
    }

    const int readyDescriptors = pollFor(pollDescriptors_, timeout);

    if (readyDescriptors > 0 && (pollDescriptors_.front().revents & POLLIN) != 0) {
        if (closesWaylandWindow(reportDispatchFailure(wl_display_read_events(display_)))) {
            return true;
        }
    } else {
        wl_display_cancel_read(display_);
    }

    reportDispatchFailure(wl_display_dispatch_pending(display_));

    if (clipboard_ != nullptr) {
        clipboard_->transfers().advance();
    }

    return hasDispatched || readyDescriptors > 0;
}

void WaylandWindow::handleActivationTokenDone(void* data, xdg_activation_token_v1* token, const char* tokenString) {
    WaylandWindow* window = static_cast<WaylandWindow*>(data);

    window->requestedActivationToken_ = tokenString == nullptr ? "" : std::string(tokenString);
    xdg_activation_token_v1_destroy(token);
    window->pendingActivationToken_ = nullptr;
}

void WaylandWindow::completeStartupActivation(const std::string& token) {
    if (activation_ == nullptr) {
        return;
    }

    // The inbound half: the token string is the credential, `activate` names the surface it raises.
    xdg_activation_v1_activate(activation_, token.c_str(), surface_);
}

void WaylandWindow::requestActivationToken() {
    if (activation_ == nullptr || pendingActivationToken_ != nullptr) {
        return;
    }

    const std::optional<uint32_t> serial = serialLedger_.requestSerial(WaylandSerialKind::Selection);

    if (!serial.has_value()) {
        // A token bound to no press serial is declined exactly as an interactive move given a release serial is:
        // the ledger's rule, and the reason the request waits until a press has happened rather than sending a
        // serial that is known-wrong. See *Window host* in docs/cpp-toolchain.md.
        return;
    }

    pendingActivationToken_ = xdg_activation_v1_get_activation_token(activation_);
    static const xdg_activation_token_v1_listener kActivationTokenListener = {
        .done = WaylandWindow::handleActivationTokenDone,
    };

    xdg_activation_token_v1_add_listener(pendingActivationToken_, &kActivationTokenListener, this);
    xdg_activation_token_v1_set_serial(pendingActivationToken_, serial.value(), seat_->seat());
    xdg_activation_token_v1_set_surface(pendingActivationToken_, surface_);
    xdg_activation_token_v1_commit(pendingActivationToken_);
}

std::optional<std::string> WaylandWindow::takeActivationToken() {
    std::optional<std::string> token = std::move(requestedActivationToken_);
    requestedActivationToken_.reset();

    return token;
}

void WaylandWindow::onToplevelConfigure(int32_t width, int32_t height, const wl_array* states) {
    applyConfigure(width, height,
                   decodeToplevelStates(static_cast<const uint32_t*>(states->data), states->size / sizeof(uint32_t)));
}

void WaylandWindow::injectConfigure(uint32_t width, uint32_t height, ToplevelState state) noexcept {
    applyConfigure(static_cast<int32_t>(width), static_cast<int32_t>(height), state);
}

void WaylandWindow::applyConfigure(int32_t width, int32_t height, ToplevelState decoded) noexcept {
    if (decoded != toplevelState_) {
        toplevelState_ = decoded;
        pendingStateChange_ = true;
    }

    if (width <= 0 || height <= 0) {
        return;
    }

    const WindowSize configuredSize{static_cast<uint32_t>(width), static_cast<uint32_t>(height)};

    if (configuredSize.width != size_.width || configuredSize.height != size_.height) {
        size_ = configuredSize;
        pendingResize_ = true;

        if (viewport_ != nullptr) {
            wp_viewport_set_destination(viewport_, width, height);
        }
    }
}

// Asking for server-side decorations is the whole negotiation: the compositor answers with a `configure` naming
// the mode it actually chose, and `decideDecorationMode` turns that answer — or its absence, which is GNOME —
// into who draws. Under --force-client-decorations or --no-decorations no decoration object is created at all:
// the first draws its own bar instead, the second asks for nothing and draws nothing.
void WaylandWindow::negotiateDecorations() {
    if (decorationManager_ == nullptr || forceClientDecorations_ || noDecorations_) {
        return;
    }

    toplevelDecoration_ = zxdg_decoration_manager_v1_get_toplevel_decoration(decorationManager_, toplevel_);
    zxdg_toplevel_decoration_v1_add_listener(toplevelDecoration_, &kDecorationListener, this);
    zxdg_toplevel_decoration_v1_set_mode(toplevelDecoration_, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
}

// fractional-scale-v1 requires the viewport: a buffer drawn at the preferred scale only maps back onto the logical
// surface through `wp_viewport.set_destination`, so a compositor missing either leaves the window at scale 1.
void WaylandWindow::attachOutputScale() {
    if (viewporter_ == nullptr || fractionalScaleManager_ == nullptr) {
        return;
    }

    viewport_ = wp_viewporter_get_viewport(viewporter_, surface_);
    wp_viewport_set_destination(viewport_, static_cast<int32_t>(size_.width), static_cast<int32_t>(size_.height));
    fractionalScale_ = wp_fractional_scale_manager_v1_get_fractional_scale(fractionalScaleManager_, surface_);
    wp_fractional_scale_v1_add_listener(fractionalScale_, &kFractionalScaleListener, this);
}

void WaylandWindow::destroyFrameCallback() noexcept {
    if (frameCallback_ != nullptr) {
        wl_callback_destroy(frameCallback_);
        frameCallback_ = nullptr;
    }
}

void WaylandWindow::handleRegistryGlobal(void* data, wl_registry* registry, uint32_t name, const char* interfaceName,
                                         uint32_t version) {
    static_cast<WaylandWindow*>(data)->bindGlobal(registry, name, interfaceName, version);
}

void WaylandWindow::handleRegistryGlobalRemove(void* /*data*/, wl_registry* /*registry*/, uint32_t /*name*/) {}

void WaylandWindow::handleWmBasePing(void* /*data*/, xdg_wm_base* wmBase, uint32_t serial) {
    xdg_wm_base_pong(wmBase, serial);
}

void WaylandWindow::handleSurfaceConfigure(void* data, xdg_surface* xdgSurface, uint32_t serial) {
    WaylandWindow* window = static_cast<WaylandWindow*>(data);

    window->serialLedger_.recordConfigure(serial);
    // Recorded and then read back from the ledger it was just written to, rather than acked from the argument
    // directly: this is the whole of what #330 asks of ack_configure, and it is what keeps this the one
    // ack_configure call site a future one could get wrong by reading a different event's serial.
    xdg_surface_ack_configure(xdgSurface, window->serialLedger_.serial(WaylandSerialKind::Configure));
    window->configured_ = true;
}

void WaylandWindow::handleSurfaceEnter(void* data, wl_surface* /*surface*/, wl_output* /*output*/) {
    ++static_cast<WaylandWindow*>(data)->outputEnterCount_;
}

void WaylandWindow::handleSurfaceLeave(void* data, wl_surface* /*surface*/, wl_output* /*output*/) {
    ++static_cast<WaylandWindow*>(data)->outputLeaveCount_;
}

void WaylandWindow::handleToplevelConfigure(void* data, xdg_toplevel* /*toplevel*/, int32_t width, int32_t height,
                                            wl_array* states) {
    static_cast<WaylandWindow*>(data)->onToplevelConfigure(width, height, states);
}

void WaylandWindow::handleToplevelClose(void* data, xdg_toplevel* /*toplevel*/) {
    static_cast<WaylandWindow*>(data)->closed_ = true;
}

void WaylandWindow::handleToplevelConfigureBounds(void* /*data*/, xdg_toplevel* /*toplevel*/, int32_t /*width*/,
                                                  int32_t /*height*/) {}

void WaylandWindow::handleToplevelWmCapabilities(void* /*data*/, xdg_toplevel* /*toplevel*/,
                                                 wl_array* /*capabilities*/) {}

void WaylandWindow::handleDecorationConfigure(void* data, zxdg_toplevel_decoration_v1* /*decoration*/, uint32_t mode) {
    static_cast<WaylandWindow*>(data)->configuredDecorationMode_ = mode;
}

void WaylandWindow::handleFrameDone(void* data, wl_callback* callback, uint32_t /*time*/) {
    WaylandWindow* window = static_cast<WaylandWindow*>(data);

    wl_callback_destroy(callback);
    window->frameCallback_ = nullptr;
    window->frameCallbackFired_ = true;
    // An empty commit's callback means a refresh went by with nothing painted. A frame that replaces the empty commit
    // before this is that refresh's own, so its interval is a frame time (#1005).
    window->hasSkippedFrame_ = window->hasSkippedFrame_ || window->isCallbackOfEmptyCommit_;

    // The readiness signal of #373 degrades to this callback only when the compositor advertises no
    // wp_presentation: with it bound, handleFeedbackPresented is the more precise signal, because a frame
    // callback fires on every commit regardless of whether that commit ever reached the screen.
    if (window->presentation_ == nullptr) {
        window->presentedFirstFrame_ = true;
    }
}

void WaylandWindow::handlePreferredScale(void* data, wp_fractional_scale_v1* /*fractionalScale*/, uint32_t scale) {
    WaylandWindow* window = static_cast<WaylandWindow*>(data);

    if (scale == 0 || scale == window->preferredScale_) {
        return;
    }

    window->preferredScale_ = scale;
    window->pendingResize_ = true;
}

// The presentation clock is whatever clock_id names, and it is retained rather than dropped: `FrameTiming` only
// ever subtracts two presentation timestamps, but the frame journal compares one against a `steady_clock` dirty
// edge, which needs the domain resolved. See `presentationClockOffsetNanoseconds` in FrameJournal.h.
void WaylandWindow::handlePresentationClockId(void* data, wp_presentation* /*presentation*/, uint32_t clockId) {
    static_cast<WaylandWindow*>(data)->presentationClockId_ = clockId;
}

void WaylandWindow::handleFeedbackSyncOutput(void* /*data*/, struct wp_presentation_feedback* /*feedback*/,
                                             wl_output* /*output*/) {}

// `presented` and `discarded` are both destructor events: the compositor has already destroyed the server-side
// object, and the client-side proxy is this handler's to free.
void WaylandWindow::handleFeedbackPresented(void* data, struct wp_presentation_feedback* feedback, uint32_t secondsHigh,
                                            uint32_t secondsLow, uint32_t nanoseconds, uint32_t refresh,
                                            uint32_t sequenceHigh, uint32_t sequenceLow, uint32_t flags) {
    WaylandWindow* window = static_cast<WaylandWindow*>(data);
    const uint64_t seconds = (static_cast<uint64_t>(secondsHigh) << kHighWordShift) | secondsLow;
    const uint64_t presentedNanoseconds = (seconds * kNanosecondsPerSecond) + nanoseconds;
    const uint64_t sequence = (static_cast<uint64_t>(sequenceHigh) << kHighWordShift) | sequenceLow;

    const auto frame = window->frameTiming_.recordPresented(sequence, presentedNanoseconds, refresh, flags);
    if (window->logFrames_) {
        window->presentationEvents_.push_back({presentationFeedbackId(feedback), frame});
    }
    window->presentedFirstFrame_ = true;
    wp_presentation_feedback_destroy(feedback);
}

void WaylandWindow::handleFeedbackPresentedAfterIdle(void* data, struct wp_presentation_feedback* feedback,
                                                     uint32_t secondsHigh, uint32_t secondsLow, uint32_t nanoseconds,
                                                     uint32_t refresh, uint32_t sequenceHigh, uint32_t sequenceLow,
                                                     uint32_t flags) {
    static_cast<WaylandWindow*>(data)->frameTiming_.startRun();
    handleFeedbackPresented(data, feedback, secondsHigh, secondsLow, nanoseconds, refresh, sequenceHigh, sequenceLow,
                            flags);
}

void WaylandWindow::handleFeedbackDiscarded(void* data, struct wp_presentation_feedback* feedback) {
    static_cast<WaylandWindow*>(data)->recordDiscardedFeedback(feedback, false);
}

void WaylandWindow::handleFeedbackDiscardedAfterIdle(void* data, struct wp_presentation_feedback* feedback) {
    static_cast<WaylandWindow*>(data)->recordDiscardedFeedback(feedback, true);
}

void WaylandWindow::recordDiscardedFeedback(struct wp_presentation_feedback* feedback, bool startsRun) {
    frameTiming_.recordDiscarded(startsRun);
    if (logFrames_) {
        presentationEvents_.push_back({presentationFeedbackId(feedback), std::nullopt});
    }

    // A discarded content update is owed no `wl_surface.frame` callback, so a client that only draws on one would
    // stop here and show whatever the compositor last accepted, which after the first frame is nothing.
    contentUpdateDiscarded_ = true;
    wp_presentation_feedback_destroy(feedback);
}

} // namespace react_native_linux
