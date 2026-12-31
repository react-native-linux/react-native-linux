#include "../FrameWakeTestSupport.h"
#include "FabricHost.h"
#include "InputPipeline.h"
#include "OnJavaScriptThread.h"
#include "ReactHost.h"

#include <chrono>
#include <cxxreact/JSBigString.h>
#include <gtest/gtest.h>
#include <memory>

namespace react_native_linux {
namespace {

constexpr facebook::react::Size kSurfaceSize{.width = 400, .height = 300};
constexpr std::chrono::milliseconds kQuiescenceBudget{5000};
constexpr char kField[] = R"JAVASCRIPT(
const fabric = globalThis.nativeFabricUIManager;
const handle = { stateNode: { node: null } };
globalThis.mountField = () => {
  handle.stateNode.node = fabric.createNode(2, 'TextInput', 1, { accessible: true, width: 240, height: 48 }, handle);
  const children = fabric.createChildSet();
  fabric.appendChildToSet(children, handle.stateNode.node);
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

} // namespace
} // namespace react_native_linux
