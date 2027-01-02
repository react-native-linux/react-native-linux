#include "ScrollController.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <react/renderer/components/scrollview/ScrollEvent.h>
#include <react/renderer/components/scrollview/ScrollViewEventEmitter.h>
#include <react/renderer/components/scrollview/ScrollViewProps.h>
#include <react/renderer/components/scrollview/ScrollViewState.h>
#include <react/renderer/core/ConcreteState.h>
#include <react/renderer/core/LayoutableShadowNode.h>
#include <react/renderer/core/ShadowNode.h>
#include <react/renderer/core/ShadowNodeFamily.h>
#include <react/renderer/core/StateData.h>
#include <react/renderer/graphics/Float.h>
#include <react/renderer/graphics/Point.h>
#include <react/renderer/graphics/RectangleEdges.h>
#include <react/renderer/graphics/Size.h>
#include <react/renderer/graphics/rounding.h>
#include <react/renderer/mounting/ShadowTree.h>
#include <react/timing/primitives.h>

namespace react_native_linux {

namespace {

// A frame this short cannot have happened and a frame this long is a stall, and integrating either literally
// would turn a hiccup into a jump. The range brackets everything between a 1000 Hz redraw and a tenth of a second.
constexpr double kMinimumFrameMilliseconds = 1.0;
constexpr double kMaximumFrameMilliseconds = 100.0;
constexpr double kMillisecondsPerSecond = 1000.0;

/**
 * What the physics needs to know about a ScrollView this frame, read fresh because a commit may have resized the
 * viewport or grown the content since the last one.
 */
struct ScrollViewMetrics {
    facebook::react::Size viewportSize;
    facebook::react::Size contentSize;
    facebook::react::EdgeInsets contentInset;
    double decelerationRate{kDecelerationRateNormal};
    double scrollEventThrottleMilliseconds{0.0};
    facebook::react::Float pointScaleFactor{1.0F};
    ScrollSnapConfiguration snapping;
};

/**
 * One axis of what the physics may scroll over. `contentInset` is an `EdgeInsets` and an axis has two ends, so
 * this is where the four named edges become a leading and a trailing one — `left`/`right` across, `top`/`bottom`
 * down — and it is the only place either mapping is written.
 */
ScrollAxisBounds axisBounds(const ScrollViewMetrics& metrics, bool isHorizontal) {
    return ScrollAxisBounds{.contentLength = isHorizontal ? metrics.contentSize.width : metrics.contentSize.height,
                            .viewportLength = isHorizontal ? metrics.viewportSize.width : metrics.viewportSize.height,
                            .leadingInset = isHorizontal ? metrics.contentInset.left : metrics.contentInset.top,
                            .trailingInset = isHorizontal ? metrics.contentInset.right : metrics.contentInset.bottom};
}

ScrollSnapAlignment toSnapAlignment(facebook::react::ScrollViewSnapToAlignment alignment) {
    if (alignment == facebook::react::ScrollViewSnapToAlignment::Center) {
        return ScrollSnapAlignment::Center;
    }

    if (alignment == facebook::react::ScrollViewSnapToAlignment::End) {
        return ScrollSnapAlignment::End;
    }

    return ScrollSnapAlignment::Start;
}

/**
 * The snap props, read for both axes rather than for the scrolling one. `horizontal` is not modelled — see
 * *ScrollView* in docs/cpp-toolchain.md — and it does not need to be: an axis with nothing to scroll has a single
 * snap point at zero, which is where it already is.
 */
ScrollSnapConfiguration readSnapping(const facebook::react::ScrollViewProps& props) {
    return ScrollSnapConfiguration{.interval = props.snapToInterval,
                                   .offsets =
                                       std::vector<double>(props.snapToOffsets.begin(), props.snapToOffsets.end()),
                                   .alignment = toSnapAlignment(props.snapToAlignment),
                                   .snapToStart = props.snapToStart,
                                   .snapToEnd = props.snapToEnd,
                                   .isPagingEnabled = props.pagingEnabled,
                                   .isIntervalMomentumDisabled = props.disableIntervalMomentum};
}

ScrollViewMetrics readMetrics(const facebook::react::ScrollViewShadowNode& scrollView) {
    return ScrollViewMetrics{.viewportSize = scrollView.getLayoutMetrics().frame.size,
                             .contentSize = scrollView.getStateData().getContentSize(),
                             .contentInset = scrollView.getConcreteProps().contentInset,
                             .decelerationRate = scrollView.getConcreteProps().decelerationRate,
                             .scrollEventThrottleMilliseconds = scrollView.getConcreteProps().scrollEventThrottle,
                             .pointScaleFactor = scrollView.getLayoutMetrics().pointScaleFactor,
                             .snapping = readSnapping(scrollView.getConcreteProps())};
}

/**
 * `readMetrics` with the sizes that are on screen, and the corrections made for them queued on the axes. The committed
 * sizes can be newer than both, and clamping to them would count a shrink again when its correction arrives. A
 * ScrollView that is not mounted has only the committed ones.
 */
ScrollViewMetrics takeMountedMetrics(const facebook::react::ScrollViewShadowNode& scrollView,
                                     LinuxMountingManager& mountingManager, ScrollTargetAxis& horizontal,
                                     ScrollTargetAxis& vertical) {
    ScrollViewMetrics metrics = readMetrics(scrollView);
    const std::optional<MountedScroll> mounted = mountingManager.takeMountedScroll(scrollView.getTag());

    if (mounted.has_value()) {
        metrics.viewportSize = mounted->viewportSize;
        metrics.contentSize = mounted->contentSize;
        metrics.contentInset = mounted->contentInset;
        horizontal.pendingCorrection += mounted->correction.x;
        vertical.pendingCorrection += mounted->correction.y;
    }

    return metrics;
}

/**
 * The ScrollView a gesture on this axis scrolls: the deepest enabled one on the path from the root down to the hit
 * node that has somewhere to go on it. One resting at its end stop still counts, so scrolling never chains.
 *
 * `getAncestors` hands that path back as (parent, child index) pairs ordered from the root down, so walking it
 * backwards visits the hit node itself first and each of its ancestors after it, and the first ScrollView found
 * that way is the innermost one.
 */
std::shared_ptr<const facebook::react::ScrollViewShadowNode>
deepestScrollView(const facebook::react::ShadowNode& hitNode, const facebook::react::ShadowNode& rootNode,
                  bool isHorizontal) {
    const facebook::react::ShadowNodeFamily::AncestorList ancestors = hitNode.getFamily().getAncestors(rootNode);

    for (size_t depth = ancestors.size(); depth > 0; --depth) {
        const facebook::react::ShadowNode& parent = ancestors[depth - 1].first.get();
        const std::shared_ptr<const facebook::react::ScrollViewShadowNode> scrollView =
            std::dynamic_pointer_cast<const facebook::react::ScrollViewShadowNode>(
                parent.getChildren()[static_cast<size_t>(ancestors[depth - 1].second)]);

        if (scrollView == nullptr || !scrollView->getConcreteProps().scrollEnabled) {
            continue;
        }

        const ScrollAxisBounds bounds = axisBounds(readMetrics(*scrollView), isHorizontal);

        // Layout on the pixel grid can leave content that fits a fraction of a point longer than its viewport.
        if (maximumScrollOffset(bounds) - minimumScrollOffset(bounds) >= 1.0) {
            return scrollView;
        }
    }

    return nullptr;
}

/**
 * Re-aims a glide at the snap point it is going to settle on, by replacing its velocity with the one whose curve
 * covers exactly the distance to that point, so snapping introduces no second motion model and keeps the ordinary
 * momentum bracket.
 *
 * It runs every frame rather than once at the release because that is a fixed point rather than a repetition: the
 * analytic landing point of a decelerating velocity does not change as the curve is walked, so every later frame
 * re-chooses the snap point the first one aimed at.
 *
 * `isSettlingFromRelease` is the one frame a motionless release owns. `UIScrollView` pages on any release, not
 * only on a flick, so a finger that stops before it lifts still has to align — but an idle ScrollView and the
 * offset an unanimated `scrollTo` just wrote must not be dragged off by the same rule, and neither of those is a
 * release. A moving axis needs no flag: its velocity is already the gesture.
 */
ScrollAxisState aimAtSnapPoint(const ScrollAxisState& axis, bool isSettlingFromRelease, double decelerationRate,
                               const ScrollAxisBounds& bounds, const ScrollSnapConfiguration& snapping) {
    if ((axis.velocity == 0.0 && !isSettlingFromRelease) || !hasSnapPoints(snapping)) {
        return axis;
    }

    const double target = settleTargetOffset(axis, decelerationRate, bounds, snapping);

    return ScrollAxisState{.offset = axis.offset,
                           .velocity = velocityForTravel(target - axis.offset, decelerationRate)};
}

/**
 * One frame of the wheel. A notch moves the target of the ease that is running, or starts one from where the axis is.
 * That ease takes over the speed of a fling in its direction and stops one that goes the other way. Snapping waits for
 * the ease to end, so notches add up past the middle of a page, and starts in that same frame, so both are one momentum
 * bracket.
 */
void advanceWheelEase(ScrollTargetAxis& axis, double frameMilliseconds, double decelerationRate,
                      const ScrollAxisBounds& bounds, const ScrollSnapConfiguration& snapping) {
    if (axis.pendingNotches != 0.0) {
        const double from = axis.wheelEase.has_value() ? axis.wheelEase->target : axis.state.offset;

        if (!axis.wheelEase.has_value() && axis.state.velocity * axis.pendingNotches < 0.0) {
            axis.state.velocity = 0.0;
        }

        axis.wheelEase = WheelEase{.target = from + axis.pendingNotches * kWheelNotchDistance};
    }

    axis.state = easeAxis(axis.state, axis.wheelEase.value(), frameMilliseconds, bounds);

    if (axis.wheelEase->remainingMilliseconds == 0.0) {
        axis.wheelEase.reset();
        axis.state = aimAtSnapPoint(axis.state, true, decelerationRate, bounds, snapping);
    }
}

/**
 * Advances one axis by one frame and clears what it consumed.
 *
 * A finger on a touchpad moves the content one-to-one and leaves the velocity that delta implies behind it, which
 * is what a fling starts from. The wheel eases to its target, and everything else decelerates.
 */
void advanceAxis(ScrollTargetAxis& axis, bool isFingerDown, bool isSettlingFromRelease, double frameMilliseconds,
                 double decelerationRate, const ScrollAxisBounds& bounds, const ScrollSnapConfiguration& snapping) {
    if (axis.pendingOffset.has_value()) {
        axis.state = ScrollAxisState{.offset = axis.pendingOffset.value()};
        axis.pendingOffset.reset();
    }

    if (axis.pendingVelocity.has_value()) {
        axis.state.velocity = axis.pendingVelocity.value();
        axis.pendingVelocity.reset();
    }

    if (isFingerDown) {
        axis.wheelEase.reset();
        axis.state = dragAxis(axis.state, axis.pendingDrag, frameMilliseconds, bounds);
    } else if (axis.wheelEase.has_value() || axis.pendingNotches != 0.0) {
        advanceWheelEase(axis, frameMilliseconds, decelerationRate, bounds, snapping);
    } else {
        const ScrollAxisState aimed =
            aimAtSnapPoint(axis.state, isSettlingFromRelease, decelerationRate, bounds, snapping);

        axis.state = decelerateAxis(aimed, frameMilliseconds, decelerationRate, bounds);
    }

    axis.pendingDrag = 0.0;
    axis.pendingNotches = 0.0;
}

/**
 * Adopts the mounting transactions' `maintainVisibleContentPosition` adjustment for one axis.
 *
 * It is taken here, after the frame has read the offset it compares against and before the physics run, for the
 * same reason the adjustment used to be computed here: the commit that changed the children is the commit that
 * has to emit the `onScroll` for the move, and the offset has to be the frame's own new position rather than its
 * previous one. What changed with #292 is only who decided the number — the mount did, and the scene it produced
 * already carries it, so there is no frame between the two that could paint a displaced one.
 */
void adoptMaintainedOffset(ScrollTargetAxis& axis) {
    const double correction = std::exchange(axis.pendingCorrection, 0.0);

    axis.state.offset += correction;

    if (axis.wheelEase.has_value()) {
        axis.wheelEase->target += correction;
    }
}

bool isAxisMoving(const ScrollTargetAxis& axis) { return axis.state.velocity != 0.0 || axis.wheelEase.has_value(); }

double finiteOrZero(double value) { return std::isfinite(value) ? value : 0.0; }

/**
 * One positional argument of a `dispatchCommand` payload, or a default. A command whose arguments are missing, of
 * the wrong type, or not a finite number scrolls to the origin rather than failing: it arrives from JavaScript,
 * and the frame thread is not where a third-party library's mistake should be fatal.
 *
 * Non-finite is grouped with the other two rather than clamped because `clampScrollOffset` is `std::clamp`, which
 * passes a `NaN` straight through to `contentOffset` and from there to every descendant's composed origin. That
 * is issue #73's boundary rule at the command boundary.
 */
double readNumberArgument(const folly::dynamic& args, size_t index) {
    if (!args.isArray() || index >= args.size() || !args[index].isNumber()) {
        return 0.0;
    }

    return finiteOrZero(args[index].asDouble());
}

bool readBooleanArgument(const folly::dynamic& args, size_t index) {
    if (!args.isArray() || index >= args.size() || !args[index].isBool()) {
        return false;
    }

    return args[index].asBool();
}

void applyDestination(ScrollTargetAxis& axis, const ScrollDestination& destination) {
    // Of two commands in one frame the last one wins, also when the content is already where it asks for.
    axis.pendingOffset.reset();
    axis.pendingVelocity.reset();

    if (axis.wheelEase.has_value()) {
        axis.wheelEase.reset();
        axis.state.velocity = 0.0;
    }

    if (!destination.hasWork) {
        return;
    }

    if (destination.velocity == 0.0) {
        axis.pendingOffset = destination.offset;

        return;
    }

    axis.pendingVelocity = destination.velocity;
}

/**
 * Where the target is for everyone else: the scene, JavaScript and layout. It is on whole device pixels, as on iOS and
 * Android, so a line of text or a border is as sharp in a scrolled list as in one at its start (#1043).
 */
facebook::react::Point offsetOnDevicePixels(const ScrollTargetAxis& horizontal, const ScrollTargetAxis& vertical,
                                            facebook::react::Float pointScaleFactor) {
    const facebook::react::Point exactOffset{.x = static_cast<facebook::react::Float>(horizontal.state.offset),
                                             .y = static_cast<facebook::react::Float>(vertical.state.offset)};

    return facebook::react::roundToPixel<&roundHalfUp>(exactOffset, pointScaleFactor);
}

facebook::react::ScrollEvent makeScrollEvent(const ScrollViewMetrics& metrics, facebook::react::Point contentOffset) {
    facebook::react::ScrollEvent scrollEvent;

    scrollEvent.contentSize = metrics.contentSize;
    scrollEvent.contentOffset = contentOffset;
    scrollEvent.containerSize = metrics.viewportSize;
    scrollEvent.zoomScale = 1;
    scrollEvent.timestamp = static_cast<facebook::react::Float>(
        facebook::react::HighResTimeStamp::now().toDOMHighResTimeStamp() / kMillisecondsPerSecond);
    // A glide scrolls under a held press without ending it, as on Android. The InputDispatcher cancels for a wheel.
    scrollEvent.responderIgnoreScroll = true;

    return scrollEvent;
}

/**
 * Tells the shadow tree, and through it JavaScript and layout, where the platform scrolled to.
 *
 * The transforming form of `updateState` is what is called rather than the replacing one: a commit may land
 * between reading the state and applying this update, and only one of the fields in it is ours to move.
 */
void writeContentOffset(const facebook::react::ScrollViewShadowNode& scrollView, facebook::react::Point contentOffset) {
    const std::shared_ptr<const facebook::react::ConcreteState<facebook::react::ScrollViewState>> state =
        std::dynamic_pointer_cast<const facebook::react::ConcreteState<facebook::react::ScrollViewState>>(
            scrollView.getState());

    if (state == nullptr) {
        return;
    }

    state->updateState(
        [contentOffset](const facebook::react::ScrollViewState& previousData) -> facebook::react::StateData::Shared {
            facebook::react::ScrollViewState data = previousData;

            data.contentOffset = contentOffset;

            return std::make_shared<const facebook::react::ScrollViewState>(data);
        });
}

} // namespace

ScrollController::ScrollController(std::shared_ptr<facebook::react::UIManager> uiManager,
                                   std::shared_ptr<LinuxMountingManager> mountingManager,
                                   facebook::react::SurfaceId surfaceId,
                                   std::function<bool(facebook::react::Tag)> canFieldScroll)
    : uiManager_(std::move(uiManager)), mountingManager_(std::move(mountingManager)), surfaceId_(surfaceId),
      canFieldScroll_(std::move(canFieldScroll)) {}

void ScrollController::dispatch(const std::vector<InputEvent>& events) {
    for (const InputEvent& event : events) {
        if (isScrollEvent(event)) {
            route(event);
        }
    }
}

bool ScrollController::advance(double frameMilliseconds, std::optional<double> elapsedMilliseconds) {
    const double physicsMilliseconds =
        std::clamp(frameMilliseconds, kMinimumFrameMilliseconds, kMaximumFrameMilliseconds);
    bool isScrolling = false;

    hasDispatchedScrollEvent_ = false;

    for (auto entry = targets_.begin(); entry != targets_.end();) {
        ScrollTarget& target = entry->second;
        const std::shared_ptr<const facebook::react::ScrollViewShadowNode> scrollView =
            std::dynamic_pointer_cast<const facebook::react::ScrollViewShadowNode>(
                uiManager_->getNewestCloneOfShadowNode(*target.shadowNode));

        if (scrollView == nullptr) {
            entry = targets_.erase(entry);

            continue;
        }

        target.shadowNode = scrollView;
        isScrolling = advanceTarget(target, *scrollView, physicsMilliseconds,
                                    elapsedMilliseconds.value_or(physicsMilliseconds)) ||
                      isScrolling;
        ++entry;
    }

    return isScrolling;
}

bool ScrollController::hasDispatchedScrollEvent() const noexcept { return hasDispatchedScrollEvent_; }

bool ScrollController::isScrollActive() const noexcept {
    for (const auto& entry : targets_) {
        const ScrollTarget& target = entry.second;
        const bool hasPendingCommand =
            target.horizontal.pendingOffset.has_value() || target.horizontal.pendingVelocity.has_value() ||
            target.vertical.pendingOffset.has_value() || target.vertical.pendingVelocity.has_value();

        if (target.isFingerDown || target.isMomentumRunning || target.isSettlingFromRelease || hasPendingCommand) {
            return true;
        }
    }

    return false;
}

bool ScrollController::hasUnreportedScroll() const noexcept {
    return std::ranges::any_of(targets_,
                               [](const auto& entry) { return entry.second.cadence.hasUnreportedMovement(); });
}

void ScrollController::route(const InputEvent& event) {
    if (event.kind == InputEventKind::PointerScrollStop) {
        // The stop carries no position, and a gesture that turned can leave a finger on several ScrollViews, so it
        // releases every target that has one. It is also the gesture boundary the axis lock needs: two fingers leaving
        // is the one unambiguous "the next delta starts over" (#341).
        axisLock_.release();

        for (auto& entry : targets_) {
            entry.second.hasReleased = entry.second.hasReleased || entry.second.isFingerDown;
        }

        return;
    }

    const double amount = axisLock_.filter(event);

    // Drift the axis lock removed must not put a finger on the view that scrolls the other way.
    if (amount == 0.0) {
        return;
    }

    ScrollTarget* target = acquire(event);

    if (target == nullptr) {
        return;
    }

    ScrollTargetAxis& axis = event.scrollAxis == ScrollAxisKind::Horizontal ? target->horizontal : target->vertical;

    if (event.kind == InputEventKind::PointerScrollDiscrete) {
        axis.pendingNotches += amount;

        return;
    }

    axis.pendingDrag += amount;
    target->isFingerDown = true;
}

void ScrollController::dispatchCommands(const std::vector<SceneCommand>& commands) {
    for (const SceneCommand& command : commands) {
        routeCommand(command);
    }
}

void ScrollController::applyMaintainedScrollOffsets(const std::vector<MaintainedScrollOffset>& maintainedOffsets) {
    for (const MaintainedScrollOffset& maintained : maintainedOffsets) {
        const std::shared_ptr<const facebook::react::ScrollViewShadowNode> scrollView =
            scrollViewWithTag(maintained.tag);

        if (scrollView == nullptr) {
            continue;
        }

        ScrollTarget& target = acquireMaintainedNode(scrollView);

        target.horizontal.pendingCorrection += maintained.correction.x;
        target.vertical.pendingCorrection += maintained.correction.y;
    }
}

/**
 * One `scrollTo(x, y, animated)` or `scrollToEnd(animated)`, turned into what the next frame should do.
 *
 * The arguments are read positionally out of the `folly::dynamic` array upstream's `ScrollViewNativeComponent`
 * sends, and anything missing reads as zero or false rather than failing the command: a malformed command from a
 * third-party library should scroll to the origin, not take the frame thread down.
 */
void ScrollController::routeCommand(const SceneCommand& command) {
    const bool isScrollTo = command.name == "scrollTo";

    if (!isScrollTo && command.name != "scrollToEnd") {
        return;
    }

    const std::shared_ptr<const facebook::react::ScrollViewShadowNode> scrollView = scrollViewWithTag(command.tag);

    if (scrollView == nullptr) {
        return;
    }

    ScrollTarget* target = acquireNode(scrollView);

    if (target == nullptr) {
        return;
    }

    // A command states where the content should be, so it takes the gesture's place rather than queueing behind
    // it: a release recorded but not yet advanced, and the settle frame it would arm, would otherwise snap the
    // offset the command just asked for straight off again.
    target->isFingerDown = false;
    target->hasReleased = false;
    target->isSettlingFromRelease = false;

    const ScrollViewMetrics metrics =
        takeMountedMetrics(*scrollView, *mountingManager_, target->horizontal, target->vertical);
    const bool isAnimated = isScrollTo ? readBooleanArgument(command.args, 2) : readBooleanArgument(command.args, 0);
    const ScrollAxisBounds horizontalBounds = axisBounds(metrics, true);
    const ScrollAxisBounds verticalBounds = axisBounds(metrics, false);
    // core#57522: `scrollToEnd` on an inset ScrollView has to land on the adjusted content end rather than on the
    // content's own, which is what `maximumScrollOffset` answers once the inset is part of the bounds.
    const double targetX = isScrollTo ? readNumberArgument(command.args, 0) : maximumScrollOffset(horizontalBounds);
    const double targetY = isScrollTo ? readNumberArgument(command.args, 1) : maximumScrollOffset(verticalBounds);

    // From where the mounts have already put the content on screen, which `advanceTarget` adopts later in this frame.
    const double currentX = target->horizontal.state.offset + target->horizontal.pendingCorrection;
    const double currentY = target->vertical.state.offset + target->vertical.pendingCorrection;

    applyDestination(target->horizontal,
                     scrollToDestination(currentX, targetX, isAnimated, metrics.decelerationRate, horizontalBounds));
    applyDestination(target->vertical,
                     scrollToDestination(currentY, targetY, isAnimated, metrics.decelerationRate, verticalBounds));
}

ScrollController::ScrollTarget& ScrollController::acquireMaintainedNode(
    const std::shared_ptr<const facebook::react::ScrollViewShadowNode>& scrollView) {
    const auto existing = targets_.find(scrollView->getTag());

    if (existing != targets_.end()) {
        return existing->second;
    }

    // Seeded from the state, so a ScrollView that JavaScript mounted at a non-zero `contentOffset` keeps it, and
    // so does one this controller already scrolled before its entry was dropped.
    const facebook::react::Point contentOffset = scrollView->getStateData().contentOffset;
    const ScrollTarget target{
        .shadowNode = scrollView,
        .horizontal = ScrollTargetAxis{.state = ScrollAxisState{.offset = finiteOrZero(contentOffset.x)}},
        .vertical = ScrollTargetAxis{.state = ScrollAxisState{.offset = finiteOrZero(contentOffset.y)}},
        .publishedOffset = contentOffset};

    return targets_.emplace(scrollView->getTag(), target).first->second;
}

ScrollController::ScrollTarget*
ScrollController::acquireNode(const std::shared_ptr<const facebook::react::ScrollViewShadowNode>& scrollView) {
    // The interactive gate, and only the interactive gate. `scrollEnabled={false}` refuses a wheel, a drag and a
    // `scrollTo`; it does not refuse the content moving under a reader, which is why the maintained path acquires
    // through `acquireMaintainedNode` instead of here.
    if (!scrollView->getConcreteProps().scrollEnabled) {
        return nullptr;
    }

    return &acquireMaintainedNode(scrollView);
}

ScrollController::ScrollTarget* ScrollController::acquire(const InputEvent& event) {
    const std::shared_ptr<const facebook::react::ScrollViewShadowNode> scrollView =
        scrollViewUnderPointer(event.surfacePoint, event.scrollAxis);

    return scrollView == nullptr ? nullptr : acquireNode(scrollView);
}

bool ScrollController::advanceTarget(ScrollTarget& target, const facebook::react::ScrollViewShadowNode& scrollView,
                                     double frameMilliseconds, double elapsedMilliseconds) {
    const ScrollViewMetrics metrics =
        takeMountedMetrics(scrollView, *mountingManager_, target.horizontal, target.vertical);
    const ScrollAxisBounds horizontalBounds = axisBounds(metrics, true);
    const ScrollAxisBounds verticalBounds = axisBounds(metrics, false);

    const bool isSettlingFromRelease = target.isSettlingFromRelease;

    target.isSettlingFromRelease = false;

    adoptMaintainedOffset(target.horizontal);
    adoptMaintainedOffset(target.vertical);

    advanceAxis(target.horizontal, target.isFingerDown, isSettlingFromRelease, frameMilliseconds,
                metrics.decelerationRate, horizontalBounds, metrics.snapping);
    advanceAxis(target.vertical, target.isFingerDown, isSettlingFromRelease, frameMilliseconds,
                metrics.decelerationRate, verticalBounds, metrics.snapping);

    // The release is applied after the frame it arrived in has been dragged, so the velocity the last delta left
    // behind is the velocity the fling starts with.
    if (target.hasReleased) {
        target.isFingerDown = false;
        target.hasReleased = false;
        target.isSettlingFromRelease = hasSnapPoints(metrics.snapping);
    }

    target.isMomentumRunning =
        !target.isFingerDown && (isAxisMoving(target.horizontal) || isAxisMoving(target.vertical));

    const facebook::react::Point contentOffset =
        offsetOnDevicePixels(target.horizontal, target.vertical, metrics.pointScaleFactor);
    const bool hasMoved = contentOffset != target.publishedOffset;

    target.publishedOffset = contentOffset;

    // On every frame, not only on one that moved: a view that was unmounted and mounted again starts from the state,
    // which can be older than this offset.
    mountingManager_->setScrollOffset(scrollView.getTag(), contentOffset);

    if (hasMoved) {
        writeContentOffset(scrollView, contentOffset);
    }

    const std::shared_ptr<const facebook::react::ScrollViewEventEmitter> emitter =
        std::dynamic_pointer_cast<const facebook::react::ScrollViewEventEmitter>(scrollView.getEventEmitter());

    const ScrollCadenceEvents cadenceEvents =
        target.cadence.advance(ScrollCadenceFrame{.frameMilliseconds = elapsedMilliseconds,
                                                  .throttleMilliseconds = metrics.scrollEventThrottleMilliseconds,
                                                  .hasMoved = hasMoved,
                                                  .isDragging = target.isFingerDown,
                                                  .isMomentumRunning = target.isMomentumRunning});

    if (emitter != nullptr) {
        const facebook::react::ScrollEvent scrollEvent = makeScrollEvent(metrics, contentOffset);

        if (cadenceEvents.beginDrag) {
            emitter->onScrollBeginDrag(scrollEvent);
        }

        if (cadenceEvents.scroll) {
            emitter->onScroll(scrollEvent);
            hasDispatchedScrollEvent_ = true;
        }

        if (cadenceEvents.endDrag) {
            emitter->onScrollEndDrag(scrollEvent);
        }

        if (cadenceEvents.momentumBegin) {
            emitter->onMomentumScrollBegin(scrollEvent);
        }

        if (cadenceEvents.momentumEnd) {
            emitter->onMomentumScrollEnd(scrollEvent);
        }
    }

    return target.isFingerDown || target.isMomentumRunning || target.isSettlingFromRelease;
}

namespace {

/**
 * The node with this tag anywhere under `node`, or nothing. A command names a tag rather than a point, and so does
 * the scene's topmost overlay.
 */
std::shared_ptr<const facebook::react::ShadowNode>
findNodeWithTag(const std::shared_ptr<const facebook::react::ShadowNode>& node, facebook::react::Tag tag) {
    if (node->getTag() == tag) {
        return node;
    }

    for (const std::shared_ptr<const facebook::react::ShadowNode>& child : node->getChildren()) {
        const std::shared_ptr<const facebook::react::ShadowNode> found = findNodeWithTag(child, tag);

        if (found != nullptr) {
            return found;
        }
    }

    return nullptr;
}

} // namespace

/**
 * The surface's current root, which both lookups below start from: one walks it for a tag and the other hit-tests
 * it for a point.
 */
std::shared_ptr<const facebook::react::ShadowNode> ScrollController::rootShadowNode() const {
    std::shared_ptr<const facebook::react::ShadowNode> rootNode;

    uiManager_->getShadowTreeRegistry().visit(surfaceId_, [&rootNode](const facebook::react::ShadowTree& tree) {
        rootNode = tree.getCurrentRevision().rootShadowNode;
    });

    return rootNode;
}

std::shared_ptr<const facebook::react::ScrollViewShadowNode>
ScrollController::scrollViewWithTag(facebook::react::Tag tag) const {
    const std::shared_ptr<const facebook::react::ShadowNode> rootNode = rootShadowNode();

    return rootNode == nullptr
               ? nullptr
               : std::dynamic_pointer_cast<const facebook::react::ScrollViewShadowNode>(findNodeWithTag(rootNode, tag));
}

std::shared_ptr<const facebook::react::ScrollViewShadowNode>
ScrollController::scrollViewUnderPointer(facebook::react::Point surfacePoint, ScrollAxisKind scrollAxis) const {
    // The scene's tag before the committed root, as `InputDispatcher::syncFocusables` reads them.
    const facebook::react::Tag overlayTag = mountingManager_->topmostOverlayTag(surfaceId_);
    const std::shared_ptr<const facebook::react::ShadowNode> surfaceRoot = rootShadowNode();

    if (surfaceRoot == nullptr) {
        return nullptr;
    }

    const std::shared_ptr<const facebook::react::ShadowNode> overlay =
        overlayTag == 0 ? nullptr : findNodeWithTag(surfaceRoot, overlayTag);

    // A dismissal committed and not yet mounted: the scene still covers the page, so the wheel reaches nothing.
    if (overlayTag != 0 && overlay == nullptr) {
        return nullptr;
    }

    const std::shared_ptr<const facebook::react::ShadowNode> rootNode = overlay == nullptr ? surfaceRoot : overlay;

    // The scene's hit and not the shadow tree's, which places scrolled content where JavaScript last heard it was.
    std::shared_ptr<const facebook::react::ShadowNode> hitNode =
        findNodeWithTag(surfaceRoot, mountingManager_->findNodeAtPoint(surfaceId_, surfacePoint).tag);

    if (hitNode == nullptr) {
        // The view on screen was replaced by a commit that is not mounted yet, so only that tree can say what scrolls.
        // An overlay lays out at its parent's origin but is painted at the surface's, hence the offset.
        const facebook::react::Point rootOrigin =
            dynamic_cast<const facebook::react::LayoutableShadowNode&>(*rootNode).getLayoutMetrics().frame.origin;

        hitNode = uiManager_->findNodeAtPoint(rootNode, surfacePoint + rootOrigin);
    }

    if (hitNode == nullptr) {
        return nullptr;
    }

    // A field whose lines outgrow it is the deepest scrollable under the pointer, so a vertical wheel is its rather
    // than an enclosing ScrollView's — the same rule two nested ScrollViews follow, and the answer to the tug-of-war
    // in react/core#49226. `TextInputController` moves it; see *Inner scrolling* in docs/cpp-toolchain.md.
    const bool isHorizontal = scrollAxis == ScrollAxisKind::Horizontal;

    if (!isHorizontal && canFieldScroll_(hitNode->getTag())) {
        return nullptr;
    }

    return deepestScrollView(*hitNode, *rootNode, isHorizontal);
}

} // namespace react_native_linux
