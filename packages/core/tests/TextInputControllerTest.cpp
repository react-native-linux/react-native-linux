#include "TextInputController.h"

#include "Clipboard.h"
#include "InputDispatcher.h"
#include "ShadowTreeTestSupport.h"
#include "TextInputSession.h"

#include <algorithm>
#include <folly/dynamic.h>
#include <gtest/gtest.h>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

#include <react/renderer/core/State.h>

namespace {

using facebook::react::RootShadowNode;
using facebook::react::ShadowNode;
using facebook::react::ShadowNodeFragment;
using facebook::react::ShadowTree;
using facebook::react::ShadowTreeCommitOptions;
using facebook::react::Tag;
using react_native_linux::clipboardText;
using react_native_linux::InputEvent;
using react_native_linux::InputEventKind;
using react_native_linux::InputModifiers;
using react_native_linux::isScrollableField;
using react_native_linux::setClipboardText;
using react_native_linux::takeClipboardPublish;
using react_native_linux::TextInputController;
using react_native_linux::TextInputFieldFixture;
using react_native_linux::TextInputKeyResult;
using react_native_linux::TextInputProps;
using react_native_linux::TextInputShadowNode;

constexpr Tag kFieldTag = 20;
constexpr facebook::react::Point kPointInsideField{.x = 20, .y = 20};
constexpr char kSelectionChangeEvent[] = "topSelectionChange";
constexpr char kChangeEvent[] = "topChange";

using ChildList = std::vector<std::shared_ptr<const ShadowNode>>;

/**
 * The key-routing decision table of issue #54, driven through the real `TextInputController` against a real
 * committed shadow tree: one focused single-line or multiline field, the controller wired to a default-constructed
 * mounting manager, and emissions dropping on the empty dispatcher. The observable is the routing result itself -
 * `Consumed`, `ConsumedAndBlurred`, `Ignored` - which is the contract: who gets the key, and whether the field
 * blurs with it.
 */
class TextInputControllerTest : public TextInputFieldFixture {
protected:
    void TearDown() override {
        react_native_linux::beginClipboardReceive();
        TextInputFieldFixture::TearDown();
    }

    TextInputController makeController() { return TextInputController(uiManager_, mountingManager_, kSurfaceId); }

    void commitTextInput(folly::dynamic extraProps) {
        controller_ = std::make_unique<TextInputController>(uiManager_, mountingManager_, kSurfaceId);
        updateTextInput(std::move(extraProps));
        controller_->setFocusedNode(mountedField_);
    }

    void updateTextInput(folly::dynamic extraProps) {
        extraProps["width"] = 200;
        extraProps["height"] = 40;

        const ShadowTreeCommitOptions commitOptions{.enableStateReconciliation = false, .mountSynchronously = true};

        shadowTree_->commit(
            [this, extraProps](const RootShadowNode& oldRootShadowNode) {
                return std::static_pointer_cast<RootShadowNode>(oldRootShadowNode.ShadowNode::clone(ShadowNodeFragment{
                    .props = ShadowNodeFragment::propsPlaceholder(),
                    .children =
                        std::make_shared<const ChildList>(ChildList{makeField(kFieldTag, std::move(extraProps))})}));
            },
            commitOptions);

        mountedField_ = newestFieldNode();
        controller_->adoptField(mountedField_);
        controller_->reconcileFields();
    }

    std::shared_ptr<const TextInputShadowNode> newestFieldNode() {
        std::shared_ptr<const ShadowNode> fieldNode;

        uiManager_->getShadowTreeRegistry().visit(kSurfaceId, [&fieldNode](const ShadowTree& tree) {
            const std::shared_ptr<const RootShadowNode> root = tree.getCurrentRevision().rootShadowNode;

            for (const std::shared_ptr<const ShadowNode>& child : root->getChildren()) {
                if (child->getTag() == kFieldTag) {
                    fieldNode = child;
                }
            }
        });

        return std::dynamic_pointer_cast<const TextInputShadowNode>(fieldNode);
    }

    static InputEvent key(const std::string& key, const InputModifiers& modifiers = {}) {
        return InputEvent{.kind = InputEventKind::KeyPress, .key = key, .modifiers = modifiers};
    }

    static InputEvent pointer(InputEventKind kind, facebook::react::Point surfacePoint) {
        return InputEvent{.kind = kind, .surfacePoint = surfacePoint};
    }

    void clickInsideField() {
        controller_->handlePointer(pointer(InputEventKind::PointerButtonPress, kPointInsideField));
        controller_->handlePointer(pointer(InputEventKind::PointerButtonRelease, kPointInsideField));
    }

    void type(const std::string& text) {
        for (const char character : text) {
            controller_->handleKey(key(std::string(1, character)));
        }
    }

    void dispatchCommand(const react_native_linux::SceneCommand& command) {
        controller_->dispatchCommand(command);
        controller_->publishFields();
    }

    void setTextAndSelection(folly::dynamic arguments) {
        dispatchCommand({.tag = kFieldTag, .name = "setTextAndSelection", .args = std::move(arguments)});
    }

    void synchronize() {
        controller_->reconcileFields();
        controller_->publishFields();
    }

    void expectCopiedFieldText(const std::string& expected) {
        setClipboardText("sentinel");
        const InputModifiers control{.control = true};
        EXPECT_EQ(controller_->handleKey(key("a", control)), TextInputKeyResult::Consumed);
        EXPECT_EQ(controller_->handleKey(key("c", control)), TextInputKeyResult::Consumed);
        EXPECT_EQ(clipboardText(), expected.empty() ? "sentinel" : expected);
    }

    size_t countRecorded(const std::string& type) const {
        return static_cast<size_t>(std::count(recordedEventTypes_->begin(), recordedEventTypes_->end(), type));
    }

