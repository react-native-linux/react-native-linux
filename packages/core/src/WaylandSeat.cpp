#include "WaylandSeat.h"

#include "TextInputClient.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <linux/input-event-codes.h>
#include <memory>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

namespace react_native_linux {

namespace {

constexpr int kUnmappedButton = -1;
constexpr size_t kKeysymNameCapacity = 64;
// The longest text one key can produce is one UTF-8 code point, which is four bytes, plus the terminator
// xkb_state_key_get_utf8 always writes.
constexpr size_t kKeyTextCapacity = 8;
// libxkbcommon reports a key as pressed with the evdev keycode the kernel used plus this offset, which is the X11
// keycode convention every keymap in the wild is written against.
constexpr uint32_t kEvdevToXkbKeycodeOffset = 8;

std::string keysymName(xkb_state* keyboardState, uint32_t keycode) {
    const xkb_keysym_t keysym = xkb_state_key_get_one_sym(keyboardState, keycode);
    std::array<char, kKeysymNameCapacity> name{};
    const int written = xkb_keysym_get_name(keysym, name.data(), name.size());

    if (written <= 0) {
        return {};
    }

    return std::string(name.data(), static_cast<size_t>(written));
}

/**
 * The text this key produces under the modifiers currently held, which is one half of the DOM `key` value.
 * A key that produces none — every named key, and every modifier — reports nothing rather than a control
 * character; `domKeyName` is what decides between the two.
 */
std::string keyText(xkb_state* keyboardState, uint32_t keycode) {
    std::array<char, kKeyTextCapacity> text{};
    const int written = xkb_state_key_get_utf8(keyboardState, keycode, text.data(), text.size());

    if (written <= 0 || static_cast<size_t>(written) >= text.size()) {
        return {};
    }

    return std::string(text.data(), static_cast<size_t>(written));
}

bool isModifierActive(xkb_state* keyboardState, const char* modifierName) {
    return xkb_state_mod_name_is_active(keyboardState, modifierName, XKB_STATE_MODS_EFFECTIVE) > 0;
}

/** Milliseconds on `CLOCK_MONOTONIC`, the clock the repeat delay and rate are measured against (#65). */
uint64_t monotonicMilliseconds() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

facebook::react::Point surfacePoint(wl_fixed_t x, wl_fixed_t y) {
    return {.x = static_cast<float>(wl_fixed_to_double(x)), .y = static_cast<float>(wl_fixed_to_double(y))};
}

} // namespace

wl_seat_listener WaylandSeat::makeSeatListener() {
    wl_seat_listener listener{};

    listener.capabilities = WaylandSeat::handleSeatCapabilities;
    listener.name = WaylandSeat::handleSeatName;

    return listener;
}

wl_pointer_listener WaylandSeat::makePointerListener() {
    // Value-initialised and then filled member by member rather than with a designated initialiser: the struct
    // grows a member with every wl_pointer version libwayland learns, and naming them all would tie this file to
    // one libwayland release. Everything wl_pointer version 5 can send is assigned here; the rest stay null and
    // are unreachable because the bound version is what decides which events a compositor may send.
    wl_pointer_listener listener{};

    listener.enter = WaylandSeat::handlePointerEnter;
    listener.leave = WaylandSeat::handlePointerLeave;
    listener.motion = WaylandSeat::handlePointerMotion;
    listener.button = WaylandSeat::handlePointerButton;
    listener.axis = WaylandSeat::handlePointerAxis;
    listener.frame = WaylandSeat::handlePointerFrame;
    listener.axis_source = WaylandSeat::handlePointerAxisSource;
    listener.axis_stop = WaylandSeat::handlePointerAxisStop;
    listener.axis_discrete = WaylandSeat::handlePointerAxisDiscrete;
    listener.axis_value120 = WaylandSeat::handlePointerAxisValue120;

    return listener;
}

wl_keyboard_listener WaylandSeat::makeKeyboardListener() {
    wl_keyboard_listener listener{};

    listener.keymap = WaylandSeat::handleKeyboardKeymap;
    listener.enter = WaylandSeat::handleKeyboardEnter;
    listener.leave = WaylandSeat::handleKeyboardLeave;
    listener.key = WaylandSeat::handleKeyboardKey;
    listener.modifiers = WaylandSeat::handleKeyboardModifiers;
    listener.repeat_info = WaylandSeat::handleKeyboardRepeatInfo;

    return listener;
}

const wl_seat_listener WaylandSeat::kSeatListener = WaylandSeat::makeSeatListener();

const wl_pointer_listener WaylandSeat::kPointerListener = WaylandSeat::makePointerListener();

const wl_keyboard_listener WaylandSeat::kKeyboardListener = WaylandSeat::makeKeyboardListener();

const wl_callback_listener WaylandSeat::kPointerSyncListener{.done = WaylandSeat::handlePointerSync};

WaylandSeat::WaylandSeat(wl_display* display, wl_seat* seat, WaylandSerialLedger& serialLedger)
    : display_(display), seat_(seat), xkbContext_(xkb_context_new(XKB_CONTEXT_NO_FLAGS)), serialLedger_(serialLedger) {
    wl_seat_add_listener(seat_, &kSeatListener, this);
}

WaylandSeat::~WaylandSeat() noexcept {
    // Before the seat proxy goes away: destroying a zwp_text_input_v3 is a request that names it.
    textInput_.reset();
    releasePointer();
    releaseKeyboard();
    if (touch_ != nullptr) {
        wl_touch_release(touch_);
    }

    if (keyboardState_ != nullptr) {
        xkb_state_unref(keyboardState_);
    }

    if (keymap_ != nullptr) {
        xkb_keymap_unref(keymap_);
    }

    if (xkbContext_ != nullptr) {
        xkb_context_unref(xkbContext_);
    }

    if (seat_ != nullptr) {
        wl_seat_release(seat_);
    }
}

wl_seat* WaylandSeat::seat() const noexcept { return seat_; }

std::vector<InputEvent> WaylandSeat::takeEvents() { return queue_.drain(); }

std::vector<InputEvent> WaylandSeat::takeDiscreteEvents() { return queue_.drainThroughDiscrete(); }

bool WaylandSeat::hasPendingEvents() const noexcept { return !queue_.isEmpty(); }

bool WaylandSeat::isKeyHeld() const noexcept { return heldKeyCode_.has_value(); }

size_t WaylandSeat::droppedEventCount() const noexcept { return queue_.droppedEventCount(); }

void WaylandSeat::advanceKeyRepeat() {
    const uint32_t repeats = keyRepeat_.advance(monotonicMilliseconds());

    if (!heldKeyCode_.has_value() || keyboardState_ == nullptr) {
        return;
    }

    for (uint32_t index = 0; index < repeats; ++index) {
        InputEvent repeated = makeKeyEvent(heldKeyCode_.value(), InputEventKind::KeyPress);
        repeated.repeat = true;
        repeated.eventTimeMilliseconds = 0;
        queue_.push(repeated);
    }
}

void WaylandSeat::pushTouch(InputEvent event) {
    event.modifiers = modifiers_;
    queue_.pushTouch(event);
}

void WaylandSeat::updateCapabilities(uint32_t capabilities) {
    const bool hasPointer = (capabilities & WL_SEAT_CAPABILITY_POINTER) != 0;
    const bool hasKeyboard = (capabilities & WL_SEAT_CAPABILITY_KEYBOARD) != 0;

    const bool hasTouch = (capabilities & WL_SEAT_CAPABILITY_TOUCH) != 0;
    if (hasTouch && touch_ == nullptr) {
        static const wl_touch_listener listener{
            .down =
                [](void* data, wl_touch*, uint32_t serial, uint32_t time, wl_surface*, int32_t id, wl_fixed_t x,
                   wl_fixed_t y) {
                    auto& seat = *static_cast<WaylandSeat*>(data);
                    seat.serialLedger_.recordTouchDown(serial);
                    seat.pushTouch({.kind = InputEventKind::TouchDown,
                                    .surfacePoint = surfacePoint(x, y),
                                    .touchId = id,
                                    .eventTimeMilliseconds = seat.recordEventTime(time)});
                },
            .up =
                [](void* data, wl_touch*, uint32_t, uint32_t time, int32_t id) {
                    auto& seat = *static_cast<WaylandSeat*>(data);
                    seat.pushTouch({.kind = InputEventKind::TouchUp,
                                    .touchId = id,
                                    .eventTimeMilliseconds = seat.recordEventTime(time)});
                },
            .motion =
                [](void* data, wl_touch*, uint32_t time, int32_t id, wl_fixed_t x, wl_fixed_t y) {
                    auto& seat = *static_cast<WaylandSeat*>(data);
                    seat.pushTouch({.kind = InputEventKind::TouchMove,
                                    .surfacePoint = surfacePoint(x, y),
                                    .touchId = id,
                                    .eventTimeMilliseconds = seat.recordEventTime(time)});
                },
            .frame = [](void*, wl_touch*) {},
            .cancel =
                [](void* data, wl_touch*) {
                    static_cast<WaylandSeat*>(data)->pushTouch({.kind = InputEventKind::TouchCancel});
                },
            .shape = nullptr,
            .orientation = nullptr};
        touch_ = wl_seat_get_touch(seat_);
        wl_touch_add_listener(touch_, &listener, this);
    } else if (!hasTouch && touch_ != nullptr) {
        pushTouch({.kind = InputEventKind::TouchCancel});
        wl_touch_release(touch_);
        touch_ = nullptr;
    }

    if (hasPointer && pointer_ == nullptr) {
        pointer_ = wl_seat_get_pointer(seat_);
        wl_pointer_add_listener(pointer_, &kPointerListener, this);
        pointerSync_ = wl_display_sync(display_);
        wl_callback_add_listener(pointerSync_, &kPointerSyncListener, this);
    } else if (!hasPointer) {
        releasePointer();
    }

    if (hasKeyboard && keyboard_ == nullptr) {
        keyboard_ = wl_seat_get_keyboard(seat_);
        wl_keyboard_add_listener(keyboard_, &kKeyboardListener, this);
    } else if (!hasKeyboard) {
        releaseKeyboard();
    }
}

void WaylandSeat::loadKeymap(uint32_t format, int32_t keymapDescriptor, uint32_t size) {
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || xkbContext_ == nullptr) {
        close(keymapDescriptor);

        return;
    }

