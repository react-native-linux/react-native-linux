#pragma once

#include <cstddef>
#include <cstdint>
#include <folly/dynamic.h>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <react/renderer/components/view/PointerEvent.h>
#include <react/renderer/components/view/TouchEvent.h>
#include <react/renderer/core/ReactPrimitives.h>
#include <react/renderer/graphics/Point.h>

namespace react_native_linux {

/**
 * The modifier state as the keyboard last reported it, carried on every event because a pointer event needs it too.
 */
struct InputModifiers {
    bool control{false};
    bool shift{false};
    bool alt{false};
    bool meta{false};
};

enum class InputEventKind : uint8_t {
    PointerMotion,
    PointerButtonPress,
    PointerButtonRelease,
    PointerLeave,
    TouchDown,
    TouchMove,
    TouchUp,
    TouchCancel,
    KeyPress,
    KeyRelease,
    ImePreedit,
    ImeCommit,
    ImeDeleteSurrounding,
    /**
     * `wl_pointer.axis`: a smooth scroll delta in surface points, which is what a touchpad produces while two
     * fingers are down.
     */
    PointerScrollContinuous,
    /**
     * `wl_pointer.axis_discrete`: whole wheel notches. A compositor sends an `axis` event carrying the same notch
     * in units of its own choosing alongside it, and the queue drops that one in favour of this one.
     */
    PointerScrollDiscrete,
    /**
     * `wl_pointer.axis_stop`: the fingers left the touchpad, so whatever velocity the last deltas implied becomes
     * a fling.
     */
    PointerScrollStop,
};

/**
 * Which axis a scroll event moved. `wl_pointer` numbers these 0 and 1; this is the same pair, named.
 */
enum class ScrollAxisKind : uint8_t {
    Vertical,
    Horizontal,
};

/**
 * One thing the compositor told us, in surface coordinates and with no Wayland types in it.
 *
 * `button` is the DOM button number — 0 primary, 1 auxiliary, 2 secondary — not the `BTN_*` code Wayland sends;
 * the seat maps it. `key` and `code` are the DOM key values `domKeyName` and `domKeyCode` produce, and are empty
 * for pointer events. `scrollAmount` is points for `PointerScrollContinuous`, whole notches for
 * `PointerScrollDiscrete`, and unused otherwise; both grow in the direction `contentOffset` grows in, which is
 * content moving up or left.
 *
 * `eventTimeMilliseconds` is the timestamp carried by the pointer, keyboard or touch event, in the compositor's own
 * units. Wayland defines its base as unspecified, so it is meaningful only for relative comparisons within the session
 * — which is what the axis lock uses it for — and the window maps it onto the client clock once per session into
 * `eventTime`. `eventTime` is that mapped value; it is absent for a synthetic injected event and for a protocol
 * event that carried no time, and the pointer event falls back to the route time then.
 */
struct InputEvent {
    InputEventKind kind{InputEventKind::PointerMotion};
    facebook::react::Point surfacePoint{};
    int touchId{0};
    int button{0};
    std::string key{};
    std::string code{};
    InputModifiers modifiers{};
    std::string text{};
    int32_t preeditCursorBegin{0};
    int32_t preeditCursorEnd{0};
    uint32_t deleteBeforeLength{0};
    uint32_t deleteAfterLength{0};
    /** The field that owned the IME session, or zero for an unbound injected event. */
    int32_t imeFieldTag{0};
    ScrollAxisKind scrollAxis{ScrollAxisKind::Vertical};
    double scrollAmount{0.0};
    uint32_t eventTimeMilliseconds{0};
    std::optional<facebook::react::HighResTimeStamp> eventTime{};
    /** A `keyDown` the platform synthesized from `wl_keyboard.repeat_info`, not one the compositor sent (#65). */
    bool repeat{false};
};

/**
 * Whether this event belongs to the scroll pipeline rather than the pointer one. The two are routed separately
 * because a wheel moves the deepest `<ScrollView>` under the pointer, which is not the node a click would land on.
 */
bool isScrollEvent(const InputEvent& event);

/**
 * Maps the compositor's event clock onto the client's `HighResTimeStamp` clock (#455).
 *
 * Wayland carries a millisecond `time` with every pointer and keyboard event, but the protocol does not say what
 * its zero point is — a compositor may count from boot, from its own start, or from anything else. The first
 * timed event samples the offset between the two clocks and every later event is shifted by it, so a client never
 * assumes the compositor shares `steady_clock`'s epoch. The first event reads as its own receipt time, which is
 * the best a cross-clock mapping can say without a round trip, and the offset it establishes keeps later events
 * in the correct relative order.
 */
class EventTimeMapper final {
public:
    facebook::react::HighResTimeStamp map(uint32_t eventTimeMilliseconds, facebook::react::HighResTimeStamp now);

private:
    std::optional<facebook::react::HighResDuration> offset_;
};

/**
 * The earliest mapped event time in a batch, in `std::chrono::steady_clock` nanoseconds, or nothing when no event
 * in the batch was timed. The frame journal charges it to the frame that answers the input, which is what turns
 * the compositor's own timestamp into an observable input-to-present latency (#455).
 */
std::optional<uint64_t> earliestEventTimeNanoseconds(const std::vector<InputEvent>& events);

/**
 * The scroll axis a `wl_pointer` axis event takes. A horizontal axis is horizontal, and a vertical axis with
 * shift held is horizontal too - the wheel-and-shift horizontal scrolling a desktop user expects and a mouse
 * without a horizontal wheel cannot send (react-native-macos#1922). Without shift, the axis passes through.
 */
ScrollAxisKind scrollAxisForPointerAxis(uint32_t waylandAxis, const InputModifiers& modifiers);

/**
 * The notch count one `wl_pointer.axis_value120` event carries: 120 units are one logical detent, so a 30 is a
 * quarter detent and a -240 is two backward detents. The fractions are kept - the scroll integration consumes
 * partial notches, which is what makes a high-resolution wheel smooth where `axis_discrete` steps.
 */
double notchesForValue120(int32_t value120);

/**
 * The dominant-axis lock a two-finger touchpad scroll needs (#341).
 *
 * Wayland hands a client raw axis deltas and nothing else, and a two-finger scroll is never exactly vertical, so
 * without a lock a downward scroll inside a horizontally scrollable row drifts sideways. The rule is GPUI's
 * `OngoingScroll`: the first non-zero delta picks the dominant axis and the other axis is zeroed while the lock
 * holds; the lock releases only when the other axis exceeds `kUnlockDistancePoints` and is at least
 * `kUnlockRatio` times the locked axis's accumulated distance — a deliberate turn; and a pause longer than
 * `kGestureSeparationMilliseconds` starts a new gesture when the compositor sent no `axis_stop`. A discrete wheel
 * is neither locked nor locking, because it is already axis-aligned by construction.
 */
class ScrollAxisLock final {
public:
    /** Public so the unit table and the implementation cannot drift apart on the numbers. */
    static constexpr uint32_t kGestureSeparationMilliseconds = 28;
    static constexpr double kUnlockDistancePoints = 6.0;
    static constexpr double kUnlockRatio = 1.9;

