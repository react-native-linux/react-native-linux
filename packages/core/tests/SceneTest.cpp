#include "ExpoBlur.h"
#include "ImageContent.h"
#include "LinuxMountingManager.h"
#include "RecordingEventDispatcher.h"
#include "RetainedScene.h"
#include "SceneTestSupport.h"
#include "ScreenChrome.h"
#include "TextInputComponent.h"

#include <cstdint>
#include <folly/dynamic.h>
#include <functional>
#include <gtest/gtest.h>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <yoga/enums/Edge.h>
#include <yoga/enums/Overflow.h>
#include <yoga/enums/PositionType.h>
#include <yoga/style/StyleLength.h>

#include <react/renderer/attributedstring/AttributedString.h>
#include <react/renderer/attributedstring/AttributedStringBox.h>
#include <react/renderer/attributedstring/ParagraphAttributes.h>
#include <react/renderer/attributedstring/TextAttributes.h>
#include <react/renderer/components/image/ImageEventEmitter.h>
#include <react/renderer/components/image/ImageProps.h>
#include <react/renderer/components/image/ImageState.h>
#include <react/renderer/components/scrollview/ScrollViewState.h>
#include <react/renderer/components/text/ParagraphState.h>
#include <react/renderer/components/textinput/TextInputState.h>
#include <react/renderer/components/view/ViewProps.h>
#include <react/renderer/core/ConcreteState.h>
#include <react/renderer/core/EventBeat.h>
#include <react/renderer/core/EventDispatcher.h>
#include <react/renderer/core/EventListener.h>
#include <react/renderer/core/EventQueueProcessor.h>
#include <react/renderer/core/RawEvent.h>
#include <react/renderer/core/RawPropsParser.h>
#include <react/renderer/core/ReactPrimitives.h>
#include <react/renderer/core/ShadowNodeFamily.h>
#include <react/renderer/graphics/BackgroundImage.h>
#include <react/renderer/graphics/Color.h>
#include <react/renderer/graphics/ColorStop.h>
#include <react/renderer/graphics/LinearGradient.h>
#include <react/renderer/graphics/Point.h>
#include <react/renderer/graphics/Rect.h>
#include <react/renderer/graphics/RectangleEdges.h>
#include <react/renderer/graphics/Size.h>
#include <react/renderer/graphics/Transform.h>
#include <react/renderer/graphics/ValueUnit.h>
#include <react/renderer/imagemanager/ImageRequest.h>
#include <react/renderer/imagemanager/ImageRequestParams.h>
#include <react/renderer/imagemanager/primitives.h>
#include <react/renderer/mounting/MountingTransaction.h>
#include <react/renderer/mounting/ShadowView.h>
#include <react/renderer/mounting/ShadowViewMutation.h>
#include <react/renderer/runtimescheduler/RuntimeScheduler.h>
#include <react/renderer/telemetry/TransactionTelemetry.h>

namespace {

// A 45-degree Z rotation: its damage and clip boxes are the (w + h) / sqrt(2) rotated half-extents the skew
// terms of its affine matrix produce.
constexpr float kQuarterTurnRadians = 0.78539816F;

namespace yoga = facebook::yoga;

SharedColor invisibleBlue() { return facebook::react::colorFromRGBA(51, 102, 204, 0); }

/**
 * One `experimental_backgroundImage` layer as `BaseViewProps` parses it: a corner keyword and two stops, the
 * first unpositioned so the scene is proved to copy the authored values rather than a resolved ramp.
 */
facebook::react::LinearGradient blueToRedGradient() {
    return facebook::react::LinearGradient{
        .direction = facebook::react::GradientKeyword::ToBottomRight,
        .colorStops = {facebook::react::ColorStop{.color = blue(), .position = ValueUnit{}},
                       facebook::react::ColorStop{.color = red(), .position = ValueUnit{100.0F, UnitType::Percent}}}};
}

std::shared_ptr<ViewProps> propsWithGradients(std::vector<facebook::react::BackgroundImage> backgroundImage) {
    const std::shared_ptr<ViewProps> viewProps = std::make_shared<ViewProps>();

    viewProps->backgroundImage = std::move(backgroundImage);

    return viewProps;
}

SceneSnapshot snapshotOfSingleChild(const std::shared_ptr<ViewProps>& viewProps, Rect frame) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeStyledView(2, frame, viewProps));

    return scene.snapshot();
}

RetainedScene sceneWithPaintedChild() {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makePaintedView(2, makeRect(10, 20, 200, 100), blue()));

    return scene;
}

void expectPrimitive(const react_native_linux::ScenePrimitive& primitive, Rect frame, uint32_t colorArgb) {
    EXPECT_FLOAT_EQ(primitive.frame.origin.x, frame.origin.x);
    EXPECT_FLOAT_EQ(primitive.frame.origin.y, frame.origin.y);
    EXPECT_FLOAT_EQ(primitive.frame.size.width, frame.size.width);
    EXPECT_FLOAT_EQ(primitive.frame.size.height, frame.size.height);
    EXPECT_EQ(primitive.backgroundColorArgb, colorArgb);
}

void expectRect(const Rect& rect, Rect expected) {
    EXPECT_FLOAT_EQ(rect.origin.x, expected.origin.x);
    EXPECT_FLOAT_EQ(rect.origin.y, expected.origin.y);
    EXPECT_FLOAT_EQ(rect.size.width, expected.size.width);
    EXPECT_FLOAT_EQ(rect.size.height, expected.size.height);
}

bool sameMatrix(const react_native_linux::SceneMatrix& left, const react_native_linux::SceneMatrix& right) {
    return left.scaleX == right.scaleX && left.scaleY == right.scaleY && left.skewX == right.skewX &&
           left.skewY == right.skewY && left.translateX == right.translateX && left.translateY == right.translateY;
}

bool sameClipList(const std::vector<react_native_linux::SceneClip>& left,
                  const std::vector<react_native_linux::SceneClip>& right) {
    if (left.size() != right.size()) {
        return false;
    }

    for (size_t index = 0; index < left.size(); ++index) {
        if (left[index].frame.origin.x != right[index].frame.origin.x ||
            left[index].frame.origin.y != right[index].frame.origin.y ||
            left[index].frame.size.width != right[index].frame.size.width ||
            left[index].frame.size.height != right[index].frame.size.height ||
            left[index].borderRadii != right[index].borderRadii ||
            !sameMatrix(left[index].matrix, right[index].matrix)) {
            return false;
        }
    }

    return true;
}

/**
 * Snapshot equality in content, not in mount order: the test helper inserts children at index 0, so a list
 * built incrementally can paint its rows in the opposite order from a fresh build while holding identical
 * geometry - and the equivalence contract of issue #47 is about the pixels, not the mount history. Transform
 * and clip state are pixel state too, so the matrix and the inherited clip list are part of the comparison -
 * two primitives that match on frame and colour but carry a different matrix or clips paint differently.
 */
bool sameSnapshot(SceneSnapshot first, SceneSnapshot second) {
    const auto byTag = [](const ScenePrimitive& primitive) { return primitive.tag; };

    std::sort(first.begin(), first.end(),
              [&](const ScenePrimitive& a, const ScenePrimitive& b) { return byTag(a) < byTag(b); });
    std::sort(second.begin(), second.end(),
              [&](const ScenePrimitive& a, const ScenePrimitive& b) { return byTag(a) < byTag(b); });

    if (first.size() != second.size()) {
        return false;
    }

    for (size_t index = 0; index < first.size(); ++index) {
        const ScenePrimitive& left = first[index];
        const ScenePrimitive& right = second[index];

        if (left.tag != right.tag || left.frame.origin.x != right.frame.origin.x ||
            left.frame.origin.y != right.frame.origin.y || left.frame.size.width != right.frame.size.width ||
            left.frame.size.height != right.frame.size.height ||
            left.backgroundColorArgb != right.backgroundColorArgb || !sameMatrix(left.matrix, right.matrix) ||
            !sameClipList(left.clips, right.clips)) {
            return false;
        }
    }

    return true;
}

Rect boundsOf(const SceneDamage& damage) {
    Rect bounds = damage.front();

    for (const Rect& rect : damage) {
        bounds.unionInPlace(rect);
    }

    return bounds;
}

void expectMatrix(const react_native_linux::SceneMatrix& matrix, float scaleX, float scaleY, float translateX,
                  float translateY) {
    EXPECT_FLOAT_EQ(matrix.scaleX, scaleX);
    EXPECT_FLOAT_EQ(matrix.scaleY, scaleY);
    EXPECT_FLOAT_EQ(matrix.translateX, translateX);
    EXPECT_FLOAT_EQ(matrix.translateY, translateY);
    EXPECT_FLOAT_EQ(matrix.skewX, 0);
    EXPECT_FLOAT_EQ(matrix.skewY, 0);
}

SceneDamage damageAfterUpdatingPaintedChild(Rect newFrame) {
    RetainedScene scene = sceneWithPaintedChild();

    scene.takeDamage();
    scene.updateNode(makePaintedView(2, newFrame, red()));

    return scene.takeDamage();
}

RetainedScene sceneWithClippingParent(const std::shared_ptr<ViewProps>& clippingProps, Rect frame) {
    RetainedScene scene;

    clippingProps->yogaStyle.setOverflow(yoga::Overflow::Hidden);
    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeStyledView(2, frame, clippingProps));

    return scene;
}

// Issue #240's comparison: is every node this snapshot painted painted in the same place in that one. The rows
// are a chat log, the second snapshot is the same log with messages prepended above it, and the tags are what the
// two are matched on because the prepend renumbered every index.

SceneSnapshot logSnapshot(const std::vector<std::pair<facebook::react::Tag, float>>& rows) {
    SceneSnapshot snapshot;

    for (const auto& [tag, top] : rows) {
        snapshot.push_back(ScenePrimitive{.tag = tag, .frame = makeRect(0, top, 100, 100)});
    }

    return snapshot;
}

TEST(SceneDisplacementTest, ANodePaintedInTheSamePlaceIsNotDisplaced) {
    const SceneSnapshot before = logSnapshot({{11, 0}, {12, 100}});
    const SceneSnapshot after = logSnapshot({{21, -100}, {11, 0}, {12, 100}});

    EXPECT_FALSE(findDisplacedPrimitive(before, after).has_value());
}

TEST(SceneDisplacementTest, ANodeThePrependPushedDownIsDisplaced) {
    const SceneSnapshot before = logSnapshot({{11, 0}, {12, 100}});
    const SceneSnapshot after = logSnapshot({{21, 0}, {11, 100}, {12, 200}});
    const std::optional<ScenePrimitiveDisplacement> displaced = findDisplacedPrimitive(before, after);

    ASSERT_TRUE(displaced.has_value());
    EXPECT_EQ(displaced->tag, 11);
    EXPECT_FALSE(displaced->isMissing);
    EXPECT_FLOAT_EQ(displaced->before.origin.y, 0);
    EXPECT_FLOAT_EQ(displaced->after.origin.y, 100);
}

// A prepend that drops what it was supposed to preserve: tag 12 is painted nowhere afterwards, and a comparison
// that took a missing node for a matching one would call that scene unchanged.
TEST(SceneDisplacementTest, ANodeTheSecondSnapshotDoesNotPaintAtAllIsDisplaced) {
    const SceneSnapshot before = logSnapshot({{11, 0}, {12, 100}});
    const SceneSnapshot after = logSnapshot({{21, -200}, {22, -100}, {11, 0}});
    const std::optional<ScenePrimitiveDisplacement> displaced = findDisplacedPrimitive(before, after);

    ASSERT_TRUE(displaced.has_value());
    EXPECT_EQ(displaced->tag, 12);
    EXPECT_TRUE(displaced->isMissing);
    EXPECT_FLOAT_EQ(displaced->before.origin.y, 100);
}

// The content container is the node a prepend is supposed to grow, and a box of a different size is not the same
// box, so it is not compared at all.
TEST(SceneDisplacementTest, ANodeThatChangedSizeIsNotComparedAtAll) {
    const SceneSnapshot before = logSnapshot({{11, 0}});
    SceneSnapshot after = logSnapshot({{11, 40}});

    after[0].frame.size.height = 300;

    EXPECT_FALSE(findDisplacedPrimitive(before, after).has_value());
}

TEST(RetainedSceneTest, EmptySceneRendersAndDumpsNothing) {
    const RetainedScene scene;

    EXPECT_TRUE(scene.snapshot().empty());
    EXPECT_EQ(scene.dump(), "");
}

TEST(RetainedSceneTest, SurfaceRootCarriesItsSizeAndPaintsNothing) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});

    EXPECT_EQ(scene.dump(), "RootView #1 frame=(0.00, 0.00, 800.00, 600.00)\n");
    EXPECT_TRUE(scene.snapshot().empty());
}

TEST(RetainedSceneTest, NestedFramesComposeIntoAbsoluteOrigins) {
    RetainedScene scene = sceneWithPaintedChild();

    addChild(scene, 2, makePaintedView(3, makeRect(5, 7, 50, 40), red()));

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 2U);
    expectPrimitive(snapshot[0], makeRect(10, 20, 200, 100), kBlueArgb);
    expectPrimitive(snapshot[1], makeRect(15, 27, 50, 40), kRedArgb);
}

TEST(RetainedSceneTest, DumpKeepsParentRelativeFramesAndIndentsByDepth) {
    RetainedScene scene = sceneWithPaintedChild();

    addChild(scene, 2, makeView(3, makeRect(5, 7, 50, 40)));

    EXPECT_EQ(scene.dump(), "RootView #1 frame=(0.00, 0.00, 800.00, 600.00)\n"
                            "  View #2 frame=(10.00, 20.00, 200.00, 100.00) backgroundColor=rgba(51, 102, 204, 1)\n"
                            "    View #3 frame=(5.00, 7.00, 50.00, 40.00)\n");
}

TEST(RetainedSceneTest, UpdateReplacesFrameAndBackgroundColorInPlace) {
    RetainedScene scene = sceneWithPaintedChild();

    scene.updateNode(makePaintedView(2, makeRect(1, 2, 30, 40), red()));

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 1U);
    expectPrimitive(snapshot[0], makeRect(1, 2, 30, 40), kRedArgb);
    EXPECT_NE(scene.dump().find("View #2 frame=(1.00, 2.00, 30.00, 40.00)"), std::string::npos);
}

TEST(RetainedSceneTest, UpdateCanDropABackgroundColor) {
    RetainedScene scene = sceneWithPaintedChild();

    scene.updateNode(makeView(2, makeRect(10, 20, 200, 100)));

    EXPECT_TRUE(scene.snapshot().empty());
    EXPECT_EQ(scene.dump().find("backgroundColor"), std::string::npos);
}

TEST(RetainedSceneTest, NodesWithoutAMeaningfulBackgroundColorAreNotPainted) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeView(2, makeRect(0, 0, 10, 10)));
    addChild(scene, kSurfaceTag, makePaintedView(3, makeRect(0, 0, 10, 10), invisibleBlue()));
    addChild(scene, kSurfaceTag, makePaintedView(4, makeRect(0, 0, 10, 10), blue()));

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_EQ(snapshot[0].backgroundColorArgb, kBlueArgb);
}

TEST(RetainedSceneTest, RemoveDetachesTheChildAndLeavesItAsItsOwnRoot) {
    RetainedScene scene = sceneWithPaintedChild();

    scene.removeChild(kSurfaceTag, makePaintedView(2, makeRect(10, 20, 200, 100), blue()));

    EXPECT_EQ(scene.dump(), "RootView #1 frame=(0.00, 0.00, 800.00, 600.00)\n"
                            "View #2 frame=(10.00, 20.00, 200.00, 100.00) backgroundColor=rgba(51, 102, 204, 1)\n");
}

TEST(RetainedSceneTest, ReparentingRecomposesTheAbsoluteOrigin) {
    RetainedScene scene = sceneWithPaintedChild();
    const ShadowView secondParent = makeView(3, makeRect(100, 200, 400, 300));
    const ShadowView moved = makePaintedView(2, makeRect(10, 20, 200, 100), blue());

    scene.createNode(secondParent);
    scene.insertChild(kSurfaceTag, secondParent, 1);
    scene.removeChild(kSurfaceTag, moved);
    scene.insertChild(3, moved, 0);

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 1U);
    expectPrimitive(snapshot[0], makeRect(110, 220, 200, 100), kBlueArgb);
}

