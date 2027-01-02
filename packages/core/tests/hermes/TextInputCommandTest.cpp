#include "FabricHost.h"
#include "InputPipeline.h"
#include "OnJavaScriptThread.h"
#include "ReactHost.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cxxreact/JSBigString.h>
#include <future>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace react_native_linux {
namespace {

constexpr facebook::react::Size kSurfaceSize{.width = 400, .height = 300};
constexpr double kFrameMilliseconds = 16.0;
constexpr char kField[] = R"JAVASCRIPT(
const fabric = globalThis.nativeFabricUIManager;
const handle = { stateNode: { node: null } };
const field = fabric.createNode(2, 'TextInput', 1, {
  accessible: true, width: 240, height: 48, text: 'abc',
}, handle);
handle.stateNode.node = field;
const children = fabric.createChildSet();
fabric.appendChildToSet(children, field);
fabric.completeRoot(1, children);
globalThis.clearField = () => fabric.dispatchCommand(field, 'setTextAndSelection', [0, '', 0, 0]);
)JAVASCRIPT";

class ClearOnFocusSink final : public TextInputFocusSink {
public:
    explicit ClearOnFocusSink(ReactHost& reactHost) : reactHost_(reactHost) {}

    void focusField(int32_t /*fieldIdentifier*/, TextInputContentPurpose /*contentPurpose*/) override {
        if (didQueueClear) {
            return;
        }

        didQueueClear = onJavaScriptThread<bool>(reactHost_, [](facebook::jsi::Runtime& runtime) {
            runtime.global().getPropertyAsFunction(runtime, "clearField").call(runtime);

            return true;
        });
        // Fabric queues the command in the rendering update after the JavaScript task returns.
        reactHost_.drainJavaScriptThread();
    }

    void blurField() override {}

    void setSurroundingText(std::string text, int32_t /*cursor*/, int32_t /*anchor*/) override {
        pendingText_ = std::move(text);
    }

    void setCursorRectangle(int32_t /*x*/, int32_t /*y*/, int32_t /*width*/, int32_t /*height*/) override {}

    void flushTextInput() override {
        EXPECT_EQ(pendingText_, "");
        pendingText_.reset();
        ++flushCount;
    }

    bool didQueueClear{false};
    int flushCount{0};

private:
    ReactHost& reactHost_;
    std::optional<std::string> pendingText_;
};

TEST(TextInputCommandTest, AClearQueuedDuringFocusReachesTheFieldBeforeTheOnlyFlush) {
    ReactHost reactHost;
    ClearOnFocusSink sink(reactHost);
    auto fabricHost = std::make_unique<FabricHost>(reactHost, kSurfaceSize);
    fabricHost->setTextInputFocusSink(&sink);
    reactHost.loadScript(std::make_unique<facebook::react::JSBigStdString>(kField), "TextInputCommandTest.js");
    reactHost.drainJavaScriptThread();

    fabricHost->dispatchInput({});
    fabricHost->injectFocusCommand(2);
    fabricHost->advanceScroll(kFrameMilliseconds);
    EXPECT_TRUE(sink.didQueueClear);
    EXPECT_EQ(sink.flushCount, 1);

    fabricHost->dispatchInput({});
    fabricHost->advanceScroll(kFrameMilliseconds);
    EXPECT_EQ(sink.flushCount, 2);

    fabricHost->stopSurface();
    reactHost.drainJavaScriptThread();
    fabricHost.reset();
    EXPECT_FALSE(reactHost.hasReportedFatalError());
}

