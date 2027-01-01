#include "InputPipeline.h"
#include "ScrollController.h"
#include "ScrollEventCadence.h"
#include "ScrollPhysics.h"
#include "ShadowTreeTestSupport.h"
#include "TextInputComponent.h"

#include <LinuxMountingManager.h>
#include <algorithm>
#include <cstddef>
#include <gtest/gtest.h>
#include <limits>
#include <numeric>
#include <utility>
#include <vector>

#include <react/renderer/components/scrollview/ScrollViewComponentDescriptor.h>
#include <react/renderer/components/scrollview/ScrollViewShadowNode.h>
#include <react/renderer/core/LayoutConstraints.h>
#include <react/renderer/core/LayoutContext.h>
#include <react/renderer/graphics/Point.h>
#include <react/renderer/mounting/ShadowTree.h>

namespace {

using facebook::react::ScrollViewComponentDescriptor;
using facebook::react::UIManager;
using react_native_linux::clampScrollOffset;
using react_native_linux::decelerateAxis;
using react_native_linux::dragAxis;
using react_native_linux::hasSnapPoints;
using react_native_linux::InputEvent;
using react_native_linux::InputEventKind;
using react_native_linux::InputQueue;
using react_native_linux::isScrollEvent;
using react_native_linux::kDecelerationRateFast;
using react_native_linux::kDecelerationRateNormal;
using react_native_linux::kWheelNotchDistance;
using react_native_linux::maintainedScrollOffset;
using react_native_linux::MaintainedScrollOffset;
using react_native_linux::MaintainVisibleContentPosition;
using react_native_linux::makeConfiguredShadowNode;
using react_native_linux::makeTaskDroppingUIManager;
using react_native_linux::maximumScrollOffset;
using react_native_linux::minimumScrollOffset;
using react_native_linux::PassThroughShadowTreeDelegate;
using react_native_linux::PointerDispatch;
using react_native_linux::PointerRouter;
using react_native_linux::SceneCommand;
using react_native_linux::ScrollAxisBounds;
using react_native_linux::ScrollAxisKind;
using react_native_linux::ScrollAxisState;
using react_native_linux::ScrollCadenceEvents;
using react_native_linux::ScrollCadenceFrame;
using react_native_linux::ScrollChildFrame;
using react_native_linux::ScrollController;
using react_native_linux::ScrollDestination;
using react_native_linux::ScrollEventCadence;
using react_native_linux::ScrollSnapAlignment;
using react_native_linux::ScrollSnapConfiguration;
using react_native_linux::scrollToDestination;
using react_native_linux::settleTargetOffset;
using react_native_linux::TextInputComponentDescriptor;
using react_native_linux::velocityForTravel;

constexpr SurfaceId kSurfaceId = 1;
using ChildList = std::vector<std::shared_ptr<const ShadowNode>>;

// One 60 Hz frame and one 120 Hz frame, in milliseconds.
constexpr double kFrameMilliseconds60Hz = 1000.0 / 60.0;
constexpr double kFrameMilliseconds120Hz = 1000.0 / 120.0;

// The per-frame decay factors the per-millisecond constants work out as at 60 Hz. These are the numbers
// *ScrollView* in docs/cpp-toolchain.md quotes, asserted here so the documented mapping is a test rather than a
// claim.
constexpr double kNormalDecayPerFrame60Hz = 0.967184;
constexpr double kFastDecayPerFrame60Hz = 0.845771;
constexpr double kDecayTolerance = 1e-4;

// Longer than any fling in this file travels, so nothing clamps unless the test is about clamping.
constexpr double kUnboundedContent = 1e6;
constexpr double kViewportLength = 150.0;

// The fixture's real geometry: 470 points of content in a 150 point viewport leaves 320 points to scroll.
constexpr double kContentLength = 470.0;
constexpr double kMaximumOffset = 320.0;

// Content shorter than the viewport it sits in: nothing scrolls, and the offset belongs at the start.
constexpr ScrollAxisBounds kShortContentBounds{.contentLength = 100.0, .viewportLength = kViewportLength};
constexpr ScrollAxisBounds kBounds{.contentLength = kContentLength, .viewportLength = kViewportLength};
constexpr ScrollAxisBounds kUnboundedBounds{.contentLength = kUnboundedContent, .viewportLength = kViewportLength};

// The inset table's geometry (#241): the same 470 points of content, 50 points of `contentInset` above it and 30
// below, so the range is [-50, 350] rather than [0, 320].
constexpr double kLeadingInset = 50.0;
constexpr double kTrailingInset = 30.0;
constexpr ScrollAxisBounds kInsetBounds{.contentLength = kContentLength,
                                        .viewportLength = kViewportLength,
                                        .leadingInset = kLeadingInset,
                                        .trailingInset = kTrailingInset};

// Longer than the slowest curve `decelerationRate` can ask for takes to come to rest.
constexpr size_t kSettleFrameLimit = 20000;

/**
 * Where a fling of `velocity` ends up, integrated one frame at a time until the physics reports it stopped.
 */
double settledOffset(double velocity, double frameMilliseconds, double decelerationRate) {
    ScrollAxisState axis{.offset = 0.0, .velocity = velocity};

    for (size_t frame = 0; frame < kSettleFrameLimit && axis.velocity != 0.0; ++frame) {
        axis = decelerateAxis(axis, frameMilliseconds, decelerationRate, kUnboundedBounds);
    }

    return axis.offset;
}

InputEvent makeScroll(InputEventKind kind, ScrollAxisKind scrollAxis, double amount) {
    return InputEvent{.kind = kind, .scrollAxis = scrollAxis, .scrollAmount = amount};
}

// Issue #45. The cadence is what `VirtualizedList` windowing is written against, so each of these is a sentence
// from that contract: a drag is bracketed once, momentum brackets itself inside it, the throttle bounds how often
// `onScroll` arrives without ever dropping the newest offset, and a boundary always reports where it ended.

ScrollCadenceFrame movingFrame(bool isDragging, bool isMomentumRunning, double throttleMilliseconds = 0.0) {
    return ScrollCadenceFrame{.frameMilliseconds = kFrameMilliseconds60Hz,
                              .throttleMilliseconds = throttleMilliseconds,
                              .hasMoved = true,
                              .isDragging = isDragging,
                              .isMomentumRunning = isMomentumRunning};
}

TEST(ScrollEventCadenceTest, AMovementUnderTheThrottleStaysOwedUntilItIsReported) {
    ScrollEventCadence cadence;
    ScrollCadenceFrame frame = movingFrame(true, false, 2 * kFrameMilliseconds60Hz);

    EXPECT_FALSE(cadence.advance(frame).scroll);
    EXPECT_TRUE(cadence.hasUnreportedMovement());

    frame.hasMoved = false;
    EXPECT_TRUE(cadence.advance(frame).scroll);
    EXPECT_FALSE(cadence.hasUnreportedMovement());
}

TEST(ScrollEventCadenceTest, AnUnthrottledFrameThatMovedReportsItAndOneThatDidNotDoesNot) {
    ScrollEventCadence cadence;
    const ScrollCadenceEvents moved = cadence.advance(movingFrame(true, false));

    EXPECT_TRUE(moved.beginDrag);
    EXPECT_TRUE(moved.scroll);

    ScrollCadenceFrame still = movingFrame(true, false);

    still.hasMoved = false;

    const ScrollCadenceEvents settled = cadence.advance(still);

    EXPECT_FALSE(settled.beginDrag);
    EXPECT_FALSE(settled.scroll);
}

TEST(ScrollEventCadenceTest, ADragIsBracketedExactlyOnceAndTheReleaseEndsItBeforeMomentumBegins) {
    ScrollEventCadence cadence;
    const ScrollCadenceEvents first = cadence.advance(movingFrame(true, false));
    const ScrollCadenceEvents second = cadence.advance(movingFrame(true, false));

    EXPECT_TRUE(first.beginDrag);
    EXPECT_FALSE(second.beginDrag);
    EXPECT_FALSE(first.endDrag);

    // The release: the finger is up and the fling has started, in one frame. Both are reported, and the struct
    // names them in the order they are emitted — the drag ends before the momentum begins.
    const ScrollCadenceEvents released = cadence.advance(movingFrame(false, true));

    EXPECT_TRUE(released.endDrag);
    EXPECT_TRUE(released.momentumBegin);
    EXPECT_TRUE(released.scroll);

    const ScrollCadenceEvents gliding = cadence.advance(movingFrame(false, true));

    EXPECT_FALSE(gliding.endDrag);
    EXPECT_FALSE(gliding.momentumBegin);

    ScrollCadenceFrame stopped = movingFrame(false, false);

    stopped.hasMoved = false;

    const ScrollCadenceEvents rest = cadence.advance(stopped);

    EXPECT_TRUE(rest.momentumEnd);
    EXPECT_FALSE(rest.scroll);
}

TEST(ScrollEventCadenceTest, TheThrottleIsAMinimumIntervalRatherThanASamplingRate) {
    constexpr double kThrottleMilliseconds = 50.0;
    ScrollEventCadence cadence;

    // 16.67 ms a frame against a 50 ms throttle: the first frame is under the interval and the third crosses it.
    EXPECT_FALSE(cadence.advance(movingFrame(true, false, kThrottleMilliseconds)).scroll);
    EXPECT_FALSE(cadence.advance(movingFrame(true, false, kThrottleMilliseconds)).scroll);
    EXPECT_TRUE(cadence.advance(movingFrame(true, false, kThrottleMilliseconds)).scroll);

    // And the interval starts again from the frame that reported, not from the one that moved.
    EXPECT_FALSE(cadence.advance(movingFrame(true, false, kThrottleMilliseconds)).scroll);
}

TEST(ScrollEventCadenceTest, AFrameThatMovedInsideTheIntervalIsFoldedIntoTheNextReport) {
    constexpr double kThrottleMilliseconds = 50.0;
    ScrollEventCadence cadence;
    ScrollCadenceFrame still = movingFrame(true, false, kThrottleMilliseconds);

    still.hasMoved = false;

    EXPECT_FALSE(cadence.advance(movingFrame(true, false, kThrottleMilliseconds)).scroll);

    // Nothing moves for two frames, but the movement from the first is still unreported when the interval
    // elapses, so it is reported then rather than lost.
    EXPECT_FALSE(cadence.advance(still).scroll);
    EXPECT_TRUE(cadence.advance(still).scroll);
}

TEST(ScrollEventCadenceTest, AThrottledDragReportsWhereItEndedWhateverTheIntervalSays) {
    constexpr double kThrottleMilliseconds = 1000.0;
    ScrollEventCadence cadence;

    EXPECT_FALSE(cadence.advance(movingFrame(true, false, kThrottleMilliseconds)).scroll);

    const ScrollCadenceEvents released = cadence.advance(movingFrame(false, false, kThrottleMilliseconds));

    EXPECT_TRUE(released.endDrag);
    EXPECT_TRUE(released.scroll);
}

TEST(ScrollEventCadenceTest, AThrottledFlingReportsWhereItStopped) {
    constexpr double kThrottleMilliseconds = 1000.0;
    ScrollEventCadence cadence;

    EXPECT_TRUE(cadence.advance(movingFrame(false, true, kThrottleMilliseconds)).momentumBegin);
    EXPECT_FALSE(cadence.advance(movingFrame(false, true, kThrottleMilliseconds)).scroll);

    const ScrollCadenceEvents stopped = cadence.advance(movingFrame(false, false, kThrottleMilliseconds));

    EXPECT_TRUE(stopped.momentumEnd);
    EXPECT_TRUE(stopped.scroll);
}

// Issue #109, and the rule core#34327 landed: a `scrollTo` to where the content already is is not a scroll. The
// geometry is the fixture's own — 470 points of content in a 150 point viewport — so the offset range is
// [0, kMaximumOffset].

ScrollDestination destinationFor(double currentOffset, double targetOffset, bool isAnimated = false) {
    return scrollToDestination(currentOffset, targetOffset, isAnimated, kDecelerationRateNormal, kBounds);
}

TEST(ScrollToDestinationTest, ScrollingToWhereTheContentAlreadyIsIsNoWorkAndEmitsNothing) {
    EXPECT_FALSE(destinationFor(120.0, 120.0).hasWork);
    EXPECT_FALSE(destinationFor(120.0, 120.0, true).hasWork);
}

TEST(ScrollToDestinationTest, ATargetPastEitherEndIsClampedBeforeItIsReturned) {
    // core#41034: the negative offset reached JavaScript because the clamp came after the event.
    const ScrollDestination beforeTheStart = destinationFor(120.0, -500.0);
    const ScrollDestination pastTheEnd = destinationFor(120.0, 5000.0);

    EXPECT_TRUE(beforeTheStart.hasWork);
    EXPECT_DOUBLE_EQ(beforeTheStart.offset, 0.0);
    EXPECT_TRUE(pastTheEnd.hasWork);
    EXPECT_DOUBLE_EQ(pastTheEnd.offset, kMaximumOffset);
}

TEST(ScrollToDestinationTest, AClampedTargetThatLandsOnTheCurrentOffsetIsStillNoWork) {
    // Already at the end, asked to go further: the clamp makes it the offset it is already at.
    EXPECT_FALSE(destinationFor(kMaximumOffset, 5000.0).hasWork);
    EXPECT_FALSE(destinationFor(0.0, -1.0).hasWork);
}

TEST(ScrollToDestinationTest, ContentShorterThanTheViewportSettlesAtZero) {
    const ScrollDestination destination =
        scrollToDestination(0.0, 300.0, false, kDecelerationRateNormal, kShortContentBounds);

    EXPECT_FALSE(destination.hasWork);
}

TEST(ScrollToDestinationTest, AnUnanimatedScrollArrivesImmediatelyAndCarriesNoVelocity) {
    const ScrollDestination destination = destinationFor(120.0, 300.0);

    EXPECT_TRUE(destination.hasWork);
    EXPECT_DOUBLE_EQ(destination.offset, 300.0);
    EXPECT_DOUBLE_EQ(destination.velocity, 0.0);
}

TEST(ScrollToDestinationTest, AnAnimatedScrollLeavesTheOffsetAloneAndFlicksTowardsTheTarget) {
    const ScrollDestination forwards = destinationFor(120.0, 300.0, true);
    const ScrollDestination backwards = destinationFor(300.0, 120.0, true);

    EXPECT_DOUBLE_EQ(forwards.offset, 120.0);
    EXPECT_DOUBLE_EQ(forwards.velocity, velocityForTravel(180.0, kDecelerationRateNormal));
    EXPECT_DOUBLE_EQ(backwards.velocity, -velocityForTravel(180.0, kDecelerationRateNormal));
}

// Issue #46. A ScrollView's content can shrink under an offset that was valid a frame ago — a list emptied, a
// paragraph re-measured shorter, an image that turned out smaller than its placeholder — and the offset has to
// follow it down in the same frame rather than sit past the end of the content until the next gesture. The rest
// state is the case that matters: nothing is moving, so only the per-frame re-clamp can do it.

TEST(ScrollPhysicsTest, AnOffsetAtRestFollowsContentThatShrankBelowIt) {
    // 320 was the end of 470 points of content; the content is now 300, so the end is 150.
    const ScrollAxisState resting{.offset = kMaximumOffset, .velocity = 0.0};
    const ScrollAxisState followed =
        decelerateAxis(resting, kFrameMilliseconds60Hz, kDecelerationRateNormal,
                       ScrollAxisBounds{.contentLength = 300.0, .viewportLength = kViewportLength});

    EXPECT_DOUBLE_EQ(followed.offset, 150.0);
    EXPECT_DOUBLE_EQ(followed.velocity, 0.0);
}

TEST(ScrollPhysicsTest, AnOffsetAtRestStaysPutWhenTheContentGrows) {
    const ScrollAxisState resting{.offset = 120.0, .velocity = 0.0};
    const ScrollAxisState unchanged =
        decelerateAxis(resting, kFrameMilliseconds60Hz, kDecelerationRateNormal,
                       ScrollAxisBounds{.contentLength = kContentLength * 2, .viewportLength = kViewportLength});

    EXPECT_DOUBLE_EQ(unchanged.offset, 120.0);
}

TEST(ScrollPhysicsTest, ContentThatNoLongerFillsTheViewportSendsTheOffsetHome) {
    const ScrollAxisState resting{.offset = 40.0, .velocity = 0.0};
    const ScrollAxisState home =
        decelerateAxis(resting, kFrameMilliseconds60Hz, kDecelerationRateNormal, kShortContentBounds);

    EXPECT_DOUBLE_EQ(home.offset, 0.0);
}

#pragma mark - contentInset (#241)

// Issue #241. `contentInset` is one thing to this arithmetic and one thing only: the range grows by the inset at
// each end, so the content may come to rest at `-inset.top` and at `contentSize + inset.bottom - viewport`. The
// axis has a leading end and a trailing end rather than four named edges, which is what makes the vertical
// `top`/`bottom` pair and the horizontal `left`/`right` pair the same rows of this table read twice.

struct InsetRangeCase {
    const char* what;
    ScrollAxisBounds bounds;
    double offset;
    double expected;
};

TEST(ScrollInsetTest, TheInsetExtendsTheRangeAtWhicheverEndsItIsSetOn) {
    const std::vector<InsetRangeCase> cases{
        {.what = "the leading inset is how far past the start of the content the offset may rest",
         .bounds = kInsetBounds,
         .offset = -400.0,
         .expected = -kLeadingInset},
        {.what = "the trailing inset is added to the content before the viewport is taken off it",
         .bounds = kInsetBounds,
         .offset = 400.0,
         .expected = kContentLength + kTrailingInset - kViewportLength},
        {.what = "an offset inside the range is untouched by either inset",
         .bounds = kInsetBounds,
         .offset = 200.0,
         .expected = 200.0},
        {.what = "the start of the content is still a resting place with an inset above it",
         .bounds = kInsetBounds,
         .offset = 0.0,
         .expected = 0.0},
        {.what = "an axis with no inset keeps the range it had before contentInset existed",
         .bounds = kBounds,
         .offset = -30.0,
         .expected = 0.0},
        {.what = "a leading inset alone leaves the end of the content where it was",
         .bounds = ScrollAxisBounds{.contentLength = kContentLength,
                                    .viewportLength = kViewportLength,
                                    .leadingInset = kLeadingInset},
         .offset = 400.0,
         .expected = kMaximumOffset},
        {.what = "a trailing inset alone leaves the start of the content where it was",
         .bounds = ScrollAxisBounds{.contentLength = kContentLength,
                                    .viewportLength = kViewportLength,
                                    .trailingInset = kTrailingInset},
         .offset = -1.0,
         .expected = 0.0},
        {.what = "content shorter than its viewport rests inside its own leading inset rather than above it",
         .bounds =
             ScrollAxisBounds{.contentLength = 100.0, .viewportLength = kViewportLength, .leadingInset = kLeadingInset},
         .offset = 0.0,
         .expected = -kLeadingInset},
    };

    for (const InsetRangeCase& insetCase : cases) {
        EXPECT_DOUBLE_EQ(clampScrollOffset(insetCase.offset, insetCase.bounds), insetCase.expected) << insetCase.what;
    }
}

TEST(ScrollInsetTest, TheEndsOfTheRangeAreTheInsetEndsAndNotTheContentEnds) {
    // core#57522: `scrollToEnd` reads this number, and reading the content's own end is what that issue is.
    EXPECT_DOUBLE_EQ(minimumScrollOffset(kInsetBounds), -kLeadingInset);
    EXPECT_DOUBLE_EQ(maximumScrollOffset(kInsetBounds), kContentLength + kTrailingInset - kViewportLength);
    EXPECT_DOUBLE_EQ(minimumScrollOffset(kBounds), 0.0);
    EXPECT_DOUBLE_EQ(maximumScrollOffset(kBounds), kMaximumOffset);
}

TEST(ScrollInsetTest, MomentumIntoAnInsetStopsDeadAtTheInsetEnd) {
    const ScrollAxisState intoTheLeadingInset =
        decelerateAxis(ScrollAxisState{.offset = -48.0, .velocity = -velocityForTravel(200.0, kDecelerationRateNormal)},
                       kFrameMilliseconds60Hz, kDecelerationRateNormal, kInsetBounds);
    const ScrollAxisState intoTheTrailingInset =
        decelerateAxis(ScrollAxisState{.offset = 348.0, .velocity = velocityForTravel(200.0, kDecelerationRateNormal)},
                       kFrameMilliseconds60Hz, kDecelerationRateNormal, kInsetBounds);

    EXPECT_DOUBLE_EQ(intoTheLeadingInset.offset, -kLeadingInset);
    EXPECT_EQ(intoTheLeadingInset.velocity, 0.0);
    EXPECT_DOUBLE_EQ(intoTheTrailingInset.offset, kMaximumOffset + kTrailingInset);
    EXPECT_EQ(intoTheTrailingInset.velocity, 0.0);
}

TEST(ScrollInsetTest, ADragIntoTheLeadingInsetCoversTheInsetAndNoMore) {
    const ScrollAxisState dragged = dragAxis(ScrollAxisState{}, -80.0, 10.0, kInsetBounds);

    EXPECT_DOUBLE_EQ(dragged.offset, -kLeadingInset);
    EXPECT_DOUBLE_EQ(dragged.velocity, -kLeadingInset / 10.0);
}

TEST(ScrollInsetTest, AScrollToPastEitherEndIsClampedOntoTheInsetRatherThanOntoTheContent) {
    const ScrollDestination beforeTheStart =
        scrollToDestination(0.0, -500.0, false, kDecelerationRateNormal, kInsetBounds);
    const ScrollDestination pastTheEnd = scrollToDestination(0.0, 5000.0, false, kDecelerationRateNormal, kInsetBounds);

    EXPECT_DOUBLE_EQ(beforeTheStart.offset, -kLeadingInset);
    EXPECT_DOUBLE_EQ(pastTheEnd.offset, kMaximumOffset + kTrailingInset);
}

TEST(ScrollInsetTest, TheStartSnapToStartNamesIsTheInsetStart) {
    // `snapToStart` names the start of the *range*, which the inset moved: a flick most of the way into the top
    // inset settles at the inset's own end rather than back at the content's first page. With `snapToStart` off
    // there is no snap point on that side at all and the flick settles where momentum put it, which is the rule
    // the props are documented with and the reason the inset only enters through that flag.
    const ScrollAxisState axis{.offset = 0.0, .velocity = -velocityForTravel(45.0, kDecelerationRateNormal)};
    const ScrollAxisBounds bounds{
        .contentLength = kContentLength, .viewportLength = kViewportLength, .leadingInset = kLeadingInset};

    EXPECT_DOUBLE_EQ(
        settleTargetOffset(axis, kDecelerationRateNormal, bounds, ScrollSnapConfiguration{.isPagingEnabled = true}),
        -kLeadingInset);
    EXPECT_DOUBLE_EQ(settleTargetOffset(axis, kDecelerationRateNormal, bounds,
                                        ScrollSnapConfiguration{.snapToStart = false, .isPagingEnabled = true}),
                     -45.0);
}

TEST(ScrollPhysicsTest, ClampsBetweenZeroAndTheContentThatDoesNotFit) {
    EXPECT_DOUBLE_EQ(maximumScrollOffset(kBounds), kMaximumOffset);
    EXPECT_DOUBLE_EQ(maximumScrollOffset(kShortContentBounds), 0.0);
    EXPECT_DOUBLE_EQ(clampScrollOffset(-30.0, kBounds), 0.0);
    EXPECT_DOUBLE_EQ(clampScrollOffset(400.0, kBounds), kMaximumOffset);
    EXPECT_DOUBLE_EQ(clampScrollOffset(200.0, kBounds), 200.0);
}

TEST(ScrollPhysicsTest, DecaysVelocityByTheRateRaisedToTheFrameTime) {
    const ScrollAxisState normal = decelerateAxis(ScrollAxisState{.offset = 0.0, .velocity = 1.0},
                                                  kFrameMilliseconds60Hz, kDecelerationRateNormal, kUnboundedBounds);
    const ScrollAxisState fast = decelerateAxis(ScrollAxisState{.offset = 0.0, .velocity = 1.0}, kFrameMilliseconds60Hz,
                                                kDecelerationRateFast, kUnboundedBounds);

    EXPECT_NEAR(normal.velocity, kNormalDecayPerFrame60Hz, kDecayTolerance);
    EXPECT_NEAR(fast.velocity, kFastDecayPerFrame60Hz, kDecayTolerance);
}

TEST(ScrollPhysicsTest, TravelsExactlyTheDistanceAWheelNotchAsksFor) {
    const double travelled = settledOffset(velocityForTravel(kWheelNotchDistance, kDecelerationRateNormal),
                                           kFrameMilliseconds60Hz, kDecelerationRateNormal);

    EXPECT_NEAR(travelled, kWheelNotchDistance, 1e-9);
}

TEST(ScrollPhysicsTest, TravelsTheSameDistanceAtOneHundredAndTwentyHertzAsAtSixty) {
    const double velocity = velocityForTravel(3.0 * kWheelNotchDistance, kDecelerationRateNormal);

    EXPECT_NEAR(settledOffset(velocity, kFrameMilliseconds120Hz, kDecelerationRateNormal),
                settledOffset(velocity, kFrameMilliseconds60Hz, kDecelerationRateNormal), 1e-9);
}

TEST(ScrollPhysicsTest, AFasterRateCoversLessGroundForTheSameVelocity) {
    EXPECT_LT(settledOffset(1.0, kFrameMilliseconds60Hz, kDecelerationRateFast),
              settledOffset(1.0, kFrameMilliseconds60Hz, kDecelerationRateNormal));
}

TEST(ScrollPhysicsTest, FoldsTheLastHalfPointIntoTheStepThatStops) {
    const ScrollAxisState stopping =
        decelerateAxis(ScrollAxisState{.offset = 0.0, .velocity = velocityForTravel(0.4, kDecelerationRateNormal)},
                       kFrameMilliseconds60Hz, kDecelerationRateNormal, kUnboundedBounds);
    const ScrollAxisState gliding =
        decelerateAxis(ScrollAxisState{.offset = 0.0, .velocity = velocityForTravel(0.6, kDecelerationRateNormal)},
                       kFrameMilliseconds60Hz, kDecelerationRateNormal, kUnboundedBounds);

    EXPECT_EQ(stopping.velocity, 0.0);
    EXPECT_NEAR(stopping.offset, 0.4, 1e-12);
    EXPECT_GT(gliding.velocity, 0.0);
    EXPECT_LT(gliding.offset, 0.6);
}

TEST(ScrollPhysicsTest, ReachingTheEndOfTheContentStopsMomentumDead) {
    const ScrollAxisState advanced =
        decelerateAxis(ScrollAxisState{.offset = 318.0, .velocity = velocityForTravel(200.0, kDecelerationRateNormal)},
                       kFrameMilliseconds60Hz, kDecelerationRateNormal, kBounds);

    EXPECT_DOUBLE_EQ(advanced.offset, kMaximumOffset);
    EXPECT_EQ(advanced.velocity, 0.0);
}

TEST(ScrollPhysicsTest, ConfinesDecelerationRatesTheCurveIsNotDefinedAt) {
    // React Native accepts 0, meaning "stop the moment the finger lifts", and 1, meaning "never stop". The
    // momentum integral is defined at neither, so both resolve into the range where it is: a rate of 0 glides for
    // under two points and a rate of 1 for thousands, and both come to a stop rather than dividing by zero.
    EXPECT_LT(settledOffset(1.0, kFrameMilliseconds60Hz, 0.0), 2.0);
    EXPECT_GT(settledOffset(1.0, kFrameMilliseconds60Hz, 1.0), 1000.0);
}

TEST(ScrollPhysicsTest, ADragMovesOneToOneAndReportsTheVelocityItImplies) {
    const ScrollAxisState dragged = dragAxis(ScrollAxisState{}, 25.0, 10.0, kBounds);

    EXPECT_DOUBLE_EQ(dragged.offset, 25.0);
    EXPECT_DOUBLE_EQ(dragged.velocity, 2.5);
}

TEST(ScrollPhysicsTest, ADragThatHitsTheEndReportsOnlyTheDistanceItCovered) {
    const ScrollAxisState dragged = dragAxis(ScrollAxisState{.offset = 310.0, .velocity = 0.0}, 40.0, 10.0, kBounds);

    EXPECT_DOUBLE_EQ(dragged.offset, kMaximumOffset);
    EXPECT_DOUBLE_EQ(dragged.velocity, 1.0);
}

TEST(ScrollPhysicsTest, ADragInAFrameShorterThanATouchpadReportImpliesTheVelocityOverTheReport) {
    const ScrollAxisState dragged = dragAxis(ScrollAxisState{}, 14.0, 1.0, kBounds);

    EXPECT_DOUBLE_EQ(dragged.offset, 14.0);
    EXPECT_DOUBLE_EQ(dragged.velocity, 2.0);
}

TEST(ScrollPhysicsTest, ADragInsideAZeroLengthFrameImpliesNoVelocity) {
    const ScrollAxisState dragged = dragAxis(ScrollAxisState{}, 25.0, 0.0, kBounds);

    EXPECT_DOUBLE_EQ(dragged.offset, 25.0);
    EXPECT_DOUBLE_EQ(dragged.velocity, 0.0);
}

#pragma mark - the settle target (#239)

// The table `settleTargetOffset` is graded against. Every row is one flick: where it started, how far its
// velocity would carry it if nothing snapped, and where it has to come to rest instead.
//
// `travel` rather than a velocity, because a velocity is not a distance anybody can read: `velocityForTravel`
// turns the number in the row into the velocity whose curve covers exactly it, which is the same inversion a
// wheel notch uses.

struct SettleCase {
    const char* what;
    double offset;
    double travel;
    double contentLength;
    double viewportLength;
    ScrollSnapConfiguration snapping;
    double expected;
};

double settleTargetFor(const SettleCase& settleCase) {
    const ScrollAxisState axis{.offset = settleCase.offset,
                               .velocity = velocityForTravel(settleCase.travel, kDecelerationRateNormal)};

    return settleTargetOffset(
        axis, kDecelerationRateNormal,
        ScrollAxisBounds{.contentLength = settleCase.contentLength, .viewportLength = settleCase.viewportLength},
        settleCase.snapping);
}

// A five-page carousel, one page per viewport. The fractional pair is core#48393's case: a 150 point viewport
// under wp_fractional_scale_v1 is 149.5 points wide, and the snap points are fractional with it.
constexpr double kPagedViewport = 150.0;
constexpr double kPagedContent = 750.0;
constexpr double kFractionalViewport = 149.5;
constexpr double kFractionalContent = 747.5;

// A 411 physical-pixel viewport at scale 1.25 is 328.8 points, which is neither an integer nor a value any
// rounding of the viewport reproduces.
constexpr double kScaledViewport = 411.0 / 1.25;
constexpr double kScaledContent = kScaledViewport * 5.0;

ScrollSnapConfiguration paging() { return ScrollSnapConfiguration{.isPagingEnabled = true}; }

ScrollSnapConfiguration interval(double length, ScrollSnapAlignment alignment) {
    return ScrollSnapConfiguration{.interval = length, .alignment = alignment};
}

ScrollSnapConfiguration offsets(std::vector<double> points) {
    return ScrollSnapConfiguration{.offsets = std::move(points)};
}

TEST(SettleTargetTest, ProjectsEveryFlickOntoTheSnapPointItsPropsDescribe) {
    const std::vector<SettleCase> cases{
        {.what = "no snap point at all leaves the landing point where momentum put it",
         .offset = 0.0,
         .travel = 120.0,
         .contentLength = kContentLength,
         .viewportLength = kViewportLength,
         .snapping = ScrollSnapConfiguration{},
         .expected = 120.0},
        {.what = "a landing point past the end is clamped before anything is projected onto it",
         .offset = 0.0,
         .travel = 5000.0,
         .contentLength = kContentLength,
         .viewportLength = kViewportLength,
         .snapping = ScrollSnapConfiguration{},
         .expected = kMaximumOffset},
        {.what = "paging lands on the page nearest where momentum stopped",
         .offset = 0.0,
         .travel = 160.0,
         .contentLength = kPagedContent,
         .viewportLength = kPagedViewport,
         .snapping = paging(),
         .expected = 150.0},
        {.what = "less than half a page forward stays on the page it started on",
         .offset = 0.0,
         .travel = 70.0,
         .contentLength = kPagedContent,
         .viewportLength = kPagedViewport,
         .snapping = paging(),
         .expected = 0.0},
        {.what = "more than half a page forward takes the next one",
         .offset = 0.0,
         .travel = 80.0,
         .contentLength = kPagedContent,
         .viewportLength = kPagedViewport,
         .snapping = paging(),
         .expected = 150.0},
        {.what = "a backwards flick snaps the same way",
         .offset = 300.0,
         .travel = -160.0,
         .contentLength = kPagedContent,
         .viewportLength = kPagedViewport,
         .snapping = paging(),
         .expected = 150.0},
        {.what = "core#48393: a fractional viewport has fractional pages and still snaps",
         .offset = 0.0,
         .travel = 160.0,
         .contentLength = kFractionalContent,
         .viewportLength = kFractionalViewport,
         .snapping = paging(),
         .expected = kFractionalViewport},
        {.what = "core#48393 at a 1.25 scale: 411 physical pixels is 328.8 points and page two is at 328.8",
         .offset = 0.0,
         .travel = 400.0,
         .contentLength = kScaledContent,
         .viewportLength = kScaledViewport,
         .snapping = paging(),
         .expected = kScaledViewport},
        {.what = "an interval snaps to its multiples",
         .offset = 0.0,
         .travel = 260.0,
         .contentLength = kContentLength,
         .viewportLength = kViewportLength,
         .snapping = interval(100.0, ScrollSnapAlignment::Start),
         .expected = 300.0},
        {.what = "a centred interval leaves half the leftover viewport on each side of the item",
         .offset = 0.0,
         .travel = 260.0,
         .contentLength = kContentLength,
         .viewportLength = kViewportLength,
         .snapping = interval(100.0, ScrollSnapAlignment::Center),
         .expected = 275.0},
        {.what = "an end-aligned interval puts the item's trailing edge on the viewport's",
         .offset = 0.0,
         .travel = 260.0,
         .contentLength = kContentLength,
         .viewportLength = kViewportLength,
         .snapping = interval(100.0, ScrollSnapAlignment::End),
         .expected = 250.0},
        {.what = "an item longer than the viewport centres by a negative shift",
         .offset = 0.0,
         .travel = 160.0,
         .contentLength = kContentLength,
         .viewportLength = kViewportLength,
         .snapping = interval(200.0, ScrollSnapAlignment::Center),
         .expected = 225.0},
        {.what = "the end of the content is a snap point of its own, so the last partial page is reachable",
         .offset = 0.0,
         .travel = 315.0,
         .contentLength = kContentLength,
         .viewportLength = kViewportLength,
         .snapping = interval(100.0, ScrollSnapAlignment::Start),
         .expected = kMaximumOffset},
        {.what = "snapToEnd false lets the content settle past the last interval instead",
         .offset = 0.0,
         .travel = 315.0,
         .contentLength = kContentLength,
         .viewportLength = kViewportLength,
         .snapping = ScrollSnapConfiguration{.interval = 100.0, .snapToEnd = false},
         .expected = 315.0},
        {.what = "snapToStart false lets it settle before the first one",
         .offset = 0.0,
         .travel = 30.0,
         .contentLength = kContentLength,
         .viewportLength = kViewportLength,
         .snapping =
             ScrollSnapConfiguration{.interval = 100.0, .alignment = ScrollSnapAlignment::Center, .snapToStart = false},
         .expected = 30.0},
        {.what = "an interval with no multiple inside the scrollable range snaps to nothing",
         .offset = 0.0,
         .travel = 0.0,
         .contentLength = kViewportLength,
         .viewportLength = kViewportLength,
         .snapping = interval(100.0, ScrollSnapAlignment::End),
         .expected = 0.0},
        {.what = "an explicit offset list snaps to its nearest entry",
         .offset = 0.0,
         .travel = 200.0,
         .contentLength = kContentLength,
         .viewportLength = kViewportLength,
         .snapping = offsets({0.0, 90.0, 210.0, kMaximumOffset}),
         .expected = 210.0},
        {.what = "offsets outside the scrollable range are not snap points",
         .offset = 0.0,
         .travel = 200.0,
         .contentLength = kContentLength,
         .viewportLength = kViewportLength,
         .snapping = offsets({-50.0, 90.0, 900.0}),
         .expected = 90.0},
        {.what = "the start of the content is a snap point beside an offset list with no entry there",
         .offset = 0.0,
         .travel = 30.0,
         .contentLength = kContentLength,
         .viewportLength = kViewportLength,
         .snapping = offsets({90.0, 210.0}),
         .expected = 0.0},
        {.what = "snapToStart false frees the range between the start and the first offset",
         .offset = 0.0,
         .travel = 30.0,
         .contentLength = kContentLength,
         .viewportLength = kViewportLength,
         .snapping = ScrollSnapConfiguration{.offsets = {90.0, 210.0}, .snapToStart = false},
         .expected = 30.0},
        {.what = "snapToEnd false frees the range between the last offset and the end",
         .offset = 0.0,
         .travel = 300.0,
         .contentLength = kContentLength,
         .viewportLength = kViewportLength,
         .snapping = ScrollSnapConfiguration{.offsets = {0.0, 90.0, 210.0}, .snapToEnd = false},
         .expected = 300.0},
        {.what = "snapToStart false still snaps a landing point that is not before the first offset",
         .offset = 0.0,
         .travel = 200.0,
         .contentLength = kContentLength,
         .viewportLength = kViewportLength,
         .snapping = ScrollSnapConfiguration{.offsets = {90.0, 210.0}, .snapToStart = false},
         .expected = 210.0},
        {.what = "snapToEnd false still snaps a landing point that is not past the last offset",
         .offset = 0.0,
         .travel = 200.0,
         .contentLength = kContentLength,
         .viewportLength = kViewportLength,
         .snapping = ScrollSnapConfiguration{.offsets = {0.0, 90.0, 210.0}, .snapToEnd = false},
         .expected = 210.0},
        {.what = "an offset list wins over an interval, which is the order RCTScrollView resolves them in",
         .offset = 0.0,
         .travel = 200.0,
         .contentLength = kContentLength,
         .viewportLength = kViewportLength,
         .snapping = ScrollSnapConfiguration{.interval = 100.0, .offsets = {0.0, 90.0, 210.0}},
         .expected = 210.0},
        {.what = "disableIntervalMomentum takes the point ahead of the release, not the one momentum would reach",
         .offset = 20.0,
         .travel = 400.0,
         .contentLength = kPagedContent,
         .viewportLength = kPagedViewport,
         .snapping = ScrollSnapConfiguration{.isPagingEnabled = true, .isIntervalMomentumDisabled = true},
         .expected = 150.0},
        {.what = "a release exactly on a point with disableIntervalMomentum advances rather than travelling zero",
         .offset = 150.0,
         .travel = 400.0,
         .contentLength = kPagedContent,
         .viewportLength = kPagedViewport,
         .snapping = ScrollSnapConfiguration{.isPagingEnabled = true, .isIntervalMomentumDisabled = true},
         .expected = 300.0},
        {.what = "the same release backwards takes the point behind it",
         .offset = 150.0,
         .travel = -400.0,
         .contentLength = kPagedContent,
         .viewportLength = kPagedViewport,
         .snapping = ScrollSnapConfiguration{.isPagingEnabled = true, .isIntervalMomentumDisabled = true},
         .expected = 0.0},
        {.what = "a directional release with nothing ahead of it stays on the point it is already on",
         .offset = 600.0,
         .travel = 400.0,
         .contentLength = kPagedContent,
         .viewportLength = kPagedViewport,
         .snapping = ScrollSnapConfiguration{.isPagingEnabled = true, .isIntervalMomentumDisabled = true},
         .expected = 600.0},
        {.what = "a motionless release with disableIntervalMomentum has no direction and takes the nearest",
         .offset = 160.0,
         .travel = 0.0,
         .contentLength = kPagedContent,
         .viewportLength = kPagedViewport,
         .snapping = ScrollSnapConfiguration{.isPagingEnabled = true, .isIntervalMomentumDisabled = true},
         .expected = 150.0},
        {.what = "a motionless release settles onto the nearest snap point, which is what UIScrollView pages on",
         .offset = 80.0,
         .travel = 0.0,
         .contentLength = kPagedContent,
         .viewportLength = kPagedViewport,
         .snapping = paging(),
         .expected = 150.0},
        {.what = "a motionless release with nothing configured stays exactly where the finger left it",
         .offset = 80.0,
         .travel = 0.0,
         .contentLength = kPagedContent,
         .viewportLength = kPagedViewport,
         .snapping = ScrollSnapConfiguration{},
         .expected = 80.0},
        {.what = "a directional release takes the nearest point ahead of it however the offsets were listed",
         .offset = 50.0,
         .travel = 400.0,
         .contentLength = kContentLength,
         .viewportLength = kViewportLength,
         .snapping = ScrollSnapConfiguration{.offsets = {0.0, 300.0, 90.0}, .isIntervalMomentumDisabled = true},
         .expected = 90.0},
        {.what = "snapToInterval takes precedence over pagingEnabled, which the prop is documented as replacing",
         .offset = 0.0,
         .travel = 160.0,
         .contentLength = kContentLength,
         .viewportLength = kViewportLength,
         .snapping = ScrollSnapConfiguration{.interval = 100.0, .isPagingEnabled = true},
         .expected = 200.0},
        {.what = "the same flick with momentum left on carries three pages further",
         .offset = 20.0,
         .travel = 400.0,
         .contentLength = kPagedContent,
         .viewportLength = kPagedViewport,
         .snapping = paging(),
         .expected = 450.0},
        {.what = "content shorter than its viewport has one snap point, at the origin",
         .offset = 0.0,
         .travel = 120.0,
         .contentLength = 100.0,
         .viewportLength = kPagedViewport,
         .snapping = paging(),
         .expected = 0.0}};

    for (const SettleCase& settleCase : cases) {
        SCOPED_TRACE(settleCase.what);

        EXPECT_DOUBLE_EQ(settleTargetFor(settleCase), settleCase.expected);
    }
}

TEST(SettleTargetTest, KnowsWhichConfigurationsDescribeASnapPointAtAll) {
    EXPECT_FALSE(hasSnapPoints(ScrollSnapConfiguration{}));
    EXPECT_TRUE(hasSnapPoints(paging()));
    EXPECT_TRUE(hasSnapPoints(interval(100.0, ScrollSnapAlignment::Start)));
    EXPECT_TRUE(hasSnapPoints(offsets({90.0})));
}

#pragma mark - maintainVisibleContentPosition (#240)

// The table `maintainedScrollOffset` is graded against. Every row is one commit: the children before it, the
// children after it, where the content was, and where it has to be so that the child the user was looking at is
// painted in the same place.
//
// The list is a chat log: rows 100 points tall, laid out from zero, named by tag. A prepend is the same tags with
// new ones in front of them, which is the only thing that distinguishes it from a scroll — the indices all moved
// and the tags did not.

constexpr double kRowLength = 100.0;

// Room for every row of every case below, so a case that is about the clamp says so rather than meeting it by
// accident.
constexpr double kLogContent = 2000.0;
constexpr double kLogViewport = 150.0;

struct MaintainCase {
    const char* what;
    double offset;
    std::vector<ScrollChildFrame> previousChildren;
    std::vector<ScrollChildFrame> currentChildren;
    MaintainVisibleContentPosition maintaining;
    double expected;
    double contentLength{kLogContent};
    double viewportLength{kLogViewport};
};

std::vector<ScrollChildFrame> rows(const std::vector<int>& tags) {
    std::vector<ScrollChildFrame> children;

    for (size_t index = 0; index < tags.size(); ++index) {
        children.push_back(ScrollChildFrame{
            .tag = tags[index], .position = static_cast<double>(index) * kRowLength, .length = kRowLength});
    }

    return children;
}

// The log as the reader has it, and the same log with two messages prepended above everything in it.
std::vector<ScrollChildFrame> logRows() { return rows({11, 12, 13}); }

std::vector<ScrollChildFrame> prependedRows() { return rows({21, 22, 11, 12, 13}); }

TEST(MaintainVisibleContentPositionTest, HoldsTheVisibleChildStillAcrossEveryCommitThatMovedIt) {
    const std::vector<MaintainCase> cases{
        {.what = "two rows prepended above the anchor move the offset by exactly what the anchor moved",
         .offset = 100.0,
         .previousChildren = logRows(),
         .currentChildren = prependedRows(),
         .maintaining = MaintainVisibleContentPosition{},
         .expected = 300.0},
        {.what = "the anchor is the first row any part of which is visible, not the first fully visible one",
         .offset = 150.0,
         .previousChildren = logRows(),
         .currentChildren = prependedRows(),
         .maintaining = MaintainVisibleContentPosition{},
         .expected = 350.0},
        {.what = "minIndexForVisible skips the header the list keeps pinned at the top",
         .offset = 0.0,
         .previousChildren = logRows(),
         .currentChildren = rows({11, 21, 12, 13}),
         .maintaining = MaintainVisibleContentPosition{.minimumIndexForVisible = 1},
         .expected = 100.0},
        {.what = "a minIndexForVisible past the last child is no anchor at all",
         .offset = 100.0,
         .previousChildren = logRows(),
         .currentChildren = prependedRows(),
         .maintaining = MaintainVisibleContentPosition{.minimumIndexForVisible = 5},
         .expected = 100.0},
        {.what = "a negative minIndexForVisible reads as the first child rather than as an index",
         .offset = 0.0,
         .previousChildren = logRows(),
         .currentChildren = prependedRows(),
         .maintaining = MaintainVisibleContentPosition{.minimumIndexForVisible = -1},
         .expected = 200.0},
        {.what = "an offset past every child anchors on the last one",
         .offset = 500.0,
         .previousChildren = logRows(),
         .currentChildren = prependedRows(),
         .maintaining = MaintainVisibleContentPosition{},
         .expected = 700.0},
        {.what = "rows removed from the start move the offset back by what the anchor came up",
         .offset = 200.0,
         .previousChildren = logRows(),
         .currentChildren = rows({12, 13}),
         .maintaining = MaintainVisibleContentPosition{},
         .expected = 100.0},
        {.what = "an anchor the commit unmounted leaves the offset where it was",
         .offset = 100.0,
         .previousChildren = logRows(),
         .currentChildren = {ScrollChildFrame{.tag = 11, .position = 0.0, .length = kRowLength},
                             ScrollChildFrame{.tag = 13, .position = kRowLength, .length = kRowLength}},
         .maintaining = MaintainVisibleContentPosition{},
         .expected = 100.0},
        {.what = "an anchor that moved by less than half a point is an anchor that did not move",
         .offset = 100.0,
         .previousChildren = logRows(),
         .currentChildren = {ScrollChildFrame{.tag = 11, .position = 0.0, .length = kRowLength},
                             ScrollChildFrame{.tag = 12, .position = 100.4, .length = kRowLength},
                             ScrollChildFrame{.tag = 13, .position = 200.4, .length = kRowLength}},
         .maintaining = MaintainVisibleContentPosition{},
         .expected = 100.0},
        {.what = "a reader within autoscrollToTopThreshold of the top is taken to the new top",
         .offset = 40.0,
         .previousChildren = logRows(),
         .currentChildren = prependedRows(),
         .maintaining = MaintainVisibleContentPosition{.autoscrollToTopThreshold = 50.0},
         .expected = 0.0},
        {.what = "a reader past the threshold is pinned to the anchor instead",
         .offset = 60.0,
         .previousChildren = logRows(),
         .currentChildren = prependedRows(),
         .maintaining = MaintainVisibleContentPosition{.autoscrollToTopThreshold = 50.0},
         .expected = 260.0},
        {.what = "the threshold is not consulted by a commit that moved nothing",
         .offset = 40.0,
         .previousChildren = logRows(),
         .currentChildren = logRows(),
         .maintaining = MaintainVisibleContentPosition{.autoscrollToTopThreshold = 50.0},
         .expected = 40.0},
        {.what = "the first frame of a target has nothing to compare against and adjusts nothing",
         .offset = 100.0,
         .previousChildren = {},
         .currentChildren = prependedRows(),
         .maintaining = MaintainVisibleContentPosition{},
         .expected = 100.0},
        {.what = "the adjusted offset is clamped against the content the commit produced",
         .offset = 300.0,
         .previousChildren = logRows(),
         .currentChildren = prependedRows(),
         .maintaining = MaintainVisibleContentPosition{},
         .expected = 450.0,
         .contentLength = 600.0},
    };

    for (const MaintainCase& maintainCase : cases) {
        EXPECT_DOUBLE_EQ(maintainedScrollOffset(maintainCase.offset, maintainCase.previousChildren,
                                                maintainCase.currentChildren, maintainCase.maintaining,
                                                ScrollAxisBounds{.contentLength = maintainCase.contentLength,
                                                                 .viewportLength = maintainCase.viewportLength}),
                         maintainCase.expected)
            << maintainCase.what;
    }
}

TEST(ScrollQueueTest, SumsConsecutiveDeltasOnOneAxis) {
    InputQueue queue;

    queue.push(makeScroll(InputEventKind::PointerScrollContinuous, ScrollAxisKind::Vertical, 4.5));
    queue.push(makeScroll(InputEventKind::PointerScrollContinuous, ScrollAxisKind::Vertical, 5.5));

    const std::vector<InputEvent> drained = queue.drain();

    ASSERT_EQ(drained.size(), 1U);
    EXPECT_DOUBLE_EQ(drained[0].scrollAmount, 10.0);
}

TEST(ScrollQueueTest, KeepsTheTwoAxesApart) {
    InputQueue queue;

    queue.push(makeScroll(InputEventKind::PointerScrollContinuous, ScrollAxisKind::Vertical, 4.0));
    queue.push(makeScroll(InputEventKind::PointerScrollContinuous, ScrollAxisKind::Horizontal, 7.0));

    const std::vector<InputEvent> drained = queue.drain();

    ASSERT_EQ(drained.size(), 2U);
    EXPECT_EQ(drained[0].scrollAxis, ScrollAxisKind::Vertical);
    EXPECT_EQ(drained[1].scrollAxis, ScrollAxisKind::Horizontal);
}

TEST(ScrollQueueTest, DropsTheContinuousDeltaThatDuplicatesAWheelNotch) {
    InputQueue queue;

    // The order one wl_pointer frame carrying a wheel notch arrives in: the notch, then the same notch again as an
    // axis value in units the compositor chose.
    queue.push(makeScroll(InputEventKind::PointerScrollDiscrete, ScrollAxisKind::Vertical, 1.0));
    queue.push(makeScroll(InputEventKind::PointerScrollContinuous, ScrollAxisKind::Vertical, 15.0));
    queue.push(makeScroll(InputEventKind::PointerScrollDiscrete, ScrollAxisKind::Vertical, 1.0));
    queue.push(makeScroll(InputEventKind::PointerScrollContinuous, ScrollAxisKind::Vertical, 15.0));

    const std::vector<InputEvent> drained = queue.drain();

    ASSERT_EQ(drained.size(), 1U);
    EXPECT_EQ(drained[0].kind, InputEventKind::PointerScrollDiscrete);
    EXPECT_DOUBLE_EQ(drained[0].scrollAmount, 2.0);
}

TEST(ScrollQueueTest, ANotchBehindASmoothDeltaIsItsOwnEvent) {
    InputQueue queue;

    queue.push(makeScroll(InputEventKind::PointerScrollContinuous, ScrollAxisKind::Vertical, 12.0));
    queue.push(makeScroll(InputEventKind::PointerScrollDiscrete, ScrollAxisKind::Vertical, 1.0));

    const std::vector<InputEvent> drained = queue.drain();

    ASSERT_EQ(drained.size(), 2U);
    EXPECT_EQ(drained[0].kind, InputEventKind::PointerScrollContinuous);
    EXPECT_EQ(drained[1].kind, InputEventKind::PointerScrollDiscrete);
}

TEST(ScrollQueueTest, KeepsAStopBehindTheDeltasItEnds) {
    InputQueue queue;

    queue.push(makeScroll(InputEventKind::PointerScrollContinuous, ScrollAxisKind::Vertical, 8.0));
    queue.push(makeScroll(InputEventKind::PointerScrollStop, ScrollAxisKind::Vertical, 0.0));
    queue.push(makeScroll(InputEventKind::PointerScrollStop, ScrollAxisKind::Vertical, 0.0));

    const std::vector<InputEvent> drained = queue.drain();

    ASSERT_EQ(drained.size(), 3U);
    EXPECT_EQ(drained[2].kind, InputEventKind::PointerScrollStop);
}

TEST(ScrollQueueTest, AMotionBetweenTwoDeltasSplitsThem) {
    InputQueue queue;

    queue.push(makeScroll(InputEventKind::PointerScrollContinuous, ScrollAxisKind::Vertical, 8.0));
    queue.push(InputEvent{.kind = InputEventKind::PointerMotion, .surfacePoint = Point{.x = 10, .y = 10}});
    queue.push(makeScroll(InputEventKind::PointerScrollContinuous, ScrollAxisKind::Vertical, 8.0));

    EXPECT_EQ(queue.drain().size(), 3U);
}

TEST(ScrollRoutingTest, IdentifiesTheEventsTheScrollPipelineOwns) {
    EXPECT_TRUE(isScrollEvent(makeScroll(InputEventKind::PointerScrollContinuous, ScrollAxisKind::Vertical, 1.0)));
    EXPECT_TRUE(isScrollEvent(makeScroll(InputEventKind::PointerScrollDiscrete, ScrollAxisKind::Vertical, 1.0)));
    EXPECT_TRUE(isScrollEvent(makeScroll(InputEventKind::PointerScrollStop, ScrollAxisKind::Vertical, 0.0)));
    EXPECT_FALSE(isScrollEvent(InputEvent{.kind = InputEventKind::PointerMotion}));
}

TEST(ScrollRoutingTest, TheMousePointerRouterIgnoresScrollEvents) {
    PointerRouter router;
    const std::vector<InputEventKind> kinds{InputEventKind::PointerScrollContinuous,
                                            InputEventKind::PointerScrollDiscrete, InputEventKind::PointerScrollStop};

    for (InputEventKind kind : kinds) {
        const std::vector<PointerDispatch> dispatches =
            router.route(makeScroll(kind, ScrollAxisKind::Vertical, 1.0), 4, Point{});

        EXPECT_TRUE(dispatches.empty());
    }
}

#pragma mark - the controller wiring (#45)

/**
 * The controller-level rig: a real UIManager whose registry holds a real ShadowTree committed with one
 * ScrollView (100x100) over a 100x300 page, so wheel input hit-tests, integrates and publishes exactly the way
 * the window path runs it. The event dispatcher is the empty one the mounting tests use: emissions drop on the
 * floor, which makes `hasDispatchedScrollEvent` and `isScrollActive` the two observables, together with
 * whatever the frames settle into.
 */
class ScrollControllerTest : public ::testing::Test {
protected:
    ScrollControllerTest() {
        uiManager_ = makeTaskDroppingUIManager(contextContainer_);
        shadowTree_ = addRegisteredShadowTree(*uiManager_, shadowTreeDelegate_, *contextContainer_, kSurfaceId);
        mountingManager_->startSurface(kSurfaceId, Size{.width = 100, .height = 100});
    }

