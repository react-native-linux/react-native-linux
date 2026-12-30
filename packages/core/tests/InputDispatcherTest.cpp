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
using react_native_linux::SceneCommand;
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

        // Picks up the two fields just committed without focusing either one.
        dispatcher_->dispatch({});
        dispatcher_->finishInputFrame();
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
        dispatcher_->finishInputFrame();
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
        dispatcher_->finishInputFrame();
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
 * A `focus()` from an effect can target a node committed after the frame's input dispatch. Without re-reading
 * the tree the node is missing from the focusable set, and the command clears focus instead of moving it.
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
    dispatcher_->finishInputFrame();

    ASSERT_EQ(sink_.calls.size(), 2U);
    EXPECT_FALSE(sink_.calls.back().isFocus);
    dispatcher_->dispatch({});
    dispatcher_->finishInputFrame();
    EXPECT_EQ(sink_.calls.size(), 2U);

    ChildList editableFields{makeField(kFieldAlphaTag, folly::dynamic::object("accessible", true)("text", "sample"))};
    react_native_linux::commitChildren(*shadowTree_, std::make_shared<const ChildList>(std::move(editableFields)));
    sink_.stateCalls.clear();
    dispatcher_->dispatch({});
    dispatcher_->finishInputFrame();

    ASSERT_EQ(sink_.calls.size(), 3U);
    expectFocusFieldCall(sink_.calls.back(), kFieldAlphaTag);
    EXPECT_EQ(sink_.stateCalls, (std::vector<std::string>{"focus", "surrounding sample", "flush"}));
    for (const auto& type : *recordedEventTypes_) {
        EXPECT_NE(type, "topFocus");
        EXPECT_NE(type, "topBlur");
    }
}

TEST_F(InputDispatcherTest, TheFirstKeyAfterACommitUsesTheNewLengthLimitAndMultilineMode) {
    const auto field =
        makeField(kFieldGammaTag, folly::dynamic::object("accessible", true)("text", "abcd")("maxLength", 4));
    react_native_linux::commitChildren(*shadowTree_, std::make_shared<const ChildList>(ChildList{field}));
    focus(kFieldGammaTag);

    const auto mounted = shadowTree_->getCurrentRevision().rootShadowNode->getChildren().front();
    const auto props =
        fieldDescriptor_.cloneProps(PropsParserContext{kSurfaceId, *contextContainer_}, mounted->getProps(),
                                    RawProps{folly::dynamic::object("maxLength", 6)("multiline", true)});
    const auto updated = mounted->clone({.props = props});
    react_native_linux::commitChildren(*shadowTree_, std::make_shared<const ChildList>(ChildList{updated}));
    sink_.stateCalls.clear();
    dispatcher_->dispatch({InputEvent{.kind = InputEventKind::KeyPress, .key = "Enter"}});
    dispatcher_->finishInputFrame();

    EXPECT_EQ(sink_.stateCalls, (std::vector<std::string>{"surrounding abcd\n", "flush"}));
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

    void flushTextInput() override {
        ++flushCount;
        batch = session.takeBatch();
    }

    TextInputSession session;
    TextInputSessionBatch batch;
    size_t flushCount{0};
};

class SecureFieldCommandTest : public TextInputFieldFixture {
protected:
    void SetUp() override {
        TextInputFieldFixture::SetUp();
        const auto field = makeField(
            kFieldAlphaTag, folly::dynamic::object("accessible", true)("text", "sample")("secureTextEntry", true));
        react_native_linux::commitChildren(*shadowTree_, std::make_shared<const ChildList>(ChildList{field}));

        dispatcher_ = std::make_unique<InputDispatcher>(uiManager_, mountingManager_, kSurfaceId);
        dispatcher_->setTextInputFocusSink(&sink_);
        sink_.session.enter();
        dispatcher_->dispatch({InputEvent{.kind = InputEventKind::KeyPress, .key = "Tab"}});
        dispatcher_->finishInputFrame();
        ASSERT_EQ(sink_.flushCount, 1U);
        ASSERT_EQ(sink_.batch.contentPurpose, TextInputContentPurpose::Password);
        ASSERT_TRUE(sink_.batch.surroundingText.has_value());
        ASSERT_EQ(sink_.batch.surroundingText->text, "••••••");
    }