TEST(TextInputCommandTest, FirstFrameSelectionPrecedesEnterAndContentSizeWaitsForLayout) {
    ReactHost reactHost;
    auto fabricHost = std::make_unique<FabricHost>(reactHost, kSurfaceSize);
    const std::string script = std::string(kField) + R"JAVASCRIPT(
globalThis.events = '';
fabric.registerEventHandler((handle, type, payload) => {
  if (type === 'topKeyDown') {
    globalThis.events += payload.key + ' ';
  } else if (type === 'topKeyPress') {
    globalThis.events += 'press:' + payload.key;
  } else if (type === 'topSelectionChange' && payload.selection.start === 2) {
    globalThis.events += ' selection 2..' + payload.selection.end + ' ';
  } else if (type === 'topContentSizeChange') {
    const {width, height} = payload.contentSize;
    globalThis.events += width > 0 && height > 0 ? ' measured' : ' empty';
  }
});
)JAVASCRIPT";
    reactHost.loadScript(std::make_unique<facebook::react::JSBigStdString>(script), "TextInputCommandTest.js");
    reactHost.drainJavaScriptThread();

    const auto events = [&fabricHost, &reactHost]() {
        fabricHost->induceEventBeat();
        reactHost.drainJavaScriptThread();

        return onJavaScriptThread<std::string>(reactHost, [](facebook::jsi::Runtime& runtime) {
            return runtime.global().getProperty(runtime, "events").getString(runtime).utf8(runtime);
        });
    };
    fabricHost->dispatchInput({InputEvent{.kind = InputEventKind::KeyPress, .key = "Tab"},
                               InputEvent{.kind = InputEventKind::KeyPress, .key = "ArrowLeft"},
                               InputEvent{.kind = InputEventKind::KeyPress, .key = "Enter"}});
    EXPECT_EQ(events(), "ArrowLeft press:ArrowLeft selection 2..2 Enter press:Enter");
    fabricHost->advanceScroll(kFrameMilliseconds);
    EXPECT_EQ(events(), "ArrowLeft press:ArrowLeft selection 2..2 Enter press:Enter measured");

    fabricHost->stopSurface();
    reactHost.drainJavaScriptThread();
    fabricHost.reset();
    EXPECT_FALSE(reactHost.hasReportedFatalError());
}

// `TextInput.js` in short: a parent answers every edit with `answer(text)`, and a different text also goes out as the
// command. `render` changes the field's props, and `unmount` and `mountAgain` replace it under its own tag. `renderRow`
// grows a list beside it by one row.
constexpr char kAnsweringParent[] = R"JAVASCRIPT(
const fabric = globalThis.nativeFabricUIManager;
const handles = [];
const node = (tag, componentName, props) => {
  const handle = { stateNode: { node: null } };
  handles.push(handle);
  handle.stateNode.node = fabric.createNode(tag, componentName, 1, props, handle);
  return handle.stateNode.node;
};
const rows = [];
let eventCount = 0;
let field = node(2, 'TextInput', { accessible: true, width: 240, text: 'abc', ...globalThis.fieldProps });
const commit = (withField = true) => {
  const children = fabric.createChildSet();
  if (withField) {
    fabric.appendChildToSet(children, field);
  }
  rows.forEach((row) => fabric.appendChildToSet(children, row));
  fabric.completeRoot(1, children);
};
globalThis.renderRow = () => {
  rows.push(node(10 + 2 * rows.length, 'View', { width: 240, height: 20 }));
  commit();
};
globalThis.render = (props) => {
  field = fabric.cloneNodeWithNewProps(field, { mostRecentEventCount: eventCount, ...props });
  handles[0].stateNode.node = field;
  commit();
};
globalThis.unmount = () => commit(false);
globalThis.renderWithoutCount = () => {
  field = fabric.cloneNodeWithNewProps(field, { text: 'no count' });
  commit();
};
// One render from before every key, after which the parent renders no more.
globalThis.renderStale = () => {
  globalThis.render({ text: 'stale', mostRecentEventCount: 0 });
  globalThis.render = () => {};
};
globalThis.showMention = (text = '@you', style = {}) => {
  const value = node(4, 'TextInput', { accessible: true, width: 240, height: 48, text: 'see ', ...globalThis.fieldProps });
  const mention = node(6, 'RCTVirtualText', { color: 0xff0000ff | 0, ...style });
  fabric.appendChild(mention, node(8, 'RawText', { text }));
  fabric.appendChild(value, mention);
  rows.push(value);
  commit(false);
};
globalThis.mountAgain = (text) => {
  eventCount = 0;
  field = node(2, 'TextInput', { accessible: true, width: 240, text, ...globalThis.fieldProps });
  commit();
};
globalThis.fieldEvents = '';
fabric.registerEventHandler((handle, type, payload) => {
  if (type === 'topChange') {
    globalThis.fieldEvents += payload.text + '/';
    const text = globalThis.answer(payload.text);
    eventCount = payload.eventCount;
    globalThis.render({ text });
    if (text !== payload.text) {
      fabric.dispatchCommand(field, 'setTextAndSelection', [eventCount, text, -1, -1]);
    }
  } else if (type === 'topSubmitEditing') {
    globalThis.fieldEvents += 'submit:' + payload.text + '/';
  } else if (type === 'topContentSizeChange') {
    globalThis.contentHeight = payload.contentSize.height;
  } else if (type === 'topKeyPress') {
    globalThis.keyPresses = (globalThis.keyPresses ?? '') + JSON.stringify(payload.key);
  } else if (type === 'topSubmitEditing') {
    globalThis.fieldEvents = (globalThis.fieldEvents ?? '') + 'submit:' + payload.text + '/';
  } else if (type === 'topEndEditing') {
    globalThis.fieldEvents = (globalThis.fieldEvents ?? '') + 'end:' + payload.text + '/';
  }
});
commit();
)JAVASCRIPT";

