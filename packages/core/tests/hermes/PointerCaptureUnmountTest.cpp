#include "FabricHost.h"
#include "InputPipeline.h"
#include "OnJavaScriptThread.h"
#include "ReactHost.h"

#include <chrono>
#include <cxxreact/JSBigString.h>
#include <gtest/gtest.h>
#include <jsi/instrumentation.h>
#include <memory>
#include <string>
#include <vector>

namespace react_native_linux {
namespace {

constexpr facebook::react::Size kSurfaceSize{.width = 400, .height = 300};
constexpr double kFrameMilliseconds = 16.0;
constexpr int kPrimaryButton = 0;
constexpr std::chrono::milliseconds kQuiescenceBudget{5000};
constexpr facebook::react::Point kOnGrip{.x = 100, .y = 100};
constexpr facebook::react::Point kStillOnGrip{.x = 101, .y = 100};
constexpr facebook::react::Point kOffGrip{.x = 20, .y = 20};

// A panel holding a grip that captures the pointer it is pressed with. `removeGrip` unmounts the grip while
// JavaScript still holds its node, as a component's ref does; `rerenderGrip` replaces its node.
constexpr char kCapture[] = R"JAVASCRIPT(
const fabric = globalThis.nativeFabricUIManager;
const turboModuleProxy = globalThis.__turboModuleProxy;
const dom = typeof turboModuleProxy === 'function'
  ? turboModuleProxy('NativeDOMCxx') : globalThis.nativeModuleProxy.NativeDOMCxx;
const listeners = {
  onPointerDown: true, onPointerMove: true, onPointerUp: true, onClick: true,
  onGotPointerCapture: true, onLostPointerCapture: true,
};
const view = (tag, name, style) => {
  const handle = { name, stateNode: { node: null } };
  handle.stateNode.node = fabric.createNode(tag, 'View', 1, { position: 'absolute', ...style, ...listeners }, handle);
  return handle;
};
const grip = view(4, 'grip', { left: 50, top: 50, width: 100, height: 100 });
const panel = view(2, 'panel', { left: 0, top: 0, width: 200, height: 200 });
const commit = () => {
  const children = fabric.createChildSet();
  fabric.appendChildToSet(children, panel.stateNode.node);
  fabric.completeRoot(1, children);
};
fabric.appendChild(panel.stateNode.node, grip.stateNode.node);
commit();

globalThis.events = '';
fabric.registerEventHandler((handle, type, payload) => {
  if (!type.startsWith('topTouch')) {
    globalThis.events += type.slice(3) + ':' + handle.name + ' ';
  }
  if (type === 'topPointerDown' && handle === grip) {
    dom.setPointerCapture(grip.stateNode.node, payload.pointerId);
  }
});
globalThis.rerenderGrip = () => {
  grip.stateNode.node = fabric.cloneNodeWithNewProps(grip.stateNode.node, { opacity: 0.5 });
  panel.stateNode.node = fabric.cloneNodeWithNewChildren(panel.stateNode.node);
  fabric.appendChild(panel.stateNode.node, grip.stateNode.node);
  commit();
};
globalThis.removeGrip = () => {
  panel.stateNode.node = fabric.cloneNodeWithNewChildren(panel.stateNode.node);
  commit();
};
)JAVASCRIPT";

struct PointerKinds {
    InputEventKind press;
    InputEventKind move;
    InputEventKind release;
    int32_t touchId;
};

class PointerCaptureUnmountTest : public ::testing::TestWithParam<PointerKinds> {
protected:
    void SetUp() override {
        reactHost_.loadScript(std::make_unique<facebook::react::JSBigStdString>(kCapture),
                              "PointerCaptureUnmountTest.js");
        ASSERT_TRUE(reactHost_.runUntilQuiescent(kQuiescenceBudget));
        ASSERT_FALSE(reactHost_.hasReportedFatalError());
    }

    void TearDown() override {
        fabricHost_->stopSurface();
        reactHost_.drainJavaScriptThread();
        fabricHost_.reset();
        EXPECT_FALSE(reactHost_.hasReportedFatalError());
    }

