#include "InputDispatcher.h"

#include "Clipboard.h"
#include "InputPipeline.h"
#include "ShadowTreeTestSupport.h"
#include "TextInputSession.h"

#include <algorithm>
#include <folly/dynamic.h>
#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using facebook::react::ShadowNode;
using facebook::react::Tag;
using react_native_linux::InputDispatcher;
using react_native_linux::InputEvent;
using react_native_linux::InputEventKind;
using react_native_linux::TextInputContentPurpose;
using react_native_linux::TextInputFieldFixture;
using react_native_linux::TextInputFocusSink;
using react_native_linux::TextInputSession;
using react_native_linux::TextInputSessionBatch;

constexpr Tag kFieldAlphaTag = 20;
constexpr Tag kFieldBetaTag = 21;
constexpr Tag kFieldGammaTag = 22;
constexpr Tag kContainerTag = 23;
constexpr char kFocusCommandName[] = "focus";

using ChildList = std::vector<std::shared_ptr<const ShadowNode>>;

/** One `focusField`/`blurField` call, in the order the dispatcher made it. */
struct RecordedFocusCall {
    bool isFocus;
    Tag fieldIdentifier;
    TextInputContentPurpose contentPurpose;
};

/**
 * A `TextInputFocusSink` that records every `focusField`/`blurField` call rather than acting on it, so a test can
 * assert on the exact sequence a focus change produced without a real `zwp_text_input_v3` object behind it.
 */
class RecordingTextInputFocusSink final : public TextInputFocusSink {
public:
    void focusField(int32_t fieldIdentifier, TextInputContentPurpose contentPurpose) override {
        calls.push_back(
            RecordedFocusCall{.isFocus = true, .fieldIdentifier = fieldIdentifier, .contentPurpose = contentPurpose});
        stateCalls.push_back("focus");

        if (onNextFocus) {
            std::exchange(onNextFocus, nullptr)();
        }
    }

    void blurField() override {
        calls.push_back(RecordedFocusCall{
            .isFocus = false, .fieldIdentifier = 0, .contentPurpose = TextInputContentPurpose::Normal});
        stateCalls.push_back("blur");
    }

    void setSurroundingText(std::string text, int32_t /*cursor*/, int32_t /*anchor*/) override {
        stateCalls.push_back("surrounding " + text);
    }

    void setCursorRectangle(int32_t /*x*/, int32_t /*y*/, int32_t /*width*/, int32_t /*height*/) override {}

    void flushTextInput() override { stateCalls.push_back("flush"); }

    std::vector<RecordedFocusCall> calls;
    std::vector<std::string> stateCalls;
    std::function<void()> onNextFocus;
};

/**
 * Issue #397's regression: two mounted `<TextInput>` fields of the same content purpose, focused through the
 * dispatcher exactly as a `<View>` ref's `focus()` or a click would, with a recording sink standing in for
 * `TextInputClient`. `reportedContentPurpose_` alone could not tell the two fields apart — both are `Normal` —
 * so a focus change from one straight to the other found nothing had "changed" and `focusField` was never called
 * for the new field at all, leaving `TextInputSession` (and so the compositor's session) still pointed at the
 * field that had already lost focus. `TextInputSession::focusField` is what turns a field-identifier change into
 * the protocol's own disable-then-enable — see `TwoFieldsSwappedInOneFrameAreATeardownAndASetup` in
 * TextInputSessionTest.cpp — so the dispatcher's own contract is only ever "call `focusField` for the field that
 * now holds the caret", once per change.
 */
class InputDispatcherTest : public TextInputFieldFixture {
protected:
    void SetUp() override {
        TextInputFieldFixture::SetUp();

        commitFields({kFieldAlphaTag, kFieldBetaTag});

        dispatcher_ = std::make_unique<InputDispatcher>(uiManager_, mountingManager_, kSurfaceId,
                                                        [this]() { ++hardwareBackPresses_; });
        dispatcher_->setTextInputFocusSink(&sink_);

        // Picks up the two fields just committed; neither is focused yet, so this produces no sink call.
        dispatcher_->dispatch({});
    }