constexpr char kAccept[] = "(text) => text";

struct PaintedField {
    std::string text;
    size_t caret;

    bool operator==(const PaintedField&) const = default;
};

class TypingTest : public ::testing::Test {
protected:
    void mount(const std::string& answer, const std::string& fieldProps = "{ height: 48 }") {
        run("globalThis.answer = " + answer + "; globalThis.fieldProps = " + fieldProps + ";" + kAnsweringParent);
        press("Tab");
        settle();
    }

    void run(const std::string& script) {
        reactHost_.loadScript(std::make_unique<facebook::react::JSBigStdString>(script), "TypingTest.js");
        reactHost_.drainJavaScriptThread();
    }

    std::promise<void> blockJavaScript() {
        std::promise<void> release;

        reactHost_.reactInstance().getUnbufferedRuntimeExecutor()(
            [released = release.get_future().share()](facebook::jsi::Runtime& /*runtime*/) { released.wait(); });

        return release;
    }

    ~TypingTest() override {
        fabricHost_->stopSurface();
        reactHost_.drainJavaScriptThread();
        fabricHost_.reset();
        EXPECT_FALSE(reactHost_.hasReportedFatalError());
    }

    TypingTest() = default;
    TypingTest(const TypingTest&) = delete;
    TypingTest(TypingTest&&) = delete;
    TypingTest& operator=(const TypingTest&) = delete;
    TypingTest& operator=(TypingTest&&) = delete;

    // One frame of the window's loop up to the paint, which waits for no JavaScript.
    void frame(const std::vector<InputEvent>& events) {
        fabricHost_->dispatchInput(events);
        fabricHost_->advanceScroll(kFrameMilliseconds);
        fabricHost_->induceEventBeat();
    }

    void press(const std::string& key, const std::string& text = {}) {
        frame({InputEvent{.kind = InputEventKind::KeyPress, .key = key, .text = text}});
    }

    // Text of any length, which a key event does not carry.
    void insert(const std::string& text) { frame({InputEvent{.kind = InputEventKind::ImeCommit, .text = text}}); }

    std::string fieldEvents() {
        reactHost_.drainJavaScriptThread();

        return onJavaScriptThread<std::string>(reactHost_, [](facebook::jsi::Runtime& runtime) {
            return runtime.global().getProperty(runtime, "fieldEvents").getString(runtime).utf8(runtime);
        });
    }

    void settle() {
        for (int count = 0; count < kSettleFrames; ++count) {
            reactHost_.drainJavaScriptThread();
            frame({});
        }

        reactHost_.drainJavaScriptThread();
    }

    ScenePrimitive paintedPrimitive() {
        const SceneFrame frame = fabricHost_->takeFrame();
        const auto field = std::find_if(frame.scene.begin(), frame.scene.end(), [](const ScenePrimitive& primitive) {
            return primitive.editor.has_value() && primitive.text.has_value();
        });

        if (field == frame.scene.end()) {
            ADD_FAILURE() << "the frame paints no field";

            ScenePrimitive missing;
            missing.text.emplace().attributedString = std::make_shared<facebook::react::AttributedString>();
            missing.editor.emplace();

            return missing;
        }

        return *field;
    }

    PaintedField painted() {
        const ScenePrimitive field = paintedPrimitive();

        return PaintedField{.text = field.text.value().attributedString->getString(),
                            .caret = field.editor.value().state.caretUtf16};
    }

    static constexpr int kSettleFrames = 4;
    ReactHost reactHost_;
    std::unique_ptr<FabricHost> fabricHost_{std::make_unique<FabricHost>(reactHost_, kSurfaceSize)};
};

struct Answer {
    std::string name;
    std::string script;
    PaintedField painted;
};

class TypingAnswerTest : public TypingTest, public ::testing::WithParamInterface<Answer> {};

// #1006: the frame that answers a key press paints the letter with its caret, whatever JavaScript is doing, and the
// parent's answer to the last edit is what stays, through a blur too.
TEST_P(TypingAnswerTest, LettersAppearWhileJavaScriptIsBlockedAndItsAnswerToTheLastOneStays) {
    mount(GetParam().script);
    std::promise<void> release = blockJavaScript();

    press("d", "d");
    EXPECT_EQ(painted(), (PaintedField{.text = "abcd", .caret = 4}));
    press("e", "e");
    EXPECT_EQ(painted(), (PaintedField{.text = "abcde", .caret = 5}));

    release.set_value();
    settle();
    EXPECT_EQ(painted(), GetParam().painted);

    press("Escape");
    settle();
    EXPECT_EQ(painted(), GetParam().painted);
}

