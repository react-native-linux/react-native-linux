#pragma once

#include "EditorModel.h"
#include "InputPipeline.h"
#include "LinuxMountingManager.h"
#include "TextInputComponent.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>

#include <react/renderer/components/textinput/TextInputEventEmitter.h>
#include <react/renderer/core/ReactPrimitives.h>
#include <react/renderer/core/ShadowNode.h>
#include <react/renderer/graphics/Point.h>
#include <react/renderer/graphics/Rect.h>
#include <react/renderer/graphics/Size.h>
#include <react/renderer/uimanager/UIManager.h>

namespace react_native_linux {

/**
 * What a key press did to the focused field, and therefore what the input dispatcher must not also do with it.
 *
 * `Ignored` leaves the key to the traversal and activation rules, which is what keeps Tab moving focus out of a
 * field. `Consumed` stops there, which is what keeps Space from activating the field as if it were a
 * `<Pressable>`. `ConsumedAndBlurred` additionally asks for focus to leave, which is Escape and a submit that
 * blurs — react-native-macos#1082 is what happens when the field swallows Enter and does neither.
 */
enum class TextInputKeyResult : uint8_t { Ignored, Consumed, ConsumedAndBlurred };

/**
 * The `<TextInput>` half of the platform: one `EditorModel` per mounted field, the reconciliation between those
 * buffers and React's controlled `value`, and every event a field sends back.
 *
 * The split against `EditorModel` is the one this codebase makes everywhere: everything that can be
 * arithmetically wrong — where the caret lands, what a selection covers, what a paste does to it, what
 * `maxLength` truncates, which byte range is composing — is in `EditorModel`, inside the coverage gate. What is
 * left here is a `UIManager` lookup, a state write, an event emitter and a scene mark, none of which exists
 * without a committed shadow tree; `hello_react --type` is the test for it, exactly as `--scroll-to` is the test
 * for `ScrollController`.
 *
 * The text lives in **three** places on purpose, and the direction of travel between them is the whole
 * controlled-value contract:
 *
 * - `EditorModel` holds the buffer the user is editing, and the event count of the last edit.
 * - `TextInputState` holds what Yoga measures — the masked string for a `secureTextEntry` field —
 *   and is written by this class after every edit, so Yoga remeasures without React being involved. The scene
 *   draws it only until the first `publish`.
 * - `props.text`, reaching us as the state's `reactTreeAttributedString`, holds what React believes the value
 *   is. It is adopted only when it **changed** and when the event count React echoed back matches the buffer's,
 *   which together mean "React has seen every edit and this is a new value". Either half alone is a bug:
 *   without the change test an uncontrolled field is emptied on every re-render, and without the count test a
 *   render that is one keystroke behind drags the caret backwards mid-word — react-native-macos#2066 and #2127.
 *
 * Threading contract: the frame thread owns this object, like everything else the input dispatcher holds. It
 * writes shadow state through `ConcreteState::updateState`, which is documented as callable from any thread and
 * is the same call `ScrollController` makes per frame.
 */
class TextInputController final : public ImeSink {
public:
    TextInputController(std::shared_ptr<facebook::react::UIManager> uiManager,
                        std::shared_ptr<LinuxMountingManager> mountingManager, facebook::react::SurfaceId surfaceId);

    /**
     * Takes a `<TextInput>` node a commit added or changed. A known field keeps its buffer until
     * `reconcileFields`, which adopts a new controlled value and drops a field whose node left the tree.
     */
    void adoptField(const std::shared_ptr<const TextInputShadowNode>& shadowNode);

    /**
     * Follows the focus model. A field that loses focus keeps its buffer, so tabbing away and back does not
     * clear what was typed.
     */
    void setFocusedNode(const std::shared_ptr<const facebook::react::ShadowNode>& shadowNode);

    /**
     * Whether the focused field is mid-composition, in which case no key reaches React and no editing command
     * runs. That is the ordering rule from *IME* in docs/cpp-toolchain.md: text arrives as a commit and only as
     * a commit, so a field that also inserted the key events an input method leaves behind would double every
     * character it composes.
     */
    bool isComposing() const;

    TextInputKeyResult handleKey(const InputEvent& event);

    /**
     * Places the caret where the pointer went down inside the focused field, and extends the selection while the
     * button stays down. A press outside the field does nothing here; the focus model has already blurred it.
     */
    void handlePointer(const InputEvent& event);

    /**
     * Scrolls the multiline field under the pointer by one frame's wheel or touchpad input.
     *
     * A multiline field is a window on content allowed to be taller than it is, so a wheel over it moves that
     * window and not the enclosing `<ScrollView>` — react/core#49226 is the tug-of-war when both move. Which of
     * the two the wheel reaches is decided once, in `ScrollController::scrollViewUnderPointer`, by the same
     * deepest-scrollable-wins rule nested ScrollViews already follow; there is no chaining at the end stops,
     * for the same reason there is none between two nested ScrollViews.
     *
     * The wheel moves the window and never the caret, so nothing here follows a caret and the distance is
     * applied whole on the next frame rather than decelerating: a field is a window a few lines tall and a
     * fling across it would overshoot every time.
     */
    void handleScroll(const InputEvent& event);

    /** Whether the field with this tag scrolls and its lines outgrew its box when it was last published. */
    bool canScroll(facebook::react::Tag tag) const;

    /**
     * Reconcile with React after the frame's input. Publish once after both command batches.
     */
    void reconcileFields();
    void publishFields();

