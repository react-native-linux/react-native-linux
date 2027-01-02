#include "TextInputController.h"

#include "Clipboard.h"
#include "ScrollPhysics.h"
#include "TextGeometry.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include <react/renderer/attributedstring/AttributedString.h>
#include <react/renderer/attributedstring/AttributedStringBox.h>
#include <react/renderer/attributedstring/TextAttributes.h>
#include <react/renderer/components/textinput/TextInputState.h>
#include <react/renderer/components/textinput/basePrimitives.h>
#include <react/renderer/core/ConcreteState.h>
#include <react/renderer/core/LayoutMetrics.h>
#include <react/renderer/core/LayoutPrimitives.h>
#include <react/renderer/core/StateData.h>
#include <react/renderer/graphics/Float.h>
#include <react/renderer/graphics/Size.h>

namespace react_native_linux {

namespace {

// Roughly the blink period every desktop toolkit uses; GTK's own default is 1200 ms for a full cycle.
constexpr double kCaretBlinkMilliseconds = 600.0;
constexpr char kSelectAllKey[] = "a";
constexpr char kCopyKey[] = "c";
constexpr char kCutKey[] = "x";
constexpr char kPasteKey[] = "v";
constexpr char kLeftKey[] = "ArrowLeft";
constexpr char kRightKey[] = "ArrowRight";
constexpr char kUpKey[] = "ArrowUp";
constexpr char kDownKey[] = "ArrowDown";
constexpr char kHomeKey[] = "Home";
constexpr char kEndKey[] = "End";
constexpr char kBackspaceKey[] = "Backspace";
constexpr char kDeleteKey[] = "Delete";
constexpr char kEnterKey[] = "Enter";
constexpr char kEscapeKey[] = "Escape";
// The text upstream's `TextInputEventEmitter` turns back into the DOM names `onKeyPress` reports: an empty
// string becomes `Backspace` and a line feed becomes `Enter`. See `keyPressMetricsPayload`.
constexpr char kBackspaceKeyPressText[] = "";
constexpr char kNewlineText[] = "\n";

bool allowsEditing(const TextInputProps& props) { return props.editable && !props.readOnly; }

facebook::react::AttributedString makeAttributedString(const TextInputProps& props, const std::string& text) {
    facebook::react::AttributedString attributedString;
    const facebook::react::TextAttributes textAttributes = props.getEffectiveTextAttributes(1.0F);

    attributedString.setBaseTextAttributes(textAttributes);

    if (!text.empty()) {
        attributedString.appendFragment(facebook::react::AttributedString::Fragment{
            .string = text, .textAttributes = textAttributes, .parentShadowView = {}});
    }

    return attributedString;
}

/** What the field draws and is measured against. React's own value keeps the styles of its nested texts. */
facebook::react::AttributedString drawnAttributedString(const TextInputShadowNode& shadowNode,
                                                        const std::string& displayed) {
    const facebook::react::TextInputState& stateData = shadowNode.getStateData();
    // An empty one has no attributes to measure with.
    const bool isReactTreeText = !displayed.empty() && stateData.reactTreeAttributedString.getString() == displayed;

    return isReactTreeText ? stateData.reactTreeAttributedString
                           : makeAttributedString(shadowNode.getConcreteProps(), displayed);
}

CaretMotion horizontalMotion(const std::string& key, bool isWordMotion) {
    if (key == kLeftKey) {
        return isWordMotion ? CaretMotion::WordLeft : CaretMotion::Left;
    }

    return isWordMotion ? CaretMotion::WordRight : CaretMotion::Right;
}

/**
 * The field's own event emitter. Every `<TextInput>` has one, but the cast is what says so, and a shadow view
 * built by a test fixture or a bundle that never registered a handler has none.
 */
std::shared_ptr<const facebook::react::TextInputEventEmitter> emitterOf(const TextInputShadowNode& shadowNode) {
    return std::dynamic_pointer_cast<const facebook::react::TextInputEventEmitter>(shadowNode.getEventEmitter());
}

bool isPointInside(const facebook::react::Rect& box, facebook::react::Point point) {
    return point.x >= box.origin.x && point.y >= box.origin.y && point.x <= box.origin.x + box.size.width &&
           point.y <= box.origin.y + box.size.height;
}

} // namespace

TextInputController::TextInputController(std::shared_ptr<facebook::react::UIManager> uiManager,
                                         std::shared_ptr<LinuxMountingManager> mountingManager,
                                         facebook::react::SurfaceId surfaceId)
    : uiManager_(std::move(uiManager)), mountingManager_(std::move(mountingManager)), surfaceId_(surfaceId) {}

void TextInputController::TextInputField::adoptShadowNode(const std::shared_ptr<const TextInputShadowNode>& node) {
    shadowNode = node;
    const TextInputProps& props = node->getConcreteProps();
    editor.setMaximumLength(props.maxLength);
    editor.setMultiline(props.multiline);
    editor.setSecure(props.secureTextEntry);
}

void TextInputController::adoptField(const std::shared_ptr<const TextInputShadowNode>& shadowNode) {
    const auto [entry, isNew] = fields_.try_emplace(shadowNode->getTag());
    TextInputField& field = entry->second;

    field.adoptShadowNode(shadowNode);

    if (!isNew) {
        return;
    }

    // A field is seeded from its own state rather than from zero, so a `defaultValue` and a mounted `value`
    // are there to be edited rather than replaced by the first keystroke.
    const std::string reactTreeText = shadowNode->getStateData().reactTreeAttributedString.getString();

    field.editor.setSegmenter(kPlatformTextSegmenter);
    field.editor.setText(reactTreeText);
    field.editor.setSelectionRange(reactTreeText.size(), reactTreeText.size());
    field.reactTreeText = reactTreeText;
    field.emittedText = reactTreeText;
}

void TextInputController::setFocusedNode(const std::shared_ptr<const facebook::react::ShadowNode>& shadowNode) {
    const std::shared_ptr<const TextInputShadowNode> textInput =
        std::dynamic_pointer_cast<const TextInputShadowNode>(shadowNode);
    const facebook::react::Tag nextTag = textInput == nullptr ? 0 : textInput->getTag();

    // Teardown events carry the old field's tag and are dropped after focus moves, so the client must
    // clear the previous field's pre-edit here (#340).
    if (nextTag != focusedTag_) {
        TextInputField* previous = focusedField();

        if (previous != nullptr && previous->editor.isComposing()) {
            previous->editor.applyPreedit("", 0, 0);
        }
    }

    isSelectingByPointer_ = false;
    isCaretVisible_ = true;
    blinkMilliseconds_ = 0.0;
    focusedTag_ = nextTag;
}

bool TextInputController::isComposing() const {
    const TextInputField* field = focusedField();

    return field != nullptr && field->editor.isComposing();
}

TextInputKeyResult TextInputController::handleKey(const InputEvent& event) {
    if (event.kind != InputEventKind::KeyPress) {
        return TextInputKeyResult::Ignored;
    }

    TextInputField* field = focusedField();

    if (field == nullptr) {
        return TextInputKeyResult::Ignored;
    }

    const TextInputProps& props = field->shadowNode->getConcreteProps();
    const bool isEditable = allowsEditing(props);

    isCaretVisible_ = true;
    blinkMilliseconds_ = 0.0;

    if (isEditable && (event.key == kLeftKey || event.key == kRightKey || event.key == kUpKey ||
                       event.key == kDownKey || event.key == kEscapeKey)) {
        emitKeyPress(*field, event.key);
    }

    // A field that submits on Return still takes a line break from Shift, Alt or Meta with it, Ctrl or not. Inserted
    // here, it cannot be overtaken by the key typed after it.
    if (event.key == kEnterKey && (event.modifiers.shift || event.modifiers.alt || event.modifiers.meta) &&
        props.multiline && props.getNonDefaultSubmitBehavior() != facebook::react::SubmitBehavior::Newline) {
        if (isEditable) {
            emitKeyPress(*field, kNewlineText);
            field->editor.insertText(kNewlineText);
        }

        return TextInputKeyResult::Consumed;
    }

    // Ctrl and an arrow key is word motion rather than a shortcut, so it goes to the motion rules below.
    if (event.modifiers.control && !props.disableKeyboardShortcuts && event.key != kLeftKey && event.key != kRightKey) {
        return handleShortcut(event, *field, isEditable);
    }

    const TextInputKeyResult namedKeyResult = handleNamedKey(event, *field, isEditable);

    if (namedKeyResult != TextInputKeyResult::Ignored) {
        return namedKeyResult;
    }

    if (!isTextKey(event.key) || event.modifiers.control || event.modifiers.meta) {
        return TextInputKeyResult::Ignored;
    }

    if (isEditable) {
        emitKeyPress(*field, event.key);
        field->editor.insertText(event.key);
    }

    return TextInputKeyResult::Consumed;
}

/**
 * Ctrl and a letter, which on this platform reaches the focused field and never the application —
 * react-native-macos#2075 is the bug filed when it reached neither.
 *
 * Ctrl+Z is deliberately **not** consumed. There is no undo stack yet, and swallowing a key that does nothing
 * would make undo look implemented and broken rather than absent; see the deferrals in *TextInput* in
 * docs/cpp-toolchain.md.
 */
TextInputKeyResult TextInputController::handleShortcut(const InputEvent& event, TextInputField& field,
                                                       bool isEditable) {
    if (event.key == kSelectAllKey) {
        field.editor.selectAll();

        return TextInputKeyResult::Consumed;
    }

    if (event.key == kCopyKey || event.key == kCutKey) {
        if (field.shadowNode->getConcreteProps().secureTextEntry || !field.editor.hasSelection()) {
            return TextInputKeyResult::Consumed;
        }

        setClipboardText(field.editor.selectedText());

        if (event.key == kCutKey && isEditable) {
            field.editor.deleteBackward();
        }

        return TextInputKeyResult::Consumed;
    }

    if (event.key == kPasteKey) {
        if (isEditable) {
            field.editor.insertText(clipboardText());
        }

        return TextInputKeyResult::Consumed;
    }

    return TextInputKeyResult::Ignored;
}

/**
 * The keys whose DOM value is a name rather than a character.
 *
 * Tab is absent on purpose, and that absence is the decision: Tab always moves focus, in a multiline field as
 * well as a single-line one, because a field that inserted a tab would be a field with no keyboard way out.
 * Escape blurs, which is the other half of the same decision; both are written down in *TextInput* in
 * docs/cpp-toolchain.md, which is what react-native-macos#1082 asked for.
 */
TextInputKeyResult TextInputController::handleNamedKey(const InputEvent& event, TextInputField& field,
                                                       bool isEditable) {
    if (event.key == kLeftKey || event.key == kRightKey) {
        field.editor.moveCaret(horizontalMotion(event.key, event.modifiers.control), event.modifiers.shift);

        return TextInputKeyResult::Consumed;
    }

    if (event.key == kHomeKey || event.key == kEndKey) {
        field.editor.moveCaret(event.key == kHomeKey ? CaretMotion::LineStart : CaretMotion::LineEnd,
                               event.modifiers.shift);

        return TextInputKeyResult::Consumed;
    }

    if ((event.key == kUpKey || event.key == kDownKey) && field.shadowNode->getConcreteProps().multiline) {
        moveCaretVertically(field, event.key == kDownKey, event.modifiers.shift);

        return TextInputKeyResult::Consumed;
    }

    if (event.key == kBackspaceKey) {
        if (isEditable) {
            emitKeyPress(field, kBackspaceKeyPressText);
            field.editor.deleteBackward();
        }

        return TextInputKeyResult::Consumed;
    }

    if (event.key == kDeleteKey) {
        if (isEditable) {
            field.editor.deleteForward();
        }

        return TextInputKeyResult::Consumed;
    }

    if (event.key == kEscapeKey) {
        return TextInputKeyResult::ConsumedAndBlurred;
    }

    if (event.key != kEnterKey) {
        return TextInputKeyResult::Ignored;
    }

    const facebook::react::SubmitBehavior submitBehavior =
        field.shadowNode->getConcreteProps().getNonDefaultSubmitBehavior();

    if (submitBehavior == facebook::react::SubmitBehavior::Newline) {
        if (isEditable) {
            emitKeyPress(field, kNewlineText);
            field.editor.insertText(kNewlineText);
        }

        return TextInputKeyResult::Consumed;
    }

    emitKeyPress(field, kNewlineText);
    emitSubmit(field);

    return submitBehavior == facebook::react::SubmitBehavior::BlurAndSubmit ? TextInputKeyResult::ConsumedAndBlurred
                                                                            : TextInputKeyResult::Consumed;
}

void TextInputController::handlePointer(const InputEvent& event) {
    if (event.kind == InputEventKind::PointerButtonRelease) {
        isSelectingByPointer_ = false;

        return;
    }

    const bool isPress = event.kind == InputEventKind::PointerButtonPress;
    const bool isDrag = event.kind == InputEventKind::PointerMotion && isSelectingByPointer_;

    if (!isPress && !isDrag) {
        return;
    }

    TextInputField* field = focusedField();

    if (field == nullptr) {
        return;
    }

    const facebook::react::Rect box = contentBox(*field->shadowNode);

    if (isPress && !isPointInside(box, event.surfacePoint)) {
        return;
    }

    isCaretVisible_ = true;
    blinkMilliseconds_ = 0.0;
    isSelectingByPointer_ = isSelectingByPointer_ || isPress;
    placeCaretAtPoint(*field, box, event.surfacePoint, isDrag);
}

void TextInputController::handleScroll(const InputEvent& event) {
    if (event.kind == InputEventKind::PointerScrollStop) {
        axisLock_.release();

        return;
    }

    // Every axis feeds the lock, so the drift of a sideways pan does not move the field while an ancestor scrolls.
    const double amount = axisLock_.filter(event);

    // A multiline field wraps rather than scrolling horizontally, so the horizontal axis — a shift-wheel or a
    // touchpad's second axis — has nothing to move and is left to the enclosing ScrollView.
    if (event.scrollAxis != ScrollAxisKind::Vertical) {
        return;
    }

    TextInputField* field = fieldUnderPointer(event.surfacePoint);

    if (field == nullptr) {
        return;
    }

    // A notch is the same distance a ScrollView's notch covers, so one turn of the wheel moves a field and the
    // page it sits on by the same amount.
    const double distance = event.kind == InputEventKind::PointerScrollDiscrete ? amount * kWheelNotchDistance : amount;

    field->pendingWheelDistanceY += static_cast<float>(distance);
}

/**
 * The multiline field the pointer is over, from the painted scene rather than from layout, because a field
 * inside a scrolled `<ScrollView>` is drawn somewhere its layout frame never moved to.
 */
TextInputController::TextInputField* TextInputController::fieldUnderPointer(facebook::react::Point surfacePoint) {
    const SceneHit hit = mountingManager_->findNodeAtPoint(surfaceId_, surfacePoint);

    return canScroll(hit.tag) ? &fields_.at(hit.tag) : nullptr;
}

bool TextInputController::canScroll(facebook::react::Tag tag) const {
    const auto entry = fields_.find(tag);

    return entry != fields_.end() && entry->second.canScroll;
}

#ifdef RNL_ENABLE_TEXT_GEOMETRY

void TextInputController::placeCaretAtPoint(TextInputField& field, const facebook::react::Rect& box,
                                            facebook::react::Point surfacePoint, bool isExtending) {
    const std::string displayed = field.editor.displayText();
    const facebook::react::Point localPoint{.x = surfacePoint.x - box.origin.x + field.scrollOffsetX,
                                            .y = surfacePoint.y - box.origin.y + field.scrollOffsetY};
    const TextInputProps& props = field.shadowNode->getConcreteProps();
    const size_t utf16Index = utf16IndexAtPoint(drawnAttributedString(*field.shadowNode, displayed),
                                                props.paragraphAttributes, layoutWidthOf(field, box), localPoint);
    const size_t byteOffset = field.editor.byteForDisplayOffset(utf8OffsetForUtf16Index(displayed, utf16Index));

    field.editor.setSelectionRange(isExtending ? field.editor.selection().anchorByte : byteOffset, byteOffset);
    field.editor.clearGoalColumn();
}

/**
 * The width the last frame measured this field against, so a click or an arrow lands on the glyph that was drawn
 * rather than on the one a differently wrapped layout would have put there. A field that has never been
 * published has no such width yet, and its content box is the closest thing to one.
 */
float TextInputController::layoutWidthOf(const TextInputField& field, const facebook::react::Rect& box) const {
    return field.layoutWidth > 0.0F ? field.layoutWidth : static_cast<float>(box.size.width);
}

void TextInputController::moveCaretVertically(TextInputField& field, bool isDown, bool isExtending) {
    const std::string displayed = field.editor.displayText();
    const TextInputProps& props = field.shadowNode->getConcreteProps();
    const size_t caretUtf16 =
        utf16LengthOfUtf8(displayed, field.editor.displayOffsetForByte(field.editor.selection().caretByte));
    const LineMove move =
        moveByLine(drawnAttributedString(*field.shadowNode, displayed), props.paragraphAttributes,
                   layoutWidthOf(field, contentBox(*field.shadowNode)), caretUtf16, field.editor.goalColumn(), isDown);

    field.editor.moveCaretToLine(field.editor.byteForDisplayOffset(utf8OffsetForUtf16Index(displayed, move.caretUtf16)),
                                 move.column, isExtending);
    // An arrow that only collapses a selection leaves the caret's offset alone, and still scrolls back to it.
    field.followedCaretUtf16 = std::numeric_limits<size_t>::max();
}

#else

void TextInputController::moveCaretVertically(TextInputField& /*field*/, bool /*isDown*/, bool /*isExtending*/) {}

void TextInputController::placeCaretAtPoint(TextInputField& /*field*/, const facebook::react::Rect& /*box*/,
                                            facebook::react::Point /*surfacePoint*/, bool /*isExtending*/) {}

#endif

void TextInputController::dispatchCommand(const SceneCommand& command) {
    if (command.name != "setTextAndSelection" || !command.args.isArray() || command.args.size() != 4 ||
        !command.args[0].isNumber() || (!command.args[1].isString() && !command.args[1].isNull()) ||
        !command.args[2].isNumber() || !command.args[3].isNumber()) {
        return;
    }

    const double eventCount = command.args[0].asDouble();
    const double start = command.args[2].asDouble();
    const double end = command.args[3].asDouble();

    if (!std::isfinite(eventCount) || eventCount != std::trunc(eventCount) || !std::isfinite(start) ||
        start != std::trunc(start) || !std::isfinite(end) || end != std::trunc(end)) {
        return;
    }

    const auto found = fields_.find(command.tag);

    if (found == fields_.end() || eventCount < found->second.editor.mostRecentEventCount()) {
        return;
    }

    TextInputField& field = found->second;

    if (command.args[1].isString()) {
        field.editor.setText(command.args[1].asString());
        field.emittedText = field.editor.text();
        field.writtenEventCount = -1;
    }

    if (start >= 0 && end >= 0) {
        const double maximumOffset = static_cast<double>(field.editor.text().size());

        field.editor.setSelectionRange(
            utf8OffsetForUtf16Index(field.editor.text(), static_cast<size_t>(std::min(start, maximumOffset))),
            utf8OffsetForUtf16Index(field.editor.text(), static_cast<size_t>(std::min(end, maximumOffset))));
    }
}

void TextInputController::reconcileFields() {
    for (auto entry = fields_.begin(); entry != fields_.end();) {
        // The newest clone rather than the node the commit walk handed over: a state write this loop made last
        // frame produced a new one, and reconciling against the old revision would replay the same write.
        TextInputField& field = entry->second;
        const std::shared_ptr<const TextInputShadowNode> shadowNode =
            std::dynamic_pointer_cast<const TextInputShadowNode>(
                uiManager_->getNewestCloneOfShadowNode(*field.shadowNode));

        if (shadowNode == nullptr) {
            entry = fields_.erase(entry);
            continue;
        }

        field.adoptShadowNode(shadowNode);
        reconcile(field);
        ++entry;
    }
}

void TextInputController::publishFields() {
    for (auto& entry : fields_) {
        publish(entry.second);
    }
}

void TextInputController::publishPendingChange() {
    TextInputField* field = focusedField();

    if (field == nullptr) {
        return;
    }

    if (field->editor.mostRecentEventCount() != field->emittedEventCount) {
        publish(*field);
    } else {
        emitEvents(*field);
    }
}

bool TextInputController::advanceCaretBlink(double frameMilliseconds, bool isWindowActive) {
    if (isWindowActive != isWindowActive_) {
        isWindowActive_ = isWindowActive;
        isCaretVisible_ = true;
        blinkMilliseconds_ = 0.0;

        return focusedField() != nullptr;
    }

    if (!isWindowActive_ || focusedField() == nullptr) {
        return false;
    }

    blinkMilliseconds_ += frameMilliseconds;

    if (blinkMilliseconds_ < kCaretBlinkMilliseconds) {
        return false;
    }

    blinkMilliseconds_ = 0.0;
    isCaretVisible_ = !isCaretVisible_;

    return true;
}

std::optional<double> TextInputController::millisecondsUntilCaretBlink() const {
    if (!isWindowActive_ || focusedField() == nullptr) {
        return std::nullopt;
    }

    return kCaretBlinkMilliseconds - blinkMilliseconds_;
}

void TextInputController::setTextInputFocusSink(TextInputFocusSink* textInputFocusSink) noexcept {
    textInputFocusSink_ = textInputFocusSink;
}

std::optional<TextInputContentPurpose> TextInputController::focusedContentPurpose() const {
    const TextInputField* field = focusedField();

    if (field == nullptr) {
        return std::nullopt;
    }

    const TextInputProps& props = field->shadowNode->getConcreteProps();

    if (!allowsEditing(props)) {
        return std::nullopt;
    }

    return textInputContentPurpose(props.secureTextEntry, props.keyboardType);
}

void TextInputController::onImePreedit(const std::string& text, int32_t cursorBegin, int32_t cursorEnd) {
    TextInputField* field = text.empty() ? focusedField() : focusedEditableField();

    if (field != nullptr) {
        field->editor.applyPreedit(text, cursorBegin, cursorEnd);
    }
}

void TextInputController::onImeCommit(const std::string& text) {
    TextInputField* field = focusedEditableField();

    if (field != nullptr) {
        field->editor.insertText(text);
    }
}

void TextInputController::onImeDeleteSurrounding(uint32_t beforeLength, uint32_t afterLength) {
    TextInputField* field = focusedEditableField();

    if (field != nullptr) {
        field->editor.deleteSurrounding(beforeLength, afterLength);
    }
}

TextInputController::TextInputField* TextInputController::focusedEditableField() {
    TextInputField* field = focusedField();

    return field != nullptr && allowsEditing(field->shadowNode->getConcreteProps()) ? field : nullptr;
}

TextInputController::TextInputField* TextInputController::focusedField() {
    const auto field = fields_.find(focusedTag_);

    return field == fields_.end() ? nullptr : &field->second;
}

const TextInputController::TextInputField* TextInputController::focusedField() const {
    const auto field = fields_.find(focusedTag_);

    return field == fields_.end() ? nullptr : &field->second;
}

void TextInputController::reconcile(TextInputField& field) {
    const facebook::react::TextInputState& stateData = field.shadowNode->getStateData();
    const std::string reactTreeText = stateData.reactTreeAttributedString.getString();

    if (reactTreeText == field.reactTreeText) {
        return;
    }

    field.reactTreeText = reactTreeText;
    field.writtenEventCount = -1;
    // Neither count is React's alone: `writeState` replaces the state's with the field's own, and a hidden field is not
    // laid out, so its state keeps the text of an older commit under the prop's newer count.
    const int eventCount = std::min(static_cast<int>(stateData.mostRecentEventCount),
                                    field.shadowNode->getConcreteProps().mostRecentEventCount);
    field.editor.reconcileProps(reactTreeText, eventCount);
}

void TextInputController::publish(TextInputField& field) {
    const TextInputProps& props = field.shadowNode->getConcreteProps();

    const std::string displayed = field.editor.displayText();
    const facebook::react::TextInputState& stateData = field.shadowNode->getStateData();
    const int eventCount = field.editor.mostRecentEventCount();
    const bool isStateCurrent = stateData.attributedStringBox.getValue().getString() == displayed &&
                                stateData.mostRecentEventCount == eventCount;
    if (!isStateCurrent && (field.writtenEventCount != eventCount || field.writtenSecure != props.secureTextEntry)) {
        writeState(field);
        field.writtenEventCount = eventCount;
        field.writtenSecure = props.secureTextEntry;
    } else if (isStateCurrent) {
        field.writtenEventCount = -1;
    }

    const bool isFocused = field.shadowNode->getTag() == focusedTag_;
    SceneEditorState editorState{
        .caretUtf16 =
            utf16LengthOfUtf8(displayed, field.editor.displayOffsetForByte(field.editor.selection().caretByte)),
        .selectionBeginUtf16 =
            utf16LengthOfUtf8(displayed, field.editor.displayOffsetForByte(field.editor.selectionBeginByte())),
        .selectionEndUtf16 =
            utf16LengthOfUtf8(displayed, field.editor.displayOffsetForByte(field.editor.selectionEndByte())),
        .compositionBeginUtf16 =
            utf16LengthOfUtf8(displayed, field.editor.displayOffsetForByte(field.editor.compositionBeginByte())),
        .compositionEndUtf16 =
            utf16LengthOfUtf8(displayed, field.editor.displayOffsetForByte(field.editor.compositionEndByte())),
        .scrollOffsetX = field.scrollOffsetX,
        .scrollOffsetY = field.scrollOffsetY,
        .isCaretVisible = isFocused && isWindowActive_ && isCaretVisible_,
        .text = std::make_shared<const facebook::react::AttributedString>(
            drawnAttributedString(*field.shadowNode, displayed))};

#ifdef RNL_ENABLE_TEXT_GEOMETRY
    const facebook::react::Rect box = contentBox(*field.shadowNode);
    const EditorGeometryRequest request{.caretUtf16 = editorState.caretUtf16,
                                        .selectionBeginUtf16 = editorState.selectionBeginUtf16,
                                        .selectionEndUtf16 = editorState.selectionEndUtf16,
                                        .compositionBeginUtf16 = editorState.compositionBeginUtf16,
                                        .compositionEndUtf16 = editorState.compositionEndUtf16,
                                        .isMultiline = props.multiline};
    const EditorGeometry geometry = measureEditorGeometry(*editorState.text, props.paragraphAttributes,
                                                          static_cast<float>(box.size.width), request);

    field.layoutWidth = geometry.layoutWidth;
    field.contentSize = facebook::react::Size{.width = geometry.contentWidth, .height = geometry.contentHeight};
    // A field that grows with its text is laid out on the pixel grid, up to a point short of what it measured.
    field.canScroll = isScrollableField(props) && geometry.contentHeight - box.size.height >= 1;

    // A field is a window onto content allowed to be longer than it is, and the caret drags that window —
    // `followedScrollOffset` is that rule and is the same on both axes. A single-line field is a window on one
    // long line, so it scrolls horizontally; a multiline field wraps instead, so it never scrolls horizontally
    // and scrolls vertically when its lines outgrow the box.
    //
    // The wheel moves that same window without moving the caret, so a frame whose caret did not move keeps the
    // offset the wheel left and only clamps it. Following unconditionally would drag a wheeled field straight
    // back to a caret nobody touched, which is the half of react/core#49226 that reads as the field refusing to
    // scroll at all.
    if (props.multiline) {
        const float caretTop = static_cast<float>(geometry.caret.origin.y);
        const float boxHeight = static_cast<float>(box.size.height);
        const float wheeledOffset = field.scrollOffsetY + field.pendingWheelDistanceY;
        const bool hasCaretMoved = editorState.caretUtf16 != field.followedCaretUtf16;

        field.pendingWheelDistanceY = 0.0F;
        field.followedCaretUtf16 = editorState.caretUtf16;
        field.scrollOffsetY = hasCaretMoved
                                  ? followedScrollOffset(wheeledOffset, caretTop,
                                                         caretTop + static_cast<float>(geometry.caret.size.height),
                                                         boxHeight, geometry.contentHeight)
                                  : clampedScrollOffset(wheeledOffset, boxHeight, geometry.contentHeight);
        editorState.scrollOffsetY = field.scrollOffsetY;
    } else {
        const float caretLeft = static_cast<float>(geometry.caret.origin.x);

        field.scrollOffsetX = followedScrollOffset(field.scrollOffsetX, caretLeft,
                                                   caretLeft + static_cast<float>(geometry.caret.size.width),
                                                   static_cast<float>(box.size.width), geometry.contentWidth);
        editorState.scrollOffsetX = field.scrollOffsetX;
    }
#else
    field.contentSize = field.shadowNode->getLayoutMetrics().frame.size;
#endif

    if (isFocused && textInputFocusSink_ != nullptr && allowsEditing(props)) {
        const EditorModel::SurroundingText surrounding = field.editor.surroundingText();

        textInputFocusSink_->setSurroundingText(surrounding.text, static_cast<int32_t>(surrounding.cursorByte),
                                                static_cast<int32_t>(surrounding.anchorByte));
#ifdef RNL_ENABLE_TEXT_GEOMETRY
        textInputFocusSink_->setCursorRectangle(
            static_cast<int32_t>(box.origin.x + geometry.caret.origin.x - field.scrollOffsetX),
            static_cast<int32_t>(box.origin.y + geometry.caret.origin.y),
            static_cast<int32_t>(geometry.caret.size.width), static_cast<int32_t>(geometry.caret.size.height));
#endif
    }

    mountingManager_->setEditorState(field.shadowNode->getTag(), editorState);
    emitEvents(field);
}

/**
 * Publishes the platform's buffer into the shadow tree, which is what makes Yoga remeasure the field. The scene
 * draws this state only until the first `publish`. The transforming form of `updateState` is used for the reason
 * `ScrollController` uses it: a commit may land between reading the state and applying this update, and only two
 * of its fields are ours.
 *
 * `reactTreeAttributedString` is deliberately not one of them. It is React's description of the value, and
 * upstream's `updateStateIfNeeded` compares against it to decide whether the tree changed — overwriting it here
 * would tell the shadow node that React's value is whatever the user just typed, and the next controlled update
 * would then be indistinguishable from no update at all.
 */
void TextInputController::writeState(const TextInputField& field) {
    const std::shared_ptr<const facebook::react::ConcreteState<facebook::react::TextInputState>> state =
        std::dynamic_pointer_cast<const facebook::react::ConcreteState<facebook::react::TextInputState>>(
            field.shadowNode->getState());

    if (state == nullptr) {
        return;
    }

    const facebook::react::AttributedStringBox displayedBox{
        makeAttributedString(field.shadowNode->getConcreteProps(), field.editor.displayText())};
    const int64_t eventCount = field.editor.mostRecentEventCount();

    state->updateState([displayedBox, eventCount](
                           const facebook::react::TextInputState& previousData) -> facebook::react::StateData::Shared {
        facebook::react::TextInputState data = previousData;

        data.attributedStringBox = displayedBox;
        data.mostRecentEventCount = eventCount;

        return std::make_shared<const facebook::react::TextInputState>(data);
    });
}

void TextInputController::emitEvents(TextInputField& field) {
    const std::string& text = field.editor.text();
    const size_t selectionBegin = utf16LengthOfUtf8(text, field.editor.selectionBeginByte());
    const size_t selectionEnd = utf16LengthOfUtf8(text, field.editor.selectionEndByte());
    const int eventCount = field.editor.mostRecentEventCount();
    // A count that moved with the text back where it was, such as a pre-edit and its cancellation in one frame,
    // still needs an `onChange`: it is the only event that hands JavaScript the count its next value must echo.
    const bool hasChanged = text != field.emittedText || eventCount != field.emittedEventCount;
    const bool hasSelectionChanged =
        selectionBegin != field.emittedSelectionBegin || selectionEnd != field.emittedSelectionEnd;
    const bool hasContentSizeChanged = field.contentSize != field.emittedContentSize;
    const bool hasScrolled = field.scrollOffsetY != field.emittedScrollOffsetY;

    field.emittedText = text;
    field.emittedEventCount = eventCount;
    field.emittedSelectionBegin = selectionBegin;
    field.emittedSelectionEnd = selectionEnd;
    field.emittedContentSize = field.contentSize;
    field.emittedScrollOffsetY = field.scrollOffsetY;

    if (!hasChanged && !hasSelectionChanged && !hasContentSizeChanged && !hasScrolled) {
        return;
    }

    const std::shared_ptr<const facebook::react::TextInputEventEmitter> emitter = emitterOf(*field.shadowNode);

    if (emitter == nullptr) {
        return;
    }

    const facebook::react::TextInputEventEmitter::Metrics metrics = makeMetrics(field);

    // `onChange` first, because `onChangeText` is derived from it in JavaScript and an `onSelectionChange` that
    // arrived ahead of it would describe a string React has not been told about yet. `onContentSizeChange` sits
    // between them: it is a consequence of the text, and a selection is measured against the size it reports.
    if (hasChanged) {
        emitter->onChange(metrics);
    }

    if (hasContentSizeChanged) {
        emitter->onContentSizeChange(metrics);
    }

    if (hasSelectionChanged) {
        emitter->onSelectionChange(metrics);
    }

    // Last, because the window is a consequence of everything above it: an edit changes the text, the size the
    // text measures to, the caret measured against that size, and only then where the window has to sit for the
    // caret to be inside it. `contentOffset` on the metrics is that window, so `onScroll` reports it.
    if (hasScrolled) {
        emitter->onScroll(metrics);
    }
}

void TextInputController::emitKeyPress(const TextInputField& field, const std::string& text) {
    const std::shared_ptr<const facebook::react::TextInputEventEmitter> emitter = emitterOf(*field.shadowNode);

    if (emitter != nullptr) {
        emitter->onKeyPress(facebook::react::TextInputEventEmitter::KeyPressMetrics{
            .text = text, .eventCount = field.editor.mostRecentEventCount()});
    }
}

void TextInputController::emitSubmit(const TextInputField& field) {
    const std::shared_ptr<const facebook::react::TextInputEventEmitter> emitter = emitterOf(*field.shadowNode);

    if (emitter != nullptr) {
        const facebook::react::TextInputEventEmitter::Metrics metrics = makeMetrics(field);

        emitter->onSubmitEditing(metrics);
        emitter->onEndEditing(metrics);
    }
}

facebook::react::TextInputEventEmitter::Metrics TextInputController::makeMetrics(const TextInputField& field) const {
    const std::string& text = field.editor.text();
    const size_t selectionBegin = utf16LengthOfUtf8(text, field.editor.selectionBeginByte());
    const size_t selectionEnd = utf16LengthOfUtf8(text, field.editor.selectionEndByte());
    const facebook::react::Size containerSize = field.shadowNode->getLayoutMetrics().frame.size;

    return facebook::react::TextInputEventEmitter::Metrics{
        .text = text,
        .selectionRange =
            facebook::react::AttributedString::Range{.location = static_cast<int>(selectionBegin),
                                                     .length = static_cast<int>(selectionEnd - selectionBegin)},
        .contentSize = field.contentSize.value_or(containerSize),
        .contentOffset = facebook::react::Point{.x = field.scrollOffsetX, .y = field.scrollOffsetY},
        .contentInset = {},
        .containerSize = containerSize,
        .eventCount = field.editor.mostRecentEventCount(),
        .layoutMeasurement = containerSize,
        .zoomScale = 1,
        .target = field.shadowNode->getTag()};
}

/**
 * The box the paragraph is laid out and drawn in, in surface coordinates: the field's absolute frame inset by
 * its borders and padding. It is the same box `RetainedScene` resolves for the text, which is what makes a click
 * land on the glyph it looks like it landed on.
 */
facebook::react::Rect TextInputController::contentBox(const TextInputShadowNode& shadowNode) const {
    const facebook::react::LayoutMetrics layoutMetrics = shadowNode.getLayoutMetrics();
    // The committed frame is behind the painted one while a surrounding `<ScrollView>` moves.
    const std::optional<facebook::react::Rect> paintedFrame =
        mountingManager_->frameInRoot(shadowNode.getTag(), surfaceId_);
    const facebook::react::Point origin =
        paintedFrame.has_value()
            ? paintedFrame.value().origin
            : uiManager_->getRelativeLayoutMetrics(shadowNode, nullptr, {.includeTransform = true}).frame.origin;
    const facebook::react::EdgeInsets& insets = layoutMetrics.contentInsets;

    return facebook::react::Rect{
        .origin = facebook::react::Point{.x = origin.x + insets.left, .y = origin.y + insets.top},
        .size = facebook::react::Size{.width = layoutMetrics.frame.size.width - insets.left - insets.right,
                                      .height = layoutMetrics.frame.size.height - insets.top - insets.bottom}};
}

} // namespace react_native_linux