TEST(RetainedSceneTest, InsertPlacesTheChildAtTheRequestedIndex) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 100, .height = 100});

    const ShadowView first = makePaintedView(2, makeRect(0, 0, 1, 1), blue());
    const ShadowView second = makePaintedView(3, makeRect(0, 0, 2, 2), red());
    const ShadowView third = makePaintedView(4, makeRect(0, 0, 3, 3), blue());

    scene.createNode(first);
    scene.insertChild(kSurfaceTag, first, 0);
    scene.createNode(second);
    scene.insertChild(kSurfaceTag, second, 1);
    scene.createNode(third);
    scene.insertChild(kSurfaceTag, third, 1);

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 3U);
    EXPECT_FLOAT_EQ(snapshot[0].frame.size.width, 1);
    EXPECT_FLOAT_EQ(snapshot[1].frame.size.width, 3);
    EXPECT_FLOAT_EQ(snapshot[2].frame.size.width, 2);
}

TEST(RetainedSceneTest, InsertClampsAnIndexOutsideTheChildRange) {
    RetainedScene scene = sceneWithPaintedChild();

    const ShadowView appended = makePaintedView(3, makeRect(0, 0, 3, 3), red());
    const ShadowView prepended = makePaintedView(4, makeRect(0, 0, 4, 4), red());

    scene.createNode(appended);
    scene.insertChild(kSurfaceTag, appended, 99);
    scene.createNode(prepended);
    scene.insertChild(kSurfaceTag, prepended, -5);

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 3U);
    EXPECT_FLOAT_EQ(snapshot[0].frame.size.width, 4);
    EXPECT_FLOAT_EQ(snapshot[1].frame.size.width, 200);
    EXPECT_FLOAT_EQ(snapshot[2].frame.size.width, 3);
}

TEST(RetainedSceneTest, ADeletedNodeStillReferencedByItsParentIsSkipped) {
    RetainedScene scene = sceneWithPaintedChild();

    scene.deleteNode(2);

    EXPECT_TRUE(scene.snapshot().empty());
    EXPECT_EQ(scene.dump(), "RootView #1 frame=(0.00, 0.00, 800.00, 600.00)\n");
}

TEST(RetainedSceneTest, InsertUnderAnUnknownParentLeavesTheChildUnreachable) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 100, .height = 100});

    const ShadowView orphan = makePaintedView(2, makeRect(0, 0, 5, 5), blue());

    scene.createNode(orphan);
    scene.insertChild(404, orphan, 0);

    EXPECT_TRUE(scene.snapshot().empty());
    EXPECT_EQ(scene.dump(), "RootView #1 frame=(0.00, 0.00, 100.00, 100.00)\n");
}

TEST(RetainedSceneTest, RemoveToleratesAnUnknownParentAndAnUnknownChild) {
    RetainedScene scene = sceneWithPaintedChild();

    scene.removeChild(404, makeView(2, makeRect(10, 20, 200, 100)));
    scene.removeChild(kSurfaceTag, makeView(505, makeRect(0, 0, 1, 1)));

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 1U);
    expectPrimitive(snapshot[0], makeRect(10, 20, 200, 100), kBlueArgb);
    EXPECT_EQ(scene.dump(), "RootView #1 frame=(0.00, 0.00, 800.00, 600.00)\n"
                            "View #2 frame=(10.00, 20.00, 200.00, 100.00) backgroundColor=rgba(51, 102, 204, 1)\n");
}

TEST(RetainedSceneTest, ANodeWithoutAComponentNameDumpsAnEmptyName) {
    RetainedScene scene;
    ShadowView nameless;

    nameless.tag = 7;
    scene.createNode(nameless);

    EXPECT_EQ(scene.dump(), " #7 frame=(0.00, 0.00, -1.00, -1.00)\n");
}

TEST(RetainedSceneTest, RootsAreOrderedByTagRegardlessOfCreationOrder) {
    RetainedScene scene;

    scene.createSurfaceRoot(3, Size{.width = 30, .height = 30});
    scene.createSurfaceRoot(2, Size{.width = 20, .height = 20});

    EXPECT_EQ(scene.dump(), "RootView #2 frame=(0.00, 0.00, 20.00, 20.00)\n"
                            "RootView #3 frame=(0.00, 0.00, 30.00, 30.00)\n");
}

TEST(RetainedSceneTest, ANodeWithoutATransformCarriesTheIdentityMatrixAndNoClips) {
    const RetainedScene scene = sceneWithPaintedChild();
    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 1U);
    expectMatrix(snapshot[0].matrix, 1, 1, 0, 0);
    EXPECT_TRUE(snapshot[0].clips.empty());
}

TEST(RetainedSceneTest, ATranslucentParentAndATranslucentLeafEachCompositeAsALayer) {
    RetainedScene scene;
    const std::shared_ptr<ViewProps> parentProps = propsWithBackground(blue());
    const std::shared_ptr<ViewProps> childProps = propsWithBackground(red());

    parentProps->opacity = 0.5;
    childProps->opacity = 0.5;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeStyledView(2, makeRect(0, 0, 100, 100), parentProps));
    addChild(scene, 2, makeStyledView(3, makeRect(0, 0, 50, 50), childProps));

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 2U);
    EXPECT_EQ(snapshot[0].backgroundColorArgb, kBlueArgb);
    EXPECT_EQ(layerOpacities(snapshot[0]), std::vector<float>{0.5F});
    EXPECT_EQ(snapshot[0].closesLayers, 0U);
    EXPECT_EQ(snapshot[1].backgroundColorArgb, kRedArgb);
    EXPECT_EQ(layerOpacities(snapshot[1]), std::vector<float>{0.5F});
    EXPECT_EQ(snapshot[1].closesLayers, 2U);
}

TEST(RetainedSceneTest, NestedTranslucentSubtreesOpenOutermostFirstAndCloseTogether) {
    RetainedScene scene;
    const std::shared_ptr<ViewProps> outer = std::make_shared<ViewProps>();
    const std::shared_ptr<ViewProps> inner = std::make_shared<ViewProps>();

    outer->opacity = 0.5;
    inner->opacity = 0.25;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeStyledView(2, makeRect(0, 0, 200, 200), outer));
    addChild(scene, 2, makeStyledView(3, makeRect(0, 0, 100, 100), inner));
    addChild(scene, 3, makeStyledView(4, makeRect(0, 0, 50, 50), propsWithBackground(red())));

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_EQ(snapshot[0].backgroundColorArgb, kRedArgb);
    EXPECT_EQ(layerOpacities(snapshot[0]), (std::vector<float>{0.5F, 0.25F}));
    EXPECT_EQ(snapshot[0].closesLayers, 2U);
}

TEST(RetainedSceneTest, AnOpacityLayerCoversWhatItsSubtreePaintsInsideItsClips) {
    const auto boundsOf = [](const auto& style, bool isClipped) {
        RetainedScene scene;
        const std::shared_ptr<ViewProps> clip = std::make_shared<ViewProps>();
        const std::shared_ptr<ViewProps> card = propsWithBackground(blue());

        clip->yogaStyle.setOverflow(isClipped ? yoga::Overflow::Hidden : yoga::Overflow::Visible);
        card->opacity = 0.5;
        style(*card);
        scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
        addChild(scene, kSurfaceTag, makeStyledView(2, makeRect(100, 100, 100, 100), clip));
        addChild(scene, 2, makeStyledView(3, makeRect(20, 20, 40, 20), card));
        addChild(scene, 3, makePaintedView(4, makeRect(30, 10, 100, 10), red()));

        return scene.snapshot().front().opensLayers.front().bounds;
    };
    const auto plain = [](ViewProps&) {};

    // One point of slack on every side for antialiasing; the child ends at 130 of the card.
    EXPECT_EQ(boundsOf(plain, false), makeRect(119, 119, 132, 22));
    EXPECT_EQ(boundsOf(plain, true), makeRect(119, 119, 81, 22));
    EXPECT_EQ(boundsOf([](ViewProps& props) { props.yogaStyle.setOverflow(yoga::Overflow::Hidden); }, false),
              makeRect(119, 119, 42, 22));
    EXPECT_EQ(boundsOf([](ViewProps& props) { props.transform = Transform::Scale(2, 2, 1); }, false),
              makeRect(99, 109, 262, 42));
    EXPECT_EQ(boundsOf(
                  [](ViewProps& props) {
                      props.boxShadow = {facebook::react::BoxShadow{
                          .offsetX = 0, .offsetY = 30, .blurRadius = 4, .spreadDistance = 2, .color = red()}};
                  },
                  false),
              makeRect(111, 119, 140, 60));
}

TEST(RetainedSceneTest, AnOpacityLayerFollowsWhatAnAnimationMovesOrFades) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makePaintedView(2, makeRect(100, 100, 40, 20), blue()));
    addChild(scene, 2, makePaintedView(3, makeRect(0, 0, 10, 10), red()));
    EXPECT_TRUE(scene.snapshot().front().opensLayers.empty());

    scene.applyAnimatedProps(2, folly::dynamic::object("opacity", 0.5));
    EXPECT_EQ(scene.snapshot().front().opensLayers.front().bounds, makeRect(99, 99, 42, 22));

    scene.applyAnimatedProps(
        3, folly::dynamic::object("transform", folly::dynamic::array(folly::dynamic::object("translateX", 200))));
    EXPECT_EQ(scene.snapshot().front().opensLayers.front().bounds, makeRect(99, 99, 212, 22));
}

TEST(RetainedSceneTest, NoLayerOpensForASubtreeThatPaintsNothingOrForAnInvisibleOrOpaqueParent) {
    RetainedScene scene;
    const std::shared_ptr<ViewProps> translucent = std::make_shared<ViewProps>();
    const std::shared_ptr<ViewProps> invisible = std::make_shared<ViewProps>();

    translucent->opacity = 0.5;
    invisible->opacity = 0.0;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeStyledView(2, makeRect(0, 0, 100, 100), translucent));
    addChild(scene, 2, makeStyledView(3, makeRect(0, 0, 50, 50), std::make_shared<ViewProps>()));
    addChild(scene, kSurfaceTag, makeStyledView(4, makeRect(0, 0, 100, 100), invisible));
    addChild(scene, 4, makeStyledView(5, makeRect(0, 0, 50, 50), propsWithBackground(red())));
    addChild(scene, kSurfaceTag, makeStyledView(6, makeRect(0, 0, 100, 100), propsWithBackground(blue())));
    addChild(scene, 6, makeStyledView(7, makeRect(0, 0, 50, 50), propsWithBackground(red())));

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 2U);
    EXPECT_EQ(snapshot[0].tag, 6);
    EXPECT_TRUE(snapshot[0].opensLayers.empty());
    EXPECT_EQ(snapshot[1].closesLayers, 0U);
}

TEST(RetainedSceneTest, AZeroOpacitySubtreePaintsNothing) {
    RetainedScene scene;
    const std::shared_ptr<ViewProps> parentProps = propsWithBackground(blue());

    auto blur = std::make_shared<react_native_linux::BackdropProps>();
    blur->backdropSigma = 8;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeStyledView(2, makeRect(0, 0, 100, 100), parentProps));
    addChild(scene, 2, makePaintedView(3, makeRect(0, 0, 50, 50), red()));
    addChild(scene, 2, makeStyledView(4, makeRect(0, 0, 50, 50), blur));
    ASSERT_EQ(scene.snapshot().size(), 3U);
    scene.takeDamage();

    auto invisible = propsWithBackground(blue());
    invisible->opacity = 0;
    scene.updateNode(makeStyledView(2, makeRect(0, 0, 100, 100), invisible));
    EXPECT_FALSE(scene.takeDamage().empty());
    EXPECT_TRUE(scene.snapshot().empty());
}

TEST(RetainedSceneTest, BorderRadiiAreClampedSoAdjacentCornersDoNotOverlap) {
    const std::shared_ptr<ViewProps> viewProps = propsWithBackground(blue());

    viewProps->borderRadii.all = ValueUnit{200.0F, UnitType::Point};

    const SceneSnapshot snapshot = snapshotOfSingleChild(viewProps, makeRect(0, 0, 150, 60));

    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_FLOAT_EQ(snapshot[0].borderRadii.topLeft.horizontal, 30);
    EXPECT_FLOAT_EQ(snapshot[0].borderRadii.topLeft.vertical, 30);
    EXPECT_FLOAT_EQ(snapshot[0].borderRadii.bottomRight.horizontal, 30);
    EXPECT_FLOAT_EQ(snapshot[0].borderRadii.bottomRight.vertical, 30);
}

TEST(RetainedSceneTest, PerCornerBorderRadiiOverrideTheShorthand) {
    const std::shared_ptr<ViewProps> viewProps = propsWithBackground(blue());

    viewProps->borderRadii.all = ValueUnit{8.0F, UnitType::Point};
    viewProps->borderRadii.topLeft = ValueUnit{20.0F, UnitType::Point};

    const SceneSnapshot snapshot = snapshotOfSingleChild(viewProps, makeRect(0, 0, 200, 200));

    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_FLOAT_EQ(snapshot[0].borderRadii.topLeft.horizontal, 20);
    EXPECT_FLOAT_EQ(snapshot[0].borderRadii.topRight.horizontal, 8);
    EXPECT_FLOAT_EQ(snapshot[0].borderRadii.bottomLeft.vertical, 8);
    EXPECT_FLOAT_EQ(snapshot[0].borderRadii.bottomRight.vertical, 8);
}

TEST(RetainedSceneTest, BorderWidthsAndColorsAreReadPerSide) {
    const std::shared_ptr<ViewProps> viewProps = propsWithBackground(blue());

    viewProps->yogaStyle.setBorder(yoga::Edge::Left, yoga::StyleLength::points(1));
    viewProps->yogaStyle.setBorder(yoga::Edge::Top, yoga::StyleLength::points(2));
    viewProps->yogaStyle.setBorder(yoga::Edge::Right, yoga::StyleLength::points(3));
    viewProps->yogaStyle.setBorder(yoga::Edge::Bottom, yoga::StyleLength::points(4));
    viewProps->borderColors.left = red();
    viewProps->borderColors.top = blue();

    const SceneSnapshot snapshot = snapshotOfSingleChild(viewProps, makeRect(0, 0, 100, 100));

    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_FLOAT_EQ(snapshot[0].borderWidths.left, 1);
    EXPECT_FLOAT_EQ(snapshot[0].borderWidths.top, 2);
    EXPECT_FLOAT_EQ(snapshot[0].borderWidths.right, 3);
    EXPECT_FLOAT_EQ(snapshot[0].borderWidths.bottom, 4);
    EXPECT_EQ(snapshot[0].borderColorsArgb.left, kRedArgb);
    EXPECT_EQ(snapshot[0].borderColorsArgb.top, kBlueArgb);
    EXPECT_EQ(snapshot[0].borderColorsArgb.right, 0U);
    EXPECT_EQ(snapshot[0].borderColorsArgb.bottom, 0U);
}

TEST(RetainedSceneTest, ATranslucentNodePaintsItsBorderInsideItsOpacityLayer) {
    const std::shared_ptr<ViewProps> viewProps = std::make_shared<ViewProps>();

    viewProps->opacity = 0.5;
    viewProps->yogaStyle.setBorder(yoga::Edge::All, yoga::StyleLength::points(2));
    viewProps->borderColors.all = blue();

    const SceneSnapshot snapshot = snapshotOfSingleChild(viewProps, makeRect(0, 0, 100, 100));

    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_EQ(snapshot[0].backgroundColorArgb, 0U);
    EXPECT_EQ(snapshot[0].borderColorsArgb.left, kBlueArgb);
    EXPECT_EQ(layerOpacities(snapshot[0]), std::vector<float>{0.5F});
}

TEST(RetainedSceneTest, EachBorderSideAloneIsEnoughToPaintANode) {
    RetainedScene scene;
    const std::shared_ptr<ViewProps> transparentBorder = std::make_shared<ViewProps>();

    transparentBorder->yogaStyle.setBorder(yoga::Edge::All, yoga::StyleLength::points(5));
    transparentBorder->borderColors.all = invisibleBlue();

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeView(2, makeRect(0, 0, 10, 10)));
    addChild(scene, kSurfaceTag, makeStyledView(3, makeRect(0, 0, 10, 10), transparentBorder));

    Tag nextTag = 4;

    for (const yoga::Edge edge : {yoga::Edge::Bottom, yoga::Edge::Right, yoga::Edge::Top, yoga::Edge::Left}) {
        const std::shared_ptr<ViewProps> viewProps = std::make_shared<ViewProps>();

        viewProps->yogaStyle.setBorder(edge, yoga::StyleLength::points(3));
        viewProps->borderColors.all = red();
        addChild(scene, kSurfaceTag, makeStyledView(nextTag, makeRect(0, 0, 10, 10), viewProps));
        nextTag++;
    }

    EXPECT_EQ(scene.snapshot().size(), 4U);
}