    void commitProps(folly::dynamic props) {
        const auto field = shadowTree_->getCurrentRevision().rootShadowNode->getChildren().front();
        const auto updatedProps = fieldDescriptor_.cloneProps(PropsParserContext{kSurfaceId, *contextContainer_},
                                                              field->getProps(), RawProps{std::move(props)});
        const auto updated = field->clone({.props = updatedProps});
        react_native_linux::commitChildren(*shadowTree_, std::make_shared<const ChildList>(ChildList{updated}));
    }

    void revealBetweenInputAndCommands(const std::vector<SceneCommand>& commands) {
        dispatcher_->dispatch({});
        commitProps(folly::dynamic::object("secureTextEntry", false));
        dispatcher_->dispatchCommands(commands);
        dispatcher_->finishInputFrame();

        EXPECT_EQ(sink_.flushCount, 2U);
        EXPECT_FALSE(sink_.batch.surroundingText.has_value());
        EXPECT_FALSE(sink_.batch.commit);
    }

    void dispatchFrameWithClear() {
        const size_t previousFlushCount = sink_.flushCount;
        dispatcher_->dispatch(sink_.session.applyDone());
        dispatcher_->dispatchCommands(
            {{.tag = kFieldAlphaTag, .name = "setTextAndSelection", .args = folly::dynamic::array(0, "", 0, 0)}});
        dispatcher_->finishInputFrame();

        EXPECT_EQ(sink_.flushCount, previousFlushCount + 1U);
        EXPECT_EQ(sink_.batch.contentPurpose, TextInputContentPurpose::Normal);
    }

    SessionTextInputFocusSink sink_;
    std::unique_ptr<InputDispatcher> dispatcher_;
};

TEST_F(SecureFieldCommandTest, RevealingAndClearingInOneFramePublishesNoSurroundingText) {
    commitProps(folly::dynamic::object("secureTextEntry", false));
    dispatchFrameWithClear();

    EXPECT_FALSE(sink_.batch.surroundingText.has_value());
}

TEST_F(SecureFieldCommandTest, FreshInputMakesTheClearStaleInTheRevealFrame) {
    commitProps(folly::dynamic::object("secureTextEntry", false));
    sink_.session.recordCommitString("!");
    dispatchFrameWithClear();

    ASSERT_TRUE(sink_.batch.surroundingText.has_value());
    EXPECT_EQ(sink_.batch.surroundingText->text, "sample!");
}

TEST_F(SecureFieldCommandTest, ScrollCommandsDeferTheRevealUntilTheClearCommand) {
    revealBetweenInputAndCommands(
        {{.tag = kContainerTag, .name = "scrollTo", .args = folly::dynamic::array(0, 40, false)},
         {.tag = kContainerTag, .name = "scrollToEnd", .args = folly::dynamic::array(false)}});
    dispatchFrameWithClear();

    EXPECT_FALSE(sink_.batch.surroundingText.has_value());
}

TEST_F(SecureFieldCommandTest, AnEmptyCommandBatchDefersTheRevealUntilTheControlledValueIsCleared) {
    revealBetweenInputAndCommands({});

    commitProps(folly::dynamic::object("text", ""));
    dispatcher_->dispatch({});
    dispatcher_->dispatchCommands({});
    dispatcher_->finishInputFrame();

    EXPECT_EQ(sink_.batch.contentPurpose, TextInputContentPurpose::Normal);
    EXPECT_FALSE(sink_.batch.surroundingText.has_value());
}