    void commitScrollView(folly::dynamic scrollViewProps, double contentHeight = 300) {
        scrollViewProps["width"] = 100;
        scrollViewProps["height"] = 100;
        const ShadowTreeCommitOptions commitOptions{.enableStateReconciliation = false, .mountSynchronously = true};

        shadowTree_->commit(
            [this, &scrollViewProps, contentHeight](const RootShadowNode& oldRootShadowNode) {
                return std::static_pointer_cast<RootShadowNode>(oldRootShadowNode.ShadowNode::clone(
                    ShadowNodeFragment{.props = ShadowNodeFragment::propsPlaceholder(),
                                       .children = std::make_shared<const ChildList>(
                                           ChildList{makeScrollView(20, std::move(scrollViewProps), contentHeight)})}));
            },
            commitOptions);
        react_native_linux::mountCommitted(*shadowTree_, *mountingManager_);
    }

    void setOutputScale(float scale) {
        shadowTree_->commit(
            [this, scale](const RootShadowNode& oldRootShadowNode) {
                return oldRootShadowNode.clone(PropsParserContext{kSurfaceId, *contextContainer_}, LayoutConstraints{},
                                               LayoutContext{.pointScaleFactor = scale});
            },
            {});
    }

    ScrollController makeController(bool canFieldScroll = false) {
        return ScrollController(uiManager_, mountingManager_, kSurfaceId,
                                [canFieldScroll](Tag tag) { return canFieldScroll && tag == 21; });
    }