TEST(RetainedSceneTest, ABackgroundImageGradientTravelsToThePrimitiveWithTheInheritedOpacity) {
    const std::shared_ptr<ViewProps> viewProps = propsWithGradients({blueToRedGradient()});

    viewProps->opacity = 0.5;

    const SceneSnapshot snapshot = snapshotOfSingleChild(viewProps, makeRect(0, 0, 120, 80));

    ASSERT_EQ(snapshot.size(), 1U);
    ASSERT_EQ(snapshot[0].backgroundImage.size(), 1U);
    EXPECT_TRUE(snapshot[0].backgroundImage.front() == facebook::react::BackgroundImage{blueToRedGradient()});
    EXPECT_FLOAT_EQ(snapshot[0].backgroundImageOpacity, 1.0F);
    EXPECT_EQ(layerOpacities(snapshot[0]), std::vector<float>{0.5F});
    EXPECT_EQ(snapshot[0].backgroundColorArgb, 0U);
}

TEST(RetainedSceneTest, ANodeWithoutABackgroundImageCarriesNoGradientLayers) {
    const SceneSnapshot snapshot = snapshotOfSingleChild(propsWithBackground(blue()), makeRect(0, 0, 40, 40));

    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_TRUE(snapshot[0].backgroundImage.empty());
    EXPECT_FLOAT_EQ(snapshot[0].backgroundImageOpacity, 1.0F);
}

TEST(RetainedSceneTest, AGradientAloneIsEnoughToPaintAndDamageANodeButAnEmptyListIsNot) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    scene.takeDamage();
    addChild(scene, kSurfaceTag, makeStyledView(2, makeRect(0, 0, 40, 40), propsWithGradients({})));
    addChild(scene, kSurfaceTag,
             makeStyledView(3, makeRect(10, 20, 200, 100), propsWithGradients({blueToRedGradient()})));

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_EQ(snapshot[0].backgroundImage.size(), 1U);
    expectRect(boundsOf(scene.takeDamage()), makeRect(10, 20, 200, 100));
}

TEST(RetainedSceneTest, ATransformIsAppliedAboutTheCenterOfTheAbsoluteFrame) {
    const std::shared_ptr<ViewProps> viewProps = propsWithBackground(blue());

    viewProps->transform = Transform::Scale(2, 2, 1);

    const SceneSnapshot snapshot = snapshotOfSingleChild(viewProps, makeRect(100, 50, 200, 100));

    ASSERT_EQ(snapshot.size(), 1U);
    expectMatrix(snapshot[0].matrix, 2, 2, -200, -100);
    expectPrimitive(snapshot[0], makeRect(100, 50, 200, 100), kBlueArgb);
}

TEST(RetainedSceneTest, TransformsComposeFromAncestorToDescendant) {
    RetainedScene scene;
    const std::shared_ptr<ViewProps> parentProps = propsWithBackground(blue());
    const std::shared_ptr<ViewProps> childProps = propsWithBackground(red());

    parentProps->transform = Transform::Translate(30, 40, 0);
    childProps->transform = Transform::Scale(2, 2, 1);

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeStyledView(2, makeRect(10, 20, 200, 100), parentProps));
    addChild(scene, 2, makeStyledView(3, makeRect(5, 5, 50, 50), childProps));

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 2U);
    expectMatrix(snapshot[0].matrix, 1, 1, 30, 40);
    expectMatrix(snapshot[1].matrix, 2, 2, -10, -10);
}

TEST(RetainedSceneTest, OverflowHiddenClipsDescendantsToTheRoundedPaddingBox) {
    RetainedScene scene;
    const std::shared_ptr<ViewProps> clippingProps = propsWithBackground(blue());

    clippingProps->yogaStyle.setOverflow(yoga::Overflow::Hidden);
    clippingProps->borderRadii.all = ValueUnit{16.0F, UnitType::Point};
    clippingProps->borderRadii.topLeft = ValueUnit{28.0F, UnitType::Point};
    clippingProps->yogaStyle.setBorder(yoga::Edge::Left, yoga::StyleLength::points(6));
    clippingProps->yogaStyle.setBorder(yoga::Edge::Top, yoga::StyleLength::points(10));
    clippingProps->yogaStyle.setBorder(yoga::Edge::Right, yoga::StyleLength::points(4));
    clippingProps->yogaStyle.setBorder(yoga::Edge::Bottom, yoga::StyleLength::points(2));
    clippingProps->borderColors.all = blue();

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeStyledView(2, makeRect(20, 30, 200, 150), clippingProps));
    addChild(scene, 2, makePaintedView(3, makeRect(-5, -5, 400, 400), red()));

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 2U);
    EXPECT_TRUE(snapshot[0].clips.empty());
    ASSERT_EQ(snapshot[1].clips.size(), 1U);
    expectRect(snapshot[1].clips[0].frame, makeRect(26, 40, 190, 138));
    EXPECT_FLOAT_EQ(snapshot[1].clips[0].borderRadii.topLeft.horizontal, 22);
    EXPECT_FLOAT_EQ(snapshot[1].clips[0].borderRadii.topLeft.vertical, 18);
    expectMatrix(snapshot[1].clips[0].matrix, 1, 1, 0, 0);

    EXPECT_EQ(scene.findNodeAtPoint(kSurfaceTag, Point{.x = 55, .y = 35}).tag, 2);
    EXPECT_EQ(scene.findNodeAtPoint(kSurfaceTag, Point{.x = 29, .y = 41}).tag, 2);
    EXPECT_EQ(scene.findNodeAtPoint(kSurfaceTag, Point{.x = 36, .y = 46}).tag, 3);
    EXPECT_EQ(scene.findNodeAtPoint(kSurfaceTag, Point{.x = 24, .y = 34}).tag, kSurfaceTag);
}

TEST(RetainedSceneTest, OverflowHiddenClipsDescendantsToTheSquareOrCollapsedPaddingBox) {
    RetainedScene scene;
    const std::shared_ptr<ViewProps> clippingProps = propsWithBackground(blue());

    clippingProps->yogaStyle.setOverflow(yoga::Overflow::Hidden);
    clippingProps->yogaStyle.setBorder(yoga::Edge::All, yoga::StyleLength::points(8));

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeStyledView(2, makeRect(20, 30, 100, 100), clippingProps));
    addChild(scene, 2, makePaintedView(3, makeRect(0, 0, 100, 100), red()));

    EXPECT_EQ(scene.findNodeAtPoint(kSurfaceTag, Point{.x = 27, .y = 37}).tag, 2);
    EXPECT_EQ(scene.findNodeAtPoint(kSurfaceTag, Point{.x = 28, .y = 38}).tag, 3);

    scene.updateNode(makeStyledView(2, makeRect(20, 30, 8, 12), clippingProps));
    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 2U);
    ASSERT_EQ(snapshot[1].clips.size(), 1U);
    expectRect(snapshot[1].clips[0].frame, makeRect(28, 38, 0, 0));
    EXPECT_EQ(scene.findNodeAtPoint(kSurfaceTag, Point{.x = 24, .y = 34}).tag, 2);
}

TEST(RetainedSceneTest, AClipCarriesTheTransformOfTheClippingAncestor) {
    RetainedScene scene;
    const std::shared_ptr<ViewProps> clippingProps = std::make_shared<ViewProps>();

    clippingProps->yogaStyle.setOverflow(yoga::Overflow::Hidden);
    clippingProps->transform = Transform::Scale(2, 2, 1);

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeStyledView(2, makeRect(0, 0, 100, 100), clippingProps));
    addChild(scene, 2, makePaintedView(3, makeRect(10, 10, 10, 10), red()));

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 1U);
    ASSERT_EQ(snapshot[0].clips.size(), 1U);
    expectMatrix(snapshot[0].clips[0].matrix, 2, 2, -50, -50);
    expectMatrix(snapshot[0].matrix, 2, 2, -50, -50);
}

TEST(RetainedSceneDamageTest, ExpoBlurClampsIntensityAndFallsBackToDefaultTint) {
    facebook::react::RawPropsParser parser;
    parser.prepare<facebook::react::ExpoBlurProps>();
    facebook::react::ContextContainer context;
    const facebook::react::PropsParserContext propsContext{kSurfaceTag, context};
    facebook::react::RawProps high{folly::dynamic::object("intensity", 150)("tint", "unknown")};
    high.parse(parser);
    testing::internal::CaptureStderr();
    const facebook::react::ExpoBlurProps bright(propsContext, {}, high);
    EXPECT_NE(testing::internal::GetCapturedStderr().find("Unsupported tint unknown"), std::string::npos);
    EXPECT_EQ(bright.backdropSigma, 20);
    EXPECT_EQ(bright.backgroundColor, facebook::react::colorFromRGBA(255, 255, 255, 77));

    facebook::react::RawProps low{folly::dynamic::object("intensity", -1)("tint", "dark")};
    low.parse(parser);
    const facebook::react::ExpoBlurProps transparent(propsContext, bright, low);
    EXPECT_EQ(transparent.backdropSigma, 0);
    EXPECT_EQ(transparent.backgroundColor, facebook::react::colorFromRGBA(25, 25, 25, 0));

    facebook::react::RawProps invalid{folly::dynamic::object("intensity", std::numeric_limits<double>::quiet_NaN())};
    invalid.parse(parser);
    const facebook::react::ExpoBlurProps fallback(propsContext, {}, invalid);
    EXPECT_EQ(fallback.backdropSigma, 0);
    EXPECT_EQ(fallback.backgroundColor, facebook::react::colorFromRGBA(255, 255, 255, 0));
}

TEST(RetainedSceneDamageTest, ScreenChromeReadsItsRampAndClampsWhatItCannotDraw) {
    using react_native_linux::BackdropRamp;
    const auto context = std::make_shared<const facebook::react::ContextContainer>();
    const facebook::react::PropsParserContext propsContext{kSurfaceTag, *context};
    const facebook::react::ScreenChromeComponentDescriptor descriptor{
        {.eventDispatcher = {}, .contextContainer = context, .flavor = nullptr}};
    const auto read = [&](const facebook::react::Props::Shared& source, folly::dynamic values) {
        return std::static_pointer_cast<const facebook::react::ScreenChromeProps>(
            descriptor.cloneProps(propsContext, source, facebook::react::RawProps{std::move(values)}));
    };
    testing::internal::CaptureStderr();

    const auto defaults = read(nullptr, folly::dynamic::object("plateau", 0));
    EXPECT_EQ(defaults->backdropSigma, 18);
    EXPECT_EQ(defaults->backdropRamp, BackdropRamp{});

    const auto bottom = read(nullptr, folly::dynamic::object("position", "bottom")("radius", 500)("plateau", 2));
    EXPECT_EQ(bottom->backdropSigma, 200);
    EXPECT_EQ(bottom->backdropRamp, (BackdropRamp{.isBottom = true, .plateau = 1}));

    const auto kept = read(bottom, folly::dynamic::object("radius", std::numeric_limits<double>::quiet_NaN())(
                                       "plateau", std::numeric_limits<double>::quiet_NaN()));
    EXPECT_EQ(kept->backdropSigma, 0);
    EXPECT_EQ(kept->backdropRamp, (BackdropRamp{.isBottom = true}));

    const auto styled = read(nullptr, folly::dynamic::object("position", "absolute"));
    EXPECT_EQ(styled->yogaStyle.positionType(), facebook::yoga::PositionType::Absolute);
    EXPECT_EQ(styled->backdropRamp, BackdropRamp{});

    EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
}

TEST(RetainedSceneDamageTest, OnlyOpacityLayersThatHoldABackdropAreCounted) {
    RetainedScene scene;
    const Rect frame = makeRect(0, 0, 80, 40);
    const auto translucent = std::make_shared<ViewProps>();
    translucent->opacity = 0.5;
    translucent->backgroundColor = blue();
    auto blur = std::make_shared<react_native_linux::BackdropProps>();
    blur->backdropSigma = 8;
    blur->backdropRamp = react_native_linux::BackdropRamp{.isBottom = true};
    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 200, .height = 200});
    addChild(scene, kSurfaceTag, makeStyledView(2, frame, translucent));
    addChild(scene, 2, makeStyledView(4, frame, blur));
    addChild(scene, 2, makeStyledView(3, frame, translucent));
    const auto snapshot = scene.snapshot();
    ASSERT_EQ(snapshot.size(), 3U);
    EXPECT_EQ(snapshot[0].backdropLayers, 1U);
    EXPECT_EQ(snapshot[1].backdropLayers, 0U);
    EXPECT_EQ(snapshot[2].backdropRamp, blur->backdropRamp);
}

TEST(RetainedSceneDamageTest, BackdropAlonePaintsAndDamagesItsFrameUntilRemoved) {
    RetainedScene scene;
    const Rect frame = makeRect(12, 14, 80, 40);
    auto blur = std::make_shared<react_native_linux::BackdropProps>();
    blur->backdropSigma = 8;
    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 200, .height = 200});
    addChild(scene, kSurfaceTag, makeStyledView(2, frame, blur));
    const auto snapshot = scene.snapshot();
    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_EQ(snapshot.front().backdropSigma, 8);
    scene.takeDamage();
    scene.updateNode(makeStyledView(2, frame, std::make_shared<ViewProps>()));
    EXPECT_TRUE(scene.snapshot().empty());
    const auto damage = scene.takeDamage();
    ASSERT_FALSE(damage.empty());
    expectRect(boundsOf(damage), frame);
}

TEST(RetainedSceneDamageTest, BackdropIncludesTheWholeHaloWhenOnlyTheAntialiasOutsetTouchesIt) {
    const SceneSnapshot scene{{.frame = makeRect(20.5F, 30.25F, 20, 10), .backdropSigma = 2}};
    const Rect edge = makeRect(11, 30, 1.25F, 1);
    const SceneDamage damage = expandBackdropDamage(scene, {edge});

    ASSERT_EQ(damage.size(), 2U);
    expectRect(damage.back(), makeRect(13, 23, 35, 25));
    const SceneDamage disjoint{makeRect(11, 30, 1, 1)};
    EXPECT_EQ(expandBackdropDamage(scene, disjoint), disjoint);
    EXPECT_TRUE(expandBackdropDamage(scene, {}).empty());
}

TEST(RetainedSceneDamageTest, BackdropUsesTheLargestScaleAndTheClippedTransformedBounds) {
    const SceneSnapshot scene{{.frame = makeRect(0, 0, 10, 10),
                               .matrix = {.scaleX = 0, .skewX = -2, .translateX = 50, .skewY = 3, .scaleY = 0},
                               .clips = {{.frame = makeRect(40, 0, 20, 40)}},
                               .backdropSigma = 1.5F}};
    const SceneDamage damage = expandBackdropDamage(scene, {makeRect(26, 10, 1, 1)});

    ASSERT_EQ(damage.size(), 2U);
    expectRect(damage.back(), makeRect(25, -15, 40, 60));
}

TEST(RetainedSceneDamageTest, ABackdropRotatedByFortyFiveDegreesIncludesTheKernelCorners) {
    constexpr float diagonal = 0.70710678F;
    const SceneSnapshot scene{{.frame = makeRect(0, 0, 10, 10),
                               .matrix = {.scaleX = diagonal,
                                          .skewX = -diagonal,
                                          .translateX = 20,
                                          .skewY = diagonal,
                                          .scaleY = diagonal,
                                          .translateY = 20},
                               .backdropSigma = 2}};
    const SceneDamage damage = expandBackdropDamage(scene, {makeRect(3, 20, 1, 1)});
    ASSERT_EQ(damage.size(), 2U);
    expectRect(damage.back(), makeRect(2, 10, 36, 35));
}

TEST(RetainedSceneDamageTest, ReachesEarlierBackdropsThroughTouchingHalosButSkipsZeroAndClippedOutBlurs) {
    const SceneSnapshot scene{
        {.frame = makeRect(40, 20, 10, 10), .backdropSigma = 2},
        {.frame = makeRect(20, 20, 10, 10), .backdropSigma = 2},
        {.frame = makeRect(0, 0, 200, 200)},
        {.frame = makeRect(5, 5, 5, 5), .clips = {{.frame = makeRect(60, 60, 5, 5)}}, .backdropSigma = 20}};
    const SceneDamage damage = expandBackdropDamage(scene, {makeRect(15, 20, 1, 1)});

    ASSERT_EQ(damage.size(), 3U);
    expectRect(boundsOf(damage), makeRect(13, 13, 44, 24));
}