INSTANTIATE_TEST_SUITE_P(
    Answers, TypingAnswerTest,
    ::testing::Values(
        Answer{.name = "Accepted", .script = kAccept, .painted = {.text = "abcde", .caret = 5}},
        Answer{.name = "Rejected", .script = "() => 'abc'", .painted = {.text = "abc", .caret = 3}},
        Answer{.name = "Rewritten", .script = "(text) => text.toUpperCase()", .painted = {.text = "ABCDE", .caret = 5}},
        Answer{.name = "Cleared", .script = "() => ''", .painted = {.text = "", .caret = 0}}),
    [](const ::testing::TestParamInfo<Answer>& answer) { return answer.param.name; });

TEST_F(TypingTest, EarlyKeyAndImeEditsReachJavaScriptOnceBeforeTheNextFrame) {
    mount(kAccept);

    fabricHost_->deliverEarlyInput({InputEvent{.kind = InputEventKind::KeyPress, .key = "d", .text = "d"}});
    EXPECT_EQ(fieldEvents(), "abcd/");
    fabricHost_->deliverEarlyInput({InputEvent{.kind = InputEventKind::ImeCommit, .text = "ef"}});
    EXPECT_EQ(fieldEvents(), "abcd/abcdef/");

    settle();
    EXPECT_EQ(fieldEvents(), "abcd/abcdef/");
}

TEST_F(TypingTest, AnEarlyReleaseDoesNotEchoTheParentsRewrite) {
    mount("(text) => text.toUpperCase()");
    fabricHost_->deliverEarlyInput({InputEvent{.kind = InputEventKind::KeyPress, .key = "d", .text = "d"}});
    EXPECT_EQ(fieldEvents(), "abcd/");

    fabricHost_->deliverEarlyInput({InputEvent{.kind = InputEventKind::KeyRelease, .key = "d"}});
    EXPECT_EQ(fieldEvents(), "abcd/");
    settle();
    EXPECT_EQ(fieldEvents(), "abcd/");
    EXPECT_EQ(painted().text, "ABCD");
}

TEST_F(TypingTest, TheNextKeyPressDoesNotEchoTheParentsRewrite) {
    mount("(text) => text.toUpperCase()");
    press("d", "d");
    EXPECT_EQ(fieldEvents(), "abcd/");

    press("ArrowLeft");
    settle();
    EXPECT_EQ(fieldEvents(), "abcd/");
    EXPECT_EQ(painted().text, "ABCD");
}

TEST_F(TypingTest, AnEarlyBatchReportsTheEditOnceBeforeSubmitting) {
    mount(kAccept);
    fabricHost_->deliverEarlyInput({InputEvent{.kind = InputEventKind::KeyPress, .key = "d", .text = "d"},
                                    InputEvent{.kind = InputEventKind::KeyPress, .key = "Enter"}});
    EXPECT_EQ(fieldEvents(), "abcd/submit:abcd/");
    settle();
    EXPECT_EQ(fieldEvents(), "abcd/submit:abcd/");
}

TEST_F(TypingTest, AValueSetAfterTheBlurIsInTheNextFrame) {
    mount(kAccept);
    press("d", "d");
    settle();
    press("Escape");
    settle();

    run("render({ text: 'draft' });");
    frame({});
    EXPECT_EQ(painted().text, "draft");

    run("render({ text: '' });");
    frame({});
    EXPECT_EQ(painted().text, "");
}

TEST_F(TypingTest, AFieldMountedAgainUnderItsTagStartsWithItsOwnValue) {
    mount(kAccept);
    press("d", "d");
    settle();

    run("unmount();");
    frame({});
    run("mountAgain('draft');");
    EXPECT_EQ(painted().text, "draft");
    frame({});
    EXPECT_EQ(painted().text, "draft");
}

// JavaScript runs in order: the commit of the old value, then the state write of the key typed meanwhile.
TEST_F(TypingTest, AValueOlderThanTheKeysIsRefusedAfterAStateWriteLandsOnIt) {
    mount(kAccept);
    press("d", "d");
    settle();

    std::promise<void> release = blockJavaScript();
    reactHost_.reactInstance().getUnbufferedRuntimeExecutor()([](facebook::jsi::Runtime& runtime) {
        runtime.global().getPropertyAsFunction(runtime, "renderStale").call(runtime);
    });
    press("e", "e");
    release.set_value();
    reactHost_.drainJavaScriptThread();
    frame({});
    EXPECT_EQ(painted().text, "abcde");

    settle();
    EXPECT_EQ(painted().text, "abcde");
}