    void expectCopyAndCutBlocked() {
        for (const auto* shortcut : {"c", "x"}) {
            SCOPED_TRACE(shortcut);
            for (const bool pending : {false, true}) {
                SCOPED_TRACE(pending);
                setClipboardText("earlier");
                if (!pending) {
                    takeClipboardPublish();
                }
                recordedEventTypes_->clear();

                EXPECT_EQ(controller_->handleKey(key(shortcut, {.control = true})), TextInputKeyResult::Consumed);
                controller_->publishPendingChange();

                EXPECT_EQ(clipboardText(), "earlier");
                EXPECT_EQ(takeClipboardPublish(), pending);
                EXPECT_EQ(countRecorded(kChangeEvent), 0U);
                EXPECT_EQ(countRecorded(kSelectionChangeEvent), 0U);
            }
        }
    }

    void expectCopyAfterDisablingSecureEntry() {
        updateTextInput(folly::dynamic::object());
        controller_->handleKey(key("c", {.control = true}));
        EXPECT_EQ(clipboardText(), "amp");
        EXPECT_TRUE(takeClipboardPublish());
    }

    std::unique_ptr<TextInputController> controller_;
    std::shared_ptr<const TextInputShadowNode> mountedField_;
};

TEST_F(TextInputControllerTest, EnterOnADefaultSingleLineFieldSubmitsAndBlurs) {
    commitTextInput(folly::dynamic::object());

    const auto result = controller_->handleKey(key("Enter"));

    EXPECT_EQ(result, TextInputKeyResult::ConsumedAndBlurred);
}

TEST_F(TextInputControllerTest, SynchronizeRemovesAFieldMissingFromTheShadowTree) {
    commitTextInput(folly::dynamic::object());
    ASSERT_TRUE(controller_->focusedContentPurpose().has_value());

    react_native_linux::commitChildren(*shadowTree_, std::make_shared<const ChildList>());
    synchronize();

    EXPECT_FALSE(controller_->focusedContentPurpose().has_value());
}

TEST_F(TextInputControllerTest, ProgrammaticTextChangesDoNotEchoChangeEventsAndStaleCommandsAreIgnored) {
    commitTextInput(folly::dynamic::object());
    synchronize();
    recordedEventTypes_->clear();

    setTextAndSelection(folly::dynamic::array(0.0, "Hello", 0.0, 5.0));
    EXPECT_EQ(countRecorded(kChangeEvent), 0U);
    EXPECT_EQ(countRecorded(kSelectionChangeEvent), 1U);

    type("X");
    synchronize();
    EXPECT_EQ(countRecorded(kChangeEvent), 1U);
    recordedEventTypes_->clear();

    setTextAndSelection(folly::dynamic::array(0, "stale", 0, 5));
    EXPECT_TRUE(recordedEventTypes_->empty());

    setTextAndSelection(folly::dynamic::array(1, nullptr, 0, 1));
    EXPECT_EQ(countRecorded(kSelectionChangeEvent), 1U);
    EXPECT_EQ(countRecorded(kChangeEvent), 0U);
}

TEST_F(TextInputControllerTest, InvalidCommandsAndUnmountedTargetsCannotChangeAField) {
    commitTextInput(folly::dynamic::object());
    synchronize();
    recordedEventTypes_->clear();

    for (const auto& arguments : std::vector<folly::dynamic>{
             folly::dynamic::object(), folly::dynamic::array(), folly::dynamic::array("count", "text", 0, 0),
             folly::dynamic::array(0, false, 0, 0), folly::dynamic::array(0, "text", "start", 0),
             folly::dynamic::array(0, "text", 0, "end"), folly::dynamic::array(0.5, "text", 0, 0),
             folly::dynamic::array(0, "text", 0.5, 0), folly::dynamic::array(0, "text", 0, 0.5)}) {
        setTextAndSelection(arguments);
    }

    dispatchCommand({.tag = 999, .name = "setTextAndSelection", .args = folly::dynamic::array(0, "text", 0, 0)});
    dispatchCommand({.tag = kFieldTag, .name = "unrelated", .args = folly::dynamic::array()});
    EXPECT_TRUE(recordedEventTypes_->empty());

    setTextAndSelection(folly::dynamic::array(0, nullptr, -1, -1));
    EXPECT_TRUE(recordedEventTypes_->empty());
}

TEST_F(TextInputControllerTest, NonFiniteCommandArgumentsLeaveTextAndSelectionUnchanged) {
    commitTextInput(folly::dynamic::object("text", "Hello"));
    synchronize();
    setTextAndSelection(folly::dynamic::array(0, nullptr, 1, 3));
    recordedEventTypes_->clear();
    const auto initialState = uiManager_->getNewestCloneOfShadowNode(*mountedField_)->getState();

    for (const double value : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
                               -std::numeric_limits<double>::infinity()}) {
        for (const size_t argumentIndex : {0U, 2U, 3U}) {
            SCOPED_TRACE(argumentIndex);
            SCOPED_TRACE(value);
            auto arguments = folly::dynamic::array(0, "changed", 0, 0);
            arguments[argumentIndex] = value;
            setTextAndSelection(arguments);

            EXPECT_TRUE(recordedEventTypes_->empty());
            EXPECT_EQ(uiManager_->getNewestCloneOfShadowNode(*mountedField_)->getState(), initialState);
        }
    }

    setTextAndSelection(folly::dynamic::array(0, nullptr, 1, 3));
    EXPECT_TRUE(recordedEventTypes_->empty());
}