TEST(RetainedSceneDamageTest, RechecksHalosAfterTheDamageListCollapsesAcrossAGap) {
    const SceneSnapshot scene{{.frame = makeRect(50, 25, 10, 10), .backdropSigma = 2},
                              {.frame = makeRect(10, 20, 10, 10), .backdropSigma = 2}};
    SceneDamage pending(7, makeRect(10, 25, 1, 1));
    pending.push_back(makeRect(90, 25, 1, 1));
    const SceneDamage damage = expandBackdropDamage(scene, pending);

    ASSERT_EQ(damage.size(), 2U);
    expectRect(boundsOf(damage), makeRect(3, 13, 88, 29));
}

TEST(RetainedSceneDamageTest, ANewSurfaceRootDamagesTheWholeSurface) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});

    const SceneDamage damage = scene.takeDamage();

    ASSERT_EQ(damage.size(), 1U);
    expectRect(damage[0], makeRect(0, 0, 800, 600));
}

TEST(RetainedSceneDamageTest, TakingTheDamageClearsIt) {
    RetainedScene scene = sceneWithPaintedChild();

    EXPECT_FALSE(scene.takeDamage().empty());
    EXPECT_TRUE(scene.takeDamage().empty());
}

TEST(RetainedSceneDamageTest, CreatingANodeDamagesWhereItStands) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    scene.takeDamage();
    scene.createNode(makePaintedView(2, makeRect(10, 20, 30, 40), blue()));

    const SceneDamage damage = scene.takeDamage();

    ASSERT_EQ(damage.size(), 1U);
    expectRect(damage[0], makeRect(10, 20, 30, 40));
}

TEST(RetainedSceneDamageTest, InsertingAChildDamagesTheOldAndTheNewPosition) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makePaintedView(2, makeRect(100, 200, 400, 300), blue()));

    const ShadowView child = makePaintedView(3, makeRect(10, 20, 50, 60), red());

    scene.createNode(child);
    scene.takeDamage();
    scene.insertChild(2, child, 0);

    const SceneDamage damage = scene.takeDamage();

    ASSERT_EQ(damage.size(), 2U);
    expectRect(damage[0], makeRect(10, 20, 50, 60));
    expectRect(damage[1], makeRect(110, 220, 50, 60));
}

TEST(RetainedSceneDamageTest, MovingANodeDamagesTheOldAndTheNewPosition) {
    const SceneDamage damage = damageAfterUpdatingPaintedChild(makeRect(300, 400, 50, 60));

    ASSERT_EQ(damage.size(), 2U);
    expectRect(damage[0], makeRect(10, 20, 200, 100));
    expectRect(damage[1], makeRect(300, 400, 50, 60));
}

TEST(RetainedSceneDamageTest, AColorOnlyChangeDamagesThePrimitiveBoundsTwice) {
    const SceneDamage damage = damageAfterUpdatingPaintedChild(makeRect(10, 20, 200, 100));

    ASSERT_EQ(damage.size(), 2U);
    expectRect(damage[0], makeRect(10, 20, 200, 100));
    expectRect(damage[1], makeRect(10, 20, 200, 100));
}

TEST(RetainedSceneDamageTest, RemovingAChildDamagesBothPlacesItOccupies) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeView(2, makeRect(100, 200, 400, 300)));

    const ShadowView child = makePaintedView(3, makeRect(10, 20, 50, 60), red());

    addChild(scene, 2, child);
    scene.takeDamage();
    scene.removeChild(2, child);

    const SceneDamage removal = scene.takeDamage();

    ASSERT_EQ(removal.size(), 2U);
    expectRect(removal[0], makeRect(110, 220, 50, 60));
    expectRect(removal[1], makeRect(10, 20, 50, 60));

    scene.deleteNode(3);

    const SceneDamage deletion = scene.takeDamage();

    ASSERT_EQ(deletion.size(), 1U);
    expectRect(deletion[0], makeRect(10, 20, 50, 60));
}

TEST(RetainedSceneDamageTest, DeletingAnUnknownNodeDamagesNothing) {
    RetainedScene scene = sceneWithPaintedChild();

    scene.takeDamage();
    scene.deleteNode(404);

    EXPECT_TRUE(scene.takeDamage().empty());
}

TEST(RetainedSceneDamageTest, UpdatingANodeThatPaintsNothingDamagesNothing) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeView(2, makeRect(0, 0, 50, 50)));
    scene.takeDamage();
    scene.updateNode(makeView(2, makeRect(10, 10, 50, 50)));

    EXPECT_TRUE(scene.takeDamage().empty());
}

TEST(RetainedSceneDamageTest, ATransformIsMappedIntoTheDamageBounds) {
    RetainedScene scene;
    const std::shared_ptr<ViewProps> viewProps = propsWithBackground(blue());

    viewProps->transform = Transform::Scale(2, 2, 1);

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    scene.takeDamage();
    addChild(scene, kSurfaceTag, makeStyledView(2, makeRect(100, 50, 200, 100), viewProps));

    const SceneDamage damage = scene.takeDamage();

    ASSERT_FALSE(damage.empty());
    expectRect(boundsOf(damage), makeRect(0, 0, 400, 200));
}

TEST(RetainedSceneDamageTest, AnAncestorClipCutsTheDamageBounds) {
    RetainedScene scene = sceneWithClippingParent(propsWithBackground(blue()), makeRect(25, 35, 200, 150));

    scene.takeDamage();
    addChild(scene, 2, makePaintedView(3, makeRect(10, 10, 400, 400), red()));

    const SceneDamage damage = scene.takeDamage();

    ASSERT_FALSE(damage.empty());
    expectRect(damage.back(), makeRect(35, 45, 190, 140));
}

TEST(RetainedSceneDamageTest, APrimitiveEntirelyOutsideItsClipDamagesNothing) {
    RetainedScene scene = sceneWithClippingParent(std::make_shared<ViewProps>(), makeRect(0, 0, 100, 100));

    const ShadowView hidden = makePaintedView(3, makeRect(200, 200, 50, 50), red());

    addChild(scene, 2, hidden);
    scene.takeDamage();
    scene.updateNode(hidden);

    EXPECT_TRUE(scene.takeDamage().empty());
}

TEST(RetainedSceneDamageTest, AParentUpdateDamagesItsWholeSubtree) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeView(2, makeRect(0, 0, 300, 300)));
    addChild(scene, 2, makePaintedView(3, makeRect(10, 10, 50, 50), blue()));
    addChild(scene, 2, makePaintedView(4, makeRect(100, 100, 50, 50), red()));
    scene.takeDamage();
    scene.updateNode(makeView(2, makeRect(200, 0, 300, 300)));

    const SceneDamage damage = scene.takeDamage();

    ASSERT_EQ(damage.size(), 2U);
    expectRect(damage[0], makeRect(10, 10, 140, 140));
    expectRect(damage[1], makeRect(210, 10, 140, 140));
}

TEST(RetainedSceneDamageTest, ANodeUnderAMissingParentIsMeasuredFromTheRoot) {
    RetainedScene scene;
    const ShadowView orphan = makePaintedView(2, makeRect(5, 6, 7, 8), blue());

    scene.createNode(orphan);
    scene.takeDamage();
    scene.insertChild(404, orphan, 0);

    const SceneDamage damage = scene.takeDamage();

    ASSERT_EQ(damage.size(), 2U);
    expectRect(damage[1], makeRect(5, 6, 7, 8));
}

TEST(RetainedSceneDamageTest, TheNinthRectangleCollapsesTheListIntoItsBoundingRectangle) {
    RetainedScene scene = sceneWithPaintedChild();

    scene.takeDamage();

    for (int step = 0; step < 5; ++step) {
        scene.updateNode(makePaintedView(2, makeRect(static_cast<float>(step) * 100, 0, 10, 10), blue()));
    }

    const SceneDamage damage = scene.takeDamage();

    ASSERT_EQ(damage.size(), 2U);
    expectRect(damage[0], makeRect(0, 0, 310, 120));
    expectRect(damage[1], makeRect(400, 0, 10, 10));
}

TEST(RetainedSceneDamageTest, MergingDamageFollowsTheSameCapPolicy) {
    SceneDamage damage;
    SceneDamage additions;

    for (int step = 0; step < 5; ++step) {
        additions.push_back(makeRect(static_cast<float>(step) * 10, 0, 5, 5));
    }

    react_native_linux::mergeDamage(damage, additions);

    EXPECT_EQ(damage.size(), 5U);

    react_native_linux::mergeDamage(damage, additions);

    ASSERT_EQ(damage.size(), 2U);
    expectRect(damage[0], makeRect(0, 0, 45, 5));
    expectRect(damage[1], makeRect(40, 0, 5, 5));
}

SceneSnapshot snapshotOfParagraph(const ShadowView& paragraphView) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, paragraphView);

    return scene.snapshot();
}

TEST(RetainedSceneTextTest, ParagraphStateBecomesTheTextOnTheNode) {
    const SceneSnapshot snapshot = snapshotOfParagraph(makeParagraph(2, makeRect(40, 60, 300, 48), "Hello Linux", 2));

    ASSERT_EQ(snapshot.size(), 1U);
    ASSERT_TRUE(snapshot[0].text.has_value());
    EXPECT_EQ(snapshot[0].text.value().attributedString->getString(), "Hello Linux");
    EXPECT_EQ(snapshot[0].text.value().paragraphAttributes.maximumNumberOfLines, 2);
    expectRect(snapshot[0].text.value().frame, makeRect(40, 60, 300, 48));
    expectPrimitive(snapshot[0], makeRect(40, 60, 300, 48), 0);
}

TEST(RetainedSceneTextTest, TextIsLaidOutInTheContentBoxRatherThanTheFrame) {
    ShadowView paragraphView = makeParagraph(2, makeRect(40, 60, 300, 48), "inset", 0);

    paragraphView.layoutMetrics.contentInsets =
        facebook::react::EdgeInsets{.left = 10, .top = 4, .right = 6, .bottom = 2};

    const SceneSnapshot snapshot = snapshotOfParagraph(paragraphView);

    ASSERT_EQ(snapshot.size(), 1U);
    ASSERT_TRUE(snapshot[0].text.has_value());
    expectRect(snapshot[0].text.value().frame, makeRect(50, 64, 284, 42));
    expectRect(snapshot[0].frame, makeRect(40, 60, 300, 48));
}

TEST(RetainedSceneTextTest, TextIsPaintedWithoutABackgroundColorOrABorder) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeView(2, makeRect(0, 0, 100, 20)));
    addChild(scene, kSurfaceTag, makeParagraph(3, makeRect(0, 40, 100, 20), "painted", 0));

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 1U);
    expectRect(snapshot[0].frame, makeRect(0, 40, 100, 20));
}

TEST(RetainedSceneTextTest, ANodeWithoutParagraphStateCarriesNoText) {
    RetainedScene scene = sceneWithPaintedChild();
    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_FALSE(snapshot[0].text.has_value());
}

TEST(RetainedSceneTextTest, AnEmptyAttributedStringPaintsNothing) {
    EXPECT_TRUE(snapshotOfParagraph(makeParagraph(2, makeRect(40, 60, 300, 48), "", 0)).empty());
}

TEST(RetainedSceneTextTest, UpdateReplacesTheAttributedStringInPlace) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeParagraph(2, makeRect(40, 60, 300, 48), "before", 0));
    scene.updateNode(makeParagraph(2, makeRect(40, 60, 300, 48), "after", 0));

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 1U);
    ASSERT_TRUE(snapshot[0].text.has_value());
    EXPECT_EQ(snapshot[0].text.value().attributedString->getString(), "after");
}

/**
 * A half-opaque parent with nothing of its own to paint, so the only primitive a snapshot produces is the child's
 * and every colour on it carries the inherited opacity.
 */
RetainedScene sceneWithTranslucentParent() {
    const std::shared_ptr<ViewProps> translucent = std::make_shared<ViewProps>();

    translucent->opacity = 0.5;

    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeStyledView(2, makeRect(0, 0, 400, 200), translucent));

    return scene;
}

TEST(RetainedSceneTextTest, ATranslucentAncestorFadesTextAsALayerRatherThanThroughItsFragmentColors) {
    RetainedScene scene = sceneWithTranslucentParent();

    addChild(scene, 2, makeParagraph(3, makeRect(0, 0, 400, 40), "faded", 0));

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 1U);
    ASSERT_TRUE(snapshot[0].text.has_value());

    const facebook::react::AttributedString::Fragment& fragment =
        snapshot[0].text.value().attributedString->getFragments().front();

    EXPECT_EQ(layerOpacities(snapshot[0]), std::vector<float>{0.5F});
    EXPECT_EQ(facebook::react::alphaFromColor(fragment.textAttributes.foregroundColor), 255U);
    EXPECT_EQ(facebook::react::redFromColor(fragment.textAttributes.foregroundColor), 0U);
    EXPECT_FALSE(facebook::react::isColorMeaningful(fragment.textAttributes.backgroundColor));
}

TEST(RetainedSceneTextTest, AParagraphDamagesItsOwnFrame) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    scene.takeDamage();
    addChild(scene, kSurfaceTag, makeParagraph(2, makeRect(40, 60, 300, 48), "damaging", 0));

    const SceneDamage damage = scene.takeDamage();

    ASSERT_FALSE(damage.empty());
    expectRect(boundsOf(damage), makeRect(40, 60, 300, 48));
}

TEST(RetainedSceneTextTest, DumpCarriesTheParagraphText) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeParagraph(2, makeRect(40, 60, 300, 48), "dumped", 0));

    EXPECT_EQ(scene.dump(), "RootView #1 frame=(0.00, 0.00, 800.00, 600.00)\n"
                            "  Paragraph #2 frame=(40.00, 60.00, 300.00, 48.00) text=\"dumped\"\n");
}

ShadowView makeTile(Tag tag, Rect frame, const std::string& uri) {
    return makeImage(tag, frame, uri, facebook::react::ImageResizeMode::Cover, SharedColor{});
}

RetainedScene sceneWithTile(const ShadowView& imageView) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, imageView);

    return scene;
}

react_native_linux::SceneImageResizeMode snapshotResizeMode(facebook::react::ImageResizeMode resizeMode) {
    return sceneWithTile(makeImage(2, makeRect(0, 0, 64, 48), "tile.png", resizeMode, SharedColor{}))
        .snapshot()
        .front()
        .image.value()
        .resizeMode;
}

TEST(RetainedSceneImageTest, ImageStateBecomesTheImageOnTheNode) {
    const SceneSnapshot snapshot = sceneWithTile(makeTile(2, makeRect(40, 60, 120, 90), "tile.png")).snapshot();

    ASSERT_EQ(snapshot.size(), 1U);
    ASSERT_TRUE(snapshot[0].image.has_value());
    EXPECT_EQ(snapshot[0].image.value().uri, "tile.png");
    EXPECT_EQ(snapshot[0].image.value().tintColorArgb, 0U);
    EXPECT_FLOAT_EQ(snapshot[0].image.value().opacity, 1.0F);
    expectPrimitive(snapshot[0], makeRect(40, 60, 120, 90), 0);
}

TEST(RetainedSceneImageTest, EveryResizeModeMapsOntoASceneResizeMode) {
    EXPECT_EQ(snapshotResizeMode(facebook::react::ImageResizeMode::Cover),
              react_native_linux::SceneImageResizeMode::Cover);
    EXPECT_EQ(snapshotResizeMode(facebook::react::ImageResizeMode::Contain),
              react_native_linux::SceneImageResizeMode::Contain);
    EXPECT_EQ(snapshotResizeMode(facebook::react::ImageResizeMode::Stretch),
              react_native_linux::SceneImageResizeMode::Stretch);
    EXPECT_EQ(snapshotResizeMode(facebook::react::ImageResizeMode::Repeat),
              react_native_linux::SceneImageResizeMode::Repeat);
    EXPECT_EQ(snapshotResizeMode(facebook::react::ImageResizeMode::Center),
              react_native_linux::SceneImageResizeMode::Center);
    EXPECT_EQ(snapshotResizeMode(facebook::react::ImageResizeMode::None),
              react_native_linux::SceneImageResizeMode::Center);
}

