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
// so a second commit updates the same nodes. `commitClaim()` puts a link in a view that claims
// Enter. `commitField()` renders a field below the fold with a link inside its text.
constexpr char kLinkFixture[] = R"JAVASCRIPT(
const fabric = globalThis.nativeFabricUIManager;
const instances = {};
const nodes = {};
globalThis.events = [];
fabric.registerEventHandler((instance, type, payload) => {
  if (instance === null) {
    return;
  }
  if (type === 'topClick') {
    globalThis.events.push(instance.name);
  } else if (type === 'topFocus' || type === 'topBlur') {
    globalThis.events.push(`${type} ${instance.name}`);
  } else if (type === 'topScroll') {
    globalThis.events.push(`scroll ${payload.contentOffset.y}`);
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
globalThis.commit = (width, hasDocs, hasNewPart = false) => {
  const children = fabric.createChildSet();
  fabric.appendChildToSet(children, node(10, 'paragraph', 'Paragraph', { fontSize: 20, width }, [
    text(11, 'Go '),
    ...(hasDocs ? [node(12, 'docs', 'RCTVirtualText', link, [
      text(13, 'to the '),
      node(14, 'bold', 'RCTVirtualText', { fontWeight: 'bold' }, [text(15, 'documentation')]),
      text(16, ' of the project'),
      ...(hasNewPart ? [node(21, 'new', 'RCTVirtualText', { fontStyle: 'italic' }, [text(22, ' and more')])] : []),
    ])] : []),
    node(17, 'off', 'RCTVirtualText', { ...link, isPressable: false }, [text(18, ' or ')]),
    node(19, 'button', 'RCTVirtualText', { isPressable: true, role: 'button' }, [text(20, 'search')]),
  ]));
  fabric.appendChildToSet(children, node(30, 'none', 'Paragraph', { display: 'none' }, [
    node(31, 'hidden', 'RCTVirtualText', link, [text(32, 'hidden')]),
  ]));
  fabric.completeRoot(1, children);
};
globalThis.commitClaim = () => {
  const children = fabric.createChildSet();
  fabric.appendChildToSet(children, node(50, 'claim', 'View', { keyDownEvents: [{ code: 'Enter' }] }, [
    node(51, 'claimed', 'Paragraph', { fontSize: 20 }, [
      node(52, 'inside', 'RCTVirtualText', { isPressable: true }, [text(53, 'inside')]),
    ]),
  ]));
  fabric.completeRoot(1, children);
};
globalThis.commitField = () => {
  const children = fabric.createChildSet();
  fabric.appendChildToSet(children, node(40, 'list', 'ScrollView', { height: 100, width: 200, onScroll: true }, [
    node(41, 'filler', 'View', { height: 400 }),
    node(42, 'field', 'TextInput', { accessible: true, fontSize: 20, height: 40 }, [
      node(43, 'inner', 'RCTVirtualText', link, [text(44, 'typed')]),
    ]),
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

    /** Presses the key and returns what it clicked, focused and blurred, and where it scrolled to. */
    std::string press(const std::string& key) {
        return send({InputEvent{.kind = InputEventKind::KeyPress, .key = key, .code = key},
                     InputEvent{.kind = InputEventKind::KeyRelease, .key = key}});
    }

    std::string send(const std::vector<InputEvent>& events) {
        fabricHost_->dispatchInput(events);
        fabricHost_->advanceScroll(16);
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
    EXPECT_EQ(press("Tab"), "topFocus docs");
    EXPECT_EQ(press(" "), "");
    EXPECT_EQ(press("Enter"), "docs");
    EXPECT_EQ(press("Tab"), "topBlur docs,topFocus button");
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

TEST_F(LinkFocusTest, TheRingCoversAPartACommitAddsToTheFocusedLink) {
    run("commit(800, true)");
    press("Tab");

    const double width = ringLines().front().size.width;

    run("commit(800, true, true)");

    EXPECT_GT(ringLines().front().size.width, width + 40);
}

TEST_F(LinkFocusTest, ALinkFollowsTheKeyClaimOfTheViewAroundIt) {
    run("commitClaim()");

    EXPECT_EQ(press("Tab"), "topFocus inside");
    EXPECT_EQ(press("Enter"), "");
    EXPECT_EQ(press(" "), "inside");
}

TEST_F(LinkFocusTest, ALinkThatIsRemovedLosesFocusAndItsRing) {
    press("Tab");
    run("commit(200, false)");

    EXPECT_EQ(press("Enter"), "");
    EXPECT_TRUE(ringLines().empty());
}

TEST_F(LinkFocusTest, AClickFocusesTheLinkWithoutARing) {
    press("Tab");

    const facebook::react::Point point = ringLines().front().getCenter();

    press("Tab");
    send({InputEvent{.kind = InputEventKind::PointerButtonPress, .surfacePoint = point},
          InputEvent{.kind = InputEventKind::PointerButtonRelease, .surfacePoint = point}});

    EXPECT_TRUE(ringLines().empty());
    EXPECT_EQ(press("Enter"), "docs");
}

// The text inside a field is the field's content: it has no paragraph to draw a ring in or to scroll to.
// Enter submits the field, which blurs it.
TEST_F(LinkFocusTest, ALinkInsideAFieldIsNoTabStop) {
    run("commitField()");

    EXPECT_EQ(press("Tab"), "topFocus field,scroll 340");
    EXPECT_EQ(press("Tab"), "");
    EXPECT_EQ(press("Enter"), "topBlur field");
}

} // namespace
} // namespace react_native_linux
