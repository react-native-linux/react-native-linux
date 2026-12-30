#include "FabricHost.h"
#include "InputPipeline.h"
#include "OnJavaScriptThread.h"
#include "ReactHost.h"

#include <cstdint>
#include <cxxreact/JSBigString.h>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <string>
#include <utility>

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

} // namespace
} // namespace react_native_linux