TEST_F(TextInputControllerTest, CoreIssue1082EnterWithSubmitBehaviorFiresAndNeverBlurs) {
    commitTextInput(folly::dynamic::object("submitBehavior", "submit"));

    const auto result = controller_->handleKey(key("Enter"));

    // Fires (Consumed, not Ignored) and does not blur - react-native-macos#1082's "swallowed entirely" is the
    // regression this row pins.
    EXPECT_EQ(result, TextInputKeyResult::Consumed);
}

TEST_F(TextInputControllerTest, EnterOnAMultilineFieldInsertsANewlineAndKeepsFocus) {
    commitTextInput(folly::dynamic::object("multiline", true));

    const auto result = controller_->handleKey(key("Enter"));

    EXPECT_EQ(result, TextInputKeyResult::Consumed);
}

TEST_F(TextInputControllerTest, AMultilineFieldKeepsUpAndDownToItself) {
    commitTextInput(folly::dynamic::object("multiline", true));

    EXPECT_EQ(controller_->handleKey(key("ArrowUp")), TextInputKeyResult::Consumed);
    EXPECT_EQ(controller_->handleKey(key("ArrowDown", {.shift = true})), TextInputKeyResult::Consumed);
}

TEST_F(TextInputControllerTest, OnlyEditableFieldsReportArrowsAndEscapeWithoutChangingKeyRouting) {
    for (const bool editable : {true, false}) {
        SCOPED_TRACE(editable);
        commitTextInput(folly::dynamic::object("editable", editable));
        recordedEventTypes_->clear();
        EXPECT_EQ(controller_->handleKey(key("ArrowLeft", {.control = true})), TextInputKeyResult::Consumed);
        EXPECT_EQ(controller_->handleKey(key("ArrowRight", {.shift = true})), TextInputKeyResult::Consumed);
        EXPECT_EQ(controller_->handleKey(key("ArrowUp")), TextInputKeyResult::Ignored);
        auto down = key("ArrowDown");
        EXPECT_EQ(controller_->handleKey(down), TextInputKeyResult::Ignored);
        down.repeat = true;
        EXPECT_EQ(controller_->handleKey(down), TextInputKeyResult::Ignored);
        EXPECT_EQ(controller_->handleKey(key("Escape")), TextInputKeyResult::ConsumedAndBlurred);
        EXPECT_EQ(countRecorded("topKeyPress"), editable ? 6U : 0U);
    }
}

TEST_F(TextInputControllerTest, TabIsNeverConsumedByTheField) {
    commitTextInput(folly::dynamic::object());

    // The focus model owns Tab in both single-line and multiline fields; the controller ignoring it is the
    // decision, so a field is never a keyboard dead end.
    EXPECT_EQ(controller_->handleKey(key("Tab")), TextInputKeyResult::Ignored);
}

TEST_F(TextInputControllerTest, TheShortcutKeysReachTheEditorAndCtrlZIsDeliberatelyUnconsumed) {
    commitTextInput(folly::dynamic::object());

    InputModifiers control;
    control.control = true;

    EXPECT_EQ(controller_->handleKey(key("a", control)), TextInputKeyResult::Consumed);
    EXPECT_EQ(controller_->handleKey(key("c", control)), TextInputKeyResult::Consumed);
    EXPECT_EQ(controller_->handleKey(key("v", control)), TextInputKeyResult::Consumed);
    EXPECT_EQ(controller_->handleKey(key("x", control)), TextInputKeyResult::Consumed);

    // No undo stack yet: Ctrl+Z is left for the application rather than swallowed into a no-op.
    EXPECT_EQ(controller_->handleKey(key("z", control)), TextInputKeyResult::Ignored);
}

TEST_F(TextInputControllerTest, SecureFieldsBlockCopyAndCutEvenWhenReadOnly) {
    for (const bool readOnly : {false, true}) {
        SCOPED_TRACE(readOnly);
        commitTextInput(folly::dynamic::object("secureTextEntry", true)("readOnly", readOnly));
        setTextAndSelection(folly::dynamic::array(0, "sample", 1, 4));
        expectCopyAndCutBlocked();
        expectCopyAfterDisablingSecureEntry();
    }
}

TEST_F(TextInputControllerTest, EnablingSecureEntryWhileFocusedImmediatelyBlocksCopyAndCut) {
    commitTextInput(folly::dynamic::object());
    setTextAndSelection(folly::dynamic::array(0, "sample", 1, 4));
    updateTextInput(folly::dynamic::object("secureTextEntry", true));
    expectCopyAndCutBlocked();
    expectCopyAfterDisablingSecureEntry();
}

class StateRecordingTextInputControllerTest : public TextInputControllerTest {
protected:
    void mountRecordedField(folly::dynamic props = folly::dynamic::object()) {
        props["width"] = 200;
        props["height"] = 40;
        react_native_linux::commitChildren(
            *shadowTree_, std::make_shared<const ChildList>(ChildList{react_native_linux::makeConfiguredShadowNode(
                              stateFieldDescriptor_, kFieldTag, kSurfaceId, contextContainer_, std::move(props),
                              std::make_shared<const ChildList>())}));
        mountedField_ = newestFieldNode();
        controller_ = std::make_unique<TextInputController>(uiManager_, mountingManager_, kSurfaceId);
        controller_->adoptField(mountedField_);
        controller_->setFocusedNode(mountedField_);
    }

    void commitRecordedProps(folly::dynamic rawProps) {
        const auto node = newestFieldNode();
        const auto props =
            stateFieldDescriptor_.cloneProps(facebook::react::PropsParserContext{kSurfaceId, *contextContainer_},
                                             node->getProps(), facebook::react::RawProps{std::move(rawProps)});
        react_native_linux::commitChildren(*shadowTree_,
                                           std::make_shared<const ChildList>(ChildList{node->clone({.props = props})}));
    }