TEST(RetainedSceneImageTest, AnImageAloneIsEnoughToPaintANode) {
    EXPECT_FALSE(sceneWithTile(makeTile(2, makeRect(0, 0, 64, 48), "tile.png")).snapshot().empty());
}

TEST(RetainedSceneImageTest, ANodeWithoutImagePropsCarriesNoImage) {
    EXPECT_FALSE(sceneWithPaintedChild().snapshot().front().image.has_value());
}

TEST(RetainedSceneImageTest, ANodeWithImagePropsButNoStateCarriesNoImage) {
    ShadowView statelessImage = makeTile(2, makeRect(0, 0, 64, 48), "tile.png");

    statelessImage.state = nullptr;

    EXPECT_TRUE(sceneWithTile(statelessImage).snapshot().empty());
}

TEST(RetainedSceneImageTest, AnUnrequestedSourcePaintsNothing) {
    EXPECT_TRUE(sceneWithTile(makeTile(2, makeRect(0, 0, 64, 48), "")).snapshot().empty());
}

TEST(RetainedSceneImageTest, ATranslucentAncestorFadesAnImageAsALayerRatherThanThroughItsTint) {
    RetainedScene scene = sceneWithTranslucentParent();

    addChild(scene, 2,
             makeImage(3, makeRect(0, 0, 64, 48), "tile.png", facebook::react::ImageResizeMode::Cover, red()));

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 1U);
    ASSERT_TRUE(snapshot[0].image.has_value());
    EXPECT_EQ(layerOpacities(snapshot[0]), std::vector<float>{0.5F});
    EXPECT_EQ(snapshot[0].image.value().tintColorArgb, kRedArgb);
    EXPECT_FLOAT_EQ(snapshot[0].image.value().opacity, 1.0F);
}

TEST(RetainedSceneImageTest, ADecodedSourceDamagesEveryNodeDrawingIt) {
    RetainedScene scene = sceneWithTile(makeTile(2, makeRect(40, 60, 120, 90), "tile.png"));

    addChild(scene, kSurfaceTag, makeTile(3, makeRect(400, 300, 100, 100), "other.png"));
    scene.takeDamage();
    scene.damageImageSource("tile.png", nullptr);

    const SceneDamage damage = scene.takeDamage();

    ASSERT_FALSE(damage.empty());
    expectRect(boundsOf(damage), makeRect(40, 60, 120, 90));
}

TEST(RetainedSceneImageTest, ASourceNothingDrawsDamagesNothing) {
    RetainedScene scene = sceneWithTile(makeTile(2, makeRect(40, 60, 120, 90), "tile.png"));

    scene.takeDamage();
    scene.damageImageSource("missing.png", nullptr);

    EXPECT_TRUE(scene.takeDamage().empty());
}

TEST(RetainedSceneImageTest, DumpCarriesTheImageSource) {
    EXPECT_EQ(sceneWithTile(makeTile(2, makeRect(40, 60, 120, 90), "tile.png")).dump(),
              "RootView #1 frame=(0.00, 0.00, 800.00, 600.00)\n"
              "  Image #2 frame=(40.00, 60.00, 120.00, 90.00) image=\"tile.png\"\n");
}

TEST(RetainedSceneImageTest, ANodeWithoutBlurRadiusCarriesZero) {
    EXPECT_FLOAT_EQ(
        sceneWithTile(makeTile(2, makeRect(0, 0, 64, 48), "tile.png")).snapshot().front().image.value().blurRadius,
        0.0F);
}

TEST(RetainedSceneImageTest, BlurRadiusTravelsFromPropsToTheSnapshotUnaffectedByInheritedOpacity) {
    RetainedScene scene = sceneWithTranslucentParent();

    addChild(
        scene, 2,
        makeImage(3, makeRect(0, 0, 64, 48), "tile.png", facebook::react::ImageResizeMode::Cover, SharedColor{}, 8.0F));

    EXPECT_FLOAT_EQ(scene.snapshot().front().image.value().blurRadius, 8.0F);
}

TEST(RetainedSceneImageTest, ANodeWithoutCapInsetsCarriesTheZeroEdgeInsetsThatMeanNoNineSlice) {
    EXPECT_FALSE(react_native_linux::hasCapInsets(
        sceneWithTile(makeTile(2, makeRect(0, 0, 64, 48), "tile.png")).snapshot().front().image.value().capInsets));
}

TEST(RetainedSceneImageTest, CapInsetsTravelFromPropsToTheSnapshot) {
    RetainedScene scene = sceneWithTranslucentParent();
    const facebook::react::EdgeInsets capInsets{.left = 2, .top = 3, .right = 4, .bottom = 5};

    addChild(scene, 2,
             makeImage(3, makeRect(0, 0, 64, 48), "tile.png", facebook::react::ImageResizeMode::Cover, SharedColor{},
                       0.0F, capInsets));

    EXPECT_EQ(scene.snapshot().front().image.value().capInsets, capInsets);
}

TEST(RetainedSceneImageTest, ABlurredImageDamagesOnlyItsOwnFrameLikeAnUnblurredOne) {
    RetainedScene blurred = sceneWithTile(makeImage(2, makeRect(40, 60, 120, 90), "tile.png",
                                                    facebook::react::ImageResizeMode::Cover, SharedColor{}, 8.0F));

    blurred.takeDamage();
    blurred.damageImageSource("tile.png", nullptr);

    const SceneDamage damage = blurred.takeDamage();

    ASSERT_FALSE(damage.empty());
    expectRect(boundsOf(damage), makeRect(40, 60, 120, 90));
}

/**
 * A `RuntimeScheduler` that never runs anything: `EventBeat`'s constructor needs a live one by reference, but
 * nothing in these tests ever calls `request` or `requestSynchronous` — the load observer's `didReceiveImage`
 * reaches `EventDispatcher::dispatchEvent`, and that is answered by the *listener* list below, synchronously,
 * before a beat is ever asked for. One instance is shared by every test in this file for the same reason
 * `ImagePipelineState` is a function-local static: it only has to outlive the dispatcher, never do anything.
 */
facebook::react::RuntimeScheduler& sharedNoopRuntimeScheduler() {
    static facebook::react::RuntimeScheduler runtimeScheduler{
        [](const std::function<void(facebook::jsi::Runtime&)>& /*callback*/) {}};

    return runtimeScheduler;
}

/**
 * What `dispatchEvent` did, recorded rather than delivered: an `EventListener` sees a `RawEvent` synchronously,
 * inside `EventDispatcher::dispatchEvent`, before the (never-answered) beat this test's `EventDispatcher` would
 * otherwise need to actually reach a runtime. Recording the type here is what lets a test distinguish "the
 * observer fired `onLoad`" from "the observer was never attached at all" — a `nullptr` dispatcher, the shape
 * every other emitter test in this file used before issue #321's review, cannot tell those apart.
 */
struct DispatchRecorder {
    std::vector<std::string> types;

    // `ImageEventEmitter` keeps only a `Weak` reference to its dispatcher — every real one is kept alive by the
    // `Scheduler` that owns it — so the recorder is what keeps this test's dispatcher alive instead. Without it
    // the dispatcher a test constructed would be destroyed the moment `makeRecordingImageEventEmitter` returns,
    // and `dispatchEvent`'s `eventDispatcher_.lock()` would see nothing and record nothing.
    std::shared_ptr<const facebook::react::EventDispatcher> dispatcher;
};

std::pair<std::shared_ptr<facebook::react::ImageEventEmitter>, std::shared_ptr<DispatchRecorder>>
makeRecordingImageEventEmitter() {
    const std::shared_ptr<DispatchRecorder> recorder = std::make_shared<DispatchRecorder>();

    facebook::react::EventQueueProcessor eventQueueProcessor{
        [](facebook::jsi::Runtime& /*runtime*/, facebook::react::EventTarget* /*eventTarget*/,
           const std::string& /*type*/, facebook::react::ReactEventPriority /*priority*/,
           const facebook::react::EventPayload& /*payload*/, facebook::react::HighResTimeStamp /*eventTimestamp*/) {},
        [](facebook::jsi::Runtime& /*runtime*/) {}, [](const facebook::react::StateUpdate& /*stateUpdate*/) {},
        std::weak_ptr<facebook::react::EventLogger>{}};
    std::unique_ptr<facebook::react::EventBeat> eventBeat = std::make_unique<facebook::react::EventBeat>(
        std::make_shared<facebook::react::EventBeat::OwnerBox>(), sharedNoopRuntimeScheduler());
    const std::shared_ptr<const facebook::react::EventDispatcher> eventDispatcher =
        std::make_shared<const facebook::react::EventDispatcher>(
            eventQueueProcessor, std::move(eventBeat), [](const facebook::react::StateUpdate& /*stateUpdate*/) {},
            std::weak_ptr<facebook::react::EventLogger>{});

    // The listener records into the recorder without co-owning it: the recorder owns the dispatcher, the
    // dispatcher owns this listener, so a `shared_ptr<DispatchRecorder>` capture here would close that ring and
    // strand every allocation in it at process exit (issue #411). The reference is non-owning but never dangles
    // for the same reason -- the only path that reaches this lambda starts at the recorder that holds it alive.
    eventDispatcher->addListener(std::make_shared<const facebook::react::EventListener>(
        [&recordedEventTypes = recorder->types](const facebook::react::RawEvent& event) {
            recordedEventTypes.push_back(event.type);

            return false;
        }));

    recorder->dispatcher = eventDispatcher;

    return {std::make_shared<facebook::react::ImageEventEmitter>(nullptr, eventDispatcher), recorder};
}

/**
 * An `<Image>` with `eventEmitter` set to the recording emitter above, so the mount attaches issue #301's load
 * observer, and the request's own coordinator handed back so a test can drive it. `completeBeforeMount` chooses
 * whether the request has already completed by the time it mounts — the coordinator's `addObserver` calls
 * `didReceiveImage` synchronously in that case, rather than waiting for a later publish — or is left `Loading` for
 * the test to complete, fail or progress itself.
 */
std::pair<ShadowView, std::shared_ptr<const facebook::react::ImageResponseObserverCoordinator>>
makeImageWithLoadObserver(Tag tag, Rect frame, const std::string& uri, bool completeBeforeMount,
                          const std::shared_ptr<facebook::react::ImageEventEmitter>& eventEmitter) {
    facebook::react::ImageSource imageSource;

    imageSource.type = facebook::react::ImageSource::Type::Local;
    imageSource.uri = uri;

    facebook::react::ImageRequest imageRequest{imageSource, nullptr};
    const std::shared_ptr<const facebook::react::ImageResponseObserverCoordinator> coordinator =
        imageRequest.getSharedObserverCoordinator();

    if (completeBeforeMount) {
        coordinator->nativeImageResponseComplete(facebook::react::ImageResponse{nullptr, nullptr});
    }

    ShadowView shadowView = makeTile(tag, frame, uri);

    shadowView.state = std::make_shared<const facebook::react::ConcreteState<facebook::react::ImageState>>(
        std::make_shared<const facebook::react::ImageState>(imageSource, std::move(imageRequest),
                                                            facebook::react::ImageRequestParams{}),
        facebook::react::ShadowNodeFamily::Weak{});
    shadowView.eventEmitter = eventEmitter;

    return {shadowView, coordinator};
}

ShadowView makeLoadedImage(const std::shared_ptr<facebook::react::ImageEventEmitter>& eventEmitter) {
    return makeImageWithLoadObserver(2, makeRect(40, 60, 120, 90), "tile.png", true, eventEmitter).first;
}

void attachLoadObservers(RetainedScene& scene) {
    for (const std::function<void()>& subscribe : scene.takeImageLoadSubscriptions()) {
        subscribe();
    }
}

// The mount itself is already `ImageStateBecomesTheImageOnTheNode`'s proof; this adds only the one thing that
// test cannot see — that a completed request's observer actually reached JavaScript.
TEST(RetainedSceneImageTest, ALoadObserverAttachesAndFiresWithoutDisturbingTheMount) {
    const std::pair<std::shared_ptr<facebook::react::ImageEventEmitter>, std::shared_ptr<DispatchRecorder>> recording =
        makeRecordingImageEventEmitter();
    RetainedScene scene = sceneWithTile(makeLoadedImage(recording.first));
    const SceneSnapshot snapshot = scene.snapshot();

    EXPECT_TRUE(recording.second->types.empty());
    attachLoadObservers(scene);
    EXPECT_EQ(recording.second->types, std::vector<std::string>{"topLoad"});
    ASSERT_FALSE(snapshot.empty());
    EXPECT_TRUE(snapshot[0].image.has_value());
}

// A re-render that keeps the source does not attach a second observer: this mounts the same completed request
// twice on the same recording emitter, and asserts the recorder still shows the one `onLoad` the first mount
// produced rather than two — the double-attach issue #301's `isSameSource` guard exists to skip.
TEST(RetainedSceneImageTest, AReMountWithTheSameSourceDoesNotReattachTheLoadObserver) {
    const std::pair<std::shared_ptr<facebook::react::ImageEventEmitter>, std::shared_ptr<DispatchRecorder>> recording =
        makeRecordingImageEventEmitter();
    RetainedScene scene = sceneWithTile(makeLoadedImage(recording.first));

    scene.updateNode(makeLoadedImage(recording.first));
    attachLoadObservers(scene);

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_EQ(snapshot[0].image.value().uri, "tile.png");
    EXPECT_EQ(recording.second->types, std::vector<std::string>{"topLoad"});
}

// The other two `ImageResponseObserver` methods the load observer implements as no-ops: `onLoadStart`,
// `onLoadEnd`, `onProgress` and `onError` are issue #15's job, not #301's, so nothing here turns a progress or a
// failure into an event — asserted against the recorder rather than by absence of a crash, so a future observer
// that wired one of them in by accident would fail this rather than pass it silently.
TEST(RetainedSceneImageTest, ProgressAndFailureReachTheLoadObserverButProduceNoEvent) {
    const std::pair<std::shared_ptr<facebook::react::ImageEventEmitter>, std::shared_ptr<DispatchRecorder>> recording =
        makeRecordingImageEventEmitter();
    const std::pair<ShadowView, std::shared_ptr<const facebook::react::ImageResponseObserverCoordinator>> fixture =
        makeImageWithLoadObserver(2, makeRect(40, 60, 120, 90), "tile.png", false, recording.first);
    RetainedScene scene = sceneWithTile(fixture.first);

    attachLoadObservers(scene);
    fixture.second->nativeImageResponseProgress(0.5F, 1, 2);
    fixture.second->nativeImageResponseFailed(facebook::react::ImageLoadError{nullptr});

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_EQ(snapshot[0].image.value().uri, "tile.png");
    EXPECT_TRUE(recording.second->types.empty());
}

// An image decoded before it mounts fires `onLoad` from inside the subscription, so a listener that writes a view hangs
// if the mount makes it under the scene lock (#969).
TEST(RetainedSceneImageTest, AListenerForAnAlreadyDecodedImageMayWriteAView) {
    LinuxMountingManager mountingManager;
    const std::shared_ptr<const facebook::react::EventDispatcher> eventDispatcher =
        react_native_linux::makeListeningEventDispatcher([&](const facebook::react::RawEvent& /*event*/) {
            mountingManager.synchronouslyUpdateViewOnUIThread(2, folly::dynamic::object("opacity", 0.5));

            return true;
        });

    mountChildAndTakeFrame(mountingManager, makeLoadedImage(std::make_shared<facebook::react::ImageEventEmitter>(
                                                nullptr, eventDispatcher)));
    mountingManager.finishMount([] {});

    EXPECT_EQ(mountingManager.visualTreeNodes().at(2).opacity, 0.5F);
}

// The fixture every scroll test below shares: a 200x150 viewport at (60, 60) holding 470 points of content, one
// 200x70 row of which sits 80 points down.
Rect scrollViewFrame() { return makeRect(60, 60, 200, 150); }

Rect scrollContentBounds() { return makeRect(0, 0, 200, 470); }

RetainedScene sceneWithScrollView(Point contentOffset) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeScrollView(2, scrollViewFrame(), contentOffset, scrollContentBounds()));
    addChild(scene, 2, makePaintedView(3, makeRect(0, 80, 200, 70), blue()));

    return scene;
}

// Issue #98. #16 owns the offset and #35 proved static hit/paint agreement; this is the intersection — a subtree
// translated by a scroll, or laid out outside its parent — where upstream has two open, heavily-upvoted
// regressions (core#51763, core#51290) and the cause is always the hit path reading the untranslated frame.
// The scene applies `contentOffset` in `visitNode`, which both the painter and the hit test walk, so these are
// the assertions that it stays that way.