    /**
     * Reports pending edits and selection changes before `keyDown` or `blur` so their handlers see the
     * current draft and selection even when the edit and the event share a frame.
     */
    void publishPendingChange();

    void dispatchCommand(const SceneCommand& command);

    /**
     * Advances the caret blink by one frame, and reports whether the caret changed phase.
     *
     * The blink is frame-driven rather than timer-driven because there is no timer in the frame path and
     * ADR-0001 says there will not be one. A headless run never calls it, so a caret in a golden is always in
     * its visible phase and a checked-in picture is reproducible.
     *
     * An inactive window hides its caret and does not blink it. The call that reports a change starts the blink over
     * with a visible caret and does not count `frameMilliseconds`, which passed before the change.
     */
    bool advanceCaretBlink(double frameMilliseconds, bool isWindowActive);

    /** When the caret next changes phase, which is what an idle loop must be awake for (#711). */
    std::optional<double> millisecondsUntilCaretBlink() const;

    /**
     * Registers the compositor's text input, which is what receives the surrounding text and the caret rectangle
     * an input method places its candidate window beside. Borrowed, never owned.
     */
    void setTextInputFocusSink(TextInputFocusSink* textInputFocusSink) noexcept;

    /**
     * The content purpose of the focused editable field, if any.
     *
     * This is the app half of the text-input session's enable policy, and it is a question rather than a
     * notification because the answer changes without focus moving: a "show password" toggle flips
     * `secureTextEntry` on the field that already has the caret, and the compositor has to be told.
     */
    std::optional<TextInputContentPurpose> focusedContentPurpose() const;

    void onImePreedit(const std::string& text, int32_t cursorBegin, int32_t cursorEnd) override;
    void onImeCommit(const std::string& text) override;
    void onImeDeleteSurrounding(uint32_t beforeLength, uint32_t afterLength) override;

private:
    /**
     * One field's platform-side state: the buffer, the node it belongs to, what was last reported to React, and
     * how far a single-line field has scrolled to keep the caret in view.
     */
    struct TextInputField {
        void adoptShadowNode(const std::shared_ptr<const TextInputShadowNode>& node);

        std::shared_ptr<const TextInputShadowNode> shadowNode;
        EditorModel editor;
        std::string reactTreeText;
        std::string emittedText;
        int emittedEventCount{0};
        size_t emittedSelectionBegin{0};
        size_t emittedSelectionEnd{0};
        float scrollOffsetX{0.0F};
        float scrollOffsetY{0.0F};
        // What the wheel asked for since the last frame, applied whole by the next `publish` and cleared there.
        float pendingWheelDistanceY{0.0F};
        bool canScroll{false};
        // The caret position the window was last dragged to. A frame where it is unchanged leaves the window
        // where the wheel left it and only clamps it, which is what stops a wheeled field snapping back to a
        // caret nobody moved; a frame where it changed follows the caret from wherever the wheel left the
        // window, which is what makes typing scroll back to it.
        size_t followedCaretUtf16{0};
        float emittedScrollOffsetY{0.0F};
        float layoutWidth{0.0F};
        // `contentSize` is the size the displayed text measured to this frame, at the width the field laid out
        // with; it is what `onContentSizeChange` reports, and it is compared against the last one reported so
        // the event fires when and only when the size changed — including the first frame a field exists.
        // Without text geometry it is the container, which is what the metrics carried before #114.
        std::optional<facebook::react::Size> contentSize;
        std::optional<facebook::react::Size> emittedContentSize;
        int writtenEventCount{-1};
        bool writtenSecure{false};
    };

    TextInputField* focusedEditableField();
    TextInputField* focusedField();
    TextInputField* fieldUnderPointer(facebook::react::Point surfacePoint);
    const TextInputField* focusedField() const;
    void reconcile(TextInputField& field);
    void publish(TextInputField& field);
    void writeState(const TextInputField& field);
    void emitEvents(TextInputField& field);
    void emitKeyPress(const TextInputField& field, const std::string& text);
    void emitSubmit(const TextInputField& field);
    void moveCaretVertically(TextInputField& field, bool isDown, bool isExtending);
#ifdef RNL_ENABLE_TEXT_GEOMETRY
    float layoutWidthOf(const TextInputField& field, const facebook::react::Rect& box) const;
#endif
    void placeCaretAtPoint(TextInputField& field, const facebook::react::Rect& box, facebook::react::Point surfacePoint,
                           bool isExtending);
    facebook::react::TextInputEventEmitter::Metrics makeMetrics(const TextInputField& field) const;
    facebook::react::Rect contentBox(const TextInputShadowNode& shadowNode) const;
    TextInputKeyResult handleShortcut(const InputEvent& event, TextInputField& field, bool isEditable);
    TextInputKeyResult handleNamedKey(const InputEvent& event, TextInputField& field, bool isEditable);

    std::shared_ptr<facebook::react::UIManager> uiManager_;
    std::shared_ptr<LinuxMountingManager> mountingManager_;
    facebook::react::SurfaceId surfaceId_;
    std::unordered_map<facebook::react::Tag, TextInputField> fields_;
    TextInputFocusSink* textInputFocusSink_{nullptr};
    facebook::react::Tag focusedTag_{0};
    double blinkMilliseconds_{0.0};
    bool isCaretVisible_{true};
    bool isWindowActive_{true};
    bool isSelectingByPointer_{false};
    ScrollAxisLock axisLock_;
};

} // namespace react_native_linux