    std::vector<facebook::react::StateUpdate> takeStateWrites() {
        stateDispatcher_->dispatchStateUpdate({}, facebook::react::EventQueue::UpdateMode::unstable_Immediate);
        return std::exchange(stateWrites_, {});
    }

    static react_native_linux::SceneCommand setText(Tag tag, const char* text, int caret = 0) {
        return {.tag = tag, .name = "setTextAndSelection", .args = folly::dynamic::array(0, text, caret, caret)};
    }

    void expectEmptyWritesOnReveal(const std::vector<InputEvent>& events);

private:
    std::vector<facebook::react::StateUpdate> stateWrites_;
    const std::shared_ptr<const facebook::react::EventDispatcher> stateDispatcher_ =
        react_native_linux::makeListeningEventDispatcher(
            [](const facebook::react::RawEvent& /*event*/) { return true; },
            [this](const facebook::react::StateUpdate& update) {
                if (update.family != nullptr) {
                    stateWrites_.push_back(update);
                }
            });

protected:
    react_native_linux::TextInputComponentDescriptor stateFieldDescriptor_{
        facebook::react::ComponentDescriptorParameters{
            .eventDispatcher = stateDispatcher_, .contextContainer = contextContainer_, .flavor = nullptr}};
};

/** The mask is a state write of its own, so a field nobody focuses shows its text until the dispatcher knows it. */
TEST_F(StateRecordingTextInputControllerTest, APasswordFieldFromASkippedCommitIsMaskedInTheNextFrame) {
    constexpr Tag kLaterFieldTag = 21;
    const auto makeRecordedField = [this](Tag tag, folly::dynamic props) {
        return react_native_linux::makeConfiguredShadowNode(stateFieldDescriptor_, tag, kSurfaceId, contextContainer_,
                                                            std::move(props), std::make_shared<const ChildList>());
    };
    const auto password =
        makeRecordedField(kFieldTag, folly::dynamic::object("secureTextEntry", true)("text", "sample"));
    react_native_linux::InputDispatcher dispatcher(uiManager_, mountingManager_, kSurfaceId);
    dispatcher.dispatch({});

    react_native_linux::commitChildren(*shadowTree_, std::make_shared<const ChildList>(ChildList{password}));
    react_native_linux::commitChildren(
        *shadowTree_, std::make_shared<const ChildList>(
                          ChildList{password, makeRecordedField(kLaterFieldTag, folly::dynamic::object())}));
    dispatcher.dispatch({});
    dispatcher.finishInputFrame();

    const auto writes = takeStateWrites();
    ASSERT_EQ(writes.size(), 1U);
    uiManager_->updateState(writes.front());
    EXPECT_EQ(newestFieldNode()->getStateData().attributedStringBox.getValue().getString(), "••••••");
}

void StateRecordingTextInputControllerTest::expectEmptyWritesOnReveal(const std::vector<InputEvent>& events) {
    constexpr Tag kSecondFieldTag = 21;
    ChildList fields;
    for (const Tag tag : {kFieldTag, kSecondFieldTag}) {
        fields.push_back(react_native_linux::makeConfiguredShadowNode(
            stateFieldDescriptor_, tag, kSurfaceId, contextContainer_,
            folly::dynamic::object("secureTextEntry", true)("accessible", true), std::make_shared<const ChildList>()));
    }
    react_native_linux::commitChildren(*shadowTree_, std::make_shared<const ChildList>(std::move(fields)));
    react_native_linux::InputDispatcher dispatcher(uiManager_, mountingManager_, kSurfaceId);
    dispatcher.dispatch({});
    dispatcher.dispatchCommands({{.tag = kFieldTag, .name = "focus", .args = folly::dynamic::object()},
                                 setText(kFieldTag, "sample", 6),
                                 setText(kSecondFieldTag, "sample")});
    dispatcher.finishInputFrame();

    const auto maskedWrites = takeStateWrites();
    ASSERT_EQ(maskedWrites.size(), 2U);
    for (const auto& write : maskedWrites) {
        uiManager_->updateState(write);
    }

    ChildList revealed;
    const auto root = shadowTree_->getCurrentRevision().rootShadowNode;
    for (const auto& field : root->getChildren()) {
        const auto node = std::static_pointer_cast<const TextInputShadowNode>(field);
        ASSERT_EQ(node->getStateData().attributedStringBox.getValue().getString(), "••••••");
        const auto props =
            stateFieldDescriptor_.cloneProps(PropsParserContext{kSurfaceId, *contextContainer_}, node->getProps(),
                                             RawProps{folly::dynamic::object("secureTextEntry", false)});
        revealed.push_back(node->clone({.props = props}));
    }
    react_native_linux::commitChildren(*shadowTree_, std::make_shared<const ChildList>(std::move(revealed)));
    dispatcher.dispatch(events);
    EXPECT_TRUE(takeStateWrites().empty());
    dispatcher.dispatchCommands({setText(kFieldTag, ""), setText(kSecondFieldTag, "")});
    dispatcher.finishInputFrame();

    std::vector<Tag> tags;
    for (const auto& write : takeStateWrites()) {
        tags.push_back(write.family->getTag());
        const auto state = std::static_pointer_cast<const facebook::react::TextInputState>(
            write.callback(std::make_shared<const facebook::react::TextInputState>()));
        EXPECT_EQ(state->attributedStringBox.getValue().getString(), "");
    }
    std::sort(tags.begin(), tags.end());
    EXPECT_EQ(tags, (std::vector<Tag>{kFieldTag, kSecondFieldTag}));
}