    void commitFields(const std::vector<Tag>& tags) {
        ChildList fields;

        for (const Tag tag : tags) {
            fields.push_back(makeAccessibleField(tag));
        }

        react_native_linux::commitChildren(*shadowTree_, std::make_shared<const ChildList>(std::move(fields)));
    }

    /** Replaces the tree with one container of the given `display` holding the gamma field. */
    void commitFieldInsideContainer(const std::string& display) {
        const std::shared_ptr<const ShadowNode> container = react_native_linux::makeConfiguredShadowNode(
            viewDescriptor_, kContainerTag, kSurfaceId, contextContainer_, folly::dynamic::object("display", display),
            std::make_shared<const ChildList>(ChildList{makeAccessibleField(kFieldGammaTag)}));

        react_native_linux::commitChildren(*shadowTree_, std::make_shared<const ChildList>(ChildList{container}));
    }

    void focus(Tag tag) {
        dispatcher_->dispatchCommands({{.tag = tag, .name = kFocusCommandName, .args = folly::dynamic::object()}});
    }

    void tabToFieldAndCommitProps(folly::dynamic props) {
        const auto initialField =
            makeField(kFieldAlphaTag, folly::dynamic::object("accessible", true)("text", "sample"));
        react_native_linux::commitChildren(*shadowTree_, std::make_shared<const ChildList>(ChildList{initialField}));
        const auto field = shadowTree_->getCurrentRevision().rootShadowNode->getChildren().front();
        const auto updatedProps = fieldDescriptor_.cloneProps(PropsParserContext{kSurfaceId, *contextContainer_},
                                                              field->getProps(), RawProps{std::move(props)});
        const auto updatedField = field->clone({.props = updatedProps});

        sink_.stateCalls.clear();
        sink_.onNextFocus = [this, updatedField]() {
            react_native_linux::commitChildren(*shadowTree_,
                                               std::make_shared<const ChildList>(ChildList{updatedField}));
        };
        dispatcher_->dispatch({InputEvent{.kind = InputEventKind::KeyPress, .key = "Tab"}});
    }

    /** The one shape every `focusField` call in these tests takes: a Normal-purpose field, named by its tag. */
    static void expectFocusFieldCall(const RecordedFocusCall& call, Tag fieldTag) {
        EXPECT_TRUE(call.isFocus);
        EXPECT_EQ(call.fieldIdentifier, fieldTag);
        EXPECT_EQ(call.contentPurpose, TextInputContentPurpose::Normal);
    }

    std::unique_ptr<InputDispatcher> dispatcher_;
    RecordingTextInputFocusSink sink_;
    int hardwareBackPresses_{0};

private:
    facebook::react::ViewComponentDescriptor viewDescriptor_ = makeViewComponentDescriptor(contextContainer_);

    std::shared_ptr<const ShadowNode> makeAccessibleField(Tag tag) {
        folly::dynamic props = folly::dynamic::object("accessible", true);
        props["width"] = 200;
        props["height"] = 40;

        return makeField(tag, std::move(props));
    }
};

TEST_F(InputDispatcherTest, FocusMovingBetweenTwoFieldsOfTheSamePurposeStillCallsFocusFieldForTheNewOne) {
    focus(kFieldAlphaTag);

    ASSERT_EQ(sink_.calls.size(), 1U);
    expectFocusFieldCall(sink_.calls[0], kFieldAlphaTag);

    focus(kFieldBetaTag);

    // The bug: comparing only the content purpose left this second focus indistinguishable from "nothing
    // happened", because both fields are `Normal` — this second `focusField` call never reached the sink at all.
    ASSERT_EQ(sink_.calls.size(), 2U);
    expectFocusFieldCall(sink_.calls[1], kFieldBetaTag);
}

/**
 * A `focus()` from the effect that runs right after a node mounts reaches the frame before any `dispatch` has
 * seen that commit, because the frame drains commands first. Without re-reading the tree the node is not in the
 * focusable set yet, and the command clears focus instead of moving it.
 */