    // One frame after a `scrollTo(0, y)` command on the committed ScrollView.
    static void scrollToThenAdvance(ScrollController& controller, const folly::dynamic& y) {
        controller.dispatchCommands(
            {SceneCommand{.tag = 20, .name = "scrollTo", .args = folly::dynamic::array(0, y, false)}});
        controller.advance(kFrameMilliseconds60Hz);
    }

    /**
     * A 100x100 page holding a 100x50 multiline field at its top and 300 points of plain content under it, so
     * one point of the page is over the field and another is not.
     */
    void commitScrollViewOverMultilineField(double contentWidth = 100) {
        folly::dynamic props = folly::dynamic::object("width", 100)("height", 100);
        const ShadowTreeCommitOptions commitOptions{.enableStateReconciliation = false, .mountSynchronously = true};

        shadowTree_->commit(
            [this, &props, contentWidth](const RootShadowNode& oldRootShadowNode) {
                std::vector<std::shared_ptr<const ShadowNode>> children;

                children.push_back(makeMultilineField(21, 100, 50));
                children.push_back(makeChild(22, contentWidth, 300));

                return std::static_pointer_cast<RootShadowNode>(oldRootShadowNode.ShadowNode::clone(
                    ShadowNodeFragment{.props = ShadowNodeFragment::propsPlaceholder(),
                                       .children = std::make_shared<const ChildList>(ChildList{makeConfiguredShadowNode(
                                           scrollViewDescriptor_, 20, kSurfaceId, contextContainer_, std::move(props),
                                           std::make_shared<const ChildList>(std::move(children)))})}));
            },
            commitOptions);
        react_native_linux::mountCommitted(*shadowTree_, *mountingManager_);
    }