TEST_F(StateRecordingTextInputControllerTest, RevealingAndClearingTwoFieldsQueuesOnlyEmptyStateUpdates) {
    expectEmptyWritesOnReveal({});
    for (const char* name : {"Tab", "Home"}) {
        SCOPED_TRACE(name);
        expectEmptyWritesOnReveal({key(name)});
    }
    expectEmptyWritesOnReveal({key("Home"), key("Shift")});
}

TEST_F(StateRecordingTextInputControllerTest, SettingThenClearingAnEmptyFieldQueuesNoIntermediateState) {
    mountRecordedField();
    react_native_linux::InputDispatcher dispatcher(uiManager_, mountingManager_, kSurfaceId);
    dispatcher.dispatch({});
    dispatcher.dispatchCommands({setText(kFieldTag, "sample"), setText(kFieldTag, "")});
    dispatcher.finishInputFrame();

    EXPECT_TRUE(takeStateWrites().empty());
}

TEST_F(StateRecordingTextInputControllerTest, TogglingSecureEntryWithoutEditingRefreshesThePublishedTextOnce) {
    mountRecordedField();
    type("sample");
    synchronize();

    const auto edits = takeStateWrites();
    ASSERT_EQ(edits.size(), 1U);
    uiManager_->updateState(edits.front());
    EXPECT_EQ(newestFieldNode()->getStateData().attributedStringBox.getValue().getString(), "sample");
    const auto editEventCount = newestFieldNode()->getStateData().mostRecentEventCount;
    controller_->setFocusedNode(nullptr);

    const auto setSecureEntry = [&](bool secure) {
        commitRecordedProps(folly::dynamic::object("secureTextEntry", secure));
        synchronize();
    };

    for (const bool secure : {true, false}) {
        SCOPED_TRACE(secure);
        setSecureEntry(secure);
        const auto writes = takeStateWrites();
        ASSERT_EQ(writes.size(), 1U);
        synchronize();
        EXPECT_TRUE(takeStateWrites().empty());

        uiManager_->updateState(writes.front());
        const auto mounted = newestFieldNode();
        const auto& state = mounted->getStateData();
        EXPECT_EQ(state.attributedStringBox.getValue().getString(), secure ? "••••••" : "sample");
        EXPECT_EQ(state.mostRecentEventCount, editEventCount);
        synchronize();
        EXPECT_TRUE(takeStateWrites().empty());
    }

    setSecureEntry(true);
    const auto maskedWrites = takeStateWrites();
    ASSERT_EQ(maskedWrites.size(), 1U);
    setSecureEntry(false);
    EXPECT_TRUE(takeStateWrites().empty());
    uiManager_->updateState(maskedWrites.front());
    synchronize();
    const auto revealedWrites = takeStateWrites();
    ASSERT_EQ(revealedWrites.size(), 1U);
    uiManager_->updateState(revealedWrites.front());
    EXPECT_EQ(newestFieldNode()->getStateData().attributedStringBox.getValue().getString(), "sample");
    synchronize();
    EXPECT_TRUE(takeStateWrites().empty());

    setTextAndSelection(folly::dynamic::array(editEventCount, "", 0, 0));
    const auto clearedWrites = takeStateWrites();
    ASSERT_EQ(clearedWrites.size(), 1U);
    uiManager_->updateState(clearedWrites.front());
    synchronize();
    setSecureEntry(true);
    EXPECT_TRUE(takeStateWrites().empty());

    controller_->setFocusedNode(newestFieldNode());
    type("a");
    synchronize();
    const auto maskedEditWrites = takeStateWrites();
    ASSERT_EQ(maskedEditWrites.size(), 1U);

    setSecureEntry(false);
    const auto revealedEditWrites = takeStateWrites();
    ASSERT_EQ(revealedEditWrites.size(), 1U);
    uiManager_->updateState(maskedEditWrites.front());
    uiManager_->updateState(revealedEditWrites.front());
    EXPECT_EQ(newestFieldNode()->getStateData().attributedStringBox.getValue().getString(), "a");
    synchronize();
    EXPECT_TRUE(takeStateWrites().empty());
}

TEST_F(StateRecordingTextInputControllerTest, DisablingSecureEntryWithNewTextUsesThatTextForTheNextKey) {
    mountRecordedField(folly::dynamic::object("secureTextEntry", true));
    type("secret");
    synchronize();
    const auto maskedWrites = takeStateWrites();
    ASSERT_EQ(maskedWrites.size(), 1U);
    uiManager_->updateState(maskedWrites.front());
    ASSERT_EQ(newestFieldNode()->getStateData().attributedStringBox.getValue().getString(), "••••••");
    const auto eventCount = newestFieldNode()->getStateData().mostRecentEventCount;

    commitRecordedProps(
        folly::dynamic::object("secureTextEntry", false)("text", "public")("mostRecentEventCount", eventCount));
    controller_->adoptField(newestFieldNode());
    controller_->reconcileFields();
    controller_->publishPendingChange();
    EXPECT_TRUE(takeStateWrites().empty());

    EXPECT_EQ(controller_->handleKey(key("!")), TextInputKeyResult::Consumed);
    synchronize();
    const auto publicWrites = takeStateWrites();
    ASSERT_EQ(publicWrites.size(), 1U);
    uiManager_->updateState(publicWrites.front());
    EXPECT_EQ(newestFieldNode()->getStateData().attributedStringBox.getValue().getString(), "public!");
}