    void* mapped = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, keymapDescriptor, 0);

    if (mapped != MAP_FAILED) {
        xkb_keymap* keymap = xkb_keymap_new_from_string(xkbContext_, static_cast<const char*>(mapped),
                                                        XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);

        munmap(mapped, size);

        if (keymap != nullptr) {
            if (keyboardState_ != nullptr) {
                xkb_state_unref(keyboardState_);
            }

            if (keymap_ != nullptr) {
                xkb_keymap_unref(keymap_);
            }

            keymap_ = keymap;
            keyboardState_ = xkb_state_new(keymap_);
        }
    }

    close(keymapDescriptor);
}

void WaylandSeat::updateModifiers(uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group) {
    if (keyboardState_ == nullptr) {
        return;
    }

    xkb_state_update_mask(keyboardState_, depressed, latched, locked, 0, 0, group);

    modifiers_.control = isModifierActive(keyboardState_, XKB_MOD_NAME_CTRL);
    modifiers_.shift = isModifierActive(keyboardState_, XKB_MOD_NAME_SHIFT);
    modifiers_.alt = isModifierActive(keyboardState_, XKB_MOD_NAME_ALT);
    modifiers_.meta = isModifierActive(keyboardState_, XKB_MOD_NAME_LOGO);
}

uint32_t WaylandSeat::recordEventTime(uint32_t timeMilliseconds) {
    if (timeMilliseconds != 0) {
        lastEventTimeMilliseconds_ = timeMilliseconds;
    }

    return lastEventTimeMilliseconds_;
}