    /** A 100x100 page holding a ScrollView over content of the given size, and 300 points of plain content under it. */
    void commitPageOverScrollView(folly::dynamic innerProps, double contentWidth, double contentHeight) {
        const auto inner = makeConfiguredShadowNode(
            scrollViewDescriptor_, 21, kSurfaceId, contextContainer_, std::move(innerProps),
            std::make_shared<const ChildList>(ChildList{makeChild(23, contentWidth, contentHeight)}));

        react_native_linux::commitChildren(
            *shadowTree_, std::make_shared<const ChildList>(ChildList{makeConfiguredShadowNode(
                              scrollViewDescriptor_, 20, kSurfaceId, contextContainer_,
                              folly::dynamic::object("width", 100)("height", 100),
                              std::make_shared<const ChildList>(ChildList{inner, makeChild(22, 100, 300)}))}));
        react_native_linux::mountCommitted(*shadowTree_, *mountingManager_);
    }

    /** Commits `children` as the committed ScrollView's own, and leaves the mount to the test. */
    void commitScrollViewChildren(ChildList children) {
        const std::shared_ptr<const ShadowNode> scrollView =
            shadowTree_->getCurrentRevision().rootShadowNode->getChildren().front();

        react_native_linux::commitChildren(
            *shadowTree_, std::make_shared<const ChildList>(ChildList{scrollView->clone(ShadowNodeFragment{
                              .props = ShadowNodeFragment::propsPlaceholder(),
                              .children = std::make_shared<const ChildList>(std::move(children))})}));
    }

