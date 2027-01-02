#pragma once

#include "FocusModel.h"
#include "InputPipeline.h"
#include "LinuxMountingManager.h"
#include "ScrollPhysics.h"
#include "TextInputController.h"

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <react/renderer/components/modal/ModalHostViewShadowNode.h>
#include <react/renderer/components/scrollview/ScrollViewShadowNode.h>
#include <react/renderer/components/view/TouchEventEmitter.h>
#include <react/renderer/core/ReactPrimitives.h>
#include <react/renderer/core/ShadowNode.h>
#include <react/renderer/graphics/Point.h>
#include <react/renderer/graphics/RectangleEdges.h>
#include <react/renderer/uimanager/UIManager.h>

namespace react_native_linux {

/** The tag and transform must come from the same scene hit, even when the target is animated. */
struct PointerTarget {
    std::shared_ptr<const facebook::react::ShadowNode> shadowNode;
    PointerTargetTransform transform{};
};

/**
 * The transform `pointerOffsetWithinTarget` inverts for a scene hit, read straight off `SceneHit` rather than a
 * second scene lookup: `hitTestNode`'s own walk is the only place that has the matrix for the node it just
 * matched, under the same lock and the same tree revision the tag itself came from, whether or not that node
 * painted anything at all (issue #299). A free, header-defined function rather than a private method of
 * `InputDispatcher` because `AnimatedHitTestTest.cpp` needs the identical conversion to assert `SceneHit` carries
 * the matrix it should, and that test target does not link `InputDispatcher.cpp` — one function two callers
 * share, rather than a linker dependency the test binary does not otherwise need.
 */
inline PointerTargetTransform transformOfHit(const SceneHit& hit) {
    return PointerTargetTransform{.scaleX = hit.matrix.scaleX,
                                  .skewX = hit.matrix.skewX,
                                  .translateX = hit.matrix.translateX,
                                  .skewY = hit.matrix.skewY,
                                  .scaleY = hit.matrix.scaleY,
                                  .translateY = hit.matrix.translateY,
                                  .frameOrigin = hit.frameOrigin};
}

/**
 * Turns a frame's worth of platform input into Fabric events: hit-test, translate, enqueue — and owns the one
 * focused node the keyboard talks to.
 *
 * Native animation can move a target without a shadow-tree commit (react-native#51621). The scene hit supplies
 * its tag and transform. Event delivery, fallback hit testing and focus share one shadow-tree revision per batch.
 *
 * Focus is read from the same tree, for the same reason: the focusable set is the pre-order walk of the committed
 * shadow tree filtered by props, and that walk is also where the event emitters that `onFocus` and `onBlur` go
 * through live. The retained scene has the tree and the mount order but no emitters, so reading focus off it
 * would need a second lookup to emit anything. The walk is not per frame: the committed root is one object per
 * commit, so an unchanged root pointer means an unchanged focusable set. `FocusModel` owns everything that can be
 * arithmetically wrong about the result; this class only feeds it tags and turns its answers into events, a scene
 * mark and a text-input enable.
 *
 * Key *events* go to the focused node. With nothing focused, a chord (Ctrl, Alt or Meta) a view claims in
 * `keyDownEvents` goes to the last such view in sibling z-order that is displayed, and inside the presented
 * `<Modal>` if there is one; neither
 * react-native-windows nor react-native-macos does this, and it is what an app's window-wide shortcuts need. Any
 * other key reaches no node, because a root with no instance handle cannot be an event target — see the deferral
 * in *Input*. What such a key can still do is scroll: `scrollByKey` is the last thing `dispatchKeyEvent`
 * tries, and with nothing focused it moves the surface's outermost `<ScrollView>`, which is what makes a page of
 * unfocusable text readable without a mouse. That is a platform action rather than a delivered event, so it needs
 * no target with an instance handle.
 *
 * While a `<Modal>` is presented (ADR-0005), a bare Escape is its `onRequestClose` and nothing else, the way
 * Android's dialog consumes back: a focused field inside it keeps focus, and no back press follows. A key pressed
 * while composing never gets that far.
 *
 * A bare Escape nothing consumed — no focused field blurred on it — is the desktop's hardware back (#788):
 * `onHardwareBackPress` is called, and it is what raises `hardwareBackPress` for `BackHandler`. A focused
 * `<TextInput>` keeps its Escape, because the field consumes it before this point. A repeat or a modified Escape
 * is not back: a held key would otherwise unwind a whole navigation stack.
 *
 * A queued composition is dropped if the field that accepted it no longer has focus. The
 * `TextInputFocusSink` is told which field holds the caret and what kind of text it wants, re-evaluated at the
 * end of every frame rather than only when focus moves — a field whose `secureTextEntry` was just toggled is a
 * different content type on the same tag — and is handed to the controller so the caret rectangle reaches the
 * input method. See *IME*, *Focus and keyboard* and *TextInput* in
 * docs/cpp-toolchain.md.
 *
 * A key the focused field consumes stops here: it reaches React as a `keyDown` and then goes no further, so
 * Space types a space instead of activating the field and Enter submits instead of clicking it. Tab is never
 * consumed, which is what keeps it moving focus out. While a composition is active no key is dispatched at all,
 * because text arrives as a commit and a field that also inserted the keys would double every composed
 * character.
 *
 * Threading contract: `dispatch` and `dispatchCommands` run on the platform frame thread, which alone marks the
 * focusable list stale, rebuilds it and reads it; a commit on another thread is only noticed there. Everything it
 * touches is documented as callable from any thread — `ShadowTreeRegistry::visit` and `ShadowTree::getCurrentRevision`
 * take a shared lock, shadow nodes are immutable once committed, `EventQueue::enqueueEvent` takes its own mutex, and
 * the mounting manager's focus mark is written under the same mutex that guards the scene. The scene hit test takes
 * that mutex too, which is the mutex an animation frame's synchronous prop update already writes under, so a press is
 * answered against one frame's scene state rather than against half of two. `onHardwareBackPress` is called on the
 * frame thread too, so it must only hand the event to the JavaScript thread, never run JavaScript itself.
 */
class InputDispatcher final {
public:
    InputDispatcher(
        std::shared_ptr<facebook::react::UIManager> uiManager, std::shared_ptr<LinuxMountingManager> mountingManager,
        facebook::react::SurfaceId surfaceId, std::function<void()> onHardwareBackPress = [] {});

