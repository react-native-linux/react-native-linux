#include "FabricHost.h"
#include "InputPipeline.h"
#include "OnJavaScriptThread.h"
#include "ReactHost.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cxxreact/JSBigString.h>
#include <future>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <utility>

namespace react_native_linux {
namespace {

constexpr facebook::react::Size kSurfaceSize{.width = 480, .height = 300};
constexpr double kFrameMilliseconds = 16.0;

// Holds the JavaScript thread in one task from construction until `release`.
class BlockedJavaScript final {
public:
    explicit BlockedJavaScript(ReactHost& reactHost) {
        std::promise<void> started;

        reactHost.reactInstance().getBufferedRuntimeExecutor()(
            [&started, released = released_.get_future().share()](facebook::jsi::Runtime& /*runtime*/) {
                started.set_value();
                released.wait();
            });
        started.get_future().wait();
    }

    void release() { released_.set_value(); }

private:
    std::promise<void> released_;
};

class ScrollWhileBlockedTest : public ::testing::Test {
protected:
    ~ScrollWhileBlockedTest() override {
        fabricHost_->stopSurface();
        reactHost_.drainJavaScriptThread();
        fabricHost_.reset();
    }

    ScrollWhileBlockedTest() = default;
    ScrollWhileBlockedTest(const ScrollWhileBlockedTest&) = delete;
    ScrollWhileBlockedTest(ScrollWhileBlockedTest&&) = delete;
    ScrollWhileBlockedTest& operator=(const ScrollWhileBlockedTest&) = delete;
    ScrollWhileBlockedTest& operator=(ScrollWhileBlockedTest&&) = delete;

    // The order `WindowSession` runs a frame in.
    void frame(const std::vector<InputEvent>& events = {}) {
        fabricHost_->dispatchInput(events);
        fabricHost_->advanceScroll(kFrameMilliseconds);
        fabricHost_->induceEventBeat();
        fabricHost_->tickAnimations(std::chrono::steady_clock::now());
    }

    void load(std::unique_ptr<const facebook::react::JSBigString> script) {
        reactHost_.loadScript(std::move(script), "ScrollWhileBlockedTest.js");
        settle();
    }

    void settle() {
        for (int count = 0; count < 3; count++) {
            reactHost_.drainJavaScriptThread();
            frame();
        }
    }

    static InputEvent drag(double amount) {
        return InputEvent{.kind = InputEventKind::PointerScrollContinuous,
                          .surfacePoint = facebook::react::Point{.x = 160, .y = 100},
                          .scrollAxis = ScrollAxisKind::Vertical,
                          .scrollAmount = amount};
    }

    ScenePrimitive painted(facebook::react::Tag tag, bool isScrollIndicator = false) const {
        const SceneSnapshot scene = fabricHost_->snapshotScene();
        const auto primitive =
            std::find_if(scene.begin(), scene.end(), [tag, isScrollIndicator](const ScenePrimitive& candidate) {
                return candidate.tag == tag && candidate.isScrollIndicator == isScrollIndicator;
            });

        EXPECT_NE(primitive, scene.end()) << tag;

        return primitive == scene.end() ? ScenePrimitive{} : *primitive;
    }