    /**
     * The amount to apply for one scroll event. A continuous delta is suppressed to zero while the other axis
     * holds the lock; a discrete wheel passes through untouched. `eventTimeMilliseconds` is the compositor's event
     * time, used only to detect the pause between two gestures; zero means unknown and cannot delimit one.
     */
    double filter(const InputEvent& event);

    /** `wl_pointer.axis_stop`: the fingers left the touchpad, so the next delta starts a new gesture. */
    void release();

private:
    std::optional<ScrollAxisKind> lockedAxis_;
    double lockedDistance_{0.0};
    std::optional<uint32_t> lastEventTimeMilliseconds_;
};

/**
 * The W3C `button` number an evdev button code maps to: 0 primary, 1 auxiliary, 2 secondary, 3 and 4 the
 * backward/forward pair the side buttons of a five-button mouse send. Returns -1 for codes the platform does not
 * name, and the seat drops the events carrying those.
 */
int domButtonOfEvdevCode(uint32_t evdevCode);

/**
 * The W3C `buttons` bitmask bit for one DOM button number: 1 primary, 2 secondary, 4 auxiliary, 8 backward, 16
 * forward. Returns 0 for anything else, which is the mask of a pointer with no buttons held.
 */
int buttonsMaskOfDomButton(int domButton);

/**
 * Touch up and cancel must still end their contacts when the queue is full.
 */
constexpr size_t kInputQueueCapacity = 256;

/**
 * The queue between the compositor and the frame: everything that arrived since the last frame, in order, with
 * consecutive motion collapsed to the last position.
 *
 * Coalescing is contiguous on purpose. A 1000 Hz mouse produces sixteen motion events per 60 Hz frame and
 * seventeen per 120 Hz frame, and React has no use for the intermediate positions — but it does need to know that
 * a button went down between two of them, so a press splits the run and the positions on either side survive
 * independently.
 *
 * Scroll deltas coalesce by the same contiguity rule and a different arithmetic: consecutive deltas on one axis are
 * **summed**, because every one of them is displacement rather than a position. A `wl_pointer` frame carrying a
 * wheel notch sends `axis_discrete` and then an `axis` measuring the same notch in compositor-defined units, so a
 * continuous delta that lands directly behind a discrete one on the same axis is dropped as the duplicate it is.
 *
 * Threading contract: this type is not synchronised, and does not need to be. Wayland listeners run inside
 * `wl_display_dispatch_pending` on the frame thread, which is also the thread that drains the queue.
 */
class InputQueue final {
public:
    void push(const InputEvent& event);
    void pushTouch(InputEvent event);
    std::vector<InputEvent> drainThroughDiscrete();
    std::vector<InputEvent> drain();
    bool isEmpty() const noexcept;
    size_t droppedEventCount() const noexcept;

private:
    std::vector<InputEvent> events_;
    size_t discreteEnd_{0};
    size_t droppedEventCount_{0};
    std::unordered_map<int, int> touchSlots_;
};

bool isTouchEvent(const InputEvent& event);
facebook::react::PointerEvent makeTouchPointer(const InputEvent& event, facebook::react::Point offset, bool primary);
facebook::react::TouchEvent makeTouchEvent(const facebook::react::Touch& changed, facebook::react::Touches contacts,
                                           bool down);

enum class PointerDispatchType : uint8_t {
    Move,
    Down,
    Up,
    Leave,
    Click,
};

/**
 * One event Fabric should be given, already in the shape `TouchEventEmitter` takes.
 *
 * There is no target in here: every dispatch a single `route` call returns belongs to the node the caller
 * hit-tested for that input event, so naming it twice would only create a way for the two to disagree.
 */
struct PointerDispatch {
    PointerDispatchType type{PointerDispatchType::Move};
    facebook::react::PointerEvent event{};
};

/**
 * The composed 2D affine a target paints with, in the six-value form `RetainedScene` composes it in: `x' = scaleX
 * * x + skewX * y + translateX`, `y' = skewY * x + scaleY * y + translateY`. `frameOrigin` is the target's own
 * untransformed frame origin, in the coordinates that matrix maps from.
 *
 * A target with no transform of its own, no scrolled ancestor and no rotated or scaled ancestor is the identity
 * matrix translated to its absolute origin — which is what a caller with only an absolute origin and no matrix at
 * all (the `LayoutableShadowNode::findNodeAtPoint` fallback, the surface root) builds, and it is why
 * `pointerOffsetWithinTarget` needs no separate untransformed code path: an identity matrix inverts to itself.
 */
struct PointerTargetTransform {
    float scaleX{1.0F};
    float skewX{0.0F};
    float translateX{0.0F};
    float skewY{0.0F};
    float scaleY{1.0F};
    float translateY{0.0F};
    facebook::react::Point frameOrigin{};
};

/**
 * Where a surface-space press lands inside a target's own local box — this platform's `locationX/Y`, which is the
 * same number as the pointer event's `offsetX/Y` and the responder touch's offset.
 *
 * It inverts `transform` rather than subtracting its translation, because a rotated or scaled target's local box
 * is not a translated copy of its surface footprint: the centre of a square rotated 90 degrees about its own
 * centre is still the centre once the rotation is undone, and a plain vector subtraction from the surface origin
 * reports a different point for anything but a pure translation — issue #246's table asserts the number under a
 * translated, scaled, rotated and scrolled target, not only the target `resolveTarget` already got right.
 *
 * The inverse is the same one `RetainedScene::coversPrimitive` applies to decide whether the press hit the target
 * at all — independently reimplemented here because this file, not `RetainedScene.cpp`, is the 100%-branch-covered
 * gate for input — so the box `locationX/Y` is reported against is provably the box the press was tested against.
 *
 * A transform with no inverse — `scale: 0`, the transform hit-testing itself never lands on because the target
 * has no area — reports the target's own frame origin, offset zero, rather than dividing by zero.
 */
facebook::react::Point pointerOffsetWithinTarget(const PointerTargetTransform& transform,
                                                 facebook::react::Point surfacePoint);

/**
 * The mouse state machine: which buttons are down, which node the press started on, and therefore whether a
 * release is also a click.
 *
 * Everything else a desktop pointer implies — `pointerEnter`, `pointerLeave` between siblings, `pointerOver`,
 * `pointerOut`, the hover chain, and bubbling — is computed by upstream's `PointerEventsProcessor` when the event
 * reaches `UIManagerBinding` on the JavaScript thread. This class deliberately produces only the raw events that
 * processor expects to receive from a platform, because a second hover implementation here would be a second
 * chance to disagree with React's.
 *
 * `click` is the exception: upstream treats it as synthetic and passes it straight through, so the platform is
 * what decides that a press and a release on the same target are a press gesture. That is the event
 * `Pressability` turns into `onPressIn`/`onPressOut`/`onPress`.
 */
class PointerRouter final {
public:
    /**
     * `targetOffset` is already the answer `pointerOffsetWithinTarget` gives — the caller resolves the target and
     * inverts its transform before calling this, so a router that only tracks button state never needs a matrix.
     */
    std::vector<PointerDispatch> route(const InputEvent& event, facebook::react::Tag targetTag,
                                       facebook::react::Point targetOffset);

