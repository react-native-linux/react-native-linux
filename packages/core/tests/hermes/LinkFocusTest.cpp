#include "FabricHost.h"
#include "OnJavaScriptThread.h"
#include "TextGeometry.h"

#include <algorithm>
#include <cxxreact/JSBigString.h>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <vector>

namespace react_native_linux {
namespace {

using facebook::react::Rect;

// `commit(width, hasDocs)` renders one paragraph with four links: `docs`, which holds a bold part and wraps at 200
// points, `off`, which is disabled, `button`, and `hidden`, inside a paragraph that is not displayed. Tags are fixed,
// so a second commit updates the same nodes.
constexpr char kLinkFixture[] = R"JAVASCRIPT(
const fabric = globalThis.nativeFabricUIManager;
const instances = {};
const nodes = {};
globalThis.events = [];
fabric.registerEventHandler((instance, type) => {
  if (type === 'topClick') {
    globalThis.events.push(instance.name);
  }
});
const node = (tag, name, componentName, props, children = []) => {
  if (nodes[tag] === undefined) {
    instances[tag] = { name };
    nodes[tag] = fabric.createNode(tag, componentName, 1, props, instances[tag]);
  } else {
    nodes[tag] = fabric.cloneNodeWithNewChildrenAndProps(nodes[tag], props);
  }
  children.forEach((child) => fabric.appendChild(nodes[tag], child));
  return nodes[tag];
};
const text = (tag, string) => node(tag, 'raw', 'RawText', { text: string });
const link = { isPressable: true, accessibilityRole: 'link' };
globalThis.commit = (width, hasDocs) => {
  const children = fabric.createChildSet();
  fabric.appendChildToSet(children, node(10, 'paragraph', 'Paragraph', { fontSize: 20, width }, [
    text(11, 'Go '),
    ...(hasDocs ? [node(12, 'docs', 'RCTVirtualText', link, [
      text(13, 'to the '),
      node(14, 'bold', 'RCTVirtualText', { fontWeight: 'bold' }, [text(15, 'documentation')]),
      text(16, ' of the project'),
    ])] : []),
    node(17, 'off', 'RCTVirtualText', { ...link, isPressable: false }, [text(18, ' or ')]),
    node(19, 'button', 'RCTVirtualText', { isPressable: true, role: 'button' }, [text(20, 'search')]),
  ]));
  fabric.appendChildToSet(children, node(30, 'none', 'Paragraph', { display: 'none' }, [
    node(31, 'hidden', 'RCTVirtualText', link, [text(32, 'hidden')]),
  ]));
  fabric.completeRoot(1, children);
};
commit(200, true);
)JAVASCRIPT";

class LinkFocusTest : public ::testing::Test {
protected:
    void SetUp() override { run(kLinkFixture); }

    void TearDown() override {
        fabricHost_->stopSurface();
        reactHost_.drainJavaScriptThread();
        fabricHost_.reset();

        EXPECT_FALSE(reactHost_.hasReportedFatalError());
    }

    /** Runs the script and then one frame without input, which mounts what it committed. */
    void run(const std::string& script) {
        reactHost_.loadScript(std::make_unique<facebook::react::JSBigStdString>(script), "LinkFocusTest.js");
        reactHost_.drainJavaScriptThread();
        fabricHost_->dispatchInput({});
    }

    /** Presses the key and returns who was clicked by it. */
    std::string press(const std::string& key) {
        fabricHost_->dispatchInput({InputEvent{.kind = InputEventKind::KeyPress, .key = key},
                                    InputEvent{.kind = InputEventKind::KeyRelease, .key = key}});
        fabricHost_->induceEventBeat();
        reactHost_.drainJavaScriptThread();

        return onJavaScriptThread<std::string>(reactHost_, [](facebook::jsi::Runtime& runtime) {
            const facebook::jsi::Object events = runtime.global().getPropertyAsObject(runtime, "events");
            const std::string joined = events.getPropertyAsFunction(runtime, "join")
                                           .callWithThis(runtime, events, ",")
                                           .getString(runtime)
                                           .utf8(runtime);

            events.setProperty(runtime, "length", 0);

            return joined;
        });
    }

    /** The lines the ring is drawn around, or none when no link has it. */
    std::vector<Rect> ringLines() const {
        const SceneSnapshot scene = fabricHost_->snapshotScene();
        const auto focused = std::ranges::find_if(scene, [](const ScenePrimitive& primitive) {
            return primitive.focusRing && primitive.text.has_value() && !primitive.focusedTextTags.empty();
        });

        return focused == scene.end() ? std::vector<Rect>{}
                                      : textLineRects(focused->text.value(), focused->focusedTextTags);
    }

private:
    ReactHost reactHost_;
    std::unique_ptr<FabricHost> fabricHost_ =
        std::make_unique<FabricHost>(reactHost_, facebook::react::Size{.width = 800, .height = 300});
};

TEST_F(LinkFocusTest, TabReachesEveryLinkThatCanBePressedAndTheRoleDecidesTheKey) {
    EXPECT_EQ(press("Tab"), "");
    EXPECT_EQ(press(" "), "");
    EXPECT_EQ(press("Enter"), "docs");
    EXPECT_EQ(press("Tab"), "");
    EXPECT_EQ(press(" "), "button");
    EXPECT_EQ(press("Enter"), "button");
    press("Tab");
    EXPECT_EQ(press("Enter"), "docs");
}

TEST_F(LinkFocusTest, AWrappedLinkIsOneStopWithOneRingPerLineAndFollowsAReflow) {
    press("Tab");

    const std::vector<Rect> wrapped = ringLines();

    ASSERT_EQ(wrapped.size(), 3U);
    EXPECT_GT(wrapped[0].origin.x, 0);
    EXPECT_EQ(wrapped[1].origin.x, 0);
    EXPECT_GT(wrapped[1].origin.y, wrapped[0].origin.y);

    run("commit(800, true)");

    const std::vector<Rect> reflowed = ringLines();

    ASSERT_EQ(reflowed.size(), 1U);
    EXPECT_GT(reflowed[0].size.width, 200);
    EXPECT_EQ(press("Enter"), "docs");
}

TEST_F(LinkFocusTest, ALinkThatIsRemovedLosesFocusAndItsRing) {
    press("Tab");
    run("commit(200, false)");

    EXPECT_EQ(press("Enter"), "");
    EXPECT_TRUE(ringLines().empty());
}

} // namespace
} // namespace react_native_linux