// At an offset of 120 the row laid out 80 points down the content paints from y = 20 of the viewport, clipped to
// the viewport's own top edge at 60, so its visible band is 60..90 and its unscrolled position, 140..210, is
// nothing but ScrollView.
constexpr Point kScrolledRowPoint{.x = 160, .y = 75};
constexpr Point kUnscrolledRowPoint{.x = 160, .y = 175};

TEST(RetainedSceneScrollTest, APressLandsOnTheRowWhereItIsPaintedAndNotWhereItWasLaidOut) {
    const RetainedScene scene = sceneWithScrollView(Point{.x = 0, .y = 120});

    EXPECT_EQ(scene.findNodeAtPoint(kSurfaceTag, kScrolledRowPoint).tag, 3);
    EXPECT_EQ(scene.findNodeAtPoint(kSurfaceTag, kUnscrolledRowPoint).tag, 2);
}

// Issue #241, and the +14 regression core#54123 is: the offsets a `contentInset` adds are offsets like any other,
// and the inset area has to hit-test as content rather than fall outside the hit rectangle.
//
// The last row of the content, 400 points down it, under 30 points of bottom inset. The inset-extended end is
// `470 + 30 - 150 = 350`, and the content's own end is 320: at 350 the row paints at y = 110..180 with 30 points
// of inset margin below it, and at 320 it paints at 140..210, flush with the viewport's bottom edge.
RetainedScene sceneWithScrollViewAtTheEnd(double offset) {
    RetainedScene scene = sceneWithScrollView(Point{.x = 0, .y = static_cast<float>(offset)});

    addChild(scene, 2, makePaintedView(4, makeRect(0, 400, 200, 70), red()));

    return scene;
}

constexpr Point kLastRowPoint{.x = 160, .y = 120};
constexpr Point kInsetMarginPoint{.x = 160, .y = 195};

TEST(RetainedSceneScrollTest, APressPastTheContentEndLandsOnWhatTheInsetScrolledThereAndOnTheScrollViewBelowIt) {
    const RetainedScene atTheInsetEnd = sceneWithScrollViewAtTheEnd(350);
    const RetainedScene atTheContentEnd = sceneWithScrollViewAtTheEnd(320);

    EXPECT_EQ(atTheInsetEnd.findNodeAtPoint(kSurfaceTag, kLastRowPoint).tag, 4);
    EXPECT_EQ(atTheInsetEnd.findNodeAtPoint(kSurfaceTag, kInsetMarginPoint).tag, 2);
    // The same two points 30 points earlier, where the range would have ended without the inset: neither answer
    // is a property of the coordinates alone.
    EXPECT_EQ(atTheContentEnd.findNodeAtPoint(kSurfaceTag, kLastRowPoint).tag, 2);
    EXPECT_EQ(atTheContentEnd.findNodeAtPoint(kSurfaceTag, kInsetMarginPoint).tag, 4);
}

TEST(RetainedSceneScrollTest, ThePressFollowsTheOffsetTheSceneHoldsThisCommit) {
    RetainedScene scene = sceneWithScrollView(Point{.x = 0, .y = 120});

    ASSERT_EQ(scene.findNodeAtPoint(kSurfaceTag, kScrolledRowPoint).tag, 3);

    // The controller hands the scene a new offset every frame it moves; the frame's hit test reads what it wrote.
    scene.setScrollOffset(2, Point{});

    EXPECT_EQ(scene.findNodeAtPoint(kSurfaceTag, kScrolledRowPoint).tag, 2);
    EXPECT_EQ(scene.findNodeAtPoint(kSurfaceTag, kUnscrolledRowPoint).tag, 3);
}

TEST(RetainedSceneScrollTest, AHorizontalScrollerInsideAVerticalOneComposesBothOffsets) {
    RetainedScene scene = sceneWithScrollView(Point{.x = 0, .y = 120});

    // A 200x40 horizontal scroller 170 points down the content, scrolled 50 to the right, holding a 60-wide cell
    // 100 points in. Composed: y = 60 + 170 - 120 = 110, x = 60 + 100 - 50 = 110.
    addChild(scene, 2, makeScrollView(4, makeRect(0, 170, 200, 40), Point{.x = 50, .y = 0}, makeRect(0, 0, 400, 40)));
    addChild(scene, 4, makePaintedView(5, makeRect(100, 0, 60, 40), red()));

    EXPECT_EQ(scene.findNodeAtPoint(kSurfaceTag, Point{.x = 140, .y = 130}).tag, 5);
    // Where the cell would be without the horizontal offset is the scroller itself.
    EXPECT_EQ(scene.findNodeAtPoint(kSurfaceTag, Point{.x = 190, .y = 130}).tag, 4);
}

std::shared_ptr<ViewProps> overflowProps(facebook::yoga::Overflow overflow) {
    const std::shared_ptr<ViewProps> viewProps = propsWithBackground(blue());

    viewProps->yogaStyle.setOverflow(overflow);

    return viewProps;
}

RetainedScene sceneWithOutOfFlowChild(facebook::yoga::Overflow parentOverflow) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeStyledView(2, makeRect(300, 300, 100, 100), overflowProps(parentOverflow)));
    // Laid out entirely to the right of its parent's bounds: (450, 300) to (500, 350).
    addChild(scene, 2, makePaintedView(3, makeRect(150, 0, 50, 50), red()));

    return scene;
}

TEST(RetainedSceneScrollTest, AChildPaintedOutsideItsParentIsPressableThereUnlessTheParentClips) {
    constexpr Point kOutsideTheParent{.x = 475, .y = 325};

    // core#34542 and core#37181: an absolutely positioned child outside its parent's bounds receives no gestures,
    // because the parent's bounds were used as a hit gate although the child painted past them.
    EXPECT_EQ(
        sceneWithOutOfFlowChild(facebook::yoga::Overflow::Visible).findNodeAtPoint(kSurfaceTag, kOutsideTheParent).tag,
        3);
    EXPECT_EQ(
        sceneWithOutOfFlowChild(facebook::yoga::Overflow::Hidden).findNodeAtPoint(kSurfaceTag, kOutsideTheParent).tag,
        kSurfaceTag);
}

TEST(RetainedSceneScrollTest, ContentOffsetTranslatesTheChildrenOnBothAxes) {
    const SceneSnapshot snapshot = sceneWithScrollView(Point{.x = 25, .y = 120}).snapshot();

    // The row, then the scroll view's own indicator (#49).
    ASSERT_EQ(snapshot.size(), 2U);
    expectPrimitive(snapshot[0], makeRect(35, 20, 200, 70), kBlueArgb);
}

TEST(RetainedSceneScrollTest, AScrollViewClipsItsChildrenToTheBorderBoxWithoutAnOverflowProp) {
    constexpr Point offset{.x = 0, .y = 120};
    RetainedScene scene = sceneWithScrollView(offset);
    const auto scrollProps = std::make_shared<ViewProps>();
    ShadowView scrollView = makeScrollView(2, scrollViewFrame(), offset, scrollContentBounds());

    scrollProps->yogaStyle.setBorder(yoga::Edge::All, yoga::StyleLength::points(8));
    scrollProps->borderColors.all = blue();
    scrollView.props = scrollProps;
    scene.updateNode(scrollView);

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 3U);
    EXPECT_FLOAT_EQ(snapshot[0].borderWidths.left, 8);
    ASSERT_EQ(snapshot[1].clips.size(), 1U);
    expectRect(snapshot[1].clips.front().frame, scrollViewFrame());
}

TEST(RetainedSceneScrollTest, ANodeThatIsNotAScrollViewTranslatesAndClipsNothing) {
    const SceneSnapshot snapshot = sceneWithPaintedChild().snapshot();

    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_TRUE(snapshot[0].clips.empty());
    expectPrimitive(snapshot[0], makeRect(10, 20, 200, 100), kBlueArgb);
}

TEST(RetainedSceneScrollTest, AnOffsetChangeDamagesExactlyTheScrollViewFrame) {
    RetainedScene scene = sceneWithScrollView(Point{});

    scene.takeDamage();
    scene.setScrollOffset(2, Point{.x = 0, .y = 120});

    const SceneDamage damage = scene.takeDamage();

    ASSERT_FALSE(damage.empty());
    expectRect(boundsOf(damage), scrollViewFrame());
}

TEST(RetainedSceneScrollTest, DumpCarriesTheContentOffset) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeScrollView(2, scrollViewFrame(), Point{.x = 0, .y = 120}, scrollContentBounds()));

    EXPECT_EQ(scene.dump(), "RootView #1 frame=(0.00, 0.00, 800.00, 600.00)\n"
                            "  ScrollView #2 frame=(60.00, 60.00, 200.00, 150.00) contentOffset=(0.00, 120.00)\n");
}

ShadowView mountBlueChild(LinuxMountingManager& mountingManager) {
    mountingManager.startSurface(kSurfaceTag, Size{.width = 800, .height = 600});

    const ShadowView child = makePaintedView(2, makeRect(24, 24, 120, 80), blue());
    ShadowViewMutationList mutations;

    mutations.push_back(ShadowViewMutation::CreateMutation(child));
    mutations.push_back(ShadowViewMutation::InsertMutation(kSurfaceTag, child, 0));
    mountingManager.executeMount(kSurfaceTag, transactionOf(std::move(mutations)));

    return child;
}

TEST(RetainedSceneFocusTest, AKeyboardFocusMarksThePrimitiveAndAPointerFocusDoesNot) {
    RetainedScene scene = sceneWithPaintedChild();

    scene.setFocus(2, true);

    const SceneSnapshot focused = scene.snapshot();

    ASSERT_EQ(focused.size(), 1U);
    EXPECT_TRUE(focused[0].focusRing);

    scene.setFocus(2, false);

    const SceneSnapshot clicked = scene.snapshot();

    ASSERT_EQ(clicked.size(), 1U);
    EXPECT_FALSE(clicked[0].focusRing);
}

TEST(RetainedSceneFocusTest, AFocusChangeDamagesExactlyTheFocusedFrame) {
    RetainedScene scene = sceneWithPaintedChild();

    scene.takeDamage();
    scene.setFocus(2, true);

    const SceneDamage damage = scene.takeDamage();

    ASSERT_FALSE(damage.empty());
    expectRect(boundsOf(damage), makeRect(10, 20, 200, 100));
}

// The rings around a link's lines reach past the paragraph when the link starts or ends at its edge.
TEST(RetainedSceneFocusTest, AFocusedLinkMarksItsParagraphAndDamagesTheRingsBesideIt) {
    RetainedScene scene = sceneWithPaintedChild();

    scene.setFocus(2, true, {5, 6});

    const SceneSnapshot focused = scene.snapshot();

    ASSERT_EQ(focused.size(), 1U);
    EXPECT_TRUE(focused[0].focusRing);
    EXPECT_EQ(focused[0].focusedTextTags, (std::vector<Tag>{5, 6}));
    scene.takeDamage();

    scene.setFocus(2, true, {7});

    EXPECT_EQ(scene.snapshot()[0].focusedTextTags, std::vector<Tag>{7});
    expectRect(boundsOf(scene.takeDamage()), makeRect(8, 20, 204, 100));

    scene.setFocus(2, false, {7});

    EXPECT_TRUE(scene.snapshot()[0].focusedTextTags.empty());
    expectRect(boundsOf(scene.takeDamage()), makeRect(8, 20, 204, 100));
}

TEST(RetainedSceneFocusTest, MovingFocusDamagesBothTheOldAndTheNewNode) {
    RetainedScene scene = sceneWithPaintedChild();

    addChild(scene, kSurfaceTag, makePaintedView(3, makeRect(400, 300, 100, 50), red()));
    scene.setFocus(2, true);
    scene.takeDamage();

    scene.setFocus(3, true);

    const SceneSnapshot moved = scene.snapshot();

    ASSERT_EQ(moved.size(), 2U);
    EXPECT_TRUE(moved[0].focusRing);
    EXPECT_FALSE(moved[1].focusRing);

    const SceneDamage damage = scene.takeDamage();

    ASSERT_FALSE(damage.empty());
    expectRect(boundsOf(damage), makeRect(10, 20, 490, 330));
}

TEST(RetainedSceneFocusTest, ReMarkingTheSameFocusDamagesNothing) {
    RetainedScene scene = sceneWithPaintedChild();

    scene.setFocus(2, true);
    scene.takeDamage();

    scene.setFocus(2, true);

    EXPECT_TRUE(scene.takeDamage().empty());
}

// A <Pressable> with no background of its own paints nothing until it is focused, and a ring that only appears on
// nodes the scene already had a reason to paint would be missing on exactly the controls that need it most.
TEST(RetainedSceneFocusTest, ANodeThatPaintsNothingElseIsPaintedForItsRingAlone) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeView(2, makeRect(10, 20, 200, 100)));

    EXPECT_TRUE(scene.snapshot().empty());

    scene.takeDamage();
    scene.setFocus(2, true);

    const SceneSnapshot focused = scene.snapshot();

    ASSERT_EQ(focused.size(), 1U);
    EXPECT_TRUE(focused[0].focusRing);
    expectRect(boundsOf(scene.takeDamage()), makeRect(10, 20, 200, 100));
}

TEST(RetainedSceneFocusTest, BlurringAnUnpaintedNodeStillDamagesTheRingItDrew) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeView(2, makeRect(10, 20, 200, 100)));
    scene.setFocus(2, true);
    scene.takeDamage();

    scene.setFocus(0, false);

    const SceneDamage damage = scene.takeDamage();

    ASSERT_FALSE(damage.empty());
    expectRect(boundsOf(damage), makeRect(10, 20, 200, 100));
    EXPECT_TRUE(scene.snapshot().empty());
}

TEST(LinuxMountingManagerTest, FocusIsMarkedUnderTheSceneMutex) {
    LinuxMountingManager mountingManager;

    mountBlueChild(mountingManager);
    mountingManager.takeFrame();

    mountingManager.setFocus(2, true);

    const SceneFrame frame = mountingManager.takeFrame();

    ASSERT_EQ(frame.scene.size(), 1U);
    EXPECT_TRUE(frame.scene[0].focusRing);
    ASSERT_FALSE(frame.damage.empty());
    expectRect(boundsOf(frame.damage), makeRect(24, 24, 120, 80));
}

TEST(LinuxMountingManagerTest, EditorStateIsAppliedUnderTheSceneMutex) {
    LinuxMountingManager mountingManager;

    mountBlueChild(mountingManager);
    mountingManager.takeFrame();

    mountingManager.setEditorState(2, SceneEditorState{.caretUtf16 = 1, .isCaretVisible = true});

    const SceneFrame frame = mountingManager.takeFrame();

    ASSERT_EQ(frame.scene.size(), 1U);
    ASSERT_FALSE(frame.damage.empty());
    expectRect(boundsOf(frame.damage), makeRect(24, 24, 120, 80));
}

TEST(LinuxMountingManagerTest, StartSurfaceCreatesTheRootTheDifferNeverEmits) {
    LinuxMountingManager mountingManager;

    mountingManager.startSurface(kSurfaceTag, Size{.width = 800, .height = 600});

    EXPECT_EQ(mountingManager.dumpScene(), "RootView #1 frame=(0.00, 0.00, 800.00, 600.00)\n");
    EXPECT_TRUE(mountingManager.snapshotScene().empty());
}

TEST(LinuxMountingManagerTest, CreateAndInsertMutationsReachTheScene) {
    LinuxMountingManager mountingManager;

    mountBlueChild(mountingManager);

    const SceneSnapshot snapshot = mountingManager.snapshotScene();

    ASSERT_EQ(snapshot.size(), 1U);
    expectPrimitive(snapshot[0], makeRect(24, 24, 120, 80), kBlueArgb);
}

TEST(LinuxMountingManagerTest, UpdateRemoveAndDeleteMutationsReachTheScene) {
    LinuxMountingManager mountingManager;

    const ShadowView child = mountBlueChild(mountingManager);
    const ShadowView moved = makePaintedView(2, makeRect(8, 8, 120, 80), red());
    ShadowViewMutationList update;

    update.push_back(ShadowViewMutation::UpdateMutation(child, moved, kSurfaceTag));
    mountingManager.executeMount(kSurfaceTag, transactionOf(std::move(update)));

    const SceneSnapshot updated = mountingManager.snapshotScene();

    ASSERT_EQ(updated.size(), 1U);
    expectPrimitive(updated[0], makeRect(8, 8, 120, 80), kRedArgb);

    ShadowViewMutationList unmount;

    unmount.push_back(ShadowViewMutation::RemoveMutation(kSurfaceTag, moved, 0));
    unmount.push_back(ShadowViewMutation::DeleteMutation(moved));
    mountingManager.executeMount(kSurfaceTag, transactionOf(std::move(unmount)));

    EXPECT_TRUE(mountingManager.snapshotScene().empty());
    EXPECT_EQ(mountingManager.dumpScene(), "RootView #1 frame=(0.00, 0.00, 800.00, 600.00)\n");
}