TEST_F(SecureFieldCommandTest, BlurAndRefocusInOneBatchPreserveThePendingCaret) {
    dispatcher_->dispatch({InputEvent{.kind = InputEventKind::KeyPress, .key = "Home"}});
    dispatcher_->dispatchCommands(
        {{.tag = kFieldAlphaTag, .name = "blur", .args = folly::dynamic::object()},
         {.tag = kFieldAlphaTag, .name = kFocusCommandName, .args = folly::dynamic::object()}});
    dispatcher_->finishInputFrame();

    ASSERT_TRUE(sink_.batch.surroundingText.has_value());
    EXPECT_EQ(sink_.batch.surroundingText->text, "••••••");
    EXPECT_EQ(sink_.batch.surroundingText->cursor, 0);
    EXPECT_EQ(sink_.batch.surroundingText->anchor, 0);
}

TEST_F(SecureFieldCommandTest, ACommandAdoptsTheNewPurposeAndPublishesTheReplacementText) {
    dispatcher_->dispatch({});
    commitProps(folly::dynamic::object("secureTextEntry", false));
    dispatcher_->dispatchCommands(
        {{.tag = kFieldAlphaTag, .name = "setTextAndSelection", .args = folly::dynamic::array(0, "fresh", 5, 5)}});
    dispatcher_->finishInputFrame();

    EXPECT_EQ(sink_.batch.contentPurpose, TextInputContentPurpose::Normal);
    ASSERT_TRUE(sink_.batch.surroundingText.has_value());
    EXPECT_EQ(sink_.batch.surroundingText->text, "fresh");
}

TEST_F(TextInputFieldFixture, QueuedImeInputDoesNotFollowTabToTheNextField) {
    const ChildList fields{
        makeField(kFieldAlphaTag, folly::dynamic::object("accessible", true)("text", "demo")("secureTextEntry", true)),
        makeField(kFieldBetaTag, folly::dynamic::object("accessible", true)("text", "sample"))};
    react_native_linux::commitChildren(*shadowTree_, std::make_shared<const ChildList>(fields));

    SessionTextInputFocusSink sink;
    InputDispatcher dispatcher(uiManager_, mountingManager_, kSurfaceId);
    dispatcher.setTextInputFocusSink(&sink);
    sink.session.enter();

    const InputEvent tab{.kind = InputEventKind::KeyPress, .key = "Tab"};
    dispatcher.dispatch({tab});
    dispatcher.finishInputFrame();
    ASSERT_EQ(sink.batch.contentPurpose, TextInputContentPurpose::Password);

    sink.session.recordCommitString("!");
    auto commitBeforeTab = sink.session.applyDone();
    ASSERT_EQ(commitBeforeTab.size(), 1U);
    commitBeforeTab.push_back(tab);
    dispatcher.dispatch(commitBeforeTab);
    dispatcher.finishInputFrame();
    ASSERT_EQ(sink.batch.contentPurpose, TextInputContentPurpose::Normal);
    ASSERT_TRUE(sink.batch.surroundingText.has_value());
    EXPECT_EQ(sink.batch.surroundingText->text, "sample");

    dispatcher.dispatch({InputEvent{.kind = InputEventKind::KeyPress, .key = "Tab", .modifiers = {.shift = true}}});
    dispatcher.finishInputFrame();
    ASSERT_EQ(sink.batch.contentPurpose, TextInputContentPurpose::Password);
    ASSERT_TRUE(sink.batch.surroundingText.has_value());
    EXPECT_EQ(sink.batch.surroundingText->text, "•••••");

    sink.session.recordDeleteSurroundingText(3, 0);
    sink.session.recordCommitString("!");
    sink.session.recordPreeditString("draft", 5, 5);
    auto tabBeforeQueuedImeInput = sink.session.applyDone();
    ASSERT_EQ(tabBeforeQueuedImeInput.size(), 3U);
    tabBeforeQueuedImeInput.insert(tabBeforeQueuedImeInput.begin(), tab);

    recordedEventTypes_->clear();
    dispatcher.dispatch(tabBeforeQueuedImeInput);
    dispatcher.finishInputFrame();

    ASSERT_EQ(sink.batch.contentPurpose, TextInputContentPurpose::Normal);
    ASSERT_TRUE(sink.batch.surroundingText.has_value());
    EXPECT_EQ(sink.batch.surroundingText->text, "sample");
    EXPECT_EQ(sink.batch.surroundingText->cursor, 6);
    EXPECT_EQ(std::count(recordedEventTypes_->begin(), recordedEventTypes_->end(), "topChange"), 0);
}