TEST_F(TextInputControllerTest, SecurePasteReplacesTheSelectionAndOrdinaryCopyAndCutStillWork) {
    commitTextInput(folly::dynamic::object("secureTextEntry", true));
    setTextAndSelection(folly::dynamic::array(0, "abc", 1, 2));
    setClipboardText("paste");
    takeClipboardPublish();
    const InputModifiers control{.control = true};
    controller_->handleKey(key("v", control));
    controller_->publishPendingChange();
    EXPECT_EQ(countRecorded(kChangeEvent), 1U);

    updateTextInput(folly::dynamic::object());
    controller_->handleKey(key("a", control));
    controller_->handleKey(key("c", control));
    EXPECT_EQ(clipboardText(), "apastec");
    EXPECT_TRUE(takeClipboardPublish());

    updateTextInput(folly::dynamic::object("readOnly", true));
    setClipboardText("earlier");
    takeClipboardPublish();
    controller_->handleKey(key("x", control));
    controller_->publishPendingChange();
    EXPECT_EQ(clipboardText(), "apastec");
    EXPECT_TRUE(takeClipboardPublish());
    EXPECT_EQ(countRecorded(kChangeEvent), 1U);

    updateTextInput(folly::dynamic::object());
    controller_->handleKey(key("x", control));
    controller_->publishPendingChange();
    EXPECT_EQ(clipboardText(), "apastec");
    EXPECT_TRUE(takeClipboardPublish());
    EXPECT_EQ(countRecorded(kChangeEvent), 2U);
    controller_->handleKey(key("a", control));
    controller_->handleKey(key("c", control));
    EXPECT_EQ(clipboardText(), "apastec");
    EXPECT_FALSE(takeClipboardPublish());
}

TEST_F(TextInputControllerTest, CopyAndCutAtACollapsedCaretLeaveTheClipboardAndFieldUnchanged) {
    commitTextInput(folly::dynamic::object());
    setTextAndSelection(folly::dynamic::array(0, "sample", 2, 2));
    expectCopyAndCutBlocked();

    controller_->handleKey(key("ArrowRight", {.shift = true}));
    controller_->handleKey(key("c", {.control = true}));
    EXPECT_EQ(clipboardText(), "m");
}

/**
 * Issue #330's `text-input-clipboard-click` e2e, at unit scale and Skia-free: the field is reached by a pointer
 * press and release rather than by Tab, and Ctrl+A after that click still selects the whole value — the
 * `topSelectionChange` the scenario waits for is emitted, so pointer focus is not what the scenario was failing
 * on. `isSelectingByPointer_` is left false by the release, which is the state a following shortcut needs.
 */
TEST_F(TextInputControllerTest, SelectAllAfterPointerFocusEmitsASelectionChangeJustAsAfterTabFocus) {
    commitTextInput(folly::dynamic::object());
    clickInsideField();
    type("SerialLedger");
    synchronize();
    recordedEventTypes_->clear();

    InputModifiers control;
    control.control = true;

    EXPECT_EQ(controller_->handleKey(key("a", control)), TextInputKeyResult::Consumed);
    synchronize();

    EXPECT_EQ(countRecorded(kSelectionChangeEvent), 1U);
}

/**
 * Why that scenario failed in CI anyway, and the contract behind it: emissions are differences against the last
 * frame, computed in `synchronize`, so a selection that both appears and disappears between two frames is never a
 * difference and is never emitted. Ctrl+A followed by Ctrl+X inside one frame is exactly that — the cut collapses
 * the select-all's range before any frame has seen it — and only the collapsed selection reaches JavaScript.
 *
 * The sibling `text-input-editing` scenario passes the same idiom because its Ctrl+C does not move the selection,
 * so the select-all survives to the next frame. Coalescing is deliberate (twelve keystrokes are one `topChange`,
 * not twelve), so the scenario spaces the two shortcuts instead; this row is what stops that spacing from being
 * read as superstition later.
 */
TEST_F(TextInputControllerTest, ASelectionMadeAndCollapsedInsideOneFrameIsCoalescedAwayAndOnlyEmittedWhenAFrameSeesIt) {
    commitTextInput(folly::dynamic::object());
    clickInsideField();
    type("SerialLedger");
    synchronize();
    recordedEventTypes_->clear();

    InputModifiers control;
    control.control = true;

    controller_->handleKey(key("a", control));
    controller_->handleKey(key("x", control));
    synchronize();

    // One, for the collapsed caret the cut left: the full range never existed at a frame boundary.
    EXPECT_EQ(countRecorded(kSelectionChangeEvent), 1U);
    EXPECT_EQ(countRecorded(kChangeEvent), 1U);

    recordedEventTypes_->clear();
    controller_->handleKey(key("v", control));
    synchronize();
    controller_->handleKey(key("a", control));
    synchronize();

    // Two, with a frame sitting between the paste and the select-all: the caret the paste left, then the full
    // range. That frame is what the scenario's added sleep buys, and what makes its `selection=0..12` reachable.
    EXPECT_EQ(countRecorded(kSelectionChangeEvent), 2U);
    EXPECT_EQ(countRecorded(kChangeEvent), 1U);
}

TEST_F(TextInputControllerTest, ATextKeyIsConsumedAndAnUnfocusedControllerIgnoresEverything) {
    commitTextInput(folly::dynamic::object());

    EXPECT_EQ(controller_->handleKey(key("a")), TextInputKeyResult::Consumed);

    TextInputController unfocused = makeController();

    EXPECT_EQ(unfocused.handleKey(key("a")), TextInputKeyResult::Ignored);
    EXPECT_EQ(unfocused.handleKey(key("Enter")), TextInputKeyResult::Ignored);
    unfocused.onImePreedit("draft", 5, 5);
    EXPECT_FALSE(unfocused.isComposing());
}