TEST_F(TypingTest, AnOldValueAHiddenFieldKeptInItsStateIsRefused) {
    mount(kAccept);
    run("globalThis.rerender = globalThis.render; globalThis.render = () => {};");
    press("d", "d");
    press("e", "e");
    settle();

    run("rerender({ text: 'abcd', mostRecentEventCount: 1 });"
        "rerender({ text: 'abcde', mostRecentEventCount: 2, display: 'none' });");
    frame({});
    run("rerender({ display: 'flex', mostRecentEventCount: 2 });");
    frame({});

    EXPECT_EQ(painted(), (PaintedField{.text = "abcde", .caret = 5}));
}

TEST_F(TypingTest, AParentThatDeclinesTheLastKeyBeforeAFrameReadsEitherCommitIsObeyed) {
    mount("(text) => text.replace('e', '')");

    std::promise<void> release = blockJavaScript();
    press("d", "d");
    press("e", "e");
    release.set_value();
    reactHost_.drainJavaScriptThread();
    frame({});

    EXPECT_EQ(painted(), (PaintedField{.text = "abcd", .caret = 4}));
}

TEST_F(TypingTest, AValueSetAfterTypingStoppedIsTakenWithoutACommand) {
    mount(kAccept);
    press("d", "d");
    settle();

    run("globalThis.render({ text: 'set by a button' });");
    frame({});

    EXPECT_EQ(painted().text, "set by a button");
}

TEST_F(TypingTest, AFieldWithoutAnEventCountTakesAValueBeforeItsFirstEdit) {
    mount(kAccept);

    run("globalThis.renderWithoutCount();");
    frame({});

    EXPECT_EQ(painted().text, "no count");
}

TEST_F(TypingTest, AStyleOnlyCommitIsInTheNextFrameFocusedOrNot) {
    mount(kAccept);
    press("d", "d");
    settle();

    for (const int fontSize : {31, 32}) {
        run("render({ fontSize: " + std::to_string(fontSize) + " });");
        frame({});

        const auto text = paintedPrimitive().text.value().attributedString;

        ASSERT_EQ(text->getFragments().size(), 1U);
        EXPECT_EQ(text->getString(), "abcd");
        EXPECT_EQ(text->getFragments().front().textAttributes.fontSize, static_cast<float>(fontSize));

        press("Escape");
        settle();
    }
}

// The state write of the letter carries the colour the field had when the key was pressed.
TEST_F(TypingTest, AStyleCommitOvertakenByTheLettersStateKeepsItsStyle) {
    mount(kAccept, "{ height: 48, color: 0xffff0000 | 0 }");
    run("const commitStyle = globalThis.render; globalThis.render = () => {};"
        "globalThis.recolour = () => commitStyle({ color: 0xff0000ff | 0 });");
    std::promise<void> release = blockJavaScript();

    reactHost_.reactInstance().getUnbufferedRuntimeExecutor()([](facebook::jsi::Runtime& runtime) {
        runtime.global().getPropertyAsFunction(runtime, "recolour").call(runtime);
    });
    press("d", "d");
    release.set_value();
    settle();

    const auto text = paintedPrimitive().text.value().attributedString;

    ASSERT_EQ(text->getString(), "abcd");
    EXPECT_EQ(text->getFragments().front().textAttributes.foregroundColor,
              facebook::react::colorFromRGBA(0, 0, 255, 255));
}

TEST_F(TypingTest, ANestedTextOfTheValueKeepsItsStyle) {
    mount(kAccept);
    run("showMention();");
    frame({});

    const auto fragments = paintedPrimitive().text.value().attributedString->getFragments();

    ASSERT_EQ(fragments.size(), 2U);
    EXPECT_EQ(fragments.front().string, "see ");
    EXPECT_EQ(fragments.back().string, "@you");
    EXPECT_EQ(fragments.back().textAttributes.foregroundColor, facebook::react::colorFromRGBA(0, 0, 255, 255));
}

// The sanitizer presets build without Skia, and there a text has no size.
#ifdef RNL_ENABLE_IMAGES
TEST_F(TypingTest, TheArrowsMoveThroughTheRowsANestedStyleWraps) {
    mount(kAccept, "{ multiline: true, height: 200 }");
    run("showMention('@you @you', { fontSize: 60 });");
    settle();
    press("Tab");
    settle();

    press("ArrowUp");

    EXPECT_GT(painted().caret, 0U);
    EXPECT_LT(painted().caret, painted().text.size());
}

