#pragma once

#include "AutomationProtocol.h"
#include "DimensionsSource.h"
#include "RetainedScene.h"

#include <cstdint>
#include <deque>
#include <folly/dynamic.h>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <react/renderer/components/FBReactNativeSpec/EventEmitters.h>
#include <react/renderer/core/ReactPrimitives.h>
#include <react/renderer/graphics/Point.h>
#include <react/renderer/graphics/Size.h>
#include <react/renderer/mounting/MountingTransaction.h>
#include <react/renderer/mounting/ShadowView.h>
#include <react/renderer/uimanager/IMountingManager.h>

namespace react_native_linux {

/**
 * One frame's worth of scene state: what to paint, and the region of the surface that stopped being correct since
 * the last frame was taken.
 */
struct SceneFrame {
    SceneSnapshot scene;
    SceneDamage damage;
};

/**
 * One `dispatchCommand` call, as the frame consumer receives it: which node it names, which command it is, and
 * the arguments React passed.
 *
 * Commands are queued rather than executed where they arrive because they arrive on the JavaScript thread and
 * every one of them acts on a node the frame thread owns. Queueing them under the same mutex the mutations take
 * is what makes them ordered against mounting rather than racing it: a command queued after a transaction is
 * drained after that transaction was applied, which is upstream's `dispatchCommand` timing bug read as a
 * contract. See *Commit termination and mounting atomicity* in docs/cpp-toolchain.md.
 */
struct SceneCommand {
    facebook::react::Tag tag{};
    std::string name;
    folly::dynamic args;
};

/**
 * The line logged for a prop the synchronous fast path dropped, and the whole of what a user has to go on.
 *
 * It names the prop, the set the Linux native driver can animate — read from `kAnimatableProps`, so the message
 * and the code cannot disagree — and the way out. It is a pure function of its arguments so the assertion on the
 * exact text is a unit test rather than a log-capture rig. See *Native-driver allowlist* in docs/cpp-toolchain.md.
 */
std::string rejectedAnimatedPropMessage(std::string_view propName, AnimatedPropRejection rejection);

/**
 * What the log says when a mounting transaction carried a `NaN` or an infinity into the scene. It names the node
 * and the prop, because issue #8318's whole complaint is that the failure surfaces thousands of frames from the
 * cause with nothing in it to identify either.
 */
std::string rejectedNonFinitePropMessage(facebook::react::Tag tag, std::string_view propName);

/**
 * What the mounting layer saw that the scene could not explain.
 *
 * A mutation that updates, removes or deletes a tag the scene does not hold, and a command aimed at one, are the
 * Linux face of upstream's "Unable to find viewState for tag N". The policy is loud but not fatal: count every
 * one, keep the first with enough context to name the commit that produced it, log that first one, and apply the
 * transaction anyway. The frame thread never throws and never aborts, because a dropped frame is worse than a
 * wrong one and a crash is worse than both.
 *
 * A synchronous animated prop the fast path does not apply is counted the same way and for the same reason: the
 * driver's allowlist is wider than what this renderer can paint without a commit, and a prop dropped in silence
 * is an animation that runs at the wrong values with nothing to point at. See *Sync props fast path* and
 * *Native-driver allowlist* in docs/cpp-toolchain.md.
 *
 * So is a created component whose props do not derive from `ViewProps` (#150). The scene paints every other
 * component from its `ViewProps`, which is how a third-party component that only lays out mounts as a `View`
 * with no Linux code; this one would otherwise be a blank box with no line saying why.
 */
struct MountDiagnostics {
    uint64_t unknownTagOperations{0};
    std::string firstUnknownOperation;
    facebook::react::Tag firstUnknownTag{0};
    facebook::react::MountingTransaction::Number firstUnknownTransactionNumber{0};
    uint64_t rejectedAnimatedProps{0};
    std::string firstRejectedAnimatedProp;
    uint64_t rejectedNonFiniteProps{0};
    std::string firstRejectedNonFiniteProp;
    facebook::react::Tag firstRejectedNonFiniteTag{0};
    uint64_t componentsWithoutViewProps{0};
    std::string firstComponentWithoutViewProps;
};

/**
 * Applies Fabric mounting transactions to the retained scene.
 *
 * `SerializedSchedulerDelegate` drives it.
 *
 * Threading contract: executeMount runs on the thread that committed: the JS thread, inside the rendering update the
 * `RuntimeScheduler` drains at the end of an event loop tick, or the frame thread. `SerializedSchedulerDelegate`
 * orders the two. takeFrame runs on the platform frame thread, once per frame, and snapshotScene and dumpScene on
 * the thread that owns the process run loop. Copying the scene under sceneMutex_ keeps the frame thread from
 * reading a half-applied transaction.
 *
 * takeFrame exists because the pair has to be atomic: a transaction landing between a snapshot and a damage take
 * would leave the frame thread with damage it cannot satisfy from the scene it holds, and the region would be
 * repainted from stale state and never repainted again. Taking both under one lock is the whole guarantee.
 *
 * dispatchCommand also runs on the JS thread and takes the same mutex, which is what orders a command against the
 * transactions around it; the frame thread drains the queue with takeCommands right after takeFrame. See *Commit
 * termination and mounting atomicity* in docs/cpp-toolchain.md.
 *
 * synchronouslyUpdateViewOnUIThread runs on the frame thread, inside the animation tick that precedes takeFrame,
 * while the JS thread may be committing — so the mutex is the only thing keeping the scene consistent, exactly as
 * it is for resize. It is also the one write to the scene that no Fabric commit follows. See *Sync props fast
 * path* in docs/cpp-toolchain.md.
 */
class LinuxMountingManager final : public facebook::react::IMountingManager,
                                   public std::enable_shared_from_this<LinuxMountingManager> {
public:
    void startSurface(facebook::react::SurfaceId surfaceId, facebook::react::Size size);

    /**
     * Publishes pixels to every node drawing `uri` without a Fabric mutation. The image decoder, Dawn waiter
     * or presenting runtime calls this without holding sceneMutex_ because this method acquires it.
     */
    void damageImageSource(const std::string& uri, const std::shared_ptr<const DecodedImageFrames>& decoded);

    /**
     * Where the scene reads decoded pixels from. Set once by the host with the image pipeline's cache, before any
     * surface starts; see `RetainedScene::setDecodedImageProvider`.
     */
    void setDecodedImageProvider(RetainedScene::DecodedImageProvider decodedImages);

    /**
     * Where a `defaultSource`/`loadingIndicatorSource` placeholder's decode gets queued. Set once by the host
     * beside `setDecodedImageProvider`; see `RetainedScene::setPlaceholderImageDecodeRequester`.
     */
    void setPlaceholderImageDecodeRequester(RetainedScene::ImageDecodeRequester requester);

    /**
     * The surface size a presented `<Modal>` must have (ADR-0005). Set once by the host, before any surface starts.
     * An inserted `ModalHostView` whose state holds another size asks for this one at the next event beat; see
     * `resizePresentedModals` for the resize this closes. Without it, nothing is asked.
     */
    void setDimensionsSource(std::shared_ptr<const DimensionsSource> dimensions);

    /** `RetainedScene::hasOverlays`, under the scene lock. */
    bool hasOverlays() const;

    /**
     * `RetainedScene::topmostOverlayTag`, under the scene lock: the `<Modal>` that the hit test, the focus trap and
     * the wheel all answer from (ADR-0005).
     */
    facebook::react::Tag topmostOverlayTag(facebook::react::SurfaceId surfaceId) const;

    /**
     * The `<Modal>`s a taken frame painted for the first time, for `onShow` (ADR-0005), and forgets them. The frame
     * loop calls it only once a frame was submitted, so a frame that failed to draw leaves them for the next one
     * that does. A modal is queued when it is created, so a reorder or reparent never shows it again, and a modal
     * deleted before any frame is submitted is dropped.
     */
    std::vector<std::shared_ptr<const facebook::react::ModalHostViewEventEmitter>> takeShownOverlays();

    /**
     * `RetainedScene::advanceImageAnimations` under the scene mutex, flagging pending damage when a frame
     * changed so the frame clock draws it. Called once per frame from the frame thread.
     */
    bool advanceImageAnimations(double frameMilliseconds);
    bool hasRunningImageAnimation() const;

    /**
     * `RetainedScene::advanceControlAnimations` under the scene mutex, flagging pending damage when a control
     * moved so the frame clock draws it. Called once per frame from the frame thread.
     */
    bool advanceControlAnimations(double frameMilliseconds);

    /**
     * Marks the focused node and whether it draws the focus ring. Called from the frame thread by the input
     * dispatcher, which is the other thing besides a mutation that changes what the next frame paints.
     */
    void setFocus(facebook::react::Tag tag, bool isFocusVisible,
                  std::vector<facebook::react::Tag> focusedTextTags = {});

    /**
     * Publishes a `<TextInput>`'s text, caret, selection and composing run. Called from the frame thread by the text
     * input controller, and the third thing besides a mutation and a focus change that decides what the next
     * frame paints. Flags pending damage only when the state changed: the controller publishes every field on every
     * frame, and an unchanged one must not keep an idle window drawing (#703).
     */
    void setEditorState(facebook::react::Tag tag, const SceneEditorState& editorState);

    /**
     * Moves a `<ScrollView>`'s content in the scene, with no commit, so a scroll reaches the next frame while the
     * JavaScript thread is busy (#1029). Called from the frame thread by the scroll controller.
     *
     * `offset` does not contain the corrections `takeMaintainedScrollOffsets` has not handed over yet. A mount can
     * land after the controller took them and before this call, so what is still queued for `tag` is added here,
     * under the mutex that mount held.
     */
    void setScrollOffset(facebook::react::Tag tag, facebook::react::Point offset);

    /**
     * Hands over the corrections still queued for `tag` with the sizes they were made for, or nothing when no
     * `<ScrollView>` is mounted there. Both come from one lock: a shrinking commit already clamps its correction, so
     * an offset clamped to the new sizes without that correction, or before it, would count the shrink twice.
     */
    std::optional<MountedScroll> takeMountedScroll(facebook::react::Tag tag);

    /** Where a mounted `<ScrollView>` is scrolled to on screen, which `ScrollViewState` can be behind of. */
    std::optional<facebook::react::Point> scrollOffset(facebook::react::Tag tag) const;

    /** The box a mounted node is painted in, in `surfaceId`'s coordinates. */
    std::optional<facebook::react::Rect> frameInRoot(facebook::react::Tag tag,
                                                     facebook::react::SurfaceId surfaceId) const;
    SceneFrame takeFrame();

    /**
     * Hands over every command queued since the last call, in arrival order, and empties the queue. The frame
     * consumer calls it right after `takeFrame`, so a command is delivered against the scene the same frame
     * paints and never against an older one.
     */
    std::vector<SceneCommand> takeCommands();

    /**
     * Hands over how far each mounting transaction moved a maintaining `<ScrollView>` since the last call, and
     * empties the queue.
     *
     * The scene it produced already carries these corrections — that is the point of computing them here rather than
     * on the frame that follows — so this is the frame thread being told what the mount decided, not being asked
     * to decide it. The frame consumer drains it before it advances the scroll physics, so the platform's copy of
     * the offset agrees with the picture already mounted. See *Holding the visible content still* in
     * docs/cpp-toolchain.md.
     */
    std::vector<MaintainedScrollOffset> takeMaintainedScrollOffsets();

    /**
     * What the mounting layer could not explain, for whoever is debugging a commit. Reading it never clears it:
     * the counter is cumulative for the life of the surface.
     */
    MountDiagnostics mountDiagnostics() const;

    /**
     * The node painted under `surfacePoint` in `surfaceId`'s tree, and the origin it was painted at. Called from
     * the frame thread by the input dispatcher, under the same mutex a synchronous animated update takes — so a
     * press is answered against the scene state one frame paints and never against half of two.
     */
    SceneHit findNodeAtPoint(facebook::react::SurfaceId surfaceId, facebook::react::Point surfacePoint) const;
    SceneSnapshot snapshotScene() const;
    std::string dumpScene() const;

    /**
     * Every mounted node, copied out under the scene mutex, for the automation channel's `DumpVisualTree`.
     * Called from the frame thread while the JavaScript thread may be committing, exactly as `snapshotScene` is,
     * so a dump describes one transaction's tree and never half of two. See *The automation channel* in
     * docs/cpp-toolchain.md.
     */
    SceneNodes visualTreeNodes() const;

    /**
     * Every `AccessibilityChange` committed since the last call, in commit order, and empties the queue — the
     * same drain contract `takeCommands` has. Called from the frame thread while the automation channel answers
     * `ListAccessibilityChanges` (#264). See *The accessibility tree as an assertion surface* in
     * docs/cpp-toolchain.md.
     */
    std::vector<AccessibilityChange> takeAccessibilityChanges();

    /**
     * Whether the scene has changed since the last `takeFrame`, for the frame clock's fallback-timeout decision
     * (see *Frame clock* in docs/cpp-toolchain.md): a caller pacing redraw off a withheld `wl_surface.frame` needs
     * to know there is a mounted change to paint before it spends a fallback tick drawing one. A mutation batch,
     * an image decode, a focus change and an editor-state publish all set it; only `takeFrame` clears it, so it
     * stays true across calls that do not consume the frame.
     */
    bool hasPendingDamage() const;

    /** Whether the next frame would repaint anything: a mount that is clipped away raises only the flag above. */
    bool hasSceneDamage() const;

    void executeMount(facebook::react::SurfaceId surfaceId,
                      facebook::react::MountingTransaction&& mountingTransaction) override;
    void dispatchCommand(const facebook::react::ShadowView& shadowView, const std::string& commandName,
                         const folly::dynamic& args) override;

    /**
     * Sends the events the applied transactions queued, `onLoad` and `insetsChange`, then calls `reportMount`, all in
     * mount order. The host calls it after each mount with no lock held, because an event listener or a mount hook
     * runs inside it and may write a view or commit (#969).
     *
     * Threading contract: any thread that mounts. One thread runs the queue at a time, and a call made meanwhile,
     * from another thread, a listener or a hook, returns at once and leaves its events and report to that thread.
     * Reports therefore never overlap, and the last one sees the newest mounted tree (#965). If a listener throws,
     * what is queued behind it waits for the next call.
     *
     * A queued event owns its emitter or image request and refers to neither the scene nor this object. One sent after
     * its surface stopped or the scheduler died reaches no component, because its emitter is disabled or has no
     * dispatcher. A report refers to what its caller captured, and runs only inside a call to this. What is still
     * queued when the host dies is destroyed without running.
     */
    void finishMount(std::function<void()> reportMount);

    /**
     * The non-layout fast path: the props an animation frame changed, applied straight to the retained scene with
     * no Fabric commit and no Yoga relayout behind them. `AnimationBackend` calls it through
     * `UIManager::synchronouslyUpdateViewOnUIThread` for every frame whose mutations touch no layout, which at
     * 120 Hz is the difference between a matrix multiply and a relayout per frame.
     *
     * The props of `kAnimatableProps` are applied; every other key the driver's allowlist permits, and any value
     * that is not finite, is counted in the diagnostics and logged once. An unknown tag is counted like any other
     * missing tag and damages nothing.
     */
    void synchronouslyUpdateViewOnUIThread(facebook::react::Tag tag, const folly::dynamic& props) override;

private:
    bool verifyTagIsKnown(std::string_view operation, facebook::react::Tag tag);
    void reportRejectedAnimatedProp(const RejectedAnimatedProp& rejectedProp);
    void reportRejectedNonFiniteProp(const RejectedNonFiniteProp& rejectedProp);
    void verifyPropsDeriveFromViewProps(const facebook::react::ShadowView& shadowView);
    /**
     * `changedThisTransaction` maps a tag already recorded in this transaction to its position in
     * `accessibilityChanges_`, so a second `Update` on the same tag in one transaction ORs its
     * `stateChanged`/`valueChanged` into the existing record and refreshes `testId`, rather than appending a
     * duplicate `ListAccessibilityChanges` would report as two changes for one commit. Reset to empty at the
     * start of every `executeMount` call.
     */
    void recordAccessibilityChangeIfAny(const facebook::react::ShadowView& next,
                                        std::unordered_map<facebook::react::Tag, std::size_t>& changedThisTransaction);

    mutable std::mutex sceneMutex_;
    RetainedScene scene_;

    struct SafeAreaProvider {
        facebook::react::EventEmitter::Shared emitter;
        std::optional<facebook::react::Rect> lastFrame;
    };

    std::unordered_map<facebook::react::Tag, SafeAreaProvider> safeAreaProviders_;
    std::vector<SceneCommand> commands_;
    std::vector<MaintainedScrollOffset> maintainedScrollOffsets_;
    std::vector<AccessibilityChange> accessibilityChanges_;

    struct PendingShow {
        facebook::react::Tag tag;
        std::shared_ptr<const facebook::react::ModalHostViewEventEmitter> emitter;
    };

    std::vector<PendingShow> unpaintedOverlays_;
    std::vector<PendingShow> paintedOverlays_;
    std::deque<std::function<void()>> mountFollowUps_;
    bool isFinishingMounts_{false};
    MountDiagnostics diagnostics_;
    facebook::react::MountingTransaction::Number lastTransactionNumber_{0};
    bool hasPendingDamage_{false};
    std::shared_ptr<const DimensionsSource> dimensions_;
};

} // namespace react_native_linux
