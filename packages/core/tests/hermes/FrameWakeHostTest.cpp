#include "../FrameWakeTestSupport.h"
#include "FabricHost.h"
#include "InputPipeline.h"
#include "OnJavaScriptThread.h"
#include "ReactHost.h"

#include <algorithm>
#include <chrono>
#include <cxxreact/JSBigString.h>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace react_native_linux {
namespace {

constexpr facebook::react::Size kSurfaceSize{.width = 400, .height = 300};
constexpr std::chrono::milliseconds kQuiescenceBudget{5000};
constexpr double kFrameMilliseconds = 16.0;
constexpr double kBlinkMilliseconds = 600.0;
constexpr double kSleepMilliseconds = 800.0;
constexpr char kField[] = R"JAVASCRIPT(
const fabric = globalThis.nativeFabricUIManager;
const handle = { stateNode: { node: null } };
globalThis.mountField = () => {
  handle.stateNode.node = fabric.createNode(2, 'TextInput', 1, { accessible: true, width: 240, height: 48 }, handle);
  const children = fabric.createChildSet();
  fabric.appendChildToSet(children, handle.stateNode.node);
  fabric.appendChildToSet(children, fabric.createNode(4, 'View', 1, { accessible: true, width: 240, height: 48 }, {}));
  fabric.completeRoot(1, children);
};
)JAVASCRIPT";

// #711: the two producers only a real host connects, the mount of a commit and the queue of Fabric events.
TEST(FrameWakeHostTest, AMountAndAnEventEachWakeTheFrameLoop) {
    ReactHost reactHost;
    auto fabricHost = std::make_unique<FabricHost>(reactHost, kSurfaceSize);
    reactHost.loadScript(std::make_unique<facebook::react::JSBigStdString>(kField), "FrameWakeHostTest.js");
    ASSERT_TRUE(reactHost.runUntilQuiescent(kQuiescenceBudget));
    takeFrameWake();

    onJavaScriptThread<bool>(reactHost, [](facebook::jsi::Runtime& runtime) {
        runtime.global().getPropertyAsFunction(runtime, "mountField").call(runtime);

        return true;
    });
    ASSERT_TRUE(reactHost.runUntilQuiescent(kQuiescenceBudget));
    EXPECT_TRUE(takeFrameWake());
    EXPECT_FALSE(takeFrameWake());

    fabricHost->dispatchInput({InputEvent{.kind = InputEventKind::KeyPress, .key = "Tab"}});
    EXPECT_TRUE(takeFrameWake());

    fabricHost->stopSurface();
    reactHost.drainJavaScriptThread();
    fabricHost.reset();
    EXPECT_FALSE(reactHost.hasReportedFatalError());
}

// #711: with nothing else going on, a focused field is due for a frame when its caret blinks and at no other time.
TEST(FrameWakeHostTest, OnlyACaretInAFocusedFieldBoundsTheSleep) {
    ReactHost reactHost;
    auto fabricHost = std::make_unique<FabricHost>(reactHost, kSurfaceSize);
    reactHost.loadScript(std::make_unique<facebook::react::JSBigStdString>(std::string(kField) + "mountField();"),
                         "FrameWakeHostTest.js");
    ASSERT_TRUE(reactHost.runUntilQuiescent(kQuiescenceBudget));
    const auto frame = [&fabricHost](const std::vector<InputEvent>& events) {
        fabricHost->dispatchInput(events);
        fabricHost->advanceScroll(kFrameMilliseconds);
    };
    const InputEvent tab{.kind = InputEventKind::KeyPress, .key = "Tab"};

    frame({});
    EXPECT_FALSE(fabricHost->millisecondsUntilCaretBlink().has_value());

    frame({tab});
    ASSERT_TRUE(fabricHost->millisecondsUntilCaretBlink().has_value());

    for (int blink = 0; blink < 3; blink++) {
        const double untilBlink = fabricHost->millisecondsUntilCaretBlink().value();

        fabricHost->takeFrame();
        EXPECT_FALSE(fabricHost->advanceCaretBlink(untilBlink - 1, true));
        frame({});
        EXPECT_FALSE(fabricHost->hasPendingWork());

        EXPECT_TRUE(fabricHost->advanceCaretBlink(1, true));
        frame({});
        EXPECT_TRUE(fabricHost->hasPendingWork());
    }

    const auto isCaretVisible = [&fabricHost] {
        return std::ranges::any_of(fabricHost->snapshotScene(), [](const ScenePrimitive& primitive) {
            return primitive.editor.has_value() && primitive.editor->state.isCaretVisible;
        });
    };

    for (const bool isActive : {false, true}) {
        // The sleep that the change ended was longer than a blink.
        fabricHost->advanceCaretBlink(kSleepMilliseconds, isActive);
        frame({});
        EXPECT_EQ(isCaretVisible(), isActive);
        EXPECT_EQ(fabricHost->millisecondsUntilCaretBlink(),
                  isActive ? std::optional<double>(kBlinkMilliseconds) : std::nullopt);
    }

    frame({tab});
    EXPECT_FALSE(fabricHost->millisecondsUntilCaretBlink().has_value());

    fabricHost->stopSurface();
    reactHost.drainJavaScriptThread();
    fabricHost.reset();
    EXPECT_FALSE(reactHost.hasReportedFatalError());
}

} // namespace
} // namespace react_native_linux