void WaylandSeat::pushPointerPosition(InputEventKind kind, int32_t surfaceX, int32_t surfaceY,
                                      uint32_t timeMilliseconds) {
    pointerPosition_ = surfacePoint(surfaceX, surfaceY);

    queue_.push(InputEvent{.kind = kind,
                           .surfacePoint = pointerPosition_,
                           .modifiers = modifiers_,
                           .eventTimeMilliseconds = timeMilliseconds});
}

void WaylandSeat::pushPointerButton(uint32_t serial, uint32_t button, uint32_t state, uint32_t timeMilliseconds) {
    serialLedger_.recordPointerButton(serial, state == WL_POINTER_BUTTON_STATE_PRESSED);

    const int domButton = domButtonOfEvdevCode(button);

    if (domButton == kUnmappedButton) {
        return;
    }

    const InputEventKind kind = state == WL_POINTER_BUTTON_STATE_PRESSED ? InputEventKind::PointerButtonPress
                                                                         : InputEventKind::PointerButtonRelease;

    queue_.push(InputEvent{.kind = kind,
                           .surfacePoint = pointerPosition_,
                           .button = domButton,
                           .modifiers = modifiers_,
                           .eventTimeMilliseconds = timeMilliseconds});
}

void WaylandSeat::pushPointerLeave(uint32_t timeMilliseconds) {
    queue_.push(InputEvent{.kind = InputEventKind::PointerLeave,
                           .surfacePoint = pointerPosition_,
                           .modifiers = modifiers_,
                           .eventTimeMilliseconds = timeMilliseconds});
}

