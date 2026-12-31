#include "../SceneTestSupport.h"
#include "../ShadowTreeTestSupport.h"
#include "FabricHost.h"
#include "InputDispatcher.h"
#include "OnJavaScriptThread.h"
#include "TextGeometry.h"

#include <algorithm>
#include <cxxreact/JSBigString.h>
#include <gtest/gtest.h>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <react/renderer/attributedstring/AttributedString.h>
#include <react/renderer/attributedstring/ParagraphAttributes.h>
#include <react/renderer/attributedstring/TextAttributes.h>

namespace react_native_linux {
namespace {

using facebook::react::AttributedString;
using facebook::react::Point;
using facebook::react::Tag;

constexpr Tag kParagraphTag = 10;
constexpr Tag kLinkTag = 2;
constexpr facebook::react::Size kSurfaceSize{.width = 400, .height = 300};

struct TextRun {
    Tag tag;
    std::string string;
};

/** A paragraph drawn 10 points right of and 20 below the surface's origin, one fragment per run. */
SceneTextContent textOf(const std::vector<TextRun>& runs, float width, facebook::react::TextAttributes attributes = {},
                        facebook::react::ParagraphAttributes paragraphAttributes = {}) {
    AttributedString attributedString;

    attributes.fontSize = 16;

    for (const auto& [tag, string] : runs) {
        AttributedString::Fragment fragment{.string = string, .textAttributes = attributes};

        fragment.parentShadowView.tag = tag;
        fragment.parentShadowView.layoutMetrics.frame.size = {.width = 40, .height = 16};
        attributedString.appendFragment(std::move(fragment));
    }

    return SceneTextContent{.attributedString = std::make_shared<const AttributedString>(attributedString),
                            .paragraphAttributes = paragraphAttributes,
                            .frame = {.origin = {.x = 10, .y = 20}, .size = {.width = width, .height = 300}}};
}

Tag tagAt(const SceneTextContent& text, float x, float y) {
    return textTagAtPoint(text, Point{.x = 10 + x, .y = 20 + y});
}

/** The width the string takes on one line of its own. */
float widthOf(const std::string& string) {
    const SceneTextContent text = textOf({{kParagraphTag, string}}, 2000);

    return measureParagraphMetrics(*text.attributedString, {}, 2000).longestLineWidth;
}

TEST(NestedTextHitTest, APointOnTheLinkIsTheLinkAndAPointBesideItIsNot) {
    const SceneTextContent text =
        textOf({{kParagraphTag, "Read "}, {kLinkTag, "the docs"}, {kParagraphTag, " now"}}, 300);
    const float linkStart = widthOf("Read the") - widthOf("the");

    EXPECT_EQ(tagAt(text, 5, 10), kParagraphTag);
    EXPECT_EQ(tagAt(text, linkStart + 2, 10), kLinkTag);
    EXPECT_EQ(tagAt(text, widthOf("Read the docs") - 2, 10), kLinkTag);
    EXPECT_EQ(tagAt(text, widthOf("Read the docs now") - 2, 10), kParagraphTag);
    EXPECT_EQ(tagAt(text, 290, 10), 0);
    EXPECT_EQ(tagAt(text, linkStart + 2, 200), 0);
}

TEST(NestedTextHitTest, BothHalvesOfAWrappedLinkAreTheLink) {
    const SceneTextContent text = textOf({{kParagraphTag, "Go "}, {kLinkTag, "elsewhere entirely"}}, 110);

    ASSERT_EQ(measureParagraphMetrics(*text.attributedString, {}, 110).lines.size(), 2U);

    EXPECT_EQ(tagAt(text, widthOf("Go elsewhere") - 5, 10), kLinkTag);
    EXPECT_EQ(tagAt(text, 5, 32), kLinkTag);
    EXPECT_EQ(tagAt(text, 105, 32), 0);
}

TEST(NestedTextHitTest, ARightToLeftLinkIsHitWhereItIsDrawn) {
    facebook::react::TextAttributes attributes;

    attributes.baseWritingDirection = facebook::react::WritingDirection::RightToLeft;

    const std::string link = "תיעוד";
    const SceneTextContent text = textOf({{kParagraphTag, "קרא "}, {kLinkTag, link}}, 300, attributes);

    EXPECT_EQ(tagAt(text, 5, 10), kLinkTag);
    EXPECT_EQ(tagAt(text, widthOf("קרא תיעוד") - 5, 10), kParagraphTag);
    EXPECT_EQ(tagAt(text, 295, 10), 0);
}

// `IIII` is wider than the `iiii` it is drawn from.
TEST(NestedTextHitTest, TransformedTextIsHitAsDrawn) {
    facebook::react::TextAttributes attributes;

    attributes.textTransform = facebook::react::TextTransform::Uppercase;

    const SceneTextContent text = textOf({{kParagraphTag, "iiii"}, {kLinkTag, "link"}}, 300, attributes);

    EXPECT_EQ(tagAt(text, widthOf("IIII") - 3, 10), kParagraphTag);
    EXPECT_EQ(tagAt(text, widthOf("IIII") + 3, 10), kLinkTag);
    EXPECT_EQ(tagAt(text, widthOf("IIIILINK") - 3, 10), kLinkTag);
}

// The middle is cut out of the string that is drawn, so the last word stays its own link.
TEST(NestedTextHitTest, ATruncatedParagraphIsHitAsDrawn) {
    facebook::react::ParagraphAttributes paragraphAttributes;

    paragraphAttributes.maximumNumberOfLines = 1;
    paragraphAttributes.ellipsizeMode = facebook::react::EllipsizeMode::Middle;

    const std::vector<TextRun> runs{
        {kLinkTag, "first"}, {kParagraphTag, " many words cut from the middle "}, {3, "last"}};
    const SceneTextContent middle = textOf(runs, 120, {}, paragraphAttributes);
    const float drawnWidth =
        measureParagraphMetrics(*middle.attributedString, paragraphAttributes, 120).longestLineWidth;

    EXPECT_EQ(tagAt(middle, 5, 10), kLinkTag);
    EXPECT_EQ(tagAt(middle, drawnWidth - 5, 10), 3);

    paragraphAttributes.ellipsizeMode = facebook::react::EllipsizeMode::Tail;

    const SceneTextContent tail = textOf(runs, 120, {}, paragraphAttributes);
    std::set<Tag> tags;

    for (float x = 0; x < 120; ++x) {
        tags.insert(tagAt(tail, x, 10));
    }

    EXPECT_TRUE(tags.contains(kLinkTag));
    EXPECT_FALSE(tags.contains(3));
}

// In a box shorter than its text, `clip` cuts the line that would run over the bottom padding.
TEST(NestedTextHitTest, AClippedLinkIsNotHitWhereItIsNotDrawn) {
    facebook::react::ParagraphAttributes paragraphAttributes;

    paragraphAttributes.maximumNumberOfLines = 1;
    paragraphAttributes.ellipsizeMode = facebook::react::EllipsizeMode::Clip;

    SceneTextContent text = textOf({{kLinkTag, "documentation"}}, 300, {}, paragraphAttributes);

    text.frame.size.height = 8;

    EXPECT_EQ(tagAt(text, 5, 6), kLinkTag);
    EXPECT_EQ(tagAt(text, 5, 12), 0);

    text.paragraphAttributes.ellipsizeMode = facebook::react::EllipsizeMode::Tail;

    EXPECT_EQ(tagAt(text, 5, 12), kLinkTag);
}

TEST(NestedTextHitTest, AnInlineViewIsNoText) {
    const SceneTextContent text =
        textOf({{3, AttributedString::Fragment::AttachmentCharacter()}, {kLinkTag, "link"}}, 300);

    EXPECT_EQ(tagAt(text, 20, 10), 0);
    EXPECT_EQ(tagAt(text, 45, 10), kLinkTag);
}

// The last paragraph's rectangles are kept, so everything that moves or renames them has to be part of the key.
TEST(NestedTextHitTest, AChangedParagraphIsNotAnsweredFromTheLastOne) {
    SceneTextContent text = textOf({{kParagraphTag, "Go "}, {kLinkTag, "elsewhere entirely"}}, 300);
    const float secondWord = widthOf("Go elsewhere ent");

    EXPECT_EQ(tagAt(text, secondWord, 10), kLinkTag);

    text.frame.size.width = 110;
    EXPECT_EQ(tagAt(text, secondWord, 10), 0);
    EXPECT_EQ(tagAt(text, 5, 32), kLinkTag);

    text.paragraphAttributes.maximumNumberOfLines = 1;
    EXPECT_EQ(tagAt(text, 5, 32), 0);

    text = textOf({{kParagraphTag, "Go "}, {3, "elsewhere entirely"}}, 300);
    EXPECT_EQ(tagAt(text, secondWord, 10), 3);

    text = textOf({{kParagraphTag, "Go somewhere else first "}, {3, "elsewhere entirely"}}, 300);
    EXPECT_EQ(tagAt(text, secondWord, 10), kParagraphTag);

    facebook::react::TextAttributes scaled;

    scaled.fontSizeMultiplier = 2;
    scaled.allowFontScaling = true;
    text = textOf({{kParagraphTag, "Go "}, {kLinkTag, "on"}}, 300);
    EXPECT_EQ(tagAt(text, (2 * widthOf("Go on")) - 5, 10), 0);
    text = textOf({{kParagraphTag, "Go "}, {kLinkTag, "on"}}, 300, scaled);
    EXPECT_EQ(tagAt(text, (2 * widthOf("Go on")) - 5, 10), kLinkTag);

    facebook::react::TextAttributes branded;

    branded.fontFamily = "Brand";
    text = textOf({{kParagraphTag, "documentation "}, {kLinkTag, "link"}}, 300, branded);

    const float linkStart = widthOf("documentation link") - widthOf("link");

    EXPECT_EQ(tagAt(text, linkStart + 1, 10), kLinkTag);
    ASSERT_TRUE(registerApplicationFont("Brand", {RNL_VENDORED_FONT_DIR "/NotoSans-Bold.ttf"}));
    EXPECT_EQ(tagAt(text, linkStart + 1, 10), kParagraphTag);
    registerApplicationFonts("");
}

// A string freed by an unmount can have its address reused by the next one, which must not be taken for it.
TEST(NestedTextHitTest, AnUnmountedParagraphIsForgotten) {
    for (Tag tag = kLinkTag; tag < 50; ++tag) {
        EXPECT_EQ(tagAt(textOf({{tag, "link"}}, 300), 5, 10), tag);
    }
}

// #884 skips a row the viewport hides, so its link has to come back with it.
TEST(NestedTextHitTest, ALinkInARowScrolledIntoViewTakesThePress) {
    constexpr Point kPress{.x = 5, .y = 60};
    const Rect viewport = makeRect(0, 0, 300, 100);
    const auto scrollAt = [&](float y) { return makeScrollView(20, viewport, {.x = 0, .y = y}, viewport); };
    ShadowView row = makeParagraph(kParagraphTag, makeRect(0, 1050, 300, 40), "");
    RetainedScene scene;

    row.state = std::make_shared<const facebook::react::ConcreteState<facebook::react::ParagraphState>>(
        std::make_shared<const facebook::react::ParagraphState>(
            facebook::react::ParagraphState{*textOf({{kLinkTag, "documentation"}}, 300).attributedString, {}, {}}),
        facebook::react::ShadowNodeFamily::Weak{});
    scene.createSurfaceRoot(kSurfaceTag, kSurfaceSize);
    addChild(scene, kSurfaceTag, scrollAt(0));
    addChild(scene, 20, row);

    for (const float offset : {0.0F, 1000.0F, 0.0F, 1000.0F}) {
        scene.updateNode(scrollAt(offset));

        const bool isShown = offset > 0;
        const SceneHit hit = scene.findNodeAtPoint(kSurfaceTag, kPress);

        EXPECT_EQ(std::ranges::any_of(scene.snapshot(SceneWalk::Visible),
                                      [](const ScenePrimitive& primitive) { return primitive.tag == kParagraphTag; }),
                  isShown);
        ASSERT_EQ(hit.text.has_value(), isShown);

        if (isShown) {
            EXPECT_EQ(textTagAtPoint(hit.text.value(), hit.frameOrigin + (kPress - hit.origin)), kLinkTag);
        }
    }
}

constexpr Tag kUnmountedLinkTag = 99;

/** The tag that receives a press on a paragraph whose mounted text names `linkTag`, over a tree that has `kLinkTag`. */
Tag pressedTagWithMountedLink(Tag linkTag) {
    using ChildList = std::vector<std::shared_ptr<const facebook::react::ShadowNode>>;

    std::vector<Tag> pressed;
    const auto eventDispatcher = makeListeningEventDispatcher([&pressed](const facebook::react::RawEvent& event) {
        const auto family = event.shadowNodeFamily.lock();

        if (family != nullptr && event.type == "topTouchStart") {
            pressed.push_back(family->getTag());
        }

        return true;
    });
    const auto contextContainer = std::make_shared<const facebook::react::ContextContainer>();
    facebook::react::ViewComponentDescriptor descriptor{
        {.eventDispatcher = eventDispatcher, .contextContainer = contextContainer, .flavor = nullptr}};
    const auto makeNode = [&](Tag tag, ChildList children) {
        return makeConfiguredShadowNode(descriptor, tag, kSurfaceTag, contextContainer, folly::dynamic::object(),
                                        std::make_shared<const ChildList>(std::move(children)));
    };
    const auto uiManager = makeTaskDroppingUIManager(contextContainer);
    const auto mountingManager = std::make_shared<LinuxMountingManager>();
    PassThroughShadowTreeDelegate delegate;

    commitChildren(*addRegisteredShadowTree(*uiManager, delegate, *contextContainer, kSurfaceTag),
                   std::make_shared<const ChildList>(ChildList{makeNode(kParagraphTag, {makeNode(kLinkTag, {})})}));

    ShadowView paragraph = makeParagraph(kParagraphTag, makeRect(0, 0, 300, 40), "");

    paragraph.state = std::make_shared<const facebook::react::ConcreteState<facebook::react::ParagraphState>>(
        std::make_shared<const facebook::react::ParagraphState>(
            facebook::react::ParagraphState{*textOf({{linkTag, "documentation"}}, 300).attributedString, {}, {}}),
        facebook::react::ShadowNodeFamily::Weak{});
    mountChildAndTakeFrame(*mountingManager, paragraph);

    InputDispatcher dispatcher(uiManager, mountingManager, kSurfaceTag);

    dispatcher.dispatch({InputEvent{.kind = InputEventKind::TouchDown, .surfacePoint = {20, 10}, .touchId = 2}});
    removeShadowTree(*uiManager, kSurfaceTag);

    EXPECT_EQ(pressed.size(), 1U);

    return pressed.empty() ? 0 : pressed.front();
}

TEST(NestedTextHitTest, ALinkThatIsGoneFromTheTreeLeavesThePressToTheParagraph) {
    EXPECT_EQ(pressedTagWithMountedLink(kLinkTag), kLinkTag);
    EXPECT_EQ(pressedTagWithMountedLink(kUnmountedLinkTag), kParagraphTag);
}

// An outer `<Text>` starting with a link, a second link holding an inline view, and a log of who receives a press.
// Below it, two paragraphs of one link per 30-point line: one upside down from y = 100, and one in an inverted list,
// whose row is flipped back and so is drawn from y = 240 instead of its frame's 200.
constexpr char kLinkFixture[] = R"JAVASCRIPT(
const fabric = globalThis.nativeFabricUIManager;
const instances = [];
const node = (name, componentName, props, children = []) => {
  const instance = { name };
  const created = fabric.createNode(instances.push(instance) + 1, componentName, 1, props, instance);
  children.forEach((child) => fabric.appendChild(created, child));
  return created;
};
globalThis.pressed = [];
fabric.registerEventHandler((instance, type) => {
  if (type === 'topTouchStart' || type === 'topTouchEnd') {
    globalThis.pressed.push(`${instance.name} ${type}`);
  }
});
const text = (string) => node('raw', 'RawText', { text: string });
const paragraph = node('paragraph', 'Paragraph', { fontSize: 20, width: 400, padding: 10 }, [
  node('link', 'RCTVirtualText', {}, [text('documentation')]),
  text(' and '),
  node('imageLink', 'RCTVirtualText', {}, [node('image', 'View', { width: 60, height: 20, backgroundColor: 0xff0000ff | 0 })]),
]);
const flip = [{ scaleY: -1 }];
const twoLinks = (name, props) => node(name, 'Paragraph', { fontSize: 20, lineHeight: 30, transform: flip, ...props }, [
  node(`${name}First`, 'RCTVirtualText', {}, [text('documentation')]),
  text('\n'),
  node(`${name}Second`, 'RCTVirtualText', {}, [text('documentation')]),
]);
const absolute = { position: 'absolute', left: 0, width: 400 };
const children = fabric.createChildSet();
fabric.appendChildToSet(children, paragraph);
fabric.appendChildToSet(children, twoLinks('flipped', { ...absolute, top: 100 }));
fabric.appendChildToSet(children, node('list', 'View', { ...absolute, top: 200, height: 100, transform: flip }, [
  twoLinks('row', {}),
]));
fabric.completeRoot(1, children);
)JAVASCRIPT";

TEST(NestedTextHitTest, APressIsSentToTheTextUnderIt) {
    ReactHost reactHost;
    auto fabricHost = std::make_unique<FabricHost>(reactHost, kSurfaceSize);

    reactHost.loadScript(std::make_unique<facebook::react::JSBigStdString>(kLinkFixture), "NestedTextHitTest.js");
    reactHost.drainJavaScriptThread();
    fabricHost->dispatchInput({});

    const auto pressedAt = [&](Point point) {
        fabricHost->dispatchInput({InputEvent{.kind = InputEventKind::PointerButtonPress, .surfacePoint = point},
                                   InputEvent{.kind = InputEventKind::PointerButtonRelease, .surfacePoint = point}});
        fabricHost->dispatchInput({InputEvent{.kind = InputEventKind::TouchDown, .surfacePoint = point, .touchId = 2},
                                   InputEvent{.kind = InputEventKind::TouchUp, .surfacePoint = point, .touchId = 2}});
        fabricHost->induceEventBeat();
        reactHost.drainJavaScriptThread();

        return onJavaScriptThread<std::string>(reactHost, [](facebook::jsi::Runtime& runtime) {
            const facebook::jsi::Object pressed = runtime.global().getPropertyAsObject(runtime, "pressed");
            const std::string joined = pressed.getPropertyAsFunction(runtime, "join")
                                           .callWithThis(runtime, pressed, ",")
                                           .getString(runtime)
                                           .utf8(runtime);

            pressed.setProperty(runtime, "length", 0);

            return joined;
        });
    };
    const auto pressOf = [](const std::string& name) {
        const std::string touch = name + " topTouchStart," + name + " topTouchEnd";

        return touch + "," + touch;
    };

    EXPECT_EQ(pressedAt({.x = 30, .y = 22}), pressOf("link"));
    EXPECT_EQ(pressedAt({.x = 390, .y = 22}), pressOf("paragraph"));

    float imageX = 200;

    while (imageX < 390 && fabricHost->findNodeAtPoint({.x = imageX, .y = 22}).text.has_value()) {
        ++imageX;
    }

    EXPECT_EQ(pressedAt({.x = imageX + 5, .y = 22}), pressOf("image"));

    EXPECT_EQ(pressedAt({.x = 30, .y = 115}), pressOf("flippedSecond"));
    EXPECT_EQ(pressedAt({.x = 30, .y = 145}), pressOf("flippedFirst"));
    EXPECT_EQ(pressedAt({.x = 30, .y = 255}), pressOf("rowFirst"));
    EXPECT_EQ(pressedAt({.x = 30, .y = 285}), pressOf("rowSecond"));

    fabricHost->stopSurface();
    reactHost.drainJavaScriptThread();
    fabricHost.reset();

    EXPECT_FALSE(reactHost.hasReportedFatalError());
}

} // namespace
} // namespace react_native_linux