TEST_F(InputDispatcherTest, FocusCommandReachesANodeCommittedSinceTheLastFrame) {
    focus(kFieldAlphaTag);
    commitFields({kFieldAlphaTag, kFieldBetaTag, kFieldGammaTag});

    focus(kFieldGammaTag);

    ASSERT_EQ(sink_.calls.size(), 2U);
    expectFocusFieldCall(sink_.calls[1], kFieldGammaTag);
}

/**
 * Yoga zeroes a `display: none` node's descendants but leaves each one's own `display` alone, so a control inside
 * a hidden container reads as visible on its own and stayed reachable by Tab while nothing of it was on screen.
 */
TEST_F(InputDispatcherTest, AFieldInsideAHiddenContainerCannotTakeFocus) {
    commitFieldInsideContainer("none");

    focus(kFieldGammaTag);

    EXPECT_TRUE(sink_.calls.empty());
}

TEST_F(InputDispatcherTest, AFieldInsideAVisibleContainerTakesFocus) {
    commitFieldInsideContainer("flex");

    focus(kFieldGammaTag);

    ASSERT_EQ(sink_.calls.size(), 1U);
    expectFocusFieldCall(sink_.calls[0], kFieldGammaTag);
}

TEST_F(InputDispatcherTest, FocusingTheSameFieldAgainProducesNoSecondCall) {
    focus(kFieldAlphaTag);

    ASSERT_EQ(sink_.calls.size(), 1U);

    focus(kFieldAlphaTag);

    EXPECT_EQ(sink_.calls.size(), 1U);
}

TEST_F(InputDispatcherTest, ChangingEditabilityRefreshesTheImeWithoutMovingFocus) {
    focus(kFieldAlphaTag);
    ASSERT_EQ(sink_.calls.size(), 1U);
    recordedEventTypes_->clear();

    ChildList readOnlyFields{makeField(kFieldAlphaTag, folly::dynamic::object("accessible", true)("editable", false))};
    react_native_linux::commitChildren(*shadowTree_, std::make_shared<const ChildList>(std::move(readOnlyFields)));
    dispatcher_->dispatch({});

    ASSERT_EQ(sink_.calls.size(), 2U);
    EXPECT_FALSE(sink_.calls.back().isFocus);
    dispatcher_->dispatch({});
    EXPECT_EQ(sink_.calls.size(), 2U);

    ChildList editableFields{makeField(kFieldAlphaTag, folly::dynamic::object("accessible", true)("text", "sample"))};
    react_native_linux::commitChildren(*shadowTree_, std::make_shared<const ChildList>(std::move(editableFields)));
    sink_.stateCalls.clear();
    dispatcher_->dispatch({});

    ASSERT_EQ(sink_.calls.size(), 3U);
    expectFocusFieldCall(sink_.calls.back(), kFieldAlphaTag);
    EXPECT_EQ(sink_.stateCalls, (std::vector<std::string>{"focus", "surrounding sample", "flush"}));
    for (const auto& type : *recordedEventTypes_) {
        EXPECT_NE(type, "topFocus");
        EXPECT_NE(type, "topBlur");
    }
}

TEST_F(InputDispatcherTest, MakingTheFieldSecureDuringDispatchUpdatesImeBeforePublishingSurroundingText) {
    tabToFieldAndCommitProps(folly::dynamic::object("secureTextEntry", true));

    ASSERT_EQ(sink_.calls.size(), 2U);
    expectFocusFieldCall(sink_.calls.front(), kFieldAlphaTag);
    EXPECT_TRUE(sink_.calls.back().isFocus);
    EXPECT_EQ(sink_.calls.back().fieldIdentifier, kFieldAlphaTag);
    EXPECT_EQ(sink_.calls.back().contentPurpose, TextInputContentPurpose::Password);
    EXPECT_EQ(sink_.stateCalls, (std::vector<std::string>{"focus", "focus", "surrounding ••••••", "flush"}));
}

TEST_F(InputDispatcherTest, MakingTheFieldReadOnlyDuringDispatchBlursImeBeforePublishingSurroundingText) {
    tabToFieldAndCommitProps(folly::dynamic::object("editable", false));

    ASSERT_EQ(sink_.calls.size(), 2U);
    expectFocusFieldCall(sink_.calls.front(), kFieldAlphaTag);
    EXPECT_FALSE(sink_.calls.back().isFocus);
    EXPECT_EQ(sink_.stateCalls, (std::vector<std::string>{"focus", "blur", "flush"}));
}