TEST_F(TypingTest, UpAndDownFollowTheCaretAndAClickStartsANewColumn) {
    mount(kAccept, "{ multiline: true, height: 96, text: 'mmmmmmmm\\nab\\nmmmmmmmm' }");
    const facebook::react::Point endOfSecondRow{.x = 200, .y = 28};

    press("ArrowUp");
    ASSERT_EQ(painted().caret, 11U);

    frame({InputEvent{.kind = InputEventKind::PointerButtonPress, .surfacePoint = endOfSecondRow},
           InputEvent{.kind = InputEventKind::PointerButtonRelease, .surfacePoint = endOfSecondRow}});
    ASSERT_EQ(painted().caret, 11U);
    press("ArrowDown");
    EXPECT_LT(painted().caret, painted().text.size());

    press("ArrowUp");
    press("ArrowUp");
    frame({InputEvent{.kind = InputEventKind::KeyPress, .key = "ArrowDown", .modifiers = {.shift = true}}});
    press("ArrowDown");
    EXPECT_GT(painted().caret, 11U);
}

TEST_F(TypingTest, AnArrowThatOnlyCollapsesASelectionScrollsBackToTheCaret) {
    mount(kAccept, "{ multiline: true, height: 40, text: 'a\\nb\\nc\\nd\\ne\\nf\\ng' }");
    const auto scrolled = [this]() { return paintedPrimitive().editor.value().state.scrollOffsetY; };

    frame({InputEvent{.kind = InputEventKind::KeyPress, .key = "a", .modifiers = {.control = true}}});
    frame({InputEvent{.kind = InputEventKind::PointerScrollDiscrete,
                      .surfacePoint = facebook::react::Point{.x = 10, .y = 10},
                      .scrollAmount = -1000.0}});
    ASSERT_EQ(scrolled(), 0.0F);

    press("ArrowDown");

    EXPECT_GT(scrolled(), 0.0F);
}

TEST_F(TypingTest, AComposingRunKeepsTheArrows) {
    mount(kAccept, "{ multiline: true, height: 96, text: 'ab\\ncd' }");

    frame(
        {InputEvent{.kind = InputEventKind::ImePreedit, .text = "ni", .preeditCursorBegin = 2, .preeditCursorEnd = 2}});
    press("ArrowUp");

    EXPECT_EQ(painted(), (PaintedField{.text = "ab\ncdni", .caret = 7}));
}

TEST_F(TypingTest, AnUntouchedEmptyFieldIsMeasuredInItsOwnFontSize) {
    mount(kAccept, "{ multiline: true, minHeight: 48, fontSize: 30, text: '' }");

    EXPECT_GE(onJavaScriptThread<double>(reactHost_,
                                         [](facebook::jsi::Runtime& runtime) {
                                             return runtime.global().getProperty(runtime, "contentHeight").asNumber();
                                         }),
              30.0);
}
#endif

TEST_F(TypingTest, AComposingRunIsPaintedWithItsUnderlineWhileJavaScriptIsBlocked) {
    mount(kAccept);
    std::promise<void> release = blockJavaScript();

    frame(
        {InputEvent{.kind = InputEventKind::ImePreedit, .text = "ni", .preeditCursorBegin = 2, .preeditCursorEnd = 2}});

    const ScenePrimitive field = paintedPrimitive();
    EXPECT_EQ(field.text.value().attributedString->getString(), "abcni");
    EXPECT_EQ(field.editor.value().state.compositionBeginUtf16, 3U);
    EXPECT_EQ(field.editor.value().state.compositionEndUtf16, 5U);

    release.set_value();
}

// JavaScript answers only after every key is in, so a line break it had to insert would carry an old event count.
TEST_F(TypingTest, AModifiedReturnBreaksTheLineWhileJavaScriptIsBlocked) {
    mount(kAccept, "{ multiline: true, height: 96, submitBehavior: 'submit' }");
    std::promise<void> release = blockJavaScript();

    press("d", "d");
    frame({InputEvent{.kind = InputEventKind::KeyPress, .key = "Enter", .modifiers = {.shift = true}}});
    press("e", "e");
    frame(
        {InputEvent{.kind = InputEventKind::KeyPress, .key = "Enter", .modifiers = {.shift = true, .control = true}}});
    press("Enter");
    release.set_value();
    settle();

    EXPECT_EQ(painted(), (PaintedField{.text = "abcd\ne\n", .caret = 7}));
}