TEST(LinuxMountingManagerTest, TakeFramePairsTheSceneWithItsDamageAndClearsThatDamage) {
    LinuxMountingManager mountingManager;

    mountBlueChild(mountingManager);

    const SceneFrame frame = mountingManager.takeFrame();

    ASSERT_EQ(frame.scene.size(), 1U);
    expectPrimitive(frame.scene[0], makeRect(24, 24, 120, 80), kBlueArgb);
    ASSERT_FALSE(frame.damage.empty());
    expectRect(boundsOf(frame.damage), makeRect(0, 0, 800, 600));

    const SceneFrame second = mountingManager.takeFrame();

    EXPECT_EQ(second.scene.size(), 1U);
    EXPECT_TRUE(second.damage.empty());
}

TEST(LinuxMountingManagerTest, ADecodedImageDamagesTheFrameUnderTheSceneMutex) {
    LinuxMountingManager mountingManager;
    const ShadowView imageView = makeTile(2, makeRect(24, 24, 120, 80), "tile.png");
    ShadowViewMutationList mutations;

    mountingManager.startSurface(kSurfaceTag, Size{.width = 800, .height = 600});
    mutations.push_back(ShadowViewMutation::CreateMutation(imageView));
    mutations.push_back(ShadowViewMutation::InsertMutation(kSurfaceTag, imageView, 0));
    mountingManager.executeMount(kSurfaceTag, transactionOf(std::move(mutations)));
    mountingManager.takeFrame();

    mountingManager.damageImageSource("tile.png", nullptr);

    const SceneFrame frame = mountingManager.takeFrame();

    ASSERT_FALSE(frame.damage.empty());
    expectRect(boundsOf(frame.damage), makeRect(24, 24, 120, 80));
}

TEST(LinuxMountingManagerTest, DispatchCommandLeavesTheSceneUntouched) {
    LinuxMountingManager mountingManager;

    mountingManager.startSurface(kSurfaceTag, Size{.width = 800, .height = 600});

    const std::string dumpBefore = mountingManager.dumpScene();

    mountingManager.dispatchCommand(makeView(2, makeRect(0, 0, 1, 1)), "focus", folly::dynamic::array());

    EXPECT_EQ(mountingManager.dumpScene(), dumpBefore);
}

constexpr uint32_t kDefaultCaretArgb = 0xFF599EFFU;
constexpr uint32_t kDefaultSelectionArgb = 0x59599EFFU;

Rect textInputFrame() { return makeRect(10, 20, 200, 40); }

SceneSnapshot snapshotOfTextInput(const ShadowView& field) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, field);

    return scene.snapshot();
}

SceneSnapshot snapshotOfFieldWith(const std::string& value,
                                  const std::shared_ptr<react_native_linux::TextInputProps>& textInputProps) {
    return snapshotOfTextInput(makeTextInput(2, textInputFrame(), value, textInputProps));
}

TEST(RetainedSceneTextInputTest, TheStateBecomesTheTextAndTheNodeBecomesAnEditor) {
    const SceneSnapshot snapshot = snapshotOfFieldWith("hi", textInputProps());

    ASSERT_EQ(snapshot.size(), 1U);
    ASSERT_TRUE(snapshot[0].text.has_value());
    EXPECT_EQ(snapshot[0].text.value().attributedString->getString(), "hi");
    ASSERT_TRUE(snapshot[0].editor.has_value());
    EXPECT_FALSE(snapshot[0].editor.value().isPlaceholder);
    EXPECT_FALSE(snapshot[0].editor.value().isMultiline);
    EXPECT_EQ(snapshot[0].editor.value().caretColorArgb, kDefaultCaretArgb);
    EXPECT_EQ(snapshot[0].editor.value().selectionColorArgb, kDefaultSelectionArgb);

    // Nothing has published a caret yet, so the field draws its text and no caret at all.
    EXPECT_EQ(snapshot[0].editor.value().state.caretUtf16, 0U);
    EXPECT_FALSE(snapshot[0].editor.value().state.isCaretVisible);
}

TEST(RetainedSceneTextInputTest, SecureMountAndControlledUpdateMaskTextBeforeTheControllerPublishes) {
    const auto secure = textInputProps();
    secure->secureTextEntry = true;
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeTextInput(2, textInputFrame(), "sample", secure));

    const SceneSnapshot initial = scene.snapshot();

    ASSERT_EQ(initial.size(), 1U);
    ASSERT_TRUE(initial[0].text.has_value());
    EXPECT_EQ(initial[0].text.value().attributedString->getString(), "••••••");

    scene.updateNode(makeTextInput(2, textInputFrame(), "replacement", secure));

    const SceneSnapshot updated = scene.snapshot();

    ASSERT_EQ(updated.size(), 1U);
    ASSERT_TRUE(updated[0].text.has_value());
    EXPECT_EQ(updated[0].text.value().attributedString->getString(), "•••••••••••");
}

TEST(RetainedSceneTextInputTest, AnEmptyValueDrawsThePlaceholderInItsOwnColour) {
    const std::shared_ptr<react_native_linux::TextInputProps> withPlaceholder = textInputProps();

    withPlaceholder->placeholder = "Type here";
    withPlaceholder->placeholderTextColor = red();

    const SceneSnapshot snapshot = snapshotOfFieldWith({}, withPlaceholder);

    ASSERT_EQ(snapshot.size(), 1U);
    ASSERT_TRUE(snapshot[0].text.has_value());
    EXPECT_EQ(snapshot[0].text.value().attributedString->getString(), "Type here");
    EXPECT_TRUE(snapshot[0].editor.value().isPlaceholder);
}

TEST(RetainedSceneTextInputTest, AnEmptyFieldWithNoPlaceholderIsStillPainted) {
    const SceneSnapshot snapshot = snapshotOfFieldWith({}, textInputProps());

    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_EQ(snapshot[0].text.value().attributedString->getString(), "");
    EXPECT_TRUE(snapshot[0].editor.value().isPlaceholder);
}

// #255: the placeholder is a second paragraph painted with the field's own style, not a stand-in with one of its
// own — every attribute `getEffectiveTextAttributes` resolves from the field's props reaches the placeholder
// fragment unchanged, and `placeholderTextColor` is the one substitution `readEditorContent` makes.
TEST(RetainedSceneTextInputTest, ThePlaceholderIsPaintedWithTheFieldsOwnFontWeightLetterSpacingAndAlignment) {
    // Semi-transparent, so the assertion below cannot pass by accident: `placeholderTextColor` has to replace
    // the whole foreground colour, alpha included, not just the RGB channels a fully opaque swap would share
    // with the default.
    const facebook::react::SharedColor translucentRed = facebook::react::colorFromRGBA(204, 51, 51, 128);
    const std::shared_ptr<react_native_linux::TextInputProps> styled = textInputProps();

    styled->textAttributes.fontFamily = "Georgia";
    styled->textAttributes.fontWeight = facebook::react::FontWeight::Bold;
    styled->textAttributes.letterSpacing = 2.5F;
    styled->textAttributes.alignment = facebook::react::TextAlignment::Center;
    styled->textAttributes.foregroundColor = blue();
    styled->placeholder = "Type here";
    styled->placeholderTextColor = translucentRed;

    const SceneSnapshot snapshot = snapshotOfFieldWith({}, styled);

    ASSERT_EQ(snapshot.size(), 1U);
    ASSERT_TRUE(snapshot[0].text.has_value());

    const auto& fragments = snapshot[0].text.value().attributedString->getFragments();

    ASSERT_EQ(fragments.size(), 1U);

    const facebook::react::TextAttributes& placeholderAttributes = fragments[0].textAttributes;

    EXPECT_EQ(placeholderAttributes.fontFamily, "Georgia");
    EXPECT_EQ(placeholderAttributes.fontWeight, facebook::react::FontWeight::Bold);
    EXPECT_FLOAT_EQ(placeholderAttributes.letterSpacing, 2.5F);
    EXPECT_EQ(placeholderAttributes.alignment, facebook::react::TextAlignment::Center);

    // The one attribute that is not the field's own: the placeholder is drawn in its hint colour, not the
    // colour the value would be — RGB and alpha alike, since a swap that dropped the alpha channel would still
    // pass an RGB-only assertion.
    EXPECT_NE(placeholderAttributes.foregroundColor, styled->textAttributes.foregroundColor);
    EXPECT_EQ(facebook::react::redFromColor(placeholderAttributes.foregroundColor),
              facebook::react::redFromColor(translucentRed));
    EXPECT_EQ(facebook::react::greenFromColor(placeholderAttributes.foregroundColor),
              facebook::react::greenFromColor(translucentRed));
    EXPECT_EQ(facebook::react::blueFromColor(placeholderAttributes.foregroundColor),
              facebook::react::blueFromColor(translucentRed));
    EXPECT_EQ(facebook::react::alphaFromColor(placeholderAttributes.foregroundColor),
              facebook::react::alphaFromColor(translucentRed));
}

// #984: the input side finds the nested `<Text>` in what the hit carries, never in the scene behind its lock.
TEST(RetainedSceneTextTest, AHitOnAParagraphCarriesItsTextAndAHitOnAFieldDoesNot) {
    RetainedScene scene;
    ShadowView paragraph = makeParagraph(2, makeRect(40, 60, 300, 48), "hit", 0);

    paragraph.layoutMetrics.contentInsets = facebook::react::EdgeInsets{.left = 5, .top = 6, .right = 7, .bottom = 8};
    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, paragraph);
    addChild(scene, kSurfaceTag, makeTextInput(3, makeRect(40, 200, 300, 48), "field", textInputProps()));

    const std::optional<react_native_linux::SceneTextContent> text =
        scene.findNodeAtPoint(kSurfaceTag, Point{.x = 50, .y = 70}).text;

    ASSERT_TRUE(text.has_value());
    EXPECT_EQ(text->attributedString->getString(), "hit");
    expectRect(text->frame, makeRect(45, 66, 288, 34));
    EXPECT_EQ(scene.findNodeAtPoint(kSurfaceTag, Point{.x = 50, .y = 210}).tag, 3);
    EXPECT_FALSE(scene.findNodeAtPoint(kSurfaceTag, Point{.x = 50, .y = 210}).text.has_value());
}

// `box-only` makes the paragraph the target of every press inside it, a nested `<Text>` included.
TEST(RetainedSceneTextTest, AHitOnABoxOnlyParagraphCarriesNoText) {
    RetainedScene scene;
    ShadowView paragraph = makeParagraph(2, makeRect(0, 0, 300, 48), "hit", 0);
    const auto props = std::make_shared<facebook::react::ViewProps>();

    props->pointerEvents = facebook::react::PointerEventsMode::BoxOnly;
    paragraph.props = props;
    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, paragraph);

    const react_native_linux::SceneHit hit = scene.findNodeAtPoint(kSurfaceTag, Point{.x = 10, .y = 10});

    EXPECT_EQ(hit.tag, 2);
    EXPECT_FALSE(hit.text.has_value());
}

// The frame thread reads a hit's text after the scene's lock is released, while the JavaScript thread mounts the next
// one. TSan is the assertion.
TEST(RetainedSceneTextTest, AHitsTextSurvivesAConcurrentMount) {
    react_native_linux::LinuxMountingManager mountingManager;
    ShadowView mounted = makeParagraph(2, makeRect(0, 0, 300, 48), "before", 0);

    mountChildAndTakeFrame(mountingManager, mounted);

    std::thread mountingThread([&] {
        for (int revision = 0; revision < 200; ++revision) {
            const ShadowView next = makeParagraph(2, makeRect(0, 0, 300, 48), "after " + std::to_string(revision), 0);

            mountingManager.executeMount(
                kSurfaceTag, transactionOf({ShadowViewMutation::UpdateMutation(mounted, next, kSurfaceTag)}));
            mounted = next;
        }
    });

    for (int hit = 0; hit < 200; ++hit) {
        EXPECT_FALSE(mountingManager.findNodeAtPoint(kSurfaceTag, Point{.x = 10, .y = 10})
                         .text.value()
                         .attributedString->getString()
                         .empty());
    }

    mountingThread.join();
}

// The alignment a wrapped placeholder would wrap with is the same `ParagraphAttributes` object the value wraps
// with — never a copy — so a multiline field's `maximumNumberOfLines` and break strategy apply identically to
// the hint and to whatever the user goes on to type.
TEST(RetainedSceneTextInputTest, TheMultilinePlaceholderSharesTheFieldsParagraphAttributes) {
    const std::shared_ptr<react_native_linux::TextInputProps> multiline = textInputProps();

    multiline->multiline = true;
    multiline->placeholder = "Wraps across several lines of a narrow field";
    multiline->paragraphAttributes.maximumNumberOfLines = 3;

    const SceneSnapshot snapshot = snapshotOfFieldWith({}, multiline);

    ASSERT_EQ(snapshot.size(), 1U);
    ASSERT_TRUE(snapshot[0].text.has_value());
    EXPECT_EQ(snapshot[0].text.value().paragraphAttributes.maximumNumberOfLines, 3);
    EXPECT_TRUE(snapshot[0].editor.value().isMultiline);
    EXPECT_TRUE(snapshot[0].editor.value().isPlaceholder);
}

// #255's caret invariant, at the level this file can prove it: the caret an untouched field reports is index 0,
// and the paragraph it is measured against — `measureEditorGeometry` runs on `node.text`, not on a second string
// — is the placeholder itself. Index 0 of that paragraph *is* the placeholder's first glyph by definition, so
// the two can never disagree; `--type`'s `text-input-placeholder.png` is the pixel proof of the same fact.
TEST(RetainedSceneTextInputTest, AnUntouchedFieldsCaretIndexesThePlaceholdersFirstGlyph) {
    const std::shared_ptr<react_native_linux::TextInputProps> withPlaceholder = textInputProps();

    withPlaceholder->placeholder = "Type here";

    const SceneSnapshot snapshot = snapshotOfFieldWith({}, withPlaceholder);

    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_EQ(snapshot[0].text.value().attributedString->getString(), "Type here");
    EXPECT_EQ(snapshot[0].editor.value().state.caretUtf16, 0U);
}

// The placeholder is a hint, not a name: it vanishes the instant the buffer holds one grapheme and returns the
// instant the last one is deleted, because `isPlaceholder` is a pure function of the current value and nothing
// remembers having shown it before.
TEST(RetainedSceneTextInputTest, ThePlaceholderDisappearsOnTheFirstCharacterAndReturnsOnTheLastDeletion) {
    const std::shared_ptr<react_native_linux::TextInputProps> withPlaceholder = textInputProps();

    withPlaceholder->placeholder = "Type here";

    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeTextInput(2, textInputFrame(), {}, withPlaceholder));

    ASSERT_TRUE(scene.snapshot()[0].editor.value().isPlaceholder);

    scene.updateNode(makeTextInput(2, textInputFrame(), "h", withPlaceholder));

    SceneSnapshot afterFirstCharacter = scene.snapshot();

    ASSERT_EQ(afterFirstCharacter.size(), 1U);
    EXPECT_FALSE(afterFirstCharacter[0].editor.value().isPlaceholder);
    EXPECT_EQ(afterFirstCharacter[0].text.value().attributedString->getString(), "h");

    scene.updateNode(makeTextInput(2, textInputFrame(), {}, withPlaceholder));

    SceneSnapshot afterLastDeletion = scene.snapshot();

    ASSERT_EQ(afterLastDeletion.size(), 1U);
    EXPECT_TRUE(afterLastDeletion[0].editor.value().isPlaceholder);
    EXPECT_EQ(afterLastDeletion[0].text.value().attributedString->getString(), "Type here");
}