    /**
     * The wheel-and-touchpad half of the press contract: a scroll that moved the content while a button is held
     * gives up the press target, so the release that follows is a `pointerUp` with no `click` and `Pressability`
     * reports `onPressOut` without `onPress`.
     *
     * React's responder system already does this on touch, by handing the responder to the scroll view the finger
     * dragged; there is no responder hand-off for wheel input at all
     * ([core#48488](https://github.com/facebook/react-native/issues/48488),
     * [rnw#4614](https://github.com/microsoft/react-native-windows/issues/4614)), so the platform is what
     * synthesizes the cancel. A scroll that moved nothing — `wl_pointer.axis_stop`, or deltas that coalesced to
     * zero — is not a gesture and leaves the press alone.
     */
    void cancelPressForScroll(const InputEvent& event);

    /** Forgets the press in progress, so its release clicks nothing: a `<Modal>` presented over it (ADR-0005). */
    void cancelPress() noexcept;

private:
    std::vector<PointerDispatch> routeRelease(const InputEvent& event, facebook::react::Tag targetTag,
                                              facebook::react::Point targetOffset);

    facebook::react::Tag pressedTag_{0};
    int pressedButtons_{0};
};

/**
 * The DOM `key` value for a key press: the text the key produced, or the name of the key when it produced none.
 *
 * Both halves come from the same xkbcommon call sequence the seat already makes — `keysymName` is
 * `xkb_keysym_get_name` and `keyText` is `xkb_state_key_get_utf8` — and the order they are consulted in is what
 * makes the result a DOM value rather than an X11 one. The named table wins first, so Tab, Enter, Escape and
 * Backspace do not arrive as the control characters their keysyms also produce. A single-character keysym name
 * wins next, so `Ctrl`+`a` is still `a` rather than the U+0001 the modified text would be. The text is the
 * fallback, which is what turns keysyms named `slash`, `period` and `exclam` into `/`, `.` and `!` without a
 * table entry each.
 *
 * `ISO_Left_Tab` — what a keymap reports for `Shift`+`Tab` — maps to `Tab`, because the DOM says the key is `Tab`
 * and the shift is in the modifiers. Anything left over is `Unidentified`, which is the DOM's own name for it.
 */
std::string domKeyName(const std::string& keysymName, const std::string& keyText);

/**
 * The DOM `code` value for a key: the physical key, independent of whatever keymap is on top of it, taken from
 * the evdev keycode the kernel reported. Unknown keys are `Unidentified`, which is also the DOM's answer.
 */
std::string domKeyCode(uint32_t evdevKeycode);

/**
 * `wl_keyboard.repeat_info`-driven key repeat (#65).
 *
 * Wayland clients synthesize key repeat themselves: the compositor sends `repeat_info` once — a rate in repeats
 * per second and a delay before the first repeat — and then only the physical press and release. `press` records
 * the clock the delay starts from and `advance` is called once per frame with the current monotonic clock,
 * answering how many repeats are due since the press; a frame long enough for several emits them all, in order,
 * and time before the press can never advance the delay because the delay is measured from the press. A rate of
 * zero never repeats, which is the compositor's way of saying key repeat is off.
 */
class KeyRepeat final {
public:
    void setRepeatInfo(int32_t ratePerSecond, int32_t delayMilliseconds);
    void press(uint64_t nowMilliseconds);
    void release();
    bool isHeld() const noexcept;
    uint32_t advance(uint64_t nowMilliseconds);

private:
    int32_t ratePerSecond_{0};
    int32_t delayMilliseconds_{0};
    bool isHeld_{false};
    uint64_t pressedAtMilliseconds_{0};
    uint32_t emittedRepeats_{0};
};

/**
 * The click a key activation produces on the focused node.
 *
 * `Pressability` ignores clicks carrying `pointerType` to avoid duplicate pointer presses:
 * https://github.com/facebook/react-native/blob/v0.87.1/packages/react-native/Libraries/Pressability/Pressability.js
 */
folly::dynamic makeActivationPayload(const InputEvent& event, facebook::react::Point targetOrigin);

/**
 * Whatever owns the text cursor, from the platform's side of `zwp_text_input_v3`.
 *
 * The three calls are the three things a v3 `done` can ask a text buffer to do, and they arrive already batched
 * and already ordered by `TextInputV3State`. `onImePreedit` carries the composition as it stands after that
 * batch — an empty string means the composition ended and the pre-edit run must disappear — and the cursor pair
 * is the byte range inside it that the input method wants marked, with `-1, -1` meaning no cursor at all.
 *
 * `onImeCommit` is the only source of text on this path. A key event that arrives while a composition is active
 * is the compositor's business and not text; see *IME* in docs/cpp-toolchain.md.
 *
 * The input dispatcher routes compositions through `TextInputController` only to the field that accepted them.
 * `rnl_window --ime-debug` consumes the frame's events itself rather than going through the dispatcher.
 */
class ImeSink {
public:
    ImeSink() = default;
    ImeSink(const ImeSink&) = delete;
    ImeSink(ImeSink&&) = delete;
    ImeSink& operator=(const ImeSink&) = delete;
    ImeSink& operator=(ImeSink&&) = delete;
    virtual ~ImeSink() = default;