struct ModifiedReturn {
    std::string name;
    std::string fieldProps;
    std::vector<InputEvent> events;
    PaintedField painted;
    std::string keyPresses;
    std::string fieldEvents{};
};

class ModifiedReturnTest : public TypingTest, public ::testing::WithParamInterface<ModifiedReturn> {};

// A modified Return is one typed line break: one onKeyPress, and every rule of typed text.
TEST_P(ModifiedReturnTest, ActsAsTypedText) {
    mount(kAccept, GetParam().fieldProps);

    for (const InputEvent& event : GetParam().events) {
        frame({event});
    }

    settle();

    EXPECT_EQ(painted(), GetParam().painted);

    const auto recorded = [this](const char* name) {
        return onJavaScriptThread<std::string>(reactHost_, [name](facebook::jsi::Runtime& runtime) {
            const facebook::jsi::Value record = runtime.global().getProperty(runtime, name);

            return record.isString() ? record.getString(runtime).utf8(runtime) : std::string();
        });
    };

    EXPECT_EQ(recorded("keyPresses"), GetParam().keyPresses);
    EXPECT_EQ(recorded("fieldEvents"), GetParam().fieldEvents);
}

constexpr char kSubmitting[] = "{ multiline: true, height: 96, submitBehavior: 'submit' }";
const InputEvent kShiftReturn{
    .kind = InputEventKind::KeyPress, .key = "Enter", .code = "Enter", .modifiers = {.shift = true}};
const std::string kEnterPress = R"("Enter")";

INSTANTIATE_TEST_SUITE_P(
    Rules, ModifiedReturnTest,
    ::testing::Values(
        ModifiedReturn{.name = "Shift",
                       .fieldProps = kSubmitting,
                       .events = {kShiftReturn},
                       .painted = {.text = "abc\n", .caret = 4},
                       .keyPresses = kEnterPress},
        ModifiedReturn{.name = "Alt",
                       .fieldProps = kSubmitting,
                       .events = {{.kind = InputEventKind::KeyPress, .key = "Enter", .modifiers = {.alt = true}}},
                       .painted = {.text = "abc\n", .caret = 4},
                       .keyPresses = kEnterPress},
        ModifiedReturn{.name = "Meta",
                       .fieldProps = kSubmitting,
                       .events = {{.kind = InputEventKind::KeyPress, .key = "Enter", .modifiers = {.meta = true}}},
                       .painted = {.text = "abc\n", .caret = 4},
                       .keyPresses = kEnterPress},
        ModifiedReturn{
            .name = "ReplacesTheSelection",
            .fieldProps = kSubmitting,
            .events = {{.kind = InputEventKind::KeyPress, .key = "a", .modifiers = {.control = true}}, kShiftReturn},
            .painted = {.text = "\n", .caret = 1},
            .keyPresses = kEnterPress},
        ModifiedReturn{.name = "StopsAtMaximumLength",
                       .fieldProps = "{ multiline: true, height: 96, submitBehavior: 'submit', maxLength: 3 }",
                       .events = {kShiftReturn},
                       .painted = {.text = "abc", .caret = 3},
                       .keyPresses = kEnterPress},
        ModifiedReturn{.name = "KeepsAFieldThatBlursOnSubmit",
                       .fieldProps = "{ multiline: true, height: 96, submitBehavior: 'blurAndSubmit' }",
                       .events = {kShiftReturn},
                       .painted = {.text = "abc\n", .caret = 4},
                       .keyPresses = kEnterPress},
        ModifiedReturn{.name = "LeavesAReadOnlyField",
                       .fieldProps = "{ multiline: true, height: 96, submitBehavior: 'submit', editable: false }",
                       .events = {kShiftReturn},
                       .painted = {.text = "abc", .caret = 3},
                       .keyPresses = ""},
        ModifiedReturn{
            .name = "LeavesAComposingRun",
            .fieldProps = kSubmitting,
            .events =
                {{.kind = InputEventKind::ImePreedit, .text = "ni", .preeditCursorBegin = 2, .preeditCursorEnd = 2},
                 kShiftReturn},
            .painted = {.text = "abcni", .caret = 5},
            .keyPresses = ""},
        ModifiedReturn{.name = "LeavesASingleLine",
                       .fieldProps = "{ height: 48, submitBehavior: 'submit' }",
                       .events = {kShiftReturn},
                       .painted = {.text = "abc", .caret = 3},
                       .keyPresses = kEnterPress,
                       .fieldEvents = "submit:abc/end:abc/"},
        ModifiedReturn{.name = "LeavesAKeyTheAppClaims",
                       .fieldProps = "{ multiline: true, height: 96, submitBehavior: 'submit', "
                                     "keyDownEvents: [{ code: 'Enter', shiftKey: true }] }",
                       .events = {kShiftReturn},
                       .painted = {.text = "abc", .caret = 3},
                       .keyPresses = ""}),
    [](const ::testing::TestParamInfo<ModifiedReturn>& info) { return info.param.name; });