    /** A maintaining page of ten 100-point rows in a content container, mounted and scrolled to its end at 900. */
    ScrollController makeControllerAtTheEndOfTenRows(double bottomInset = 0, double topInset = 0) {
        ChildList rows;

        for (Tag tag = 30; tag < 40; tag++) {
            rows.push_back(makeRow(tag));
        }

        commitScrollView(
            folly::dynamic::object("maintainVisibleContentPosition", folly::dynamic::object("minIndexForVisible", 0))(
                "contentInset", folly::dynamic::object("bottom", bottomInset)("top", topInset)));
        commitScrollViewChildren(ChildList{makeUnflattenedView(29, folly::dynamic::object(), std::move(rows))});
        react_native_linux::mountCommitted(*shadowTree_, *mountingManager_);
        mountingManager_->takeMaintainedScrollOffsets();

        ScrollController controller = makeController();

        scrollToThenAdvance(controller, 900);
        EXPECT_EQ(mountingManager_->scrollOffset(20), (Point{.x = 0, .y = 900}));

        return controller;
    }

    /** Commits the page of `makeControllerAtTheEndOfTenRows` without its first rows and with new ones around the rest.
     */
    void commitTenRowsChanged(int removedCount, int prependedCount, int appendedCount) {
        const std::shared_ptr<const ShadowNode> content =
            shadowTree_->getCurrentRevision().rootShadowNode->getChildren().front()->getChildren().front();
        ChildList rows(content->getChildren().begin() + removedCount, content->getChildren().end());

        for (Tag tag = 40; tag < 40 + prependedCount; tag++) {
            rows.insert(rows.begin(), makeRow(tag));
        }

        for (Tag tag = 50; tag < 50 + appendedCount; tag++) {
            rows.push_back(makeRow(tag));
        }

        commitScrollViewChildren(ChildList{
            content->clone(ShadowNodeFragment{.props = ShadowNodeFragment::propsPlaceholder(),
                                              .children = std::make_shared<const ChildList>(std::move(rows))})});
    }

    void commitWithoutTheFirstTwoRows() { commitTenRowsChanged(2, 0, 0); }

    std::shared_ptr<const ShadowNode> makeRow(Tag tag) {
        return makeUnflattenedView(tag, folly::dynamic::object("height", 100), ChildList{});
    }

    /** Mounts what is committed and runs `command` in the frame that also gets the mount's correction. */
    double offsetAfterACommandInTheFrameOfTheMount(ScrollController& controller, const SceneCommand& command) {
        react_native_linux::mountCommitted(*shadowTree_, *mountingManager_);
        controller.dispatchCommands({command});
        advanceAsTheHostDoes(controller);
        settleByDriving(controller);

        return mountingManager_->scrollOffset(20).value().y;
    }

    std::shared_ptr<const ShadowNode> makeUnflattenedView(Tag tag, folly::dynamic props, ChildList children) {
        props["collapsable"] = false;

        return makeConfiguredShadowNode(viewDescriptor_, tag, kSurfaceId, contextContainer_, std::move(props),
                                        std::make_shared<const ChildList>(std::move(children)));
    }

    void advanceAsTheHostDoes(ScrollController& controller) {
        controller.applyMaintainedScrollOffsets(mountingManager_->takeMaintainedScrollOffsets());
        controller.advance(kFrameMilliseconds60Hz);
    }

    void expectTheNewEndAfterAFrameOnEachSideOfTheMount(ScrollController& controller) {
        advanceAsTheHostDoes(controller);
        react_native_linux::mountCommitted(*shadowTree_, *mountingManager_);
        advanceAsTheHostDoes(controller);

        EXPECT_EQ(mountingManager_->scrollOffset(20), (Point{.x = 0, .y = 700}));
    }

    /** Whether a settled ScrollView is away from its start: a `scrollTo` the start then moves it. */
    static bool hasLeftTheStart(ScrollController& controller, Tag tag) {
        controller.dispatchCommands({{.tag = tag, .name = "scrollTo", .args = folly::dynamic::array(0, 0, false)}});
        controller.advance(kFrameMilliseconds60Hz);

        return controller.hasDispatchedScrollEvent();
    }

    /**
     * A controller over the committed ScrollView, scrolled to exactly 100 points by a command rather than by a
     * gesture — so whatever a later commit does to the offset is the only thing left that can move.
     */
    ScrollController makeControllerScrolledToOneHundred() {
        ScrollController controller = makeController();

        controller.dispatchCommands(
            {SceneCommand{.tag = 20, .name = "scrollTo", .args = folly::dynamic::array(0, 100, false)}});
        controller.advance(kFrameMilliseconds60Hz);

        EXPECT_TRUE(controller.hasDispatchedScrollEvent());

        return controller;
    }

    /**
     * Commits a tall scrolling page and returns a controller over it, then runs one frame. The prologue every
     * scroll-controller test shares - a helper because the same block twice is a jscpd clone at threshold 0.
     */
    ScrollController makeControllerOnTallList() {
        commitScrollView(folly::dynamic::object(), 20000);

        return makeController();
    }

    /**
     * Drives 100 ms frames until the controller stops moving or the budget is spent, and returns the frame
     * count. The settle tail of the gesture-interleave tests, shared for the same cpd reason.
     */
    int settleByDriving(ScrollController& controller) {
        int frames = 0;

        for (; frames < 400 && controller.isScrollActive(); frames++) {
            controller.advance(100.0);
        }

        EXPECT_FALSE(controller.isScrollActive());

        return frames;
    }

    /**
     * Drags, holds the finger still for a frame so the velocity the drag left decays to nothing, then lifts it.
     * That is the motionless release, and it is a helper for the same cpd reason `settleByDriving` is.
     */
    void dragAndReleaseWithoutVelocity(ScrollController& controller) {
        controller.dispatch({drag(40)});
        controller.advance(kFrameMilliseconds60Hz);
        controller.advance(kFrameMilliseconds60Hz);
        controller.dispatch({scrollStop()});
        controller.advance(kFrameMilliseconds60Hz);
    }

    static InputEvent wheel(double notches, double x = 50.0, double y = 50.0) {
        return InputEvent{.kind = InputEventKind::PointerScrollDiscrete,
                          .surfacePoint = Point{.x = static_cast<float>(x), .y = static_cast<float>(y)},
                          .scrollAxis = ScrollAxisKind::Vertical,
                          .scrollAmount = notches};
    }

    static InputEvent drag(double amount, double x = 50.0, double y = 50.0) {
        return InputEvent{.kind = InputEventKind::PointerScrollContinuous,
                          .surfacePoint = Point{.x = static_cast<float>(x), .y = static_cast<float>(y)},
                          .scrollAxis = ScrollAxisKind::Vertical,
                          .scrollAmount = amount};
    }

    static InputEvent scrollStop() { return InputEvent{.kind = InputEventKind::PointerScrollStop}; }

    ShadowTree* shadowTree_;

    std::shared_ptr<const ShadowNode> makeScrollView(Tag tag, folly::dynamic props, double contentHeight) {
        std::vector<std::shared_ptr<const ShadowNode>> children;
        children.push_back(makeChild(21, 100, contentHeight));

        return makeConfiguredShadowNode(scrollViewDescriptor_, tag, kSurfaceId, contextContainer_, std::move(props),
                                        std::make_shared<const ChildList>(std::move(children)));
    }

    std::shared_ptr<const ShadowNode> makeMultilineField(Tag tag, double width, double height) {
        return makeConfiguredShadowNode(textInputDescriptor_, tag, kSurfaceId, contextContainer_,
                                        folly::dynamic::object("width", width)("height", height)("multiline", true),
                                        std::make_shared<const ChildList>());
    }

    std::shared_ptr<const ShadowNode> makeChild(Tag tag, double width, double height) {
        return makeConfiguredShadowNode(viewDescriptor_, tag, kSurfaceId, contextContainer_,
                                        folly::dynamic::object("width", width)("height", height),
                                        std::make_shared<const ChildList>());
    }

    PassThroughShadowTreeDelegate shadowTreeDelegate_;
    std::shared_ptr<const ContextContainer> contextContainer_{std::make_shared<ContextContainer>()};
    ViewComponentDescriptor viewDescriptor_ = makeViewComponentDescriptor(contextContainer_);
    ScrollViewComponentDescriptor scrollViewDescriptor_{ComponentDescriptorParameters{
        .eventDispatcher = EventDispatcher::Shared{}, .contextContainer = contextContainer_, .flavor = nullptr}};
    TextInputComponentDescriptor textInputDescriptor_{ComponentDescriptorParameters{
        .eventDispatcher = EventDispatcher::Shared{}, .contextContainer = contextContainer_, .flavor = nullptr}};

    void TearDown() override {
        // The registry asserts on destruction while it still holds trees.
        removedTree_ = uiManager_->getShadowTreeRegistry().remove(kSurfaceId);
    }