    void dispatch(const std::vector<InputEvent>& events);

    void publishPendingChange() { textInputController_.publishPendingChange(); }

    /**
     * Applies the frame's `dispatchCommand` queue. `focus` is a `<View>` ref's
     * `focus({ preventScroll, focusVisible })` — `preventScroll` true skips the scroll-into-view every other focus
     * change gets, and `focusVisible`, when named explicitly, decides the ring. A bare `focus()` follows
     * `FocusModel::showsRingOnProgrammaticFocus`, and always rings a text field. `blur` clears focus only when its
     * tag owns it. `setTextAndSelection` reaches the text-input controller; unrelated commands are ignored. The
     * focusable set is re-read first so a `focus()` from an effect can target a node committed after input dispatch.
     */
    void dispatchCommands(const std::vector<SceneCommand>& commands);

    /** Whether the `<TextInput>` with this tag takes a vertical wheel itself. */
    bool canFieldScroll(facebook::react::Tag tag) const;

    /** Call once per frame after both command batches, even when both were empty. */
    void finishInputFrame();

    void setTextInputFocusSink(TextInputFocusSink* textInputFocusSink) noexcept;

    /**
     * Advances the focused field's caret blink by one frame. Called from the frame loop rather than from a
     * timer, because there is no timer in the frame path.
     */
    bool advanceCaretBlink(double frameMilliseconds, bool isWindowActive);
    std::optional<double> millisecondsUntilCaretBlink() const;

private:
    struct Contact {
        facebook::react::Touch touch{};
        std::shared_ptr<const facebook::react::TouchEventEmitter> emitter;
        PointerTargetTransform transform;
        bool primary;
        facebook::react::Tag downTag;
        facebook::react::Tag focusTag;
        bool hasMoved{false};
    };

    std::shared_ptr<const facebook::react::ShadowNode> rootShadowNode() const;
    PointerTarget resolveTarget(const InputEvent& event) const;
    facebook::react::Point absoluteOrigin(const facebook::react::ShadowNode& shadowNode) const;

    void dispatchPointerEvent(const InputEvent& event);
    void dispatchContact(InputEvent event, const PointerTarget& downTarget = {});
    void cancelTouches();
    void retargetUnmountedContacts(const std::shared_ptr<const facebook::react::ShadowNode>& root);
    void finishTouch(const InputEvent& event, const Contact& contact, facebook::react::PointerEvent pointer);
    void dispatchKeyEvent(const InputEvent& event);
    /** Where a key goes instead of the focused node: to the claim it found on its press, until its release. */
    facebook::react::SharedEventEmitter unfocusedKeyTarget(const InputEvent& event);
    static void emitKeyEvent(const InputEvent& event, bool isComposing,
                             const facebook::react::SharedEventEmitter& emitter);
    void emitActivation(const InputEvent& event) const;
    void emitFocusEvent(const facebook::react::ShadowNode& shadowNode, bool isFocused) const;
    void emitSwitchChange(const facebook::react::ShadowNode& shadowNode) const;

    /** Follows the newest commit: adopts its changed fields, keeps or blurs the focused node, marks the list stale. */
    void syncFocusables();

    /**
     * Hands over every field that is new or changed since `previous`, focused or not, because an unfocused field
     * still has its password mask to apply. `previous` is the last tree this walked, so a skipped revision loses
     * nothing, and a subtree both trees share is not visited.
     */
    void adoptChangedFields(const facebook::react::ShadowNode& shadowNode, const facebook::react::ShadowNode* previous);

    /**
     * The focused node's clone in `syncedRoot_`, or null when it or an ancestor no longer lets it hold focus. A family
     * never changes parent, so a node focused inside the topmost `<Modal>` is still inside it.
     */
    std::shared_ptr<const facebook::react::ShadowNode> newestFocusedNode() const;

