#include "LinuxMountingManager.h"
#include "RetainedScene.h"
#include "SceneTestSupport.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <folly/dynamic.h>
#include <gtest/gtest.h>
#include <latch>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <yoga/enums/Overflow.h>

#include <react/renderer/attributedstring/AttributedString.h>
#include <react/renderer/attributedstring/ParagraphAttributes.h>
#include <react/renderer/attributedstring/TextAttributes.h>
#include <react/renderer/components/text/ParagraphState.h>
#include <react/renderer/components/view/ViewProps.h>
#include <react/renderer/core/ConcreteState.h>
#include <react/renderer/graphics/Transform.h>

// Issue #884: what `SceneWalk::Visible` leaves out, and that nothing with a pixel or a press in it is ever left out.

namespace {

using facebook::react::AttributedString;
using react_native_linux::mapPoint;
using react_native_linux::SceneClip;
using react_native_linux::SceneMatrix;
using react_native_linux::SceneWalk;

constexpr Tag kScrollTag = 2;
constexpr Tag kContentTag = 3;
constexpr Tag kFirstRowTag = 10;
constexpr int kRowCount = 40;
constexpr float kRowHeight = 50;
constexpr float kQuarterTurnRadians = 0.78539816F;
constexpr size_t kConcurrentScrolls = 200;

ShadowView scrollAt(float y) {
    return makeScrollView(kScrollTag, makeRect(0, 0, 400, 200), Point{.x = 0, .y = y},
                          makeRect(0, 0, 400, kRowCount * kRowHeight));
}

Tag rowTag(int row) { return kFirstRowTag + (row * 2); }

ShadowView rowAt(int row, const std::shared_ptr<ViewProps>& props) {
    return makeStyledView(rowTag(row), makeRect(0, static_cast<float>(row) * kRowHeight, 200, kRowHeight), props);
}

/** A 200-point viewport over 40 rows of 50 points, each styled by its own props. */
struct List {
    RetainedScene scene;

    explicit List(const std::shared_ptr<ViewProps>& props = propsWithBackground(blue())) {
        scene.createSurfaceRoot(kSurfaceTag, Size{.width = 800, .height = 600});
        addChild(scene, kSurfaceTag, scrollAt(0));
        addChild(scene, kScrollTag, makeView(kContentTag, makeRect(0, 0, 400, kRowCount * kRowHeight)));

        for (int row = 0; row < kRowCount; ++row) {
            addChild(scene, kContentTag, rowAt(row, props));
        }
    }

    void scrollTo(float y) { scene.updateNode(scrollAt(y)); }