    std::unique_ptr<ShadowTree> removedTree_;
    std::shared_ptr<UIManager> uiManager_;
    std::shared_ptr<react_native_linux::LinuxMountingManager> mountingManager_{
        std::make_shared<react_native_linux::LinuxMountingManager>()};
};

// Issue #256 and react/core#49226. A multiline <TextInput> is a window on its own content, so it is the deepest
// scrollable under the pointer and the wheel is its rather than the page's — the same deepest-wins rule two
// nested ScrollViews follow. `TextInputController` is what then moves the field; what is asserted here is only
// that the page did not also move, because both moving is the tug-of-war the issue is about.
TEST_F(ScrollControllerTest, AWheelOverAMultilineFieldLeavesTheEnclosingPageAlone) {
    commitScrollViewOverMultilineField();
    ScrollController controller = makeController(true);

    controller.dispatch({wheel(3, 50.0, 20.0)});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_FALSE(controller.hasDispatchedScrollEvent());
    EXPECT_FALSE(controller.isScrollActive());
}

// An empty field, one whose text fits and one with `scrollEnabled={false}` have nothing to scroll, so the walk
// continues past them to the page that does (#840).
TEST_F(ScrollControllerTest, AWheelOverAFieldThatCannotScrollIsTheEnclosingPagesAfterAll) {
    commitScrollViewOverMultilineField();
    ScrollController controller = makeController();

    controller.dispatch({wheel(3, 50.0, 20.0)});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_TRUE(controller.hasDispatchedScrollEvent());
    EXPECT_TRUE(controller.isScrollActive());
}

TEST_F(ScrollControllerTest, AWheelBesideTheFieldStillScrollsTheEnclosingPage) {
    commitScrollViewOverMultilineField();
    ScrollController controller = makeController();

    controller.dispatch({wheel(3, 50.0, 80.0)});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_TRUE(controller.hasDispatchedScrollEvent());
    EXPECT_TRUE(controller.isScrollActive());
}

// A multiline field wraps, so it never scrolls sideways itself.
TEST_F(ScrollControllerTest, AHorizontalWheelOverAScrollableFieldIsTheEnclosingPages) {
    commitScrollViewOverMultilineField(300);
    ScrollController controller = makeController(true);
    InputEvent sideways = wheel(1, 50.0, 20.0);

    sideways.scrollAxis = ScrollAxisKind::Horizontal;
    controller.dispatch({sideways});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_TRUE(controller.hasDispatchedScrollEvent());
}

// Issue #840: the wheel belongs to the deepest ScrollView that can scroll on its axis, so a row that only scrolls
// sideways does not stop the page under the pointer.
TEST_F(ScrollControllerTest, EachAxisScrollsTheDeepestViewThatCanScrollOnIt) {
    commitPageOverScrollView(folly::dynamic::object("width", 100)("height", 50), 300, 50);
    ScrollController vertical = makeController();

    vertical.dispatch({wheel(1, 50.0, 20.0)});
    vertical.advance(kFrameMilliseconds60Hz);

    EXPECT_TRUE(vertical.hasDispatchedScrollEvent());

    InputEvent sideways = wheel(1, 50.0, 20.0);
    sideways.scrollAxis = ScrollAxisKind::Horizontal;

    ScrollController horizontal = makeController();

    horizontal.dispatch({sideways});
    horizontal.advance(kFrameMilliseconds60Hz);

    EXPECT_TRUE(horizontal.hasDispatchedScrollEvent());

    // Beside the row nothing scrolls sideways, and the page must not claim a gesture it cannot perform.
    sideways.surfacePoint.y = 80;
    ScrollController beside = makeController();

    beside.dispatch({sideways});
    beside.advance(kFrameMilliseconds60Hz);

    EXPECT_FALSE(beside.hasDispatchedScrollEvent());
    EXPECT_FALSE(beside.isScrollActive());
}

TEST_F(ScrollControllerTest, AWheelOverADisabledScrollViewIsTheEnclosingPages) {
    commitPageOverScrollView(folly::dynamic::object("width", 100)("height", 50)("scrollEnabled", false), 100, 300);
    ScrollController controller = makeController();

    controller.dispatch({wheel(1, 50.0, 20.0)});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_TRUE(controller.hasDispatchedScrollEvent());
}

TEST_F(ScrollControllerTest, AnOverflowBelowOnePointLeavesTheWheelToThePage) {
    commitPageOverScrollView(
        folly::dynamic::object("width", 100)("height", 50)("contentInset", folly::dynamic::object("bottom", 0.67)), 100,
        50);
    ScrollController controller = makeController();

    controller.dispatch({wheel(1, 50.0, 20.0)});
    controller.advance(kFrameMilliseconds60Hz);
    settleByDriving(controller);

    EXPECT_FALSE(hasLeftTheStart(controller, 21));
    EXPECT_TRUE(hasLeftTheStart(controller, 20));
}

TEST_F(ScrollControllerTest, AFlingOverAViewThatScrollsTheOtherWayStaysWithThePage) {
    commitPageOverScrollView(folly::dynamic::object("width", 100)("height", 50), 300, 50);
    ScrollController controller = makeController();

    controller.dispatch({drag(10, 50.0, 20.0), scrollStop()});
    controller.advance(kFrameMilliseconds60Hz);
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_TRUE(controller.hasDispatchedScrollEvent());

    settleByDriving(controller);

    EXPECT_FALSE(hasLeftTheStart(controller, 21));
    EXPECT_TRUE(hasLeftTheStart(controller, 20));
}

TEST_F(ScrollControllerTest, AnInnerScrollViewAtItsEndKeepsTheWheel) {
    commitPageOverScrollView(folly::dynamic::object("width", 100)("height", 50), 100, 300);
    ScrollController controller = makeController();

    controller.dispatchCommands({{.tag = 21, .name = "scrollToEnd", .args = folly::dynamic::array(false)}});
    controller.advance(kFrameMilliseconds60Hz);
    controller.dispatch({wheel(1, 50.0, 20.0)});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_FALSE(controller.hasDispatchedScrollEvent());
}

// Issue #1029: the state JavaScript last applied still has the inner view under the pointer, the screen has the page.
TEST_F(ScrollControllerTest, AWheelScrollsTheViewTheScreenShowsUnderThePointer) {
    commitPageOverScrollView(folly::dynamic::object("width", 100)("height", 50), 100, 300);
    ScrollController controller = makeController();

    scrollToThenAdvance(controller, 40);
    controller.dispatch({wheel(1, 50.0, 20.0)});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_EQ(mountingManager_->scrollOffset(21), Point{});
    EXPECT_GT(mountingManager_->scrollOffset(20)->y, 40);
}

TEST_F(ScrollControllerTest, AWheelOverAViewThatIsAlreadyReplacedScrollsThePage) {
    commitPageOverScrollView(folly::dynamic::object("width", 100)("height", 50), 100, 300);
    ScrollController controller = makeController();

    commitScrollViewChildren(ChildList{makeChild(24, 100, 400)});
    controller.dispatch({wheel(1, 50.0, 20.0)});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_GT(mountingManager_->scrollOffset(20)->y, 0);
}

TEST_F(ScrollControllerTest, AWheelFlingStaysActiveThroughMomentumAndSettles) {
    commitScrollView(folly::dynamic::object());
    ScrollController controller = makeController();

    controller.dispatch({wheel(3)});

    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_TRUE(controller.hasDispatchedScrollEvent());
    EXPECT_TRUE(controller.isScrollActive());

    bool settled = false;

    for (int frame = 0; frame < 400; frame++) {
        if (!controller.advance(100.0)) {
            settled = true;

            break;
        }
    }

    EXPECT_TRUE(settled);
    EXPECT_FALSE(controller.isScrollActive());

    // One idle frame: the flag describes the last advance, and the frame after settling moved nothing.
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_FALSE(controller.hasDispatchedScrollEvent());
}

TEST_F(ScrollControllerTest, AContinuousDragIsNotMomentumUntilTheStopReleasesIt) {
    commitScrollView(folly::dynamic::object());
    ScrollController controller = makeController();

    controller.dispatch({drag(5)});

    EXPECT_TRUE(controller.isScrollActive());

    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_TRUE(controller.hasDispatchedScrollEvent());

    controller.dispatch({scrollStop()});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_FALSE(controller.isScrollActive());
}

TEST_F(ScrollControllerTest, AMotionlessReleaseOnAPagedScrollViewStillHasSomethingLeftToDo) {
    commitScrollView(folly::dynamic::object("pagingEnabled", true));
    ScrollController controller = makeController();

    // A finger that drags and then holds still before it lifts: the frame with no delta behind it leaves the
    // velocity at zero, so the release that follows is the motionless one UIScrollView still pages on.
    dragAndReleaseWithoutVelocity(controller);

    EXPECT_TRUE(controller.isScrollActive());
    EXPECT_TRUE(controller.advance(kFrameMilliseconds60Hz));

    settleByDriving(controller);
}

TEST_F(ScrollControllerTest, AScrollToAfterAReleaseKeepsTheOffsetItAskedFor) {
    commitScrollView(folly::dynamic::object("pagingEnabled", true));
    ScrollController controller = makeController();

    dragAndReleaseWithoutVelocity(controller);

    ASSERT_TRUE(controller.isScrollActive());

    // 37 is nowhere near a 100 point page, so a settle frame that outlived the command would glide the content
    // off the offset the command asked for.
    controller.dispatchCommands(
        {SceneCommand{.tag = 20, .name = "scrollTo", .args = folly::dynamic::array(0, 37, false)}});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_TRUE(controller.hasDispatchedScrollEvent());
    EXPECT_FALSE(controller.isScrollActive());

    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_FALSE(controller.hasDispatchedScrollEvent());
}

TEST_F(ScrollControllerTest, AMotionlessReleaseWithNothingToSnapToIsTheEndOfTheGesture) {
    commitScrollView(folly::dynamic::object());
    ScrollController controller = makeController();

    dragAndReleaseWithoutVelocity(controller);

    EXPECT_FALSE(controller.isScrollActive());
}

TEST_F(ScrollControllerTest, TheThrottleGatesEmissionThroughConsecutiveMovingFrames) {
    commitScrollView(folly::dynamic::object("scrollEventThrottle", 16));
    ScrollController controller = makeController();

    controller.dispatch({drag(5)});

    controller.advance(8.0);

    EXPECT_FALSE(controller.hasDispatchedScrollEvent());
    EXPECT_TRUE(controller.isScrollActive());

    controller.advance(8.0);

    EXPECT_TRUE(controller.hasDispatchedScrollEvent());
}

// #711: the first frame after an idle sleep moves the content by one display frame, but the rest ran out the throttle.
TEST_F(ScrollControllerTest, ARestLongerThanTheThrottleReportsTheNextMovementAtOnce) {
    commitScrollView(folly::dynamic::object("scrollEventThrottle", 250));
    ScrollController controller = makeController();

    controller.dispatch({drag(5)});
    controller.advance(kFrameMilliseconds60Hz, 300.0);
    EXPECT_TRUE(controller.hasDispatchedScrollEvent());

    controller.dispatch({drag(5)});
    controller.advance(kFrameMilliseconds60Hz, 200.0);
    EXPECT_FALSE(controller.hasDispatchedScrollEvent());

    controller.dispatch({drag(5)});
    controller.advance(kFrameMilliseconds60Hz, 60.0);
    EXPECT_TRUE(controller.hasDispatchedScrollEvent());
}

TEST_F(ScrollControllerTest, AScrollToCommandMovesOnceAndAScrollToWhereYouAreEmitsNothing) {
    commitScrollView(folly::dynamic::object());
    ScrollController controller = makeController();

    controller.dispatchCommands(
        {SceneCommand{.tag = 20, .name = "scrollTo", .args = folly::dynamic::array(0, 150, false)}});

    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_TRUE(controller.hasDispatchedScrollEvent());

    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_FALSE(controller.isScrollActive());
    EXPECT_FALSE(controller.hasDispatchedScrollEvent());

    controller.dispatchCommands(
        {SceneCommand{.tag = 20, .name = "scrollTo", .args = folly::dynamic::array(0, 150, false)}});

    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_FALSE(controller.isScrollActive());
    EXPECT_FALSE(controller.hasDispatchedScrollEvent());
}

// Issue #241, over a committed tree rather than a table: the props reach the range. The rig's ScrollView is a
// 100-point viewport over 300 points of content, so the content's own end is 200 and the inset moves it.

TEST_F(ScrollControllerTest, ScrollToEndLandsOnTheContentEndTheTrailingInsetAdjusted) {
    commitScrollView(folly::dynamic::object("contentInset", folly::dynamic::object("bottom", 30)));
    ScrollController controller = makeController();

    controller.dispatchCommands({SceneCommand{.tag = 20, .name = "scrollToEnd", .args = folly::dynamic::array(false)}});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_TRUE(controller.hasDispatchedScrollEvent());

    // Where it landed, read through the rule that a `scrollTo` to the offset the content is already at is no
    // work: 230 is nothing to do and the content's own end, 200, is 30 points back up.
    controller.dispatchCommands(
        {SceneCommand{.tag = 20, .name = "scrollTo", .args = folly::dynamic::array(0, 230, false)}});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_FALSE(controller.hasDispatchedScrollEvent());

    controller.dispatchCommands(
        {SceneCommand{.tag = 20, .name = "scrollTo", .args = folly::dynamic::array(0, 200, false)}});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_TRUE(controller.hasDispatchedScrollEvent());
}

TEST_F(ScrollControllerTest, AWheelIntoTheLeadingInsetScrollsAndTheSameWheelWithoutOneDoesNot) {
    // core#54123: the inset area stopped scrolling at all, because the range it belongs to was the content box.
    commitScrollView(folly::dynamic::object("contentInset", folly::dynamic::object("top", 40)));
    ScrollController inset = makeController();

    inset.dispatch({wheel(-1)});
    inset.advance(kFrameMilliseconds60Hz);

    EXPECT_TRUE(inset.hasDispatchedScrollEvent());

    commitScrollView(folly::dynamic::object());
    ScrollController withoutInset = makeController();

    withoutInset.dispatch({wheel(-1)});
    withoutInset.advance(kFrameMilliseconds60Hz);

    EXPECT_FALSE(withoutInset.hasDispatchedScrollEvent());
}

TEST_F(ScrollControllerTest, TheMountsMaintainedOffsetIsAdoptedOnTheFrameItArrivesInAndOnNoOther) {
    commitScrollView(folly::dynamic::object(), 20000);
    ScrollController controller = makeControllerScrolledToOneHundred();

    // What the mounting transaction already applied to the scene, handed over the way the frame loop hands it
    // over. Nothing is recomputed here — `RetainedScene::maintainScrollPositions` decided the number while the
    // mounting mutex was held — and the frame that adopts it is the frame that reports the move.
    controller.applyMaintainedScrollOffsets({MaintainedScrollOffset{.tag = 20, .correction = Point{.x = 0, .y = 160}}});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_TRUE(controller.hasDispatchedScrollEvent());

    // On that frame and on no other: the adjustment is adopted once, not re-applied on every frame after it.
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_FALSE(controller.hasDispatchedScrollEvent());
}

TEST_F(ScrollControllerTest, AScrollViewThatHasNeverBeenScrolledAdoptsTheMountsMaintainedOffsetToo) {
    commitScrollView(folly::dynamic::object(), 20000);
    ScrollController controller = makeController();

    // No wheel, no command, no entry — and still a prepend above it moves the content, so the platform's copy of
    // the offset has to be created to hold what the mount decided rather than left at the state's zero.
    controller.applyMaintainedScrollOffsets({MaintainedScrollOffset{.tag = 20, .correction = Point{.x = 0, .y = 160}}});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_TRUE(controller.hasDispatchedScrollEvent());
}

TEST_F(ScrollControllerTest, ADisabledScrollViewStillAdoptsTheMountsMaintainedOffset) {
    commitScrollView(folly::dynamic::object("scrollEnabled", false), 20000);
    ScrollController controller = makeController();

    // `scrollEnabled={false}` refuses a wheel, a drag and a `scrollTo`. It does not refuse the content moving under
    // the reader, and acquiring through the interactive gate here would have been a null dereference on the frame
    // a prepend landed in.
    controller.applyMaintainedScrollOffsets({MaintainedScrollOffset{.tag = 20, .correction = Point{.x = 0, .y = 160}}});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_TRUE(controller.hasDispatchedScrollEvent());

    // Still not interactive: the wheel over it is refused exactly as it was before the mount gave it a target.
    controller.dispatch({wheel(-1)});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_FALSE(controller.hasDispatchedScrollEvent());
}

TEST_F(ScrollControllerTest, AMaintainedOffsetNamingANodeThatIsNotAScrollViewIsIgnored) {
    commitScrollView(folly::dynamic::object(), 20000);
    ScrollController controller = makeController();

    controller.applyMaintainedScrollOffsets({MaintainedScrollOffset{.tag = 21, .correction = Point{.x = 0, .y = 160}}});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_FALSE(controller.hasDispatchedScrollEvent());
}

// The fixture's UIManager drops every JavaScript task, so the state the controller writes never comes back (#1029).
TEST_F(ScrollControllerTest, AFrameMovesTheSceneWithoutAJavaScriptTurn) {
    commitScrollView(folly::dynamic::object());
    ScrollController controller = makeControllerScrolledToOneHundred();

    EXPECT_EQ(mountingManager_->scrollOffset(20), (Point{.x = 0, .y = 100}));
}

TEST_F(ScrollControllerTest, AScrollViewMountedAgainWithAnOlderStateReturnsToTheControllersOffset) {
    commitScrollView(folly::dynamic::object());

    const auto children =
        std::make_shared<const ChildList>(shadowTree_->getCurrentRevision().rootShadowNode->getChildren());
    ScrollController controller = makeControllerScrolledToOneHundred();

    react_native_linux::commitChildren(*shadowTree_, std::make_shared<const ChildList>());
    react_native_linux::mountCommitted(*shadowTree_, *mountingManager_);
    react_native_linux::commitChildren(*shadowTree_, children);
    react_native_linux::mountCommitted(*shadowTree_, *mountingManager_);

    EXPECT_EQ(mountingManager_->scrollOffset(20), Point{});

    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_EQ(mountingManager_->scrollOffset(20), (Point{.x = 0, .y = 100}));
}

// The mount's correction already contains the clamp to the shorter content, so clamping earlier counts it twice.
TEST_F(ScrollControllerTest, AFrameBetweenAShrinkingCommitAndItsMountKeepsTheLastRowInPlace) {
    ScrollController controller = makeControllerAtTheEndOfTenRows();

    commitWithoutTheFirstTwoRows();
    expectTheNewEndAfterAFrameOnEachSideOfTheMount(controller);
}

TEST_F(ScrollControllerTest, AShrinkMountedAfterTheFrameTookItsCorrectionsKeepsTheLastRowInPlace) {
    ScrollController controller = makeControllerAtTheEndOfTenRows();

    commitWithoutTheFirstTwoRows();
    controller.applyMaintainedScrollOffsets(mountingManager_->takeMaintainedScrollOffsets());
    react_native_linux::mountCommitted(*shadowTree_, *mountingManager_);
    controller.advance(kFrameMilliseconds60Hz);
    advanceAsTheHostDoes(controller);

    EXPECT_EQ(mountingManager_->scrollOffset(20), (Point{.x = 0, .y = 700}));
}

TEST_F(ScrollControllerTest, AScrollToEndBetweenAShrinkingCommitAndItsMountEndsAtTheNewEnd) {
    ScrollController controller = makeControllerAtTheEndOfTenRows();

    commitWithoutTheFirstTwoRows();
    controller.dispatchCommands({{.tag = 20, .name = "scrollToEnd", .args = folly::dynamic::array(false)}});
    expectTheNewEndAfterAFrameOnEachSideOfTheMount(controller);
}

TEST_F(ScrollControllerTest, AnAnimatedScrollToEndInTheFrameOfAShrinkEndsAtTheNewEnd) {
    ScrollController controller = makeControllerAtTheEndOfTenRows();

    commitWithoutTheFirstTwoRows();

    EXPECT_NEAR(offsetAfterACommandInTheFrameOfTheMount(
                    controller, {.tag = 20, .name = "scrollToEnd", .args = folly::dynamic::array(true)}),
                700, 1);
}

TEST_F(ScrollControllerTest, AnAnimatedScrollToTheStartInTheFrameOfAPrependEndsAtTheStart) {
    ScrollController controller = makeControllerAtTheEndOfTenRows();

    scrollToThenAdvance(controller, 100);
    commitTenRowsChanged(0, 2, 0);

    EXPECT_NEAR(offsetAfterACommandInTheFrameOfTheMount(
                    controller, {.tag = 20, .name = "scrollTo", .args = folly::dynamic::array(0, 0, true)}),
                0, 1);
}

TEST_F(ScrollControllerTest, TheLastOfTwoScrollsInAFrameWinsAlsoWhenTheContentIsAlreadyThere) {
    ScrollController controller = makeControllerAtTheEndOfTenRows();
    const auto scrollTo = [](double offset) {
        return SceneCommand{.tag = 20, .name = "scrollTo", .args = folly::dynamic::array(0, offset, false)};
    };

    scrollToThenAdvance(controller, 100);
    commitTenRowsChanged(0, 2, 0);
    react_native_linux::mountCommitted(*shadowTree_, *mountingManager_);
    controller.dispatchCommands({scrollTo(200), scrollTo(300)});
    advanceAsTheHostDoes(controller);

    EXPECT_EQ(mountingManager_->scrollOffset(20).value().y, 300);
}

TEST_F(ScrollControllerTest, AScrollToEndInTheFrameOfAnAppendThatAlsoTrimsReachesTheEnd) {
    for (const bool isAnimated : {true, false}) {
        ScrollController controller = makeControllerAtTheEndOfTenRows();

        commitTenRowsChanged(2, 0, 2);

        EXPECT_NEAR(offsetAfterACommandInTheFrameOfTheMount(
                        controller, {.tag = 20, .name = "scrollToEnd", .args = folly::dynamic::array(isAnimated)}),
                    900, 1)
            << "animated: " << isAnimated;
    }
}

TEST_F(ScrollControllerTest, AScrollViewThatIsNotMountedYetScrollsWithinItsCommittedSize) {
    commitScrollView(folly::dynamic::object());
    react_native_linux::commitChildren(
        *shadowTree_, std::make_shared<const ChildList>(
                          ChildList{makeScrollView(25, folly::dynamic::object("width", 100)("height", 100), 300)}));
    ScrollController controller = makeController();

    controller.dispatchCommands({{.tag = 25, .name = "scrollToEnd", .args = folly::dynamic::array(false)}});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_TRUE(controller.hasDispatchedScrollEvent());
}

TEST_F(ScrollControllerTest, AContentOffsetThatIsNotFiniteStartsAtTheOrigin) {
    commitScrollView(folly::dynamic::object(
        "contentOffset", folly::dynamic::object("x", 0)("y", std::numeric_limits<double>::quiet_NaN())));
    ScrollController controller = makeController();

    controller.dispatch({wheel(1)});
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_GT(mountingManager_->scrollOffset(20)->y, 0);
}

TEST_F(ScrollControllerTest, ProbeHitChain) {
    commitScrollView(folly::dynamic::object());

    std::shared_ptr<const ShadowNode> root;
    uiManager_->getShadowTreeRegistry().visit(
        kSurfaceId, [&root](const ShadowTree& tree) { root = tree.getCurrentRevision().rootShadowNode; });

    GTEST_LOG_(INFO) << "PROBE root=" << (root != nullptr);

    const std::shared_ptr<const ShadowNode> hit = uiManager_->findNodeAtPoint(root, Point{.x = 50, .y = 50});

    GTEST_LOG_(INFO) << "PROBE hit=" << (hit != nullptr) << " tag=" << (hit ? hit->getTag() : 0);

    if (hit != nullptr) {
        const auto ancestors = hit->getFamily().getAncestors(*root);

        GTEST_LOG_(INFO) << "PROBE ancestors=" << ancestors.size();

        for (const auto& entry : ancestors) {
            const ShadowNode& ancestorNode = entry.first;
            const auto* scrollView = dynamic_cast<const ScrollViewShadowNode*>(&ancestorNode);

            GTEST_LOG_(INFO) << "PROBE ancestor tag=" << ancestorNode.getTag()
                             << " isScrollView=" << (scrollView != nullptr);
        }
    }

    ScrollController controller = makeController();

    controller.dispatch({wheel(3)});

    GTEST_LOG_(INFO) << "PROBE after dispatch: active=" << controller.isScrollActive();

    controller.advance(kFrameMilliseconds60Hz);

    GTEST_LOG_(INFO) << "PROBE dispatched=" << controller.hasDispatchedScrollEvent()
                     << " active=" << controller.isScrollActive();

    controller.dispatch({wheel(3)});
    controller.advance(kFrameMilliseconds60Hz);

    GTEST_LOG_(INFO) << "PROBE second: dispatched=" << controller.hasDispatchedScrollEvent()
                     << " active=" << controller.isScrollActive();

    controller.dispatchCommands(
        {SceneCommand{.tag = 20, .name = "scrollTo", .args = folly::dynamic::array(0, 150, false)}});

    GTEST_LOG_(INFO) << "PROBE after scrollTo: active=" << controller.isScrollActive();

    controller.advance(kFrameMilliseconds60Hz);

    GTEST_LOG_(INFO) << "PROBE after scrollTo advance: dispatched=" << controller.hasDispatchedScrollEvent()
                     << " active=" << controller.isScrollActive();

    std::shared_ptr<const ShadowNode> scrollViewNode;
    uiManager_->getShadowTreeRegistry().visit(kSurfaceId, [&root, &scrollViewNode](const ShadowTree& tree) {
        std::shared_ptr<const ShadowNode> rootNode = tree.getCurrentRevision().rootShadowNode;

        for (const std::shared_ptr<const ShadowNode>& child : rootNode->getChildren()) {
            if (child->getTag() == 20) {
                scrollViewNode = child;
            }
        }
    });

    if (scrollViewNode == nullptr) {
        GTEST_LOG_(INFO) << "PROBE scrollview node not found";

        SUCCEED();

        return;
    }

    GTEST_LOG_(INFO) << "PROBE family surface=" << scrollViewNode->getFamily().getSurfaceId();

    const std::shared_ptr<const ShadowNode> clone = uiManager_->getNewestCloneOfShadowNode(*scrollViewNode);

    GTEST_LOG_(INFO) << "PROBE clone=" << (clone != nullptr);

    const auto* scrollView = dynamic_cast<const ScrollViewShadowNode*>(scrollViewNode.get());

    if (scrollView != nullptr) {
        GTEST_LOG_(INFO) << "PROBE scrollEnabled=" << scrollView->getConcreteProps().scrollEnabled
                         << " contentH=" << scrollView->getStateData().getContentSize().height
                         << " emitter=" << (scrollView->getEventEmitter() != nullptr);
    }

    SUCCEED();
}

/**
 * A high-resolution wheel's fractional notches accumulate in the queue exactly like whole ones: two
 * quarter-detent events on one axis sum to one half-detent delta, and a stop behind them still ends them.
 */
TEST(ScrollQueueTest, FractionalNotchesFromValue120SumLikeWholeOnes) {
    InputQueue queue;

    queue.push(makeScroll(InputEventKind::PointerScrollDiscrete, ScrollAxisKind::Vertical, 0.25));
    queue.push(makeScroll(InputEventKind::PointerScrollDiscrete, ScrollAxisKind::Vertical, 0.25));
    queue.push(makeScroll(InputEventKind::PointerScrollStop, ScrollAxisKind::Vertical, 0.0));

    const std::vector<InputEvent> events = queue.drain();

    ASSERT_EQ(events.size(), 2U);
    EXPECT_EQ(events[0].kind, InputEventKind::PointerScrollDiscrete);
    EXPECT_EQ(events[0].scrollAxis, ScrollAxisKind::Vertical);
    EXPECT_DOUBLE_EQ(events[0].scrollAmount, 0.5);
    EXPECT_EQ(events[1].kind, InputEventKind::PointerScrollStop);
    EXPECT_EQ(events[1].scrollAxis, ScrollAxisKind::Vertical);
}

#pragma mark - the wheel-versus-touchpad contract (#48)

/** #1031: a wheel notch eases 40 points to its own target in 200 ms, whatever the fling's deceleration rate is. */
class ScrollWheelTest : public ScrollControllerTest {
protected:
    /** With device pixels this small, the offset on screen is the curve itself. */
    ScrollWheelTest() { setOutputScale(1024); }

