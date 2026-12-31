#pragma once

#include "InputPipeline.h"
#include "LinuxMountingManager.h"
#include "ScrollEventCadence.h"
#include "ScrollPhysics.h"

#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include <react/renderer/components/scrollview/ScrollViewShadowNode.h>
#include <react/renderer/core/ReactPrimitives.h>
#include <react/renderer/graphics/Point.h>
#include <react/renderer/uimanager/UIManager.h>

namespace react_native_linux {

/**
 * One axis of one `<ScrollView>`: the position and velocity the physics owns, plus what arrived for it since the
 * last frame. The position is exact, so steps smaller than a device pixel add up.
 *
 * Deltas and notches are separate because they mean different things. A touchpad delta is displacement that has
 * already happened and moves the content one-to-one; a wheel notch moves the target of the ease, so its distance is
 * still ahead of it.
 */
struct ScrollTargetAxis {
    ScrollAxisState state;
    double pendingDrag{0.0};
    double pendingNotches{0.0};

    /** Set while the wheel moves this axis. It replaces the glide: the velocity is then the ease's own. */
    std::optional<WheelEase> wheelEase;

    /**
     * What a `scrollTo` command left for the next frame: an offset to jump to, a velocity to glide with, or
     * neither. It is pending rather than applied because `advanceTarget` reads the offset it is going to compare
     * against *before* it advances — a jump written straight into the state would already be the previous offset
     * by the time the frame looked, and would emit no `onScroll` for a scroll that did move.
     */
    std::optional<double> pendingOffset;
    std::optional<double> pendingVelocity;

    /**
     * How far mounting transactions moved this axis for `maintainVisibleContentPosition`, waiting to be adopted.
     *
     * It is pending for the same reason `pendingOffset` is: `advanceTarget` reads the offset it compares against
     * before it advances, so an offset written straight into the state would already be the previous one by the
     * time the frame looked, and the commit that earned the adjustment would emit no `onScroll` for it.
     */
    double pendingCorrection{0.0};
};

/**
 * The platform half of `<ScrollView>`: it owns the scroll position, integrates the deceleration curve once per
 * frame, and publishes the result back into Fabric.
 *
 * React Native has no cross-platform scrolling. `ScrollViewShadowNode` lays children out relative to the
 * ScrollView and never moves them; the position lives in `ScrollViewState::contentOffset`, and every platform is
 * expected to drive that number itself and to emit the scroll events from it. That is what this class is, and it
 * is deliberately shaped like `RCTScrollViewComponentView`'s sequence: move, write the state, emit `onScroll`,
 * bracket the drag with `onScrollBeginDrag` and `onScrollEndDrag` and the glide with `onMomentumScrollBegin` and
 * `onMomentumScrollEnd`. Which of those five a frame emits is `ScrollEventCadence`, which is the whole of the
 * cadence contract of issue #45 and is arithmetic, so it lives inside the coverage gate rather than here.
 *
 * The offset the platform holds is authoritative between commits, seeded from the state the first time a
 * ScrollView is scrolled. It goes to the scene directly, in the frame that computed it, and to JavaScript and layout
 * through `ConcreteState::updateState`. That write is queued and applied on the JavaScript thread, so a picture that
 * waited for it would freeze whenever that thread is busy (#1029).
 *
 * Routing is a hit test plus one walk up. The scene answers what is under the pointer, exactly as it does for a
 * click, and the deepest enabled `ScrollViewShadowNode` on the path from the root to that node whose content
 * overflows it on the event's axis is what a wheel over it scrolls (#840). While a `<Modal>` is presented, the walk
 * starts at the topmost one the scene's overlay list names instead of the root (ADR-0005), so a wheel over it never
 * scrolls the page beneath, and a point with no `<ScrollView>` inside it scrolls nothing.
 *
 * Threading contract: every member runs on the platform frame thread. `LinuxMountingManager` takes its own mutex.
 * `getNewestCloneOfShadowNode` and `ShadowNodeFamily::getAncestors` take the shadow tree's shared lock and are
 * documented as callable from any thread; `ConcreteState::updateState` and the event emitters enqueue under their
 * own locks and are flushed by whoever induces the beat.
 */
class ScrollController final {
public:
    /** `canFieldScroll` says whether the `<TextInput>` with this tag has lines outside its box to scroll to. */
    ScrollController(std::shared_ptr<facebook::react::UIManager> uiManager,
                     std::shared_ptr<LinuxMountingManager> mountingManager, facebook::react::SurfaceId surfaceId,
                     std::function<bool(facebook::react::Tag)> canFieldScroll);

    /**
     * Routes one frame's scroll input. Events that are not scroll events are ignored, so the caller may hand over
     * the whole frame.
     */
    void dispatch(const std::vector<InputEvent>& events);