    bool isVisible(Tag tag) const {
        return std::ranges::any_of(scene.snapshot(SceneWalk::Visible),
                                   [tag](const ScenePrimitive& primitive) { return primitive.tag == tag; });
    }
};

Rect boundsOf(const Rect& rect, const SceneMatrix& matrix) {
    const float right = rect.getMaxX();
    const float bottom = rect.getMaxY();

    return Rect::boundingRect(mapPoint(matrix, rect.origin), mapPoint(matrix, {.x = right, .y = rect.origin.y}),
                              mapPoint(matrix, {.x = right, .y = bottom}),
                              mapPoint(matrix, {.x = rect.origin.x, .y = bottom}));
}

/** The part of a primitive its clips leave, computed from the primitive alone. */
Rect visibleBounds(const ScenePrimitive& primitive) {
    Rect bounds = boundsOf(shadowExtent(primitive.frame, primitive.shadows), primitive.matrix);

    for (const SceneClip& clip : primitive.clips) {
        bounds = Rect::intersect(bounds, boundsOf(clip.frame, clip.matrix));
    }

    return bounds;
}

/** Every tag the full walk paints with a pixel inside its clips, in paint order. */
std::vector<Tag> visibleTags(const SceneSnapshot& snapshot) {
    std::vector<Tag> tags;

    for (const ScenePrimitive& primitive : snapshot) {
        const Rect bounds = visibleBounds(primitive);

        if (bounds.size.width * bounds.size.height > 0) {
            tags.push_back(primitive.tag);
        }
    }

    return tags;
}

std::optional<Rect> unionOfVisible(const SceneSnapshot& snapshot) {
    std::optional<Rect> bounds;

    for (const ScenePrimitive& primitive : snapshot) {
        const Rect visible = visibleBounds(primitive);

        if (visible.size.width * visible.size.height > 0) {
            Rect merged = bounds.value_or(visible);

            merged.unionInPlace(visible);
            bounds = merged;
        }
    }

    return bounds;
}

/** Scrolls the whole list in steps that never line up with a row, and holds each step to the full walk. */
void expectEveryStepMatchesTheFullWalk(RetainedScene& scene) {
    for (float offset = 0; offset < kRowCount * kRowHeight; offset += 33.3F) {
        scene.takeDamage();

        const std::optional<Rect> before = unionOfVisible(scene.snapshot());

        scene.updateNode(scrollAt(offset));

        const SceneSnapshot full = scene.snapshot();
        const SceneSnapshot visible = scene.snapshot(SceneWalk::Visible);

        EXPECT_EQ(visibleTags(visible), visibleTags(full)) << "at offset " << offset;
        EXPECT_LT(visible.size(), full.size() / 2) << "at offset " << offset;

        SceneDamage expected;

        for (const std::optional<Rect>& bounds : {before, unionOfVisible(full)}) {
            if (bounds.has_value()) {
                expected.push_back(bounds.value());
            }
        }

        EXPECT_EQ(scene.takeDamage(), expected) << "at offset " << offset;
    }
}

ShadowView makeText(Tag tag, Rect frame, std::vector<AttributedString::Fragment> fragments,
                    int maximumNumberOfLines = 0) {
    ShadowView shadowView = makeParagraph(tag, frame, "");
    AttributedString attributedString;
    facebook::react::ParagraphAttributes attributes;

    for (AttributedString::Fragment& fragment : fragments) {
        attributedString.appendFragment(std::move(fragment));
    }

    attributes.maximumNumberOfLines = maximumNumberOfLines;
    shadowView.state = std::make_shared<const facebook::react::ConcreteState<facebook::react::ParagraphState>>(
        std::make_shared<const facebook::react::ParagraphState>(
            facebook::react::ParagraphState{attributedString, attributes, {}}),
        facebook::react::ShadowNodeFamily::Weak{});

    return shadowView;
}

AttributedString::Fragment fragmentOf(std::string text, float fontSize) {
    AttributedString::Fragment fragment;

    fragment.string = std::move(text);
    fragment.textAttributes.fontSize = fontSize;

    return fragment;
}

/** Whether a paragraph framed at 400 to 420 is still painted by a 200-point viewport that starts at `offset`. */
bool isTextVisibleFrom(float offset, std::vector<AttributedString::Fragment> fragments, int maximumNumberOfLines = 0) {
    List list;

    addChild(list.scene, kContentTag,
             makeText(kFirstRowTag + 1, makeRect(0, 400, 100, 20), std::move(fragments), maximumNumberOfLines));
    list.scrollTo(offset);

    return list.isVisible(kFirstRowTag + 1);
}

TEST(SceneCullingTest, AStepOfAPlainListPaintsOnlyWhatTheViewportHolds) {
    List list;

    expectEveryStepMatchesTheFullWalk(list.scene);
    list.scrollTo(500);

    // Four rows, the one on each side that shares an edge with the viewport, and the scroll indicator.
    EXPECT_EQ(list.scene.snapshot(SceneWalk::Visible).size(), 7U);
    EXPECT_EQ(list.scene.snapshot().size(), static_cast<size_t>(kRowCount) + 1);
}

TEST(SceneCullingTest, RowsThatPaintOutsideTheirFramesAreKeptWhileTheyShow) {
    const std::shared_ptr<ViewProps> shadowed = propsWithBackground(blue());
    const std::shared_ptr<ViewProps> rotated = propsWithBackground(blue());

    shadowed->boxShadow = {
        facebook::react::BoxShadow{.offsetX = 0, .offsetY = 90, .blurRadius = 8, .spreadDistance = 2, .color = red()}};
    rotated->transform = Transform::RotateZ(kQuarterTurnRadians);

    for (const std::shared_ptr<ViewProps>& props : {shadowed, rotated}) {
        List list{props};

        expectEveryStepMatchesTheFullWalk(list.scene);
    }
}

TEST(SceneCullingTest, AChildOutsideItsRowIsPaintedAndPressableUnlessTheRowClips) {
    for (const bool isClipping : {false, true}) {
        const std::shared_ptr<ViewProps> props = propsWithBackground(blue());

        props->yogaStyle.setOverflow(isClipping ? facebook::yoga::Overflow::Hidden : facebook::yoga::Overflow::Visible);

        List list{props};
        const Tag child = rowTag(20) + 1;

        // Row 20 is at 1000; its child paints 300 points further down.
        addChild(list.scene, rowTag(20), makePaintedView(child, makeRect(250, 300, 40, 40), red()));
        expectEveryStepMatchesTheFullWalk(list.scene);
        list.scrollTo(1200);

        EXPECT_EQ(list.isVisible(child), !isClipping);
        EXPECT_EQ(list.scene.findNodeAtPoint(kSurfaceTag, {.x = 260, .y = 110}).tag, isClipping ? kContentTag : child);
    }
}

TEST(SceneCullingTest, ANestedScrollViewIsCutByBothClipsAndMovesItsOwnContentOnly) {
    List list;
    const Rect frame = makeRect(0, 1000, 400, 100);
    const Rect content = makeRect(0, 0, 400, 1000);

    addChild(list.scene, kContentTag, makeScrollView(4, frame, {}, content));

    for (int row = 0; row < 20; ++row) {
        addChild(list.scene, 4,
                 makePaintedView(rowTag(row) + 1, makeRect(0, static_cast<float>(row) * 50, 100, 50), red()));
    }

    expectEveryStepMatchesTheFullWalk(list.scene);
    list.scrollTo(1000);
    EXPECT_TRUE(list.isVisible(rowTag(0) + 1));
    EXPECT_FALSE(list.isVisible(rowTag(10) + 1));

    list.scene.updateNode(makeScrollView(4, frame, {.x = 0, .y = 500}, content));
    EXPECT_FALSE(list.isVisible(rowTag(0) + 1));
    EXPECT_TRUE(list.isVisible(rowTag(10) + 1));
}

TEST(SceneCullingTest, ARowAnAnimationMovesWithoutACommitIsFoundWhereItIsNow) {
    List list;
    const auto moveBy = [&list](double distance) {
        list.scene.applyAnimatedProps(
            rowTag(30),
            folly::dynamic::object("transform", folly::dynamic::array(folly::dynamic::object("translateY", distance))));
    };

    EXPECT_FALSE(list.isVisible(rowTag(30)));
    EXPECT_NE(list.scene.findNodeAtPoint(kSurfaceTag, {.x = 10, .y = 110}).tag, rowTag(30));

    // Row 30 is at 1500.
    moveBy(-1400);
    EXPECT_TRUE(list.isVisible(rowTag(30)));

    for (int row = 0; row < 5; ++row) {
        list.scene.removeChild(kContentTag, rowAt(row, propsWithBackground(blue())));
        list.scene.deleteNode(rowTag(row));
    }

    EXPECT_EQ(list.scene.findNodeAtPoint(kSurfaceTag, {.x = 10, .y = 110}).tag, rowTag(30));

    moveBy(0);
    EXPECT_FALSE(list.isVisible(rowTag(30)));
}

TEST(SceneCullingTest, ADescendantAnAnimationMovesIsFoundThroughEveryAncestor) {
    List list;
    const Tag child = rowTag(30) + 1;

    // Row 30 is at 1500, so its child moves to 100, beside the 200-point wide rows.
    addChild(list.scene, rowTag(30), makePaintedView(child, makeRect(250, 0, 40, 40), red()));
    EXPECT_FALSE(list.isVisible(child));

    list.scene.applyAnimatedProps(
        child, folly::dynamic::object("transform", folly::dynamic::array(folly::dynamic::object("translateY", -1400))));

    EXPECT_TRUE(list.isVisible(child));
    EXPECT_EQ(list.scene.findNodeAtPoint(kSurfaceTag, {.x = 260, .y = 110}).tag, child);
}

TEST(SceneCullingTest, AChildListedUnderAFormerParentAfterItsDeletionIsSkipped) {
    List list;
    const ShadowView row = rowAt(1, propsWithBackground(blue()));

    list.scene.insertChild(kSurfaceTag, row, 0);
    list.scene.deleteNode(row.tag);

    EXPECT_EQ(visibleTags(list.scene.snapshot(SceneWalk::Visible)), visibleTags(list.scene.snapshot()));
    EXPECT_FALSE(list.isVisible(row.tag));
}

TEST(SceneCullingTest, TextIsKeptForAsFarAsItsGlyphsCanReachAndNoFurther) {
    constexpr float kUnset = std::numeric_limits<float>::quiet_NaN();

    // One short line of 10 points reaches three font sizes past its frame, which ends at 420.
    EXPECT_TRUE(isTextVisibleFrom(445, {fragmentOf("a", 10)}));
    EXPECT_FALSE(isTextVisibleFrom(480, {fragmentOf("a", 10)}));

    // The same with no size of its own, at the 14 points a paragraph is then laid out with.
    EXPECT_TRUE(isTextVisibleFrom(460, {fragmentOf("a", kUnset)}));

    // Lines the frame has no room for, unless a limit drops them.
    EXPECT_TRUE(isTextVisibleFrom(480, {fragmentOf("a\nb\nc\nd\ne", 10)}));
    EXPECT_TRUE(isTextVisibleFrom(480, {fragmentOf(std::string(100, 'a'), 10)}));
    EXPECT_FALSE(isTextVisibleFrom(480, {fragmentOf(std::string(100, 'a'), 10)}, 1));

    AttributedString::Fragment shadowed = fragmentOf("a", 10);

    shadowed.textAttributes.textShadowOffset = Size{.width = 0, .height = 80};
    shadowed.textAttributes.textShadowRadius = 5;
    EXPECT_TRUE(isTextVisibleFrom(520, {shadowed}));

    AttributedString::Fragment attachment = fragmentOf(AttributedString::Fragment::AttachmentCharacter(), 10);

    attachment.parentShadowView = makeView(kFirstRowTag + 3, makeRect(0, 0, 10, 300));
    ASSERT_TRUE(attachment.isAttachment());
    EXPECT_TRUE(isTextVisibleFrom(650, {attachment, fragmentOf("a", 10)}));
}

TEST(SceneCullingTest, ALineHeightBoundsHowFarALongMessageIsTrustedToReach) {
    static constexpr int kMessageCount = 40;
    static constexpr float kMessageHeight = 340;
    const auto paintedMessages = [](float lineHeight) {
        List list;
        AttributedString::Fragment message = fragmentOf(std::string(1000, 'a'), 14);

        message.textAttributes.lineHeight = lineHeight;

        for (int row = 0; row < kMessageCount; ++row) {
            addChild(list.scene, kContentTag,
                     makeText(rowTag(row) + 1,
                              makeRect(0, static_cast<float>(row) * kMessageHeight, 400, kMessageHeight), {message}));
        }

        list.scrollTo(20 * kMessageHeight);

        return std::ranges::count_if(std::views::iota(0, kMessageCount),
                                     [&list](int row) { return list.isVisible(rowTag(row) + 1); });
    };

    // The viewport shows message 20 alone; the others are above it, kept for the 71 lines each could have.
    EXPECT_EQ(paintedMessages(20), 5);
    EXPECT_EQ(paintedMessages(std::numeric_limits<float>::quiet_NaN()), 9);
}

TEST(SceneCullingTest, AFieldsTextNeverLeavesItsBox) {
    List list;

    addChild(list.scene, kContentTag,
             makeTextInput(kFirstRowTag + 1, makeRect(0, 400, 100, 20), "a\nb\nc\nd\ne", textInputProps()));
    list.scrollTo(425);

    EXPECT_FALSE(list.isVisible(kFirstRowTag + 1));
}

// The TSan half: `snapshot` and `findNodeAtPoint` are const and still write the cached extents, so the frame thread's
// calls and the JavaScript thread's mounts are only safe because every one of them takes the scene mutex.
TEST(SceneCullingLifetimeTest, ScrollingAndMountingWhileTheFrameThreadTakesFramesAndHitTestsIsSerialized) {
    LinuxMountingManager manager;
    std::latch startLatch{2};
    std::atomic<bool> isMounting{true};
    const ShadowView extraRow = rowAt(kRowCount, propsWithBackground(red()));

    manager.startSurface(kSurfaceTag, Size{.width = 800, .height = 600});

    ShadowViewMutationList mounting;
    const auto mount = [&mounting](Tag parent, const ShadowView& view) {
        mounting.push_back(ShadowViewMutation::CreateMutation(view));
        mounting.push_back(ShadowViewMutation::InsertMutation(parent, view, 0));
    };

    mount(kSurfaceTag, scrollAt(0));
    mount(kScrollTag, makeView(kContentTag, makeRect(0, 0, 400, kRowCount * kRowHeight)));

    for (int row = 0; row < kRowCount; ++row) {
        mount(kContentTag, rowAt(row, propsWithBackground(blue())));
    }

    manager.executeMount(kSurfaceTag, transactionOf(std::move(mounting)));

    std::thread mountingThread([&] {
        startLatch.arrive_and_wait();

        for (size_t step = 0; step < kConcurrentScrolls; ++step) {
            const auto offset = static_cast<float>(step % kRowCount) * kRowHeight;

            manager.executeMount(kSurfaceTag,
                                 transactionOf({ShadowViewMutation::UpdateMutation(scrollAt(0), scrollAt(offset), 0),
                                                ShadowViewMutation::CreateMutation(extraRow),
                                                ShadowViewMutation::InsertMutation(kContentTag, extraRow, 0)}));
            manager.executeMount(kSurfaceTag,
                                 transactionOf({ShadowViewMutation::RemoveMutation(kContentTag, extraRow, 0),
                                                ShadowViewMutation::DeleteMutation(extraRow)}));
        }

        isMounting.store(false);
    });

    startLatch.arrive_and_wait();

    while (isMounting.load()) {
        manager.takeFrame();
        static_cast<void>(manager.findNodeAtPoint(kSurfaceTag, {.x = 10, .y = 100}));
    }

    mountingThread.join();

    // The rows and the scroll indicator.
    EXPECT_EQ(manager.snapshotScene().size(), static_cast<size_t>(kRowCount) + 1);
}

} // namespace