    virtual void onImePreedit(const std::string& text, int32_t cursorBegin, int32_t cursorEnd) = 0;
    virtual void onImeCommit(const std::string& text) = 0;
    virtual void onImeDeleteSurrounding(uint32_t beforeLength, uint32_t afterLength) = 0;
};

void deliverImeEvent(const InputEvent& event, ImeSink& sink);

/**
 * What kind of text a field wants, as `zwp_text_input_v3.set_content_type`'s purpose spells it.
 *
 * The protocol's own enumeration is longer; this is the part React Native can express, because `keyboardType`
 * and `secureTextEntry` are all a `<TextInput>` says about its content. A purpose the compositor does not
 * recognise is a purpose the input method ignores, so the mapping is deliberately conservative.
 */
enum class TextInputContentPurpose : uint8_t { Normal, Digits, Number, Phone, Url, Email, Password };

/** The `keyboardType` and `secureTextEntry` props of a field, as the purpose the compositor is told. */
TextInputContentPurpose textInputContentPurpose(bool secureTextEntry, std::string_view keyboardType);

/**
 * The compositor's text input, as the focus model and the focused field drive it: enabled while the focused node
 * owns a text cursor, disabled the moment focus leaves it, and told where that cursor is while it is there.
 *
 * This is the other half of the `ImeSink` seam. `ImeSink` is where a composition lands; this is what decides
 * whether a composition can start at all and where the input method may not put its candidate window, and
 * `zwp_text_input_v3` needs all of it because `enable`, `set_surrounding_text` and `set_cursor_rectangle` are
 * requests the client makes rather than state the compositor infers. `TextInputClient` is the only
 * implementation.
 *
 * Nothing here reaches the wire until `flushTextInput`, which the dispatcher calls once per frame: the protocol
 * buffers every request until a `commit`, so a frame that changed the field, its text and its caret is one
 * batch and one commit rather than three.
 *
 * The sink is borrowed, never owned, and must outlive the dispatcher it was given to.
 */
class TextInputFocusSink {
public:
    TextInputFocusSink() = default;
    TextInputFocusSink(const TextInputFocusSink&) = delete;
    TextInputFocusSink(TextInputFocusSink&&) = delete;
    TextInputFocusSink& operator=(const TextInputFocusSink&) = delete;
    TextInputFocusSink& operator=(TextInputFocusSink&&) = delete;
    virtual ~TextInputFocusSink() = default;

