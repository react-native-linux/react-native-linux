#include "RetainedScene.h"
#include "SceneTestSupport.h"
#include "SvgContent.h"

#include <gtest/gtest.h>
#include <memory>
#include <vector>
#include <yoga/enums/Overflow.h>

#include <react/renderer/components/rnsvg/Props.h>

namespace {

ShadowView svgRoot(Tag tag, Rect frame,
                   const std::shared_ptr<facebook::react::RNSVGSvgViewProps>& props =
                       std::make_shared<facebook::react::RNSVGSvgViewProps>()) {
    ShadowView root = makeStyledView(tag, frame, props);
    root.componentName = "RNSVGSvgView";
    return root;
}

ShadowView group(Tag tag) {
    ShadowView view =
        makeStyledView(tag, makeRect(0, 0, 100, 100), std::make_shared<facebook::react::RNSVGGroupProps>());
    view.componentName = "RNSVGGroup";
    return view;
}

TEST(SvgSceneTest, SnapshotsShareUnchangedBranchesAndKeepTheirMountOrder) {
    RetainedScene scene;
    scene.createSurfaceRoot(kSurfaceTag, Size{400, 400});
    addChild(scene, kSurfaceTag, svgRoot(2, makeRect(10, 20, 100, 100)));
    addChild(scene, 2, group(3));
    addChild(scene, 2, group(4));
    addChild(scene, 3, group(5));
    addChild(scene, 2, makePaintedView(6, makeRect(0, 0, 10, 10), blue()));

    const SceneSnapshot first = scene.snapshot();
    ASSERT_EQ(first.size(), 1U);
    const auto original = first.front().svg;
    ASSERT_NE(original, nullptr);
    ASSERT_EQ(original->children.size(), 2U);
    EXPECT_TRUE(original->children.front()->children.empty());
    ASSERT_EQ(original->children.back()->children.size(), 1U);

    addChild(scene, kSurfaceTag, makeView(7, makeRect(0, 0, 50, 50)));
    const SceneSnapshot unchanged = scene.snapshot();
    EXPECT_EQ(unchanged.front().svg, original);

    scene.updateNode(group(5));
    const auto updated = scene.snapshot().front().svg;
    ASSERT_NE(updated, original);
    ASSERT_EQ(updated->children.size(), 2U);
    EXPECT_EQ(updated->children.front(), original->children.front());
    EXPECT_NE(updated->children.back(), original->children.back());

    scene.removeChild(2, group(3));
    scene.insertChild(2, group(3), 0);
    const auto reordered = scene.snapshot().front().svg;
    ASSERT_EQ(reordered->children.size(), 2U);
    EXPECT_EQ(reordered->children.front()->children.size(), 1U);
    EXPECT_EQ(reordered->children.back(), original->children.front());
    EXPECT_TRUE(original->children.front()->children.empty());
}

TEST(SvgSceneTest, NestedMutationsDamageTheClippedTransformedViewportAndOnlyTheRootTakesHits) {
    RetainedScene scene;
    const auto clip = std::make_shared<ViewProps>();
    clip->yogaStyle.setOverflow(facebook::yoga::Overflow::Hidden);
    scene.createNode(makeStyledView(2, makeRect(0, 0, 80, 100), clip));
    const auto props = std::make_shared<facebook::react::RNSVGSvgViewProps>();
    props->transform = Transform::Translate(30, 0, 0);
    props->opacity = 0.5F;
    const Rect frame = makeRect(10, 20, 100, 100);
    addChild(scene, 2, svgRoot(3, frame, props));
    addChild(scene, 3, group(4));
    scene.takeDamage();

    const Rect viewport = makeRect(40, 20, 40, 80);
    addChild(scene, 4, group(5));
    EXPECT_EQ(scene.takeDamage(), SceneDamage{viewport});
    const SceneSnapshot snapshot = scene.snapshot();
    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_EQ(layerOpacities(snapshot.front()), std::vector<float>{0.5F});
    EXPECT_EQ(snapshot.front().closesLayers, 1U);
    EXPECT_EQ(scene.findNodeAtPoint(2, {45, 25}).tag, 3);
    EXPECT_EQ(scene.findNodeAtPoint(2, {15, 25}).tag, 2);
    EXPECT_EQ(scene.findNodeAtPoint(2, {85, 25}).tag, 0);

    scene.updateNode(group(5));
    EXPECT_EQ(scene.takeDamage(), (SceneDamage{viewport, viewport}));
    scene.deleteNode(5);
    EXPECT_EQ(scene.takeDamage(), SceneDamage{viewport});
    addChild(scene, 2, makePaintedView(5, makeRect(0, 0, 5, 5), red()));
    const SceneSnapshot reused = scene.snapshot();
    ASSERT_EQ(reused.size(), 2U);
    EXPECT_EQ(reused.front().svg, nullptr);
    EXPECT_TRUE(reused.back().svg->children.front()->children.empty());

    const auto disabled = std::make_shared<facebook::react::RNSVGSvgViewProps>();
    disabled->ViewProps::pointerEvents = facebook::react::PointerEventsMode::BoxNone;
    scene.updateNode(svgRoot(3, frame, disabled));
    EXPECT_EQ(scene.findNodeAtPoint(2, {45, 25}).tag, 2);
    scene.updateNode(svgRoot(3, frame));
    EXPECT_TRUE(scene.applyAnimatedProps(3, folly::dynamic::object("opacity", 0.0)).empty());
    EXPECT_EQ(scene.snapshot().size(), 1U);
}

TEST(SvgSceneTest, RejectsAnimatedDescendantPropsWithoutInvalidatingTheViewport) {
    RetainedScene scene;
    scene.createNode(svgRoot(2, makeRect(0, 0, 50, 50)));
    addChild(scene, 2, group(3));
    addChild(scene, 3, svgRoot(4, makeRect(0, 0, 10, 10)));
    const auto original = scene.snapshot().front().svg;
    scene.takeDamage();

    using folly::dynamic;
    const auto transform = dynamic::array(dynamic::object("translateX", 10));
    const dynamic props =
        dynamic::object("opacity", 0.25)("backgroundColor", -1)("transform", transform)("strokeDashoffset", 4);
    for (const Tag tag : {3, 4}) {
        SCOPED_TRACE(tag);
        const auto rejected = scene.applyAnimatedProps(tag, props);
        ASSERT_EQ(rejected.size(), props.size());
        for (const auto& prop : rejected) {
            EXPECT_EQ(prop.rejection, react_native_linux::AnimatedPropRejection::Unsupported);
            EXPECT_TRUE(props.count(prop.name));
        }
        EXPECT_TRUE(scene.takeDamage().empty());
        EXPECT_EQ(scene.nodes().at(tag).opacity, 1);
        EXPECT_EQ(scene.snapshot().front().svg, original);
    }
    EXPECT_TRUE(scene.applyAnimatedProps(2, dynamic::object("opacity", 0.25)).empty());
    EXPECT_EQ(scene.nodes().at(2).opacity, 0.25F);
}

TEST(SvgSceneTest, RewritingAnSvgTagDropsBothItsPropsAndItsCachedTree) {
    RetainedScene scene;
    const Rect frame = makeRect(0, 0, 50, 50);
    scene.createNode(svgRoot(2, frame));
    addChild(scene, 2, group(3));
    const auto snapshot = scene.snapshot();
    ASSERT_NE(scene.nodes().at(2).svgTree, nullptr);
    scene.createNode(makeView(2, frame));
    EXPECT_EQ(scene.nodes().at(2).svg, nullptr);
    EXPECT_EQ(scene.nodes().at(2).svgTree, nullptr);
    EXPECT_EQ(snapshot.front().svg->children.size(), 1U);
}

TEST(SvgSceneTest, ReparentingANestedViewportDamagesBothOuterRoots) {
    RetainedScene scene;
    const Rect left = makeRect(0, 0, 50, 50);
    const Rect right = makeRect(90, 0, 50, 50);
    scene.createNode(svgRoot(2, left));
    scene.createNode(svgRoot(3, right));
    const ShadowView child = group(4);
    addChild(scene, 2, child);
    addChild(scene, 4, svgRoot(5, makeRect(0, 0, 10, 10)));
    const SceneSnapshot before = scene.snapshot();
    ASSERT_EQ(before.size(), 2U);
    scene.takeDamage();

    scene.removeChild(2, child);
    scene.insertChild(3, child, 0);
    EXPECT_EQ(scene.takeDamage(), (SceneDamage{left, right}));
    const SceneSnapshot after = scene.snapshot();
    ASSERT_EQ(after.size(), 2U);
    EXPECT_TRUE(after.front().svg->children.empty());
    EXPECT_EQ(after.back().svg->children.size(), 1U);
    EXPECT_EQ(before.front().svg->children.size(), 1U);
    EXPECT_TRUE(before.back().svg->children.empty());
    scene.updateNode(svgRoot(5, makeRect(1, 1, 10, 10)));
    EXPECT_EQ(scene.takeDamage(), (SceneDamage{right, right}));
}

TEST(SvgSceneTest, SkipsADeletedViewWhoseOldSvgParentNeverReceivedARemove) {
    RetainedScene scene;
    const Rect frame = makeRect(0, 0, 50, 50);
    scene.createNode(svgRoot(2, frame));
    scene.createNode(makeView(3, frame));
    const ShadowView child = makeView(4, frame);
    addChild(scene, 2, child);
    scene.insertChild(3, child, 0);
    scene.deleteNode(4);
    const auto snapshot = scene.snapshot();
    ASSERT_EQ(snapshot.size(), 1U);
    ASSERT_NE(snapshot.front().svg, nullptr);
    EXPECT_TRUE(snapshot.front().svg->children.empty());
}

} // namespace