    static constexpr int kEaseFrames = 24;

    double offset() const { return mountingManager_->scrollOffset(20).value().y; }

    /** The offset after each of `frames` frames at 120 Hz. */
    std::vector<double> advanceFrames(ScrollController& controller, int frames) {
        std::vector<double> offsets;

        for (int frame = 0; frame < frames; frame++) {
            controller.advance(kFrameMilliseconds120Hz);
            offsets.push_back(offset());
        }

        return offsets;
    }

    void turnAndAdvance(ScrollController& controller, double notches, int frames) {
        controller.dispatch({wheel(notches)});
        advanceFrames(controller, frames);
    }

    /** The slowest and the fastest frame, in points. */
    static std::pair<double, double> stepRange(const std::vector<double>& offsets) {
        std::vector<double> steps(offsets.size());

        std::adjacent_difference(offsets.begin(), offsets.end(), steps.begin());

        const auto [slowest, fastest] = std::minmax_element(steps.begin() + 1, steps.end());

        return {*slowest, *fastest};
    }
};

TEST_F(ScrollWheelTest, ANotchTravelsFortyPointsInTwoHundredMillisecondsAtAnyDecelerationRate) {
    for (const double rate : {kDecelerationRateNormal, kDecelerationRateFast}) {
        commitScrollView(folly::dynamic::object("decelerationRate", rate), 20000);
        ScrollController controller = makeController();

        controller.dispatch({wheel(1)});

        const std::vector<double> offsets = advanceFrames(controller, kEaseFrames - 1);

        EXPECT_NEAR(offsets[11], kWheelNotchDistance / 2, 0.01);
        EXPECT_GE(stepRange(offsets).first, 0);
        EXPECT_LT(offsets.back(), kWheelNotchDistance);
        EXPECT_TRUE(controller.isScrollActive());

        advanceFrames(controller, 1);

        EXPECT_FLOAT_EQ(offset(), kWheelNotchDistance);
        EXPECT_FALSE(controller.isScrollActive());
    }
}

TEST_F(ScrollWheelTest, NotchesInQuickSuccessionAddUpWithoutSlowingDown) {
    ScrollController controller = makeControllerOnTallList();
    std::vector<double> offsets;

    for (int notch = 0; notch < 10; notch++) {
        controller.dispatch({wheel(1)});

        const std::vector<double> frames = advanceFrames(controller, 6);

        offsets.insert(offsets.end(), frames.begin(), frames.end());
    }

    // 40 points every 6 frames, once the wheel is up to speed.
    const auto [slowest, fastest] = stepRange(std::vector<double>(offsets.begin() + kEaseFrames, offsets.end()));

    EXPECT_GT(slowest, 40.0 / 6 * 0.85);
    EXPECT_LT(fastest, 40.0 / 6 * 1.15);
    EXPECT_GE(stepRange(advanceFrames(controller, kEaseFrames - 6)).first, 0);
    EXPECT_FLOAT_EQ(offset(), 10 * kWheelNotchDistance);
    EXPECT_FALSE(controller.isScrollActive());
}

TEST_F(ScrollWheelTest, EighthsOfANotchAddUpToANotchWithoutStalling) {
    ScrollController controller = makeControllerOnTallList();
    std::vector<double> offsets;

    for (int part = 0; part < 8; part++) {
        controller.dispatch({wheel(0.125)});
        offsets.push_back(advanceFrames(controller, 1).front());
    }

    const std::vector<double> rest = advanceFrames(controller, kEaseFrames - 2);

    offsets.insert(offsets.end(), rest.begin(), rest.end());

    EXPECT_GT(stepRange(offsets).first, 0);

    advanceFrames(controller, 1);

    EXPECT_FLOAT_EQ(offset(), kWheelNotchDistance);
    EXPECT_FALSE(controller.isScrollActive());
}

TEST_F(ScrollWheelTest, ANotchBackEndsWhereTheFirstOneBegan) {
    ScrollController controller = makeControllerOnTallList();

    turnAndAdvance(controller, 3, 60);
    turnAndAdvance(controller, 1, 12);
    turnAndAdvance(controller, -1, 1);

    EXPECT_GT(offset(), 3 * kWheelNotchDistance + 20);

    advanceFrames(controller, kEaseFrames);

    EXPECT_FLOAT_EQ(offset(), 3 * kWheelNotchDistance);
    EXPECT_FALSE(controller.isScrollActive());
}

TEST_F(ScrollWheelTest, AFingerTakesOverFromTheEase) {
    ScrollController controller = makeControllerOnTallList();

    turnAndAdvance(controller, 3, 12);

    const double before = offset();

    controller.dispatch({drag(5)});
    advanceFrames(controller, 1);

    EXPECT_FLOAT_EQ(offset(), before + 5);

    // The finger rests before it lifts, so nothing glides on.
    advanceFrames(controller, 1);
    controller.dispatch({scrollStop()});
    advanceFrames(controller, kEaseFrames);

    EXPECT_FLOAT_EQ(offset(), before + 5);
}

TEST_F(ScrollWheelTest, AScrollToReplacesTheEase) {
    ScrollController controller = makeControllerOnTallList();
    const auto scrollTo = [&controller](double target, bool isAnimated) {
        controller.dispatchCommands(
            {{.tag = 20, .name = "scrollTo", .args = folly::dynamic::array(0, target, isAnimated)}});
    };

    turnAndAdvance(controller, 3, 12);
    scrollTo(500, false);
    advanceFrames(controller, kEaseFrames);

    EXPECT_FLOAT_EQ(offset(), 500);

    turnAndAdvance(controller, 3, 12);
    scrollTo(100, true);
    settleByDriving(controller);

    EXPECT_NEAR(offset(), 100, 0.01);

    // Also when the content is just passing the place it asks for.
    turnAndAdvance(controller, 3, 12);

    const double passing = offset();

    scrollTo(passing, false);
    advanceFrames(controller, kEaseFrames);

    EXPECT_FLOAT_EQ(offset(), passing);
}

TEST_F(ScrollWheelTest, ANotchDuringAFlingEndsItFortyPointsOn) {
    ScrollController controller = makeControllerOnTallList();

    controller.dispatch({drag(50), scrollStop()});
    advanceFrames(controller, 2);

    const double before = offset();

    controller.dispatch({wheel(1)});

    EXPECT_GE(stepRange(advanceFrames(controller, kEaseFrames)).first, 0);
    EXPECT_FLOAT_EQ(offset(), before + kWheelNotchDistance);
    EXPECT_FALSE(controller.isScrollActive());
}

TEST_F(ScrollWheelTest, ANotchAgainstAFlingStopsItAtOnce) {
    ScrollController controller = makeControllerOnTallList();

    // 6 points per millisecond.
    controller.dispatch({drag(50), scrollStop()});
    advanceFrames(controller, 2);

    const double before = offset();

    controller.dispatch({wheel(-1)});

    const std::vector<double> offsets = advanceFrames(controller, kEaseFrames);

    EXPECT_LT(offsets.front(), before);
    EXPECT_LE(stepRange(offsets).second, 0);
    EXPECT_FLOAT_EQ(offset(), before - kWheelNotchDistance);
    EXPECT_FALSE(controller.isScrollActive());
}

TEST_F(ScrollWheelTest, ANotchBackDuringAFastEaseStaysInsideTheContent) {
    ScrollController controller = makeControllerOnTallList();

    turnAndAdvance(controller, 10, kEaseFrames);
    turnAndAdvance(controller, -10, 20);
    controller.dispatch({wheel(1)});

    const std::vector<double> offsets = advanceFrames(controller, kEaseFrames);

    EXPECT_EQ(*std::min_element(offsets.begin(), offsets.end()), 0);
    EXPECT_FLOAT_EQ(offset(), kWheelNotchDistance);
}

TEST_F(ScrollWheelTest, NotchesPastTheEndDoNotDelayTheWayBack) {
    ScrollController controller = makeControllerAtTheEndOfTenRows();

    turnAndAdvance(controller, 5, 1);

    EXPECT_EQ(offset(), 900);
    EXPECT_FALSE(controller.isScrollActive());

    turnAndAdvance(controller, -1, kEaseFrames);

    EXPECT_FLOAT_EQ(offset(), 900 - kWheelNotchDistance);
}

TEST_F(ScrollWheelTest, RowsThatMountDuringTheEaseMoveItsTargetOnce) {
    const auto offsetAfterAMountDuringTheEase = [this](int removed, int prepended, int appended, double notches) {
        ScrollController controller = makeControllerAtTheEndOfTenRows();

        turnAndAdvance(controller, notches, 6);
        commitTenRowsChanged(removed, prepended, appended);
        advanceFrames(controller, 1);
        react_native_linux::mountCommitted(*shadowTree_, *mountingManager_);

        // A notch in the frame of the mount reaches as far as the mounted content does.
        controller.dispatch({wheel(1)});
        advanceFrames(controller, kEaseFrames);

        return offset();
    };

    EXPECT_FLOAT_EQ(offsetAfterAMountDuringTheEase(0, 2, 0, -3), 900 + 200 - 80);
    EXPECT_FLOAT_EQ(offsetAfterAMountDuringTheEase(2, 0, 0, -3), 900 - 200 - 80);
    EXPECT_FLOAT_EQ(offsetAfterAMountDuringTheEase(0, 0, 2, -0.5), 900 - 20 + 40);
}

TEST_F(ScrollWheelTest, NotchesAddUpPastTheMiddleOfAPageAndThenSnapInOneMovement) {
    commitScrollView(folly::dynamic::object("pagingEnabled", true), 1000);
    ScrollController controller = makeController();

    turnAndAdvance(controller, 1, 12);
    controller.dispatch({wheel(1)});

    int frames = 0;

    while (controller.advance(kFrameMilliseconds120Hz) && frames < 1000) {
        frames++;
    }

    EXPECT_GT(frames, kEaseFrames);
    EXPECT_FLOAT_EQ(offset(), 100);

    // One notch does not reach the middle of the next page.
    controller.dispatch({wheel(1)});
    advanceFrames(controller, kEaseFrames - 1);

    EXPECT_GT(offset(), 139);

    settleByDriving(controller);

    EXPECT_FLOAT_EQ(offset(), 100);
}

/** #1043: what the scene and JavaScript get is on whole device pixels, and what the physics add up is exact. */
class ScrollDevicePixelTest : public ScrollWheelTest {
protected:
    ScrollDevicePixelTest() { setOutputScale(1); }