    virtual void focusField(int32_t fieldIdentifier, TextInputContentPurpose contentPurpose) = 0;
    virtual void blurField() = 0;
    virtual void setSurroundingText(std::string text, int32_t cursor, int32_t anchor) = 0;
    virtual void setCursorRectangle(int32_t x, int32_t y, int32_t width, int32_t height) = 0;
    virtual void flushTextInput() = 0;
};

/**
 * Whether a DOM `key` value is a character to insert rather than a key to act on.
 *
 * The DOM's own rule, and therefore no table: a key that produced a character has that character as its `key`,
 * so a value that is exactly one code point is text and everything longer — `Enter`, `Tab`, `ArrowLeft`, `F1`,
 * `Unidentified` — is a name. The one entry that looks like an exception is the space bar, whose `key` is `" "`;
 * it is a character, it types a space in a text field, and it activates a `<Pressable>` only because nothing
 * consumed it first.
 */
bool isTextKey(const std::string& key);

/**
 * Parses the key-sequence notation `hello_react --type` takes into the events a compositor would have sent.
 *
 * The grammar is one line long: every character is itself, and `{...}` is one named key, optionally with
 * modifiers and a payload. `{Left}`, `{Backspace}`, `{Enter}`, `{Home}` and the rest name a key. `{Shift+Left}`
 * and `{Ctrl+A}` add modifiers. `{DeleteSurrounding}` deletes one byte before the caret. `{Preedit:nih}` and
 * `{Commit:你好}` inject the composition events a `zwp_text_input_v3` input method would have sent, which is
 * what lets a headless run prove the IME path with no compositor and no input method. An unrecognised token
 * produces no events rather than failing the run, because a sequence is test input and a typo in one should read
 * as a missing keystroke rather than a crash.
 */
std::vector<InputEvent> parseKeySequence(const std::string& sequence);

/**
 * The same grammar, one token per entry: a `{...}` group, or one character. This is the unit `--inject-key-sequence`
 * paces across frames — one token's events land in one frame's batch, so a chord stays together and a composition
 * lands after the focus change that must precede it. An unterminated `{` is the sequence's last token, spelled
 * exactly as it was written, so a caller that recognises tokens can tell it from a well-formed one.
 */
std::vector<std::string> keySequenceTokens(const std::string& sequence);

} // namespace react_native_linux