    struct MountedNode {
        /** Null when the family is not in `syncedRoot_`. */
        std::shared_ptr<const facebook::react::ShadowNode> node;
        bool isHidden;
    };

    MountedNode mountedNode(const facebook::react::ShadowNodeFamily& family) const;

    /** A node that lost focus by being hidden, waiting to be shown again, and the ring it had. */
    struct HiddenFocus {
        facebook::react::ShadowNodeFamily::Shared family;
        bool isFocusVisible;
    };

    void rememberHiddenFocus();

    /**
     * Gives a remembered node that is shown again its focus back, unless something else holds it, and forgets it
     * either way, so nothing later undoes where focus went since. The newest wins, as a stack of screens pops.
     */
    void restoreShownFocus();

    /**
     * Rebuilds the focusable list if a commit left it stale. Everything that reads `focusableNodes_`, or asks
     * `focusModel_` to move focus to a tag, calls this first.
     */
    void refreshFocusables();
    void collectFocusables(const facebook::react::ShadowNode& shadowNode, bool isHidden, bool isOutsideOverlay);
    std::shared_ptr<const facebook::react::ShadowNode> scopeRoot() const;
    void applyFocusTransition(const FocusTransition& transition, bool preventScroll = false);
    void updateTextInput();
    void scrollFocusedNodeIntoView() const;
    void markFocus() const;
    std::shared_ptr<const facebook::react::ShadowNode> paragraphOfFocusedLink() const;
    void scrollByKey(const InputEvent& event) const;
    std::shared_ptr<const facebook::react::ScrollViewShadowNode> keyboardScrollTarget() const;
    std::shared_ptr<const facebook::react::ShadowNode> focusableNode(facebook::react::Tag tag) const;
    facebook::react::Tag focusableAncestorTag(const facebook::react::ShadowNode& shadowNode);

    std::shared_ptr<facebook::react::UIManager> uiManager_;
    std::shared_ptr<LinuxMountingManager> mountingManager_;
    facebook::react::SurfaceId surfaceId_;
    PointerRouter router_;
    FocusModel focusModel_;
    std::vector<std::shared_ptr<const facebook::react::ShadowNode>> focusableNodes_;
    bool areFocusablesStale_{false};
    std::shared_ptr<const facebook::react::ShadowNode> focusedNode_;
    std::vector<HiddenFocus> hiddenFocus_;
    std::shared_ptr<const facebook::react::ShadowNode> syncedRoot_;

    /**
     * The topmost presented `<Modal>` in `syncedRoot_`'s tree, which the scene's overlay list names (ADR-0005), or
     * null. While it is set, the focusable set holds only its subtree, Escape is its `onRequestClose`, and a key
     * scrolls only a `<ScrollView>` inside it. Every mounted field still reaches `textInputController_`, so a
     * draft beneath it keeps its buffer.
     */
    std::shared_ptr<const facebook::react::ModalHostViewShadowNode> overlayNode_;
    facebook::react::Tag syncedOverlayTag_{0};

    /**
     * The scene presents an overlay whose dismissal the committed tree already holds and the mount has not applied.
     * Until it has, the focus state is the last settled one, and Escape closes nothing and goes nowhere.
     */
    bool isOverlaySettling_{false};
    TextInputController textInputController_;
    std::function<void()> onHardwareBackPress_;

    /** What had focus when Enter or Space last went down: a held key's repeats activate nothing else (#861). */
    facebook::react::Tag activationKeyDownTag_{0};

    /**
     * The emitter of the last node a pointer event reached, other than the surface root. The root has no instance
     * handle, so an event aimed at it never reaches `PointerEventsProcessor` and moving onto the bare background
     * would end no hover chain (#36, case 3). A pointer event that resolves to the root is therefore delivered to
     * the processor as a pointer leave through this emitter instead, which is the event upstream already treats as
     * "the pointer left every React view" and answers with `pointerOut` and `pointerLeave` for the whole chain.
     */
    std::shared_ptr<const facebook::react::TouchEventEmitter> hoveredEmitter_;

    std::map<int, Contact> contacts_;
    std::map<std::string, facebook::react::SharedEventEmitter> unfocusedKeyTargets_;

    /**
     * The field tag and content purpose the last frame told the compositor's text input, so a trace line is
     * written when either changes and not once per frame. The tag has to travel with the purpose: two fields of
     * the same purpose (two default `Normal` fields, say) are indistinguishable by purpose alone, and comparing
     * purpose only left a focus change between them mistaken for "nothing changed" — the session was never torn
     * down and rebuilt for the new field. `std::nullopt` is "no field holds the caret".
     */
    struct ReportedTextInputField {
        facebook::react::Tag tag;
        TextInputContentPurpose contentPurpose;

        bool operator==(const ReportedTextInputField&) const = default;
    };

    std::optional<ReportedTextInputField> reportedTextInputField_;
    TextInputFocusSink* textInputFocusSink_{nullptr};
};

} // namespace react_native_linux