    static constexpr Tag kTag = 20;

    static bool movesWhenAsked(ScrollController& controller, const SceneCommand& command) {
        controller.dispatchCommands({command});
        controller.advance(kFrameMilliseconds120Hz);

        return controller.hasDispatchedScrollEvent();
    }

    static SceneCommand scrollTo(double target) {
        return {.tag = kTag, .name = "scrollTo", .args = folly::dynamic::array(0, target, false)};
    }
};

TEST_F(ScrollDevicePixelTest, StepsSmallerThanADevicePixelAddUp) {
    for (const float scale : {1.0F, 1.25F, 1.5F}) {
        setOutputScale(scale);

        ScrollController controller = makeControllerOnTallList();
        double exact = 0;
        double shown = offset();

        for (int step = 0; step < 101; step++) {
            exact += 0.3;
            controller.dispatch({drag(0.3)});
            controller.advance(kFrameMilliseconds120Hz);

            EXPECT_NEAR(offset() * scale, std::round(offset() * scale), 0.001);
            EXPECT_NEAR(offset(), exact, 0.5 / scale + 0.001);
            EXPECT_EQ(controller.hasDispatchedScrollEvent(), offset() != shown);

            shown = offset();
        }

        // The finger rests before it lifts, so the notch starts from 30.3.
        controller.advance(kFrameMilliseconds120Hz);
        controller.dispatch({scrollStop()});
        advanceFrames(controller, 1);
        turnAndAdvance(controller, 1, kEaseFrames);

        EXPECT_FLOAT_EQ(offset(), std::round((30.3F + kWheelNotchDistance) * scale) / scale);
        scrollToThenAdvance(controller, 0);
    }
}

TEST_F(ScrollDevicePixelTest, AGlideGoesOnThroughFramesThatShowNothingNew) {
    ScrollController controller = makeControllerOnTallList();

    controller.dispatch({drag(3), scrollStop()});
    controller.advance(kFrameMilliseconds120Hz);

    int silentFrames = 0;
    int frames = 0;

    for (; controller.isScrollActive() && frames < 2000; frames++) {
        const double before = offset();

        mountingManager_->takeFrame();
        controller.advance(kFrameMilliseconds120Hz);

        EXPECT_EQ(mountingManager_->hasPendingDamage(), offset() != before);
        silentFrames += controller.hasDispatchedScrollEvent() ? 0 : 1;
    }

    EXPECT_GT(silentFrames, 10);
    EXPECT_LT(frames, 2000);
    EXPECT_GT(offset(), 100);
}

TEST_F(ScrollDevicePixelTest, AFractionalTargetIsReachedOnce) {
    commitScrollView(folly::dynamic::object("contentInset", folly::dynamic::object("bottom", 20.5)));
    ScrollController controller = makeController();
    const SceneCommand scrollToEnd{.tag = kTag, .name = "scrollToEnd", .args = folly::dynamic::array(false)};

    EXPECT_TRUE(movesWhenAsked(controller, scrollTo(63.5)));
    EXPECT_EQ(offset(), 64);
    EXPECT_FALSE(movesWhenAsked(controller, scrollTo(63.5)));

    // The content ends at 220.5.
    EXPECT_TRUE(movesWhenAsked(controller, scrollToEnd));
    EXPECT_EQ(offset(), 221);
    EXPECT_FALSE(movesWhenAsked(controller, scrollToEnd));
    EXPECT_FALSE(controller.isScrollActive());
}

TEST_F(ScrollDevicePixelTest, RowsThatMountMoveAListAtAFractionalEndByTheirHeight) {
    ScrollController controller = makeControllerAtTheEndOfTenRows(20.5);

    scrollToThenAdvance(controller, 2000);
    EXPECT_EQ(offset(), 921);

    for (const double expected : {1121, 921}) {
        commitTenRowsChanged(expected == 1121 ? 0 : 2, expected == 1121 ? 2 : 0, 0);
        react_native_linux::mountCommitted(*shadowTree_, *mountingManager_);

        EXPECT_EQ(offset(), expected);

        advanceAsTheHostDoes(controller);

        EXPECT_EQ(offset(), expected);
    }
}

TEST_F(ScrollDevicePixelTest, RowsThatUnmountMoveAListPastZeroByTheirHeight) {
    ScrollController controller = makeControllerAtTheEndOfTenRows(0, 40);

    scrollToThenAdvance(controller, 99.5);
    EXPECT_EQ(offset(), 100);

    commitTenRowsChanged(1, 0, 0);
    react_native_linux::mountCommitted(*shadowTree_, *mountingManager_);

    EXPECT_EQ(offset(), 0);

    // From -0.5, which rounds to the same side as 99.5 did.
    advanceAsTheHostDoes(controller);

    EXPECT_EQ(offset(), 0);
}

TEST_F(ScrollDevicePixelTest, AListAtRestFollowsAChangedOutputScale) {
    ScrollController controller = makeControllerOnTallList();

    scrollToThenAdvance(controller, 63.5);
    EXPECT_EQ(offset(), 64);

    setOutputScale(1.25);
    controller.advance(kFrameMilliseconds120Hz);

    EXPECT_FLOAT_EQ(offset(), 63.2F);
    EXPECT_TRUE(controller.hasDispatchedScrollEvent());

    controller.advance(kFrameMilliseconds120Hz);

    EXPECT_FALSE(controller.hasDispatchedScrollEvent());
}

TEST_F(ScrollDevicePixelTest, AListMountsAtItsContentOffsetOnADevicePixel) {
    commitScrollView(folly::dynamic::object("contentOffset", folly::dynamic::object("x", 0)("y", 40.5)));

    EXPECT_EQ(offset(), 41);

    setOutputScale(1.5);
    react_native_linux::mountCommitted(*shadowTree_, *mountingManager_);

    EXPECT_FLOAT_EQ(offset(), 62.0F / 1.5F);
}

/**
 * #48: a finger gesture arriving mid-momentum takes over - the tracked path applies the drag one-to-one while
 * the finger is down, and the release starts a fresh momentum from the drag's exit velocity. The observable is
 * the glide length against the momentum-only control: an ignored drag settles in the momentum's frames, while
 * the taken-over drag injects its full 150 points and settles in more.
 */
TEST_F(ScrollControllerTest, AFingerMidMomentumTakesOverAndRunsTheTrackedPath) {
    const auto framesToSettle = [this](bool withFinger) {
        ScrollController controller = makeControllerOnTallList();

        controller.dispatch({wheel(4)});

        controller.advance(kFrameMilliseconds60Hz);

        EXPECT_TRUE(controller.isScrollActive());

        if (withFinger) {
            controller.dispatch({drag(150)});
            controller.dispatch({scrollStop()});
        }

        controller.advance(kFrameMilliseconds60Hz);

        EXPECT_TRUE(controller.hasDispatchedScrollEvent());

        return settleByDriving(controller);
    };

    EXPECT_GT(framesToSettle(true), framesToSettle(false));
}

/**
 * #48: a gesture with no axis_stop still terminates - the wheel path has no stop at all, and the ease ends
 * it (pinned with the settle budget the other controller tests use).
 */
TEST_F(ScrollControllerTest, AWheelGestureWithoutAStopStillTerminates) {
    commitScrollView(folly::dynamic::object());
    ScrollController controller = makeController();

    controller.dispatch({wheel(2)});

    bool settled = false;

    for (int frame = 0; frame < 400 && !settled; frame++) {
        settled = !controller.advance(100.0);
    }

    EXPECT_TRUE(settled);

    // One idle frame: the flag describes the last advance, and the frame after settling moved nothing.
    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_FALSE(controller.hasDispatchedScrollEvent());
}

// Issue #73 at the command boundary. `clampScrollOffset` is `std::clamp`, which passes a `NaN` straight through,
// so a `scrollTo(0, NaN)` used to write a non-finite offset that every rest test in `ScrollPhysics` compares with
// `<` and therefore never satisfies: the ScrollView scrolled to nowhere and stayed active forever. A non-finite
// argument now reads as the origin, exactly as a missing or wrongly typed one already did.
TEST_F(ScrollControllerTest, ANonFiniteScrollToArgumentReadsAsTheOrigin) {
    commitScrollView(folly::dynamic::object());
    ScrollController controller = makeController();

    scrollToThenAdvance(controller, 150);

    EXPECT_TRUE(controller.hasDispatchedScrollEvent());

    scrollToThenAdvance(controller, std::numeric_limits<double>::quiet_NaN());

    // It moved, and it moved to the origin rather than to nowhere: one more frame and the scroll is over.
    EXPECT_TRUE(controller.hasDispatchedScrollEvent());

    controller.advance(kFrameMilliseconds60Hz);

    EXPECT_FALSE(controller.isScrollActive());
}

} // namespace