InputEvent WaylandSeat::makeKeyEvent(uint32_t evdevKeycode, InputEventKind kind) const {
    const uint32_t xkbKeycode = evdevKeycode + kEvdevToXkbKeycodeOffset;

    // The DOM names are computed here rather than downstream because this is the only place that has an
    // xkb_state; the naming rules themselves are in InputPipeline, where the coverage gate scores them.
    return InputEvent{.kind = kind,
                      .surfacePoint = pointerPosition_,
                      .key = domKeyName(keysymName(keyboardState_, xkbKeycode), keyText(keyboardState_, xkbKeycode)),
                      .code = domKeyCode(evdevKeycode),
                      .modifiers = modifiers_,
                      .eventTimeMilliseconds = 0};
}

void WaylandSeat::pushKey(uint32_t serial, uint32_t key, uint32_t state, uint32_t timeMilliseconds) {
    serialLedger_.recordKeyboardKey(serial, state == WL_KEYBOARD_KEY_STATE_PRESSED);

    if (keyboardState_ == nullptr) {
        return;
    }

    const bool isPressed = state == WL_KEYBOARD_KEY_STATE_PRESSED;
    InputEvent event = makeKeyEvent(key, isPressed ? InputEventKind::KeyPress : InputEventKind::KeyRelease);
    event.eventTimeMilliseconds = timeMilliseconds;

    queue_.push(event);

    // Repeat tracks the most recently pressed key (#65): a release of a different, still-held key leaves the
    // repeat running, and only the release of the key it is repeating for stops it. A key the keymap marks as
    // non-repeating — a modifier, Caps Lock — never arms it.
    if (isPressed) {
        if (xkb_keymap_key_repeats(keymap_, key + kEvdevToXkbKeycodeOffset) != 0) {
            heldKeyCode_ = key;
            keyRepeat_.press(monotonicMilliseconds());
        }
    } else if (heldKeyCode_.has_value() && heldKeyCode_.value() == key) {
        keyRepeat_.release();
        heldKeyCode_.reset();
    }
}

void WaylandSeat::releasePointer() noexcept {
    destroyPointerSync();
    hasPointer_ = false;

    if (pointer_ != nullptr) {
        wl_pointer_release(pointer_);
        pointer_ = nullptr;
    }
}

void WaylandSeat::destroyPointerSync() noexcept {
    if (pointerSync_ != nullptr) {
        wl_callback_destroy(pointerSync_);
        pointerSync_ = nullptr;
    }
}

void WaylandSeat::handlePointerSync(void* data, wl_callback* /*callback*/, uint32_t /*callbackData*/) {
    WaylandSeat* seat = static_cast<WaylandSeat*>(data);

    seat->destroyPointerSync();
    seat->hasPointer_ = true;
}

void WaylandSeat::releaseKeyboard() noexcept {
    if (keyboard_ != nullptr) {
        wl_keyboard_release(keyboard_);
        keyboard_ = nullptr;
    }

    hasKeyboardFocus_ = false;
    // No keyboard, no repeat: with the capability gone no release can ever arrive to stop it.
    keyRepeat_.release();
    heldKeyCode_.reset();
}