    std::string send(InputEventKind kind, facebook::react::Point point = kOnGrip) {
        fabricHost_->dispatchInput(
            {InputEvent{.kind = kind, .surfacePoint = point, .touchId = GetParam().touchId, .button = kPrimaryButton}});
        fabricHost_->advanceScroll(kFrameMilliseconds);
        fabricHost_->induceEventBeat();
        EXPECT_TRUE(reactHost_.runUntilQuiescent(kQuiescenceBudget));

        return onJavaScriptThread<std::string>(reactHost_, [](facebook::jsi::Runtime& runtime) {
            const std::string events = runtime.global().getProperty(runtime, "events").getString(runtime).utf8(runtime);
            runtime.global().setProperty(runtime, "events", "");

            return events;
        });
    }

    void run(const char* function) {
        onJavaScriptThread<bool>(reactHost_, [function](facebook::jsi::Runtime& runtime) {
            runtime.global().getPropertyAsFunction(runtime, function).call(runtime);
            runtime.instrumentation().collectGarbage(function);

            return true;
        });
        EXPECT_TRUE(reactHost_.runUntilQuiescent(kQuiescenceBudget));
    }

    ReactHost reactHost_;
    std::unique_ptr<FabricHost> fabricHost_{std::make_unique<FabricHost>(reactHost_, kSurfaceSize)};
};

TEST_P(PointerCaptureUnmountTest, UnmountingTheCapturingViewLetsThePointerGo) {
    const auto [press, move, release, touchId] = GetParam();

    send(press);
    const std::string captured = send(move, kStillOnGrip);
    ASSERT_NE(captured.find("GotPointerCapture:grip"), std::string::npos) << captured;
    run("removeGrip");

    const std::string afterRemoval = send(move) + send(release);
    EXPECT_EQ(afterRemoval.find("grip"), std::string::npos) << afterRemoval;

    const std::string nextPress = send(press) + send(release);
    EXPECT_NE(nextPress.find("PointerDown:panel"), std::string::npos) << nextPress;
    EXPECT_NE(nextPress.find("PointerUp:panel"), std::string::npos) << nextPress;
}

TEST_P(PointerCaptureUnmountTest, ARerenderOfTheCapturingViewKeepsTheCapture) {
    const auto [press, move, release, touchId] = GetParam();

    send(press);
    send(move, kStillOnGrip);
    run("rerenderGrip");
    send(move, kOffGrip);
    run("rerenderGrip");

    const std::string afterRerenders = send(move, kOffGrip);
    EXPECT_NE(afterRerenders.find("PointerMove:grip"), std::string::npos) << afterRerenders;
    send(release, kOffGrip);

    const std::string nextPress = send(press, kOffGrip);
    EXPECT_NE(nextPress.find("PointerDown:panel"), std::string::npos) << nextPress;
    send(release, kOffGrip);
}

TEST_P(PointerCaptureUnmountTest, StoppingTheSurfaceDuringACaptureShutsDownCleanly) {
    const auto [press, move, release, touchId] = GetParam();

    send(press);
    ASSERT_NE(send(move, kStillOnGrip).find("GotPointerCapture:grip"), std::string::npos);
}

INSTANTIATE_TEST_SUITE_P(MouseAndTouch, PointerCaptureUnmountTest,
                         ::testing::Values(PointerKinds{.press = InputEventKind::PointerButtonPress,
                                                        .move = InputEventKind::PointerMotion,
                                                        .release = InputEventKind::PointerButtonRelease,
                                                        .touchId = 0},
                                           PointerKinds{.press = InputEventKind::TouchDown,
                                                        .move = InputEventKind::TouchMove,
                                                        .release = InputEventKind::TouchUp,
                                                        .touchId = 1}),
                         [](const ::testing::TestParamInfo<PointerKinds>& info) {
                             return info.index == 0 ? "Mouse" : "Touch";
                         });

} // namespace
} // namespace react_native_linux