class SessionTextInputFocusSink final : public TextInputFocusSink {
public:
    void focusField(int32_t fieldIdentifier, TextInputContentPurpose contentPurpose) override {
        session.focusField(fieldIdentifier, contentPurpose);
    }

    void blurField() override { session.blurField(); }

    void setSurroundingText(std::string text, int32_t cursor, int32_t anchor) override {
        session.setSurroundingText(std::move(text), cursor, anchor);
    }

    void setCursorRectangle(int32_t x, int32_t y, int32_t width, int32_t height) override {
        session.setCursorRectangle({.x = x, .y = y, .width = width, .height = height});
    }

    void flushTextInput() override { batch = session.takeBatch(); }

    TextInputSession session;
    TextInputSessionBatch batch;
};

class InputDispatcherImeTest : public TextInputFieldFixture {
protected:
    static constexpr int kPreeditEventCount = 1;

    void SetUp() override {
        TextInputFieldFixture::SetUp();

        react_native_linux::commitChildren(
            *shadowTree_, std::make_shared<const ChildList>(ChildList{
                              makeField(kFieldAlphaTag, folly::dynamic::object("accessible", true)("text", "sample")),
                              makeField(kFieldBetaTag, folly::dynamic::object("accessible", true))}));

        dispatcher_ = std::make_unique<InputDispatcher>(uiManager_, mountingManager_, kSurfaceId);
        dispatcher_->setTextInputFocusSink(&sink_);
        dispatcher_->dispatchCommands(
            {{.tag = kFieldAlphaTag, .name = kFocusCommandName, .args = folly::dynamic::object()}});
        sink_.session.enter();
        dispatcher_->dispatch({});
        ASSERT_TRUE(sink_.batch.enable);
        ASSERT_TRUE(sink_.batch.commit);

        recordedEventTypes_->clear();
        sink_.session.recordPreeditString("draft", 5, 5);
        dispatcher_->dispatch(sink_.session.applyDone());
        ASSERT_EQ(std::count(recordedEventTypes_->begin(), recordedEventTypes_->end(), "topChange"),
                  kPreeditEventCount);
    }

    void TearDown() override {
        react_native_linux::beginClipboardReceive();
        TextInputFieldFixture::TearDown();
    }

    void makeReadOnly(folly::dynamic props = folly::dynamic::object()) {
        props["editable"] = false;
        ChildList fields = shadowTree_->getCurrentRevision().rootShadowNode->getChildren();
        const auto updatedProps = fieldDescriptor_.cloneProps(PropsParserContext{kSurfaceId, *contextContainer_},
                                                              fields.front()->getProps(), RawProps{std::move(props)});
        fields.front() = fields.front()->clone({.props = updatedProps});
        react_native_linux::commitChildren(*shadowTree_, std::make_shared<const ChildList>(std::move(fields)));

        dispatcher_->dispatch({});
        EXPECT_TRUE(sink_.batch.disable);
        ASSERT_EQ(sink_.batch.events.size(), 1U);
        EXPECT_EQ(sink_.batch.events.front().kind, InputEventKind::ImePreedit);
        EXPECT_TRUE(sink_.batch.events.front().text.empty());
    }

    void deliverTeardownAndExpectText(const std::string& expectedText) {
        const auto teardownEvents = std::move(sink_.batch.events);
        dispatcher_->dispatch(teardownEvents);

        react_native_linux::setClipboardText("sentinel");
        dispatcher_->dispatch(
            {InputEvent{.kind = InputEventKind::KeyPress, .key = "a", .modifiers = {.control = true}},
             InputEvent{.kind = InputEventKind::KeyPress, .key = "c", .modifiers = {.control = true}}});
        EXPECT_EQ(react_native_linux::clipboardText(), expectedText.empty() ? "sentinel" : expectedText);

        dispatcher_->dispatch({InputEvent{.kind = InputEventKind::KeyPress, .key = "Tab"}});
        EXPECT_TRUE(sink_.batch.enable);
    }