void WaylandSeat::handleSeatCapabilities(void* data, wl_seat* /*seat*/, uint32_t capabilities) {
    static_cast<WaylandSeat*>(data)->updateCapabilities(capabilities);
}

void WaylandSeat::handleSeatName(void* /*data*/, wl_seat* /*seat*/, const char* /*name*/) {}

void WaylandSeat::handlePointerEnter(void* data, wl_pointer* /*pointer*/, uint32_t serial, wl_surface* /*surface*/,
                                     int32_t surfaceX, int32_t surfaceY) {
    WaylandSeat* seat = static_cast<WaylandSeat*>(data);

    seat->serialLedger_.recordPointerEnter(serial);
    seat->pushPointerPosition(InputEventKind::PointerMotion, surfaceX, surfaceY, seat->lastEventTimeMilliseconds_);
}

void WaylandSeat::handlePointerLeave(void* data, wl_pointer* /*pointer*/, uint32_t /*serial*/,
                                     wl_surface* /*surface*/) {
    WaylandSeat* seat = static_cast<WaylandSeat*>(data);

    seat->pushPointerLeave(seat->lastEventTimeMilliseconds_);
}

void WaylandSeat::handlePointerMotion(void* data, wl_pointer* /*pointer*/, uint32_t time, int32_t surfaceX,
                                      int32_t surfaceY) {
    WaylandSeat* seat = static_cast<WaylandSeat*>(data);

    seat->pushPointerPosition(InputEventKind::PointerMotion, surfaceX, surfaceY, seat->recordEventTime(time));
}

void WaylandSeat::handlePointerButton(void* data, wl_pointer* /*pointer*/, uint32_t serial, uint32_t time,
                                      uint32_t button, uint32_t state) {
    WaylandSeat* seat = static_cast<WaylandSeat*>(data);

    seat->pushPointerButton(serial, button, state, seat->recordEventTime(time));
}

namespace {

/**
 * One scroll event, with the seat's last pointer position and modifier state attached because `wl_pointer` sends
 * neither with an axis event.
 *
 * Wayland's axis value grows as the surface scrolls down or right, which is the direction React Native's
 * `contentOffset` grows in, so the sign passes through untouched. Nothing here decides what a value means: the
 * queue pairs a discrete notch with the `axis` event that duplicates it and the `ScrollController` turns whatever
 * survives into motion, because both of those are arithmetic a unit test can see and this file is not.
 */
InputEvent makeScrollEvent(InputEventKind kind, uint32_t waylandAxis, double amount,
                           facebook::react::Point surfacePoint, InputModifiers modifiers, uint32_t timeMilliseconds) {
    return InputEvent{.kind = kind,
                      .surfacePoint = surfacePoint,
                      .modifiers = modifiers,
                      .scrollAxis = scrollAxisForPointerAxis(waylandAxis, modifiers),
                      .scrollAmount = amount,
                      .eventTimeMilliseconds = timeMilliseconds};
}

} // namespace

void WaylandSeat::handlePointerAxis(void* data, wl_pointer* /*pointer*/, uint32_t time, uint32_t axis, int32_t value) {
    WaylandSeat* seat = static_cast<WaylandSeat*>(data);

    seat->queue_.push(makeScrollEvent(InputEventKind::PointerScrollContinuous, axis, wl_fixed_to_double(value),
                                      seat->pointerPosition_, seat->modifiers_, seat->recordEventTime(time)));
}

void WaylandSeat::handlePointerFrame(void* /*data*/, wl_pointer* /*pointer*/) {}

// wl_pointer.axis_source distinguishes a wheel from a finger, and routing does not read it: axis_discrete (or
// axis_value120) is what a wheel sends and axis_stop is what a finger sends, so the event kind that arrives is
// already the routing decision - wheel and wheel_tilt sources produce discrete events, finger and continuous
// produce tracked ones, and the sources this platform does not distinguish (wheel_button, finger_count) route
// exactly as the events they accompany. A wp_pointer_gestures pinch is out of scope: no handler, recorded here
// as the decision (react-native-macos#705).
void WaylandSeat::handlePointerAxisSource(void* /*data*/, wl_pointer* /*pointer*/, uint32_t /*axisSource*/) {}