// #1007: the focused node's claim comes before its editor.
TEST_F(TypingTest, AKeyTheFieldClaimsPutsNoTextIntoTheScene) {
    mount(kAccept, "{ height: 48, keyDownEvents: [{ code: 'KeyD' }] }");

    frame({InputEvent{.kind = InputEventKind::KeyPress, .key = "d", .code = "KeyD", .text = "d"}});
    EXPECT_EQ(painted(), (PaintedField{.text = "abc", .caret = 3}));

    frame({InputEvent{.kind = InputEventKind::KeyPress, .key = "e", .code = "KeyE", .text = "e"}});
    EXPECT_EQ(painted(), (PaintedField{.text = "abce", .caret = 4}));
}

TEST_F(TypingTest, APasswordIsNeverPaintedInPlainText) {
    mount(kAccept, "{ height: 48, secureTextEntry: true }");
    std::promise<void> release = blockJavaScript();

    press("d", "d");
    EXPECT_EQ(painted(), (PaintedField{.text = "••••", .caret = 4}));

    release.set_value();
    settle();
    EXPECT_EQ(painted(), (PaintedField{.text = "••••", .caret = 4}));
}

// The text style of the typed frame is the one the commit brings, and the window onto a one-line field follows the
// caret in that frame already.
TEST_F(TypingTest, ALongLineIsScrolledToItsCaretBeforeTheCommitAndStaysThere) {
    mount(kAccept, "{ height: 48, fontSize: 30 }");
    std::promise<void> release = blockJavaScript();

    insert(std::string(40, 'w'));
    const ScenePrimitive typed = paintedPrimitive();

    release.set_value();
    settle();
    const ScenePrimitive committed = paintedPrimitive();

    EXPECT_TRUE(typed.text.value().attributedString->isContentEqual(*committed.text.value().attributedString));
    EXPECT_EQ(typed.editor.value().state.scrollOffsetX, committed.editor.value().state.scrollOffsetX);
    // The sanitizer presets build without Skia, and there a text has no size.
#ifdef RNL_ENABLE_IMAGES
    EXPECT_GT(typed.editor.value().state.scrollOffsetX, 0.0F);
#endif
}

// The field grows only with the commit. Until then the caret's line is scrolled into the old height.
TEST_F(TypingTest, AWrappedLineIsVisibleAtTheOldHeightAndTheCommitGrowsTheField) {
    mount(kAccept, "{ multiline: true, minHeight: 20 }");
    const ScenePrimitive before = paintedPrimitive();
    std::promise<void> release = blockJavaScript();

    insert("\nw");
    const ScenePrimitive typed = paintedPrimitive();
    EXPECT_EQ(typed.text.value().attributedString->getString(), "abc\nw");
    EXPECT_EQ(typed.frame.size, before.frame.size);

    release.set_value();
    settle();
    const ScenePrimitive committed = paintedPrimitive();
    EXPECT_EQ(committed.editor.value().state.scrollOffsetY, 0.0F);
#ifdef RNL_ENABLE_IMAGES
    EXPECT_GT(typed.editor.value().state.scrollOffsetY, 0.0F);
    EXPECT_GT(committed.frame.size.height, typed.frame.size.height);
#endif
}

TEST_F(TypingTest, NoLetterIsLostWhileJavaScriptCommitsWithoutPause) {
    constexpr int kLetters = 60;

    mount("(text) => text.toUpperCase()");
    std::atomic<bool> isTyping{true};
    std::promise<void> finished;

    reactHost_.reactInstance().getUnbufferedRuntimeExecutor()([&](facebook::jsi::Runtime& runtime) {
        while (isTyping) {
            runtime.global().getPropertyAsFunction(runtime, "renderRow").call(runtime);
        }

        finished.set_value();
    });

    std::string expected = "abc";

    for (int letter = 0; letter < kLetters; ++letter) {
        press("z", "z");
        expected += "z";
        EXPECT_EQ(painted(), (PaintedField{.text = expected, .caret = expected.size()}));
    }

    isTyping = false;
    finished.get_future().wait();
    settle();
    EXPECT_EQ(painted(), (PaintedField{.text = "ABC" + std::string(kLetters, 'Z'), .caret = expected.size()}));
}

} // namespace
} // namespace react_native_linux