TEST(RetainedSceneTextInputTest, CursorAndSelectionColoursOverrideTheAccent) {
    const std::shared_ptr<react_native_linux::TextInputProps> coloured = textInputProps();

    coloured->cursorColor = red();
    coloured->selectionColor = blue();
    coloured->multiline = true;

    const SceneSnapshot snapshot = snapshotOfFieldWith("hi", coloured);

    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_EQ(snapshot[0].editor.value().caretColorArgb, kRedArgb);
    EXPECT_EQ(snapshot[0].editor.value().selectionColorArgb, kBlueArgb);
    EXPECT_TRUE(snapshot[0].editor.value().isMultiline);
}

TEST(RetainedSceneTextInputTest, CaretHiddenRemovesTheCaretColourAndTheCaretWithIt) {
    const std::shared_ptr<react_native_linux::TextInputProps> hidden = textInputProps();

    hidden->caretHidden = true;

    const SceneSnapshot snapshot = snapshotOfFieldWith("hi", hidden);

    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_EQ(snapshot[0].editor.value().caretColorArgb, 0U);
}

TEST(RetainedSceneTextInputTest, ANodeWithoutTextInputStateCarriesNoEditor) {
    ShadowView field = makeTextInput(2, textInputFrame(), "hi", textInputProps());

    field.state = nullptr;

    EXPECT_TRUE(snapshotOfTextInput(field).empty());
}

TEST(RetainedSceneTextInputTest, TheCaretAndSelectionReachTheSnapshotAndDamageOnlyWhenTheyMove) {
    RetainedScene scene;

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeTextInput(2, textInputFrame(), "hi", textInputProps()));
    scene.takeDamage();

    const SceneEditorState editorState{.caretUtf16 = 1,
                                       .selectionBeginUtf16 = 0,
                                       .selectionEndUtf16 = 1,
                                       .compositionBeginUtf16 = 0,
                                       .compositionEndUtf16 = 1,
                                       .scrollOffsetX = 4.0F,
                                       .isCaretVisible = true};

    scene.setEditorState(2, editorState);

    const SceneDamage moved = scene.takeDamage();

    ASSERT_EQ(moved.size(), 1U);
    expectRect(moved[0], textInputFrame());

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 1U);
    ASSERT_TRUE(snapshot[0].editor.has_value());
    EXPECT_EQ(snapshot[0].editor.value().state.caretUtf16, 1U);
    EXPECT_EQ(snapshot[0].editor.value().state.selectionEndUtf16, 1U);
    EXPECT_EQ(snapshot[0].editor.value().state.compositionEndUtf16, 1U);
    EXPECT_TRUE(snapshot[0].editor.value().state.isCaretVisible);
    EXPECT_EQ(snapshot[0].editor.value().state.scrollOffsetX, 4.0F);

    // A caret that has not moved is not a repaint, which is what keeps a field nobody is typing in idle.
    scene.setEditorState(2, editorState);

    EXPECT_TRUE(scene.takeDamage().empty());
}

std::string paintedText(RetainedScene& scene) {
    return scene.snapshot().at(0).text.value().attributedString->getString();
}

SceneEditorState publishedState(const std::string& text) {
    facebook::react::AttributedString value;

    if (!text.empty()) {
        value.appendFragment({.string = text, .textAttributes = {}, .parentShadowView = {}});
    }

    return SceneEditorState{.text = std::make_shared<const facebook::react::AttributedString>(value)};
}

/** #1006: the state commit of an earlier key press mounts after the scene already shows a later one. */
TEST(RetainedSceneTextInputTest, AnOlderCommitDoesNotReplaceThePublishedText) {
    RetainedScene scene;
    const ShadowView mounted = makeTextInput(2, textInputFrame(), "", textInputProps());
    const ShadowView older = makeTextInput(2, textInputFrame(), "h", textInputProps());

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, mounted);
    EXPECT_TRUE(scene.setEditorState(2, publishedState("hi")));
    EXPECT_EQ(paintedText(scene), "hi");

    scene.updateNode(older);

    EXPECT_EQ(paintedText(scene), "hi");
    EXPECT_FALSE(scene.setEditorState(2, publishedState("hi")));
    EXPECT_TRUE(scene.setEditorState(2, publishedState("")));
    EXPECT_EQ(paintedText(scene), "");
    EXPECT_TRUE(scene.setEditorState(2, SceneEditorState{}));
    EXPECT_EQ(paintedText(scene), "");
}

TEST(RetainedSceneTextInputTest, ThePublishedTextTurnsThePlaceholderOffAndOn) {
    RetainedScene scene;
    const std::shared_ptr<react_native_linux::TextInputProps> props = textInputProps();

    props->placeholder = "Search";
    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeTextInput(2, textInputFrame(), "", props));
    EXPECT_EQ(paintedText(scene), "Search");

    scene.setEditorState(2, publishedState("h"));
    EXPECT_EQ(paintedText(scene), "h");
    EXPECT_FALSE(scene.snapshot().at(0).editor.value().isPlaceholder);

    scene.setEditorState(2, publishedState(""));
    EXPECT_EQ(paintedText(scene), "Search");
    EXPECT_TRUE(scene.snapshot().at(0).editor.value().isPlaceholder);
}

TEST(RetainedSceneTextInputTest, ThePublishedTextKeepsTheStyleOfEachFragment) {
    RetainedScene scene;
    facebook::react::AttributedString value;
    facebook::react::TextAttributes highlighted;

    highlighted.foregroundColor = red();
    value.appendFragment({.string = "hi ", .textAttributes = {}, .parentShadowView = {}});
    value.appendFragment({.string = "@you", .textAttributes = highlighted, .parentShadowView = {}});
    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeTextInput(2, textInputFrame(), "", textInputProps()));
    scene.setEditorState(2, SceneEditorState{.text = std::make_shared<const facebook::react::AttributedString>(value)});

    EXPECT_TRUE(scene.snapshot().at(0).text.value().attributedString->isContentEqual(value));

    // The same letters in another colour are a change.
    value.getFragments().back().textAttributes = {};
    EXPECT_TRUE(scene.setEditorState(
        2, SceneEditorState{.text = std::make_shared<const facebook::react::AttributedString>(value)}));
    EXPECT_TRUE(scene.snapshot().at(0).text.value().attributedString->isContentEqual(value));
}

/** A field that turns secure keeps the plain text published before, until the controller publishes the masked one. */
TEST(RetainedSceneTextInputTest, AFieldThatTurnsSecureMasksThePublishedText) {
    RetainedScene scene;
    const std::shared_ptr<react_native_linux::TextInputProps> secure = textInputProps();

    secure->secureTextEntry = true;
    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, makeTextInput(2, textInputFrame(), "", textInputProps()));
    scene.setEditorState(2, publishedState("hi"));
    scene.updateNode(makeTextInput(2, textInputFrame(), "hi", secure));

    EXPECT_EQ(paintedText(scene), "••");
    EXPECT_EQ(scene.snapshot().at(0).editor.value().state.text, nullptr);
    EXPECT_EQ(scene.dump().find("hi"), std::string::npos);
}

TEST(RetainedSceneTextInputTest, DeletingAFieldForgetsItsEditorState) {
    RetainedScene scene;
    const ShadowView field = makeTextInput(2, textInputFrame(), "hi", textInputProps());

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, field);
    scene.setEditorState(2, SceneEditorState{.caretUtf16 = 1, .isCaretVisible = true});
    scene.removeChild(kSurfaceTag, field);
    scene.deleteNode(2);
    addChild(scene, kSurfaceTag, field);

    const SceneSnapshot snapshot = scene.snapshot();

    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_FALSE(snapshot[0].editor.value().state.isCaretVisible);
}

/** The controller can still hold a field the mount thread deletes, and React can mount another one under its tag. */
TEST(RetainedSceneTextInputTest, TextPublishedForADeletedFieldIsNotTheNextFieldsText) {
    RetainedScene scene;
    const ShadowView deleted = makeTextInput(2, textInputFrame(), "old", textInputProps());

    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    addChild(scene, kSurfaceTag, deleted);
    scene.removeChild(kSurfaceTag, deleted);
    scene.deleteNode(2);

    EXPECT_FALSE(scene.setEditorState(2, publishedState("old")));

    addChild(scene, kSurfaceTag, makeTextInput(2, textInputFrame(), "new", textInputProps()));
    EXPECT_EQ(paintedText(scene), "new");
}

#pragma mark - transformed rows under scroll (#47)

// The fixture both scroll tests build: a ScrollView clipping its rows, plus two transformed rows inside it.
// The scroll offset travels the production path - `ScrollViewState` on the node - so `readScrollContent`,
// `contentOrigin` and the clip stack are what the assertions exercise.
facebook::react::ShadowView makeScrollViewAt(facebook::react::Tag tag, facebook::react::Point contentOffset) {
    facebook::react::ShadowView shadowView;

    shadowView.tag = tag;
    shadowView.componentName = "ScrollView";
    shadowView.layoutMetrics.frame = facebook::react::Rect{.origin = {0, 0}, .size = {.width = 400, .height = 600}};

    const auto scrollState = std::make_shared<facebook::react::ConcreteState<facebook::react::ScrollViewState>>(
        std::make_shared<facebook::react::ScrollViewState>(facebook::react::ScrollViewState{contentOffset, {}, 0}),
        facebook::react::ShadowNodeFamily::Weak{});

    shadowView.state = scrollState;

    return shadowView;
}

struct ScrolledListFixture {
    RetainedScene scene;
    std::shared_ptr<ViewProps> rowProps = propsWithBackground(blue());

    // The surface, a clipping ScrollView, and the clearing take: every scroll test starts from this state.
    void buildScrollList() {
        scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
        scene.createNode(makeScrollViewAt(2, {0, 0}));
        scene.insertChild(kSurfaceTag, makeScrollViewAt(2, {0, 0}), 0);
    }
};

TEST(RetainedSceneDamageTest, AScrolledRotatedRowDamagesTheTransformedBoundsAtBothOffsets) {
    ScrolledListFixture fixture;

    fixture.rowProps->transform = facebook::react::Transform::RotateZ(kQuarterTurnRadians);

    fixture.buildScrollList();
    fixture.scene.takeDamage();

    const facebook::react::ShadowView row = makeStyledView(3, makeRect(100, 250, 200, 100), fixture.rowProps);

    fixture.scene.createNode(row);
    fixture.scene.insertChild(2, row, 0);

    fixture.scene.takeDamage();

    // The scroll: the content offset moves by 150 - the row
    // frame itself is untouched, exactly as a real scroll leaves it.
    fixture.scene.setScrollOffset(2, {0, -150});

    const SceneDamage damage = fixture.scene.takeDamage();

    ASSERT_FALSE(damage.empty());

    // A 200x100 row rotated 45 degrees has an axis-aligned bounding box of (w + h)/sqrt(2) per side around its
    // centre (200, 300): x 93.93..306.07, y 193.93..406.07. Independently computed, and the same half-extents
    // the assert below pins.
    //
    // The scroll offset then moves the painted row down by 150 - the row centre paints at 450 - and the frame
    // update damages BOTH paints: the union spans the old box top (193.93) to the new box bottom (556.07),
    // which is one rotated box wide and one rotated box tall plus the scroll distance.
    const float rotatedSide = (200.0F + 100.0F) * 0.70710678F;

    expectRect(boundsOf(damage),
               makeRect(200.0F - rotatedSide / 2.0F, 300.0F - rotatedSide / 2.0F, rotatedSide, rotatedSide + 150.0F));
}

TEST(RetainedSceneDamageTest, ATransformedRowOverhangingAClipIsCutTheSameScrolledOrLaidOut) {
    const std::shared_ptr<ViewProps> rowProps = propsWithBackground(blue());
    rowProps->transform = facebook::react::Transform::Scale(2, 2, 1);

    // Laid out inside the clip: created directly at the final painted position (contentOffset 0, row frame
    // y = 250, which hangs below the 150-tall viewport).
    RetainedScene laidOut;
    laidOut.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    laidOut.createNode(makeScrollViewAt(2, {0, 0}));
    laidOut.insertChild(kSurfaceTag, makeScrollViewAt(2, {0, 0}), 0);

    laidOut.takeDamage();

    const facebook::react::ShadowView row = makeStyledView(3, makeRect(50, 250, 200, 100), rowProps);

    laidOut.createNode(row);
    laidOut.insertChild(2, row, 0);

    const SceneSnapshot laidOutSnapshot = laidOut.snapshot();
    const SceneDamage laidOutDamage = laidOut.takeDamage();

    // The same painted position reached by scrolling: the row is created at content frame y = 100 and the
    // contentOffset (0, -150) shifts it down to the same painted 250 - row frame untouched.
    RetainedScene scrolled;
    scrolled.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    scrolled.createNode(makeScrollViewAt(2, {0, 0}));
    scrolled.insertChild(kSurfaceTag, makeScrollViewAt(2, {0, 0}), 0);

    scrolled.takeDamage();

    const facebook::react::ShadowView scrolledRow = makeStyledView(3, makeRect(50, 100, 200, 100), rowProps);

    scrolled.createNode(scrolledRow);
    scrolled.insertChild(2, scrolledRow, 0);

    scrolled.setScrollOffset(2, {0, -150});

    EXPECT_TRUE(sameSnapshot(scrolled.snapshot(), laidOutSnapshot));

    const SceneDamage scrolledDamage = scrolled.takeDamage();
    ASSERT_FALSE(scrolledDamage.empty());

    // The scrolled scene damages the pre-scroll paint too; its final rect is the laid-out twin's clipped row.
    ASSERT_FALSE(laidOutDamage.empty());
    EXPECT_EQ(scrolledDamage.back(), laidOutDamage.back());
}

/**
 * Point 4: scrolling down 150 and back 150 restores a snapshot identical to the start, and the return trip
 * damages exactly the band the outward trip did.
 */
TEST(RetainedSceneDamageTest, ScrollByNThenMinusNRestoresTheSnapshotAndMirrorsTheDamage) {
    ScrolledListFixture fixture;

    fixture.buildScrollList();
    fixture.scene.takeDamage();

    const facebook::react::ShadowView row = makeStyledView(3, makeRect(50, 200, 300, 100), fixture.rowProps);

    fixture.scene.createNode(row);
    fixture.scene.insertChild(2, row, 0);

    const SceneSnapshot original = fixture.scene.snapshot();

    fixture.scene.takeDamage();

    fixture.scene.setScrollOffset(2, {0, -150});

    const SceneDamage outwardDamage = fixture.scene.takeDamage();
    ASSERT_FALSE(outwardDamage.empty());

    fixture.scene.setScrollOffset(2, {0, 0});

    const SceneDamage returnDamage = fixture.scene.takeDamage();
    ASSERT_FALSE(returnDamage.empty());

    EXPECT_TRUE(sameSnapshot(fixture.scene.snapshot(), original));
    EXPECT_EQ(boundsOf(returnDamage), boundsOf(outwardDamage));
}

/**
 * Point 1: an incrementally scrolled transformed list ends where a freshly committed scene with the same rows
 * and the same final offset stands - the full-repaint equivalence, in content including transforms and clips.
 */
TEST(RetainedSceneDamageTest, AnIncrementallyScrolledTransformedListMatchesAFreshBuild) {
    const std::shared_ptr<ViewProps> rowProps = propsWithBackground(blue());
    rowProps->transform = facebook::react::Transform::RotateZ(kQuarterTurnRadians);

    RetainedScene incremental;
    incremental.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    incremental.createNode(makeScrollViewAt(2, {0, 0}));
    incremental.insertChild(kSurfaceTag, makeScrollViewAt(2, {0, 0}), 0);

    incremental.takeDamage();

    const facebook::react::ShadowView firstRow = makeStyledView(3, makeRect(100, 100, 200, 100), rowProps);
    const facebook::react::ShadowView secondRow = makeStyledView(4, makeRect(100, 300, 200, 100), rowProps);

    incremental.createNode(firstRow);
    incremental.insertChild(2, firstRow, 0);
    incremental.createNode(secondRow);
    incremental.insertChild(2, secondRow, 0);

    for (const float offset : {0.0F, -150.0F, -300.0F}) {
        incremental.setScrollOffset(2, {0, offset});
    }

    RetainedScene fresh;
    fresh.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
    fresh.createNode(makeScrollViewAt(2, {0, -300}));
    fresh.insertChild(kSurfaceTag, makeScrollViewAt(2, {0, -300}), 0);

    fresh.createNode(firstRow);
    fresh.insertChild(2, firstRow, 0);
    fresh.createNode(secondRow);
    fresh.insertChild(2, secondRow, 0);

    EXPECT_TRUE(sameSnapshot(incremental.snapshot(), fresh.snapshot()));
}

} // namespace