// wl_pointer.axis_value120 replaces axis_discrete for clients on wl_pointer version 8+: 120 units are one
// detent, and the fractions are kept so a high-resolution wheel scrolls smoothly instead of stepping. A
// compositor on the negotiated version sends value120 INSTEAD of axis_discrete, so the two handlers cannot
// double-count one detent.
void WaylandSeat::handlePointerAxisValue120(void* data, wl_pointer* /*pointer*/, uint32_t axis, int32_t value120) {
    WaylandSeat* seat = static_cast<WaylandSeat*>(data);

    seat->queue_.push(makeScrollEvent(InputEventKind::PointerScrollDiscrete, axis, notchesForValue120(value120),
                                      seat->pointerPosition_, seat->modifiers_, seat->recordEventTime(0)));
}

void WaylandSeat::handlePointerAxisStop(void* data, wl_pointer* /*pointer*/, uint32_t time, uint32_t axis) {
    WaylandSeat* seat = static_cast<WaylandSeat*>(data);

    seat->queue_.push(makeScrollEvent(InputEventKind::PointerScrollStop, axis, 0.0, seat->pointerPosition_,
                                      seat->modifiers_, seat->recordEventTime(time)));
}

void WaylandSeat::handlePointerAxisDiscrete(void* data, wl_pointer* /*pointer*/, uint32_t axis, int32_t discrete) {
    WaylandSeat* seat = static_cast<WaylandSeat*>(data);

    seat->queue_.push(makeScrollEvent(InputEventKind::PointerScrollDiscrete, axis, discrete, seat->pointerPosition_,
                                      seat->modifiers_, seat->recordEventTime(0)));
}

void WaylandSeat::handleKeyboardKeymap(void* data, wl_keyboard* /*keyboard*/, uint32_t format, int32_t keymapDescriptor,
                                       uint32_t size) {
    static_cast<WaylandSeat*>(data)->loadKeymap(format, keymapDescriptor, size);
}

void WaylandSeat::handleKeyboardEnter(void* data, wl_keyboard* /*keyboard*/, uint32_t serial, wl_surface* /*surface*/,
                                      wl_array* /*keys*/) {
    WaylandSeat* seat = static_cast<WaylandSeat*>(data);

    seat->serialLedger_.recordKeyboardEnter(serial);
    seat->hasKeyboardFocus_ = true;
}

void WaylandSeat::handleKeyboardLeave(void* data, wl_keyboard* /*keyboard*/, uint32_t /*serial*/,
                                      wl_surface* /*surface*/) {
    WaylandSeat* seat = static_cast<WaylandSeat*>(data);

    seat->hasKeyboardFocus_ = false;
    // The compositor will not deliver the release for a key held when focus left, so repeat has to stop here.
    seat->keyRepeat_.release();
    seat->heldKeyCode_.reset();
}

void WaylandSeat::handleKeyboardKey(void* data, wl_keyboard* /*keyboard*/, uint32_t serial, uint32_t time, uint32_t key,
                                    uint32_t state) {
    WaylandSeat* seat = static_cast<WaylandSeat*>(data);

    seat->pushKey(serial, key, state, seat->recordEventTime(time));
}

void WaylandSeat::handleKeyboardModifiers(void* data, wl_keyboard* /*keyboard*/, uint32_t /*serial*/,
                                          uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group) {
    static_cast<WaylandSeat*>(data)->updateModifiers(depressed, latched, locked, group);
}

void WaylandSeat::handleKeyboardRepeatInfo(void* data, wl_keyboard* /*keyboard*/, int32_t rate, int32_t delay) {
    static_cast<WaylandSeat*>(data)->keyRepeat_.setRepeatInfo(rate, delay);
}

void WaylandSeat::attachTextInput(zwp_text_input_manager_v3* manager) {
    textInput_ = std::make_unique<TextInputClient>(manager, seat_, queue_);
}

TextInputClient* WaylandSeat::textInput() const noexcept { return textInput_.get(); }

bool WaylandSeat::hasKeyboardFocus() const noexcept { return hasKeyboardFocus_; }

bool WaylandSeat::hasPointer() const noexcept { return hasPointer_; }

} // namespace react_native_linux