TEST_F(TextInputFieldFixture, QueuedCommitDoesNotFollowAFocusCommandToAnotherField) {
    const auto secureField =
        makeField(kFieldAlphaTag, folly::dynamic::object("accessible", true)("secureTextEntry", true));
    const auto plainField = makeField(kFieldBetaTag, folly::dynamic::object("accessible", true)("text", "sample"));
    react_native_linux::commitChildren(*shadowTree_,
                                       std::make_shared<const ChildList>(ChildList{secureField, plainField}));

    SessionTextInputFocusSink sink;
    InputDispatcher dispatcher(uiManager_, mountingManager_, kSurfaceId);
    dispatcher.setTextInputFocusSink(&sink);
    sink.session.enter();

    const auto focus = [&dispatcher](Tag tag) {
        dispatcher.dispatchCommands({{.tag = tag, .name = kFocusCommandName, .args = folly::dynamic::object()}});
        dispatcher.finishInputFrame();
    };

    dispatcher.dispatch({});
    focus(kFieldAlphaTag);
    ASSERT_TRUE(sink.session.isEnabled());

    sink.session.recordCommitString("!");
    const auto queuedCommit = sink.session.applyDone();
    ASSERT_EQ(queuedCommit.size(), 1U);

    recordedEventTypes_->clear();
    focus(kFieldBetaTag);
    ASSERT_EQ(std::count(recordedEventTypes_->begin(), recordedEventTypes_->end(), "topFocus"), 1);

    dispatcher.dispatch(queuedCommit);
    dispatcher.finishInputFrame();

    EXPECT_EQ(std::count(recordedEventTypes_->begin(), recordedEventTypes_->end(), "topChange"), 0);
}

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
        sink_.session.enter();
        dispatcher_->dispatch({});
        dispatcher_->dispatchCommands(
            {{.tag = kFieldAlphaTag, .name = kFocusCommandName, .args = folly::dynamic::object()}});
        dispatcher_->finishInputFrame();
        ASSERT_TRUE(sink_.batch.enable);
        ASSERT_TRUE(sink_.batch.commit);
        ASSERT_TRUE(sink_.batch.surroundingText.has_value());
        EXPECT_EQ(sink_.batch.surroundingText->text, "sample");

        recordedEventTypes_->clear();
        sink_.session.recordPreeditString("draft", 5, 5);
        dispatcher_->dispatch(sink_.session.applyDone());
        dispatcher_->finishInputFrame();
        ASSERT_EQ(std::count(recordedEventTypes_->begin(), recordedEventTypes_->end(), "topChange"),
                  kPreeditEventCount);
    }

    void TearDown() override {
        react_native_linux::beginClipboardReceive();
        TextInputFieldFixture::TearDown();
    }

    void makeReadOnly(folly::dynamic props = folly::dynamic::object(), const std::vector<SceneCommand>& commands = {}) {
        props["editable"] = false;
        ChildList fields = shadowTree_->getCurrentRevision().rootShadowNode->getChildren();
        const auto updatedProps = fieldDescriptor_.cloneProps(PropsParserContext{kSurfaceId, *contextContainer_},
                                                              fields.front()->getProps(), RawProps{std::move(props)});
        fields.front() = fields.front()->clone({.props = updatedProps});
        react_native_linux::commitChildren(*shadowTree_, std::make_shared<const ChildList>(std::move(fields)));

        dispatcher_->dispatch({});
        dispatcher_->dispatchCommands(commands);
        dispatcher_->finishInputFrame();
        EXPECT_TRUE(sink_.batch.disable);
        ASSERT_EQ(sink_.batch.events.size(), 1U);
        EXPECT_EQ(sink_.batch.events.front().kind, InputEventKind::ImePreedit);
        EXPECT_TRUE(sink_.batch.events.front().text.empty());
    }

    void deliverTeardownAndExpectText(const std::string& expectedText) {
        const auto teardownEvents = std::move(sink_.batch.events);
        dispatcher_->dispatch(teardownEvents);
        dispatcher_->finishInputFrame();

        react_native_linux::setClipboardText("sentinel");
        dispatcher_->dispatch(
            {InputEvent{.kind = InputEventKind::KeyPress, .key = "a", .modifiers = {.control = true}},
             InputEvent{.kind = InputEventKind::KeyPress, .key = "c", .modifiers = {.control = true}}});
        dispatcher_->finishInputFrame();
        EXPECT_EQ(react_native_linux::clipboardText(), expectedText.empty() ? "sentinel" : expectedText);

        dispatcher_->dispatch({InputEvent{.kind = InputEventKind::KeyPress, .key = "Tab"}});
        dispatcher_->finishInputFrame();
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
    makeReadOnly(folly::dynamic::object(), {{.tag = kFieldAlphaTag,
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
    dispatcher_->finishInputFrame();
    EXPECT_EQ(std::count(recordedEventTypes_->begin(), recordedEventTypes_->end(), "topChange"), 0);

    makeReadOnly();
    deliverTeardownAndExpectText("sample");
}

TEST_F(InputDispatcherTest, AnEditReachesReactBeforeACommandBlursTheField) {
    for (const SceneCommand& command :
         {SceneCommand{.tag = kFieldAlphaTag, .name = "blur", .args = folly::dynamic::object()},
          SceneCommand{.tag = kFieldBetaTag, .name = kFocusCommandName, .args = folly::dynamic::object()}}) {
        SCOPED_TRACE(command.name);
        focus(kFieldAlphaTag);
        recordedEventTypes_->clear();

        dispatcher_->dispatch({InputEvent{.kind = InputEventKind::KeyPress, .key = "x"}});
        dispatcher_->dispatchCommands({command});
        dispatcher_->finishInputFrame();

        const auto change = std::ranges::find(*recordedEventTypes_, "topChange");
        const auto blur = std::ranges::find(*recordedEventTypes_, "topBlur");
        ASSERT_NE(change, recordedEventTypes_->end());
        ASSERT_NE(blur, recordedEventTypes_->end());
        EXPECT_LT(change, blur);
    }
}

TEST_F(InputDispatcherTest, BlurCommandOnlyClearsTheFieldThatOwnsFocus) {
    focus(kFieldAlphaTag);
    dispatcher_->dispatchCommands({{.tag = kFieldBetaTag, .name = "blur", .args = folly::dynamic::array()}});
    dispatcher_->finishInputFrame();
    ASSERT_EQ(sink_.calls.size(), 1U);

    dispatcher_->dispatchCommands({{.tag = kFieldAlphaTag, .name = "blur", .args = folly::dynamic::array()}});
    dispatcher_->finishInputFrame();
    ASSERT_EQ(sink_.calls.size(), 2U);
    EXPECT_FALSE(sink_.calls.back().isFocus);

    dispatcher_->dispatchCommands({{.tag = kFieldAlphaTag, .name = "blur", .args = folly::dynamic::array()}});
    dispatcher_->finishInputFrame();
    EXPECT_EQ(sink_.calls.size(), 2U);
}

/**
 * A second regression on the same cache: a field focused while no sink is installed still writes
 * `reportedTextInputField_`, because `updateTextInput()` runs every frame regardless of whether there is anyone to
 * tell. Installing a sink afterward must not find that cached value unchanged and stay silent — the session would
 * never turn on until focus happened to move again. `setTextInputFocusSink()` now forgets the cached field, so the
 * very next `finishInputFrame()` replays `focusField()` for whatever is focused.
 */
TEST_F(InputDispatcherTest, InstallingASinkAfterAFieldWasFocusedWithoutOneReplaysFocusField) {
    dispatcher_->setTextInputFocusSink(nullptr);

    focus(kFieldAlphaTag);

    ASSERT_TRUE(sink_.calls.empty());

    dispatcher_->setTextInputFocusSink(&sink_);
    dispatcher_->dispatch({});
    dispatcher_->finishInputFrame();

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