    /**
     * Applies the frame's `dispatchCommand` queue. Commands that are not `scrollTo` or `scrollToEnd`, and
     * commands naming a node that is not a `<ScrollView>`, are ignored, so the caller may hand over the whole
     * queue exactly as it does with input.
     *
     * A command that asks for the offset the content is already at does nothing at all, which is the rule
     * core#34327 landed on: it must not emit `onScroll` and must not open a momentum bracket. See
     * `scrollToDestination`.
     */
    void dispatchCommands(const std::vector<SceneCommand>& commands);

    /**
     * Adopts how far mounting transactions moved maintaining `<ScrollView>`s, so the position this class
     * owns agrees with the scene that transaction already produced.
     *
     * The number is not recomputed here. `RetainedScene::maintainScrollPositions` decided it while the mounting
     * mutex was held, which is the only place both the children as they were and as they are exist at once, and
     * the only place early enough that no frame can be painted from a displaced offset. A ScrollView that has
     * never been scrolled has no entry yet and gets one, because "never scrolled" is not "never moved": a prepend
     * above a list resting at the top moves it exactly as far as one resting anywhere else.
     */
    void applyMaintainedScrollOffsets(const std::vector<MaintainedScrollOffset>& maintainedOffsets);

    /**
     * Integrates one frame and returns whether anything is still moving, which is what lets a headless run know
     * when a fling has settled. `frameMilliseconds` is confined to a plausible range, so a stalled frame slows the
     * scroll down instead of teleporting it. `elapsedMilliseconds` is the time since the last frame where that is
     * longer, after an idle sleep (#711), and only `scrollEventThrottle` counts it.
     */
    bool advance(double frameMilliseconds, std::optional<double> elapsedMilliseconds = std::nullopt);

    /**
     * Whether the last `advance` dispatched an `onScroll`. That is the frame an `Animated.event` value bound to
     * `contentOffset` can have changed in, and therefore the frame the animated graph has to be pushed through
     * before anything is painted. See *Event-driven Animated* in docs/cpp-toolchain.md.
     */
    bool hasDispatchedScrollEvent() const noexcept;

    /**
     * Whether any target is still being dragged or gliding, as of the last `advance`. Peeking this costs no
     * `UIManager` lookup, unlike `advance` itself, which is what makes it usable as the frame clock's
     * fallback-timeout pending-work signal (see *Frame clock* in docs/cpp-toolchain.md) without advancing physics
     * twice for the same frame.
     */
    bool isScrollActive() const noexcept;

    /** Whether a target still owes the `onScroll` its throttle held back, which only a later `advance` dispatches. */
    bool hasUnreportedScroll() const noexcept;

private:
    struct ScrollTarget {
        std::shared_ptr<const facebook::react::ScrollViewShadowNode> shadowNode;
        ScrollTargetAxis horizontal;
        ScrollTargetAxis vertical;
        /** What the state and `onScroll` said last. A new output scale changes it without a movement. */
        facebook::react::Point publishedOffset;
        ScrollEventCadence cadence;
        bool isFingerDown{false};
        bool hasReleased{false};
        bool isMomentumRunning{false};

        /**
         * The one frame after a finger lifts, during which a snapping ScrollView aligns whether or not the
         * release carried any velocity. See `aimAtSnapPoint`.
         */
        bool isSettlingFromRelease{false};
    };

    void route(const InputEvent& event);
    void routeCommand(const SceneCommand& command);
    ScrollTarget* acquire(const InputEvent& event);
    ScrollTarget* acquireNode(const std::shared_ptr<const facebook::react::ScrollViewShadowNode>& scrollView);

    /**
     * The same find-or-seed without the `scrollEnabled` gate, for the one caller that is not an interaction: a
     * mounting transaction that moved the content. Never null, so no caller has to handle a refusal that cannot
     * happen.
     */
    ScrollTarget& acquireMaintainedNode(const std::shared_ptr<const facebook::react::ScrollViewShadowNode>& scrollView);
    std::shared_ptr<const facebook::react::ScrollViewShadowNode> scrollViewWithTag(facebook::react::Tag tag) const;
    std::shared_ptr<const facebook::react::ShadowNode> rootShadowNode() const;
    bool advanceTarget(ScrollTarget& target, const facebook::react::ScrollViewShadowNode& scrollView,
                       double frameMilliseconds, double elapsedMilliseconds);
    std::shared_ptr<const facebook::react::ScrollViewShadowNode>
    scrollViewUnderPointer(facebook::react::Point surfacePoint, ScrollAxisKind scrollAxis) const;

    std::shared_ptr<facebook::react::UIManager> uiManager_;
    std::shared_ptr<LinuxMountingManager> mountingManager_;
    facebook::react::SurfaceId surfaceId_;
    std::function<bool(facebook::react::Tag)> canFieldScroll_;
    std::unordered_map<facebook::react::Tag, ScrollTarget> targets_;
    ScrollAxisLock axisLock_;
    bool hasDispatchedScrollEvent_{false};
};

} // namespace react_native_linux