// Issue #256, and the prop that decides both routing sites. `scrollEnabled` is not on upstream's
// `BaseTextInputProps` — iOS and Android each carry it on their own platform props — so without this row the
// prop parses to nothing and `scrollEnabled={false}` cannot be expressed at all. `editable` is deliberately not
// part of the predicate: a read-only field still scrolls, and react/core#35388 is the bug filed when it did not.
TEST_F(TextInputControllerTest, ScrollEnabledDefaultsToTrueAndIsWhatMakesAFieldAWindowOnItsOwnContent) {
    commitTextInput(folly::dynamic::object("multiline", true));

    EXPECT_TRUE(mountedField_->getConcreteProps().scrollEnabled);
    EXPECT_TRUE(isScrollableField(mountedField_->getConcreteProps()));

    commitTextInput(folly::dynamic::object("multiline", true)("scrollEnabled", false));

    EXPECT_FALSE(mountedField_->getConcreteProps().scrollEnabled);
    EXPECT_FALSE(isScrollableField(mountedField_->getConcreteProps()));

    // A read-only field is still a window on its own content.
    commitTextInput(folly::dynamic::object("multiline", true)("editable", false));

    EXPECT_TRUE(isScrollableField(mountedField_->getConcreteProps()));

    // A single-line field wraps nothing and scrolls horizontally instead, so it is never one of these however
    // the prop is set.
    commitTextInput(folly::dynamic::object("scrollEnabled", true));

    EXPECT_FALSE(isScrollableField(mountedField_->getConcreteProps()));
}

TEST_F(TextInputControllerTest, TheCompositionLifecycleSuppressesNothingTheModelDoesNotOwn) {
    commitTextInput(folly::dynamic::object());

    EXPECT_FALSE(controller_->isComposing());

    controller_->onImePreedit("ni", 0, 2);

    EXPECT_TRUE(controller_->isComposing());

    controller_->onImeCommit("你");

    EXPECT_FALSE(controller_->isComposing());
}

// #683: a pre-edit flushed to React before a composing key, then committed unchanged. The commit used to move the
// event count with no `onChange` to carry it, so JavaScript's next controlled value was stale and dropped.
TEST_F(TextInputControllerTest, ACommitOfAFlushedPreeditLeavesReactsEventCountCurrent) {
    commitTextInput(folly::dynamic::object());
    synchronize();
    recordedEventTypes_->clear();

    controller_->onImePreedit("a", 1, 1);
    controller_->publishPendingChange();
    controller_->onImeCommit("a");
    synchronize();

    EXPECT_EQ(countRecorded(kChangeEvent), 1U);

    recordedEventTypes_->clear();
    setTextAndSelection(folly::dynamic::array(1, "", 0, 0));

    EXPECT_EQ(countRecorded(kSelectionChangeEvent), 1U);
    EXPECT_EQ(countRecorded(kChangeEvent), 0U);

    // A pre-edit and its cancellation in one frame move the count twice and leave the text as it was. The
    // unchanged text still has to reach React, carrying the count its next value echoes.
    controller_->onImePreedit("e", 1, 1);
    controller_->onImePreedit("", -1, -1);
    synchronize();

    EXPECT_EQ(countRecorded(kChangeEvent), 1U);

    recordedEventTypes_->clear();
    setTextAndSelection(folly::dynamic::array(2, "stale", 5, 5));

    EXPECT_TRUE(recordedEventTypes_->empty());

    setTextAndSelection(folly::dynamic::array(3, "x", 1, 1));

    EXPECT_EQ(countRecorded(kSelectionChangeEvent), 1U);
}

TEST_F(TextInputControllerTest, AnInactiveWindowDoesNotBlinkItsCaretAndStartsOverWithTheSelectionItHad) {
    constexpr double kBlinkMilliseconds = 600.0;

    commitTextInput(folly::dynamic::object());
    type("ab");
    controller_->handleKey(key("a", {.control = true}));
    EXPECT_TRUE(controller_->advanceCaretBlink(kBlinkMilliseconds, true));

    controller_->advanceCaretBlink(kBlinkMilliseconds, false);
    controller_->publishFields();
    EXPECT_FALSE(controller_->advanceCaretBlink(kBlinkMilliseconds, false));
    EXPECT_FALSE(controller_->millisecondsUntilCaretBlink().has_value());

    controller_->advanceCaretBlink(400, true);
    EXPECT_EQ(controller_->millisecondsUntilCaretBlink(), kBlinkMilliseconds);
    EXPECT_FALSE(controller_->advanceCaretBlink(100, true));
    EXPECT_EQ(controller_->millisecondsUntilCaretBlink(), kBlinkMilliseconds - 100);

    controller_->handleKey(key("c", {.control = true}));
    EXPECT_EQ(clipboardText(), "ab");
}

// #340: the field that loses the caret mid-composition loses the composing run with it. Without this the
// abandoned pre-edit stays rendered in a field nobody is typing into, and the composition the next field starts
// is not the clean start the session's teardown promises.
TEST_F(TextInputControllerTest, AFocusChangeTakesTheAbandonedCompositionWithIt) {
    commitTextInput(folly::dynamic::object());

    controller_->onImePreedit("ni", 0, 2);

    EXPECT_TRUE(controller_->isComposing());

    controller_->setFocusedNode(nullptr);
    controller_->setFocusedNode(mountedField_);

    EXPECT_FALSE(controller_->isComposing());
}

// core#54570: an uncontrolled multiline field never grew. Upstream's `updateStateIfNeeded` skips a field whose
// React-tree text is empty, so the state's font-size multiplier stayed NaN, compared unequal to the layout's, and
// `attributedStringBoxToMeasure` measured the placeholder for the rest of the field's life. The initial state now
// carries the multiplier the root's default `LayoutContext` measures with, so the first platform-side edit — which
// advances the revision past the initial one — is what the next layout measures. `text-input-grow.png` is the
// picture of that; this is the number.
TEST_F(TextInputControllerTest, TheInitialStateCarriesTheMultiplierAPlatformEditIsMeasuredAgainst) {
    commitTextInput(folly::dynamic::object("multiline", true));

    const facebook::react::TextInputState& stateData = mountedField_->getStateData();

    EXPECT_EQ(mountedField_->getState()->getRevision(), facebook::react::State::initialRevisionValue);
    EXPECT_TRUE(stateData.attributedStringBox.getValue().isEmpty());
    EXPECT_FLOAT_EQ(stateData.reactTreeAttributedString.getBaseTextAttributes().fontSizeMultiplier, 1.0F);
}