    ReactHost reactHost_;
    std::unique_ptr<FabricHost> fabricHost_{std::make_unique<FabricHost>(reactHost_, kSurfaceSize)};
};

// #1029: the content, its scroll indicator and a view a native-driven `Animated.event` moves.
TEST_F(ScrollWhileBlockedTest, TheContentTheIndicatorAndANativeDrivenViewUseOneOffsetInOneFrame) {
    constexpr facebook::react::Tag kScrollViewTag = 3;
    constexpr facebook::react::Tag kAnimatedBoxTag = 4;
    constexpr facebook::react::Tag kContentTag = 5;

    load(facebook::react::JSBigFileString::fromPath(RNL_CORE_PACKAGE_DIR "/test-bundles/animated-scroll.js"));

    const float restingContent = painted(kContentTag).frame.origin.y;
    BlockedJavaScript block(reactHost_);

    for (const float offset : {30.0F, 60.0F, 90.0F}) {
        frame({drag(30)});

        EXPECT_FLOAT_EQ(painted(kContentTag).frame.origin.y, restingContent - offset);
        EXPECT_FLOAT_EQ(painted(kAnimatedBoxTag).matrix.translateY, offset);
    }

    const facebook::react::Rect blockedIndicator = painted(kScrollViewTag, true).frame;

    block.release();
    settle();

    EXPECT_FLOAT_EQ(painted(kContentTag).frame.origin.y, restingContent - 90.0F);
    EXPECT_FLOAT_EQ(painted(kAnimatedBoxTag).matrix.translateY, 90.0F);
    EXPECT_EQ(painted(kScrollViewTag, true).frame, blockedIndicator);
    EXPECT_FALSE(reactHost_.hasReportedFatalError());
}

// #711: nothing commits and nothing signals here, so only `hasPendingWork` keeps the frame loop from falling asleep,
// also in the tail of a glide, where the content stands on one device pixel for many frames.
TEST_F(ScrollWhileBlockedTest, AScrollKeepsTheFrameLoopAwakeUntilItEnds) {
    constexpr facebook::react::Tag kContentTag = 2;
    constexpr int kFrameLimit = 1000;

    load(std::make_unique<facebook::react::JSBigStdString>(R"JAVASCRIPT(
const fabric = globalThis.nativeFabricUIManager;
globalThis.handles = [
  ['View', { height: 3000, backgroundColor: 0xff3366cc | 0 }],
  ['ScrollView', { width: 300, height: 200 }],
].map(([componentName, props], index) => {
  const handle = { stateNode: {} };
  handle.stateNode.node = fabric.createNode(2 + index, componentName, 1, props, handle);
  return handle;
});
const [content, scrollView] = globalThis.handles.map(({ stateNode }) => stateNode.node);
fabric.appendChild(scrollView, content);
const root = fabric.createChildSet();
fabric.appendChildToSet(root, scrollView);
fabric.completeRoot(1, root);
)JAVASCRIPT"));

    BlockedJavaScript block(reactHost_);
    int framesWithoutAPicture = 0;
    const auto scrollUntilIdle = [&](const std::vector<InputEvent>& events) {
        const float start = painted(kContentTag).frame.origin.y;

        frame(events);

        for (int count = 0; count < kFrameLimit; count++) {
            fabricHost_->takeFrame();

            if (!fabricHost_->hasPendingWork()) {
                break;
            }

            const float before = painted(kContentTag).frame.origin.y;

            frame();
            framesWithoutAPicture += painted(kContentTag).frame.origin.y == before ? 1 : 0;
        }

        EXPECT_FALSE(fabricHost_->hasPendingWork());

        return start - painted(kContentTag).frame.origin.y;
    };

    InputEvent notch = drag(1);
    notch.kind = InputEventKind::PointerScrollDiscrete;

    EXPECT_FLOAT_EQ(scrollUntilIdle({notch}), 40.0F);

    framesWithoutAPicture = 0;

    EXPECT_GT(scrollUntilIdle({drag(3), InputEvent{.kind = InputEventKind::PointerScrollStop}}), 100.0F);
    EXPECT_GT(framesWithoutAPicture, 10);

    block.release();
    settle();
    EXPECT_FALSE(reactHost_.hasReportedFatalError());
}

#ifdef RNL_ENABLE_IMAGES
class CursorRectangleSink final : public TextInputFocusSink {
public:
    void focusField(int32_t /*fieldIdentifier*/, TextInputContentPurpose /*contentPurpose*/) override {}

    void blurField() override {}

    void setSurroundingText(std::string /*text*/, int32_t /*cursor*/, int32_t /*anchor*/) override {}

    void setCursorRectangle(int32_t /*x*/, int32_t y, int32_t /*width*/, int32_t /*height*/) override { top = y; }

    void flushTextInput() override {}

    int32_t top{0};
};

TEST_F(ScrollWhileBlockedTest, TheInputMethodIsToldWhereTheFocusedFieldIsPainted) {
    CursorRectangleSink sink;

    fabricHost_->setTextInputFocusSink(&sink);
    load(std::make_unique<facebook::react::JSBigStdString>(R"JAVASCRIPT(
const fabric = globalThis.nativeFabricUIManager;
globalThis.handles = [
  ['View', { height: 100 }],
  ['TextInput', { accessible: true, height: 48, text: 'abc' }],
  ['View', { height: 600 }],
  ['ScrollView', { width: 300, height: 200 }],
].map(([componentName, props], index) => {
  const handle = { stateNode: {} };
  handle.stateNode.node = fabric.createNode(2 + index, componentName, 1, props, handle);
  return handle;
});
const [spacer, field, filler, scrollView] = globalThis.handles.map(({ stateNode }) => stateNode.node);
[spacer, field, filler].forEach((child) => fabric.appendChild(scrollView, child));
const root = fabric.createChildSet();
fabric.appendChildToSet(root, scrollView);
fabric.completeRoot(1, root);
)JAVASCRIPT"));
    fabricHost_->injectFocusCommand(3);
    settle();

    const int32_t restingTop = sink.top;

    ASSERT_GT(restingTop, 90);

    BlockedJavaScript block(reactHost_);

    frame({drag(30)});
    frame();

    EXPECT_EQ(sink.top, restingTop - 30);

    block.release();
    settle();
    fabricHost_->setTextInputFocusSink(nullptr);
    EXPECT_FALSE(reactHost_.hasReportedFatalError());
}
#endif

} // namespace
} // namespace react_native_linux