    SessionTextInputFocusSink sink_;
    std::unique_ptr<InputDispatcher> dispatcher_;
};

TEST_F(InputDispatcherImeTest, MakingAComposingFieldReadOnlyDisablesImeAndCancelsPreedit) {
    makeReadOnly();
    deliverTeardownAndExpectText("sample");
}

TEST_F(InputDispatcherImeTest, AQueuedClearSurvivesImeTeardown) {
    makeReadOnly();
    dispatcher_->dispatchCommands({{.tag = kFieldAlphaTag,
                                    .name = "setTextAndSelection",
                                    .args = folly::dynamic::array(kPreeditEventCount, "", 0, 0)}});
    deliverTeardownAndExpectText("");
}

TEST_F(InputDispatcherImeTest, AControlledValueSurvivesImeTeardown) {
    makeReadOnly(folly::dynamic::object("text", "locked")("mostRecentEventCount", kPreeditEventCount));
    deliverTeardownAndExpectText("locked");
}

TEST_F(InputDispatcherImeTest, AStaleDoneLeavesAppliedPreeditAvailableForImeTeardown) {
    recordedEventTypes_->clear();
    sink_.session.recordCommitString("stale");
    const auto staleEvents = sink_.session.applyDone(0);
    EXPECT_TRUE(staleEvents.empty());
    dispatcher_->dispatch(staleEvents);
    EXPECT_EQ(std::count(recordedEventTypes_->begin(), recordedEventTypes_->end(), "topChange"), 0);

    makeReadOnly();
    deliverTeardownAndExpectText("sample");
}

TEST_F(InputDispatcherTest, BlurCommandOnlyClearsTheFieldThatOwnsFocus) {
    focus(kFieldAlphaTag);
    dispatcher_->dispatchCommands({{.tag = kFieldBetaTag, .name = "blur", .args = folly::dynamic::array()}});
    ASSERT_EQ(sink_.calls.size(), 1U);

    dispatcher_->dispatchCommands({{.tag = kFieldAlphaTag, .name = "blur", .args = folly::dynamic::array()}});
    ASSERT_EQ(sink_.calls.size(), 2U);
    EXPECT_FALSE(sink_.calls.back().isFocus);

    dispatcher_->dispatchCommands({{.tag = kFieldAlphaTag, .name = "blur", .args = folly::dynamic::array()}});
    EXPECT_EQ(sink_.calls.size(), 2U);
}

/**
 * A second regression on the same cache: a field focused while no sink is installed still writes
 * `reportedTextInputField_`, because `updateTextInput()` runs every frame regardless of whether there is anyone to
 * tell. Installing a sink afterward must not find that cached value unchanged and stay silent — the session would
 * never turn on until focus happened to move again. `setTextInputFocusSink()` now forgets the cached field, so the
 * very next `dispatch()` replays `focusField()` for whatever is focused.
 */
TEST_F(InputDispatcherTest, InstallingASinkAfterAFieldWasFocusedWithoutOneReplaysFocusField) {
    dispatcher_->setTextInputFocusSink(nullptr);

    focus(kFieldAlphaTag);

    ASSERT_TRUE(sink_.calls.empty());

    dispatcher_->setTextInputFocusSink(&sink_);
    dispatcher_->dispatch({});

    ASSERT_EQ(sink_.calls.size(), 1U);
    expectFocusFieldCall(sink_.calls[0], kFieldAlphaTag);
}

/**
 * #683: a keystroke or an IME commit and the Return after it can arrive in one frame. The edit's `onChange` used to
 * wait for the end of the frame, so a composer that sends its draft on `keyDown` sent the draft without the edit.
 */