// #251: `numberOfLines` and `ellipsizeMode` reach a field through the shared parser, and a field is never
// truncated, so the props it commits with carry neither — which is what makes Yoga's measure and the paint agree.
TEST_F(TextInputControllerTest, AFieldCommitsWithNoLineLimitAndNoEllipsisWhateverItWasGiven) {
    commitTextInput(folly::dynamic::object("multiline", true)("numberOfLines", 1)("ellipsizeMode", "tail"));

    const TextInputProps& props = mountedField_->getConcreteProps();

    EXPECT_EQ(props.paragraphAttributes.maximumNumberOfLines, 0);
    EXPECT_EQ(props.paragraphAttributes.ellipsizeMode, facebook::react::EllipsizeMode::Clip);
}

TEST_F(TextInputControllerTest, MakingAComposingFieldReadOnlyCancelsAndRejectsCurrentSerialEdits) {
    for (const bool multiline : {false, true}) {
        for (const auto* prop : {"readOnly", "editable"}) {
            SCOPED_TRACE(multiline);
            SCOPED_TRACE(prop);
            const bool readOnlyValue = std::string(prop) == "readOnly";
            const folly::dynamic editableProps = folly::dynamic::object("multiline", multiline);
            folly::dynamic readOnlyProps = editableProps;
            readOnlyProps[prop] = readOnlyValue;
            commitTextInput(editableProps);
            setTextAndSelection(folly::dynamic::array(0, "sample", 6, 6));

            react_native_linux::TextInputSession session;
            const auto deliverCurrentSerial = [&]() {
                for (const auto& event : session.applyDone()) {
                    react_native_linux::deliverImeEvent(event, *controller_);
                }
                controller_->publishPendingChange();
            };
            session.enter();
            session.focusField(kFieldTag, react_native_linux::TextInputContentPurpose::Normal);
            EXPECT_TRUE(session.takeBatch().enable);
            session.recordPreeditString("draft", 5, 5);
            deliverCurrentSerial();
            ASSERT_TRUE(controller_->isComposing());

            updateTextInput(editableProps);
            EXPECT_TRUE(controller_->isComposing());

            updateTextInput(readOnlyProps);
            synchronize();
            EXPECT_TRUE(controller_->isComposing());
            EXPECT_FALSE(controller_->focusedContentPurpose().has_value());
            recordedEventTypes_->clear();

            session.recordCommitString("denied");
            session.recordPreeditString("draft", 5, 5);
            deliverCurrentSerial();
            EXPECT_EQ(countRecorded(kChangeEvent), 0U);
            session.recordDeleteSurroundingText(1, 0);
            session.recordPreeditString("draft", 5, 5);
            deliverCurrentSerial();
            EXPECT_EQ(countRecorded(kChangeEvent), 0U);
            session.recordPreeditString("denied", 6, 6);
            deliverCurrentSerial();
            EXPECT_TRUE(controller_->isComposing());
            EXPECT_EQ(countRecorded(kChangeEvent), 0U);

            session.recordPreeditString("", -1, -1);
            deliverCurrentSerial();
            EXPECT_FALSE(controller_->isComposing());
            EXPECT_EQ(countRecorded(kChangeEvent), 1U);
            recordedEventTypes_->clear();

            expectCopiedFieldText("sample");
            controller_->handleKey(key("End"));
            EXPECT_EQ(controller_->handleKey(key("Tab")), TextInputKeyResult::Ignored);
            controller_->publishPendingChange();
            EXPECT_EQ(countRecorded(kChangeEvent), 0U);

            updateTextInput(editableProps);
            EXPECT_TRUE(controller_->focusedContentPurpose().has_value());
            session.recordCommitString("!");
            deliverCurrentSerial();
            EXPECT_EQ(countRecorded(kChangeEvent), 1U);
            expectCopiedFieldText("sample!");

            controller_->handleKey(key("End"));
            session.recordDeleteSurroundingText(1, 0);
            deliverCurrentSerial();
            EXPECT_EQ(countRecorded(kChangeEvent), 2U);
            expectCopiedFieldText("sample");
        }
    }
}

TEST_F(TextInputControllerTest, ControlledTextWinsWhenMakingAComposingFieldReadOnly) {
    commitTextInput(folly::dynamic::object());
    controller_->onImePreedit("draft", 5, 5);
    ASSERT_TRUE(controller_->isComposing());

    updateTextInput(folly::dynamic::object("text", "locked")("mostRecentEventCount", 1)("editable", false));
    EXPECT_FALSE(controller_->isComposing());
    expectCopiedFieldText("locked");

    controller_->onImePreedit("", -1, -1);
    EXPECT_FALSE(controller_->isComposing());
    expectCopiedFieldText("locked");
}

TEST_F(TextInputControllerTest, AStaleControlledMountDoesNotReplaceNewerNativeText) {
    commitTextInput(folly::dynamic::object());
    type("a");

    updateTextInput(folly::dynamic::object("text", "stale")("mostRecentEventCount", 0));
    ASSERT_EQ(mountedField_->getStateData().reactTreeAttributedString.getString(), "stale");
    EXPECT_EQ(controller_->handleKey(key("b")), TextInputKeyResult::Consumed);
    expectCopiedFieldText("ab");
}

} // namespace