TEST_F(InputDispatcherTest, AnEditEarlierInTheFrameReachesReactBeforeTheNextKeyDown) {
    const InputEvent enter{.kind = InputEventKind::KeyPress, .key = "Enter"};
    const auto positionOf = [this](const std::string& type, size_t occurrence) {
        size_t seen = 0;

        for (size_t index = 0; index < recordedEventTypes_->size(); ++index) {
            if ((*recordedEventTypes_)[index] == type && seen++ == occurrence) {
                return index;
            }
        }

        return recordedEventTypes_->size();
    };

    focus(kFieldAlphaTag);
    dispatcher_->dispatch({});
    recordedEventTypes_->clear();

    dispatcher_->dispatch({InputEvent{.kind = InputEventKind::KeyPress, .key = "x"}, enter});

    EXPECT_LT(positionOf("topChange", 0), positionOf("topKeyDown", 1));

    focus(kFieldAlphaTag);
    dispatcher_->dispatch({});
    recordedEventTypes_->clear();

    dispatcher_->dispatch({InputEvent{.kind = InputEventKind::ImeCommit, .text = "\u00e9"}, enter});

    EXPECT_LT(positionOf("topChange", 0), positionOf("topKeyDown", 0));

    // A caret move earlier in the frame reaches React first too, so a handler that edits at the selection on
    // `keyDown` edits where the caret now is.
    focus(kFieldAlphaTag);
    dispatcher_->dispatch({});
    recordedEventTypes_->clear();

    dispatcher_->dispatch({InputEvent{.kind = InputEventKind::KeyPress, .key = "Home"}, enter});

    EXPECT_LT(positionOf("topSelectionChange", 0), positionOf("topKeyDown", 1));
}

/** #788: an Escape nothing consumed is the desktop's hardware back; its release and other keys are not. */
TEST_F(InputDispatcherTest, AnUnconsumedEscapeIsAHardwareBackPress) {
    dispatcher_->dispatch({InputEvent{.kind = InputEventKind::KeyPress, .key = "Escape"},
                           InputEvent{.kind = InputEventKind::KeyRelease, .key = "Escape"},
                           InputEvent{.kind = InputEventKind::KeyPress, .key = "a"}});

    EXPECT_EQ(hardwareBackPresses_, 1);
}

/** A held Escape is one back, not one per repeat, or react-navigation would unwind its whole stack. */
TEST_F(InputDispatcherTest, ARepeatedEscapeIsNoHardwareBackPress) {
    dispatcher_->dispatch({InputEvent{.kind = InputEventKind::KeyPress, .key = "Escape"},
                           InputEvent{.kind = InputEventKind::KeyPress, .key = "Escape", .repeat = true},
                           InputEvent{.kind = InputEventKind::KeyPress, .key = "Escape", .repeat = true}});

    EXPECT_EQ(hardwareBackPresses_, 1);
}

/** Only a bare Escape is back; Shift, Alt and Meta with it are not. */
TEST_F(InputDispatcherTest, AModifiedEscapeIsNoHardwareBackPress) {
    dispatcher_->dispatch({InputEvent{.kind = InputEventKind::KeyPress, .key = "Escape", .modifiers = {.shift = true}},
                           InputEvent{.kind = InputEventKind::KeyPress, .key = "Escape", .modifiers = {.alt = true}},
                           InputEvent{.kind = InputEventKind::KeyPress, .key = "Escape", .modifiers = {.meta = true}}});

    EXPECT_EQ(hardwareBackPresses_, 0);
}

/**
 * A focused `<TextInput>` keeps its Escape and blurs on it; only the next Escape goes back. Ctrl+Escape, which the
 * field does not consume, does not go back either.
 */
TEST_F(InputDispatcherTest, AFocusedFieldKeepsItsEscape) {
    const InputEvent escape{.kind = InputEventKind::KeyPress, .key = "Escape"};

    focus(kFieldAlphaTag);
    dispatcher_->dispatch(
        {InputEvent{.kind = InputEventKind::KeyPress, .key = "Escape", .modifiers = {.control = true}}});

    EXPECT_EQ(hardwareBackPresses_, 0);
    ASSERT_EQ(sink_.calls.size(), 1U);

    dispatcher_->dispatch({escape});

    EXPECT_EQ(hardwareBackPresses_, 0);
    ASSERT_EQ(sink_.calls.size(), 2U);
    EXPECT_FALSE(sink_.calls.back().isFocus);

    dispatcher_->dispatch({escape});

    EXPECT_EQ(hardwareBackPresses_, 1);
}

} // namespace
