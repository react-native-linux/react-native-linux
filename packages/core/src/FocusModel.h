#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <react/renderer/components/view/AccessibilityPrimitives.h>
#include <react/renderer/core/ReactPrimitives.h>

namespace react_native_linux {

/**
 * Where a focus change came from, which is the whole of focus-visible: a keyboard traversal draws the focus ring
 * and a click does not, the way every desktop toolkit and every browser behaves.
 */
enum class FocusOrigin : uint8_t { Keyboard, Pointer };

enum class FocusDirection : uint8_t { Forward, Backward };

/**
 * What one focus change asks its caller to do: blur one node, focus another, and re-mark the scene.
 *
 * A tag of zero means there is nothing to do on that side — nothing held focus before, or nothing holds it now —
 * so a caller that emits one event per non-zero tag emits exactly one `blur` and one `focus` per transition, and
 * nothing at all when focus did not move. That is the double-emit prevention, by construction rather than by a
 * guard at the call site.
 *
 * `hasChanged` is broader than the two tags, because visibility can change without focus moving: a Tab press on
 * the node a click already focused moves nothing and still turns the ring on.
 */
struct FocusTransition {
    facebook::react::Tag blurredTag{0};
    facebook::react::Tag focusedTag{0};
    bool hasChanged{false};
};

/**
 * The one focused node of a surface, and the three rules that move it: traversal, click, and unmount.
 *
 * React Native has no focus concept to inherit. `BaseViewEventEmitter` carries `onFocus` and `onBlur` and nothing
 * else, so every desktop platform invents `focusable`, an order, a ring and activation keys, and then spends
 * years keeping the four consistent — thirteen react-native-macos issues' worth. This class is the part of that
 * which can be wrong arithmetically, kept where the coverage gate can see it, exactly as `TextInputV3State` is
 * for composition.
 *
 * Order is the caller's, and it is Fabric's document order: the focusable tags arrive in the pre-order walk of
 * the committed shadow tree, which is mount order and therefore already `zIndex` order. Traversal wraps at both
 * ends. Nothing here knows what made a node focusable, what it looks like, or which events its caller emits;
 * a tag is the whole vocabulary.
 *
 * Threading contract: the frame thread owns this object, like everything else the input dispatcher holds.
 */
class FocusModel final {
public:
    /**
     * Replaces the focusable set after a commit. A focused node that is no longer in it was unmounted, hidden or
     * disabled, and is blurred; focus does not move to a neighbour, because the nearest-focusable-ancestor rule
     * needs a tree and this class deliberately has none.
     *
     * `overlayTag` is the topmost presented `<Modal>`, or zero (ADR-0005), and the set is already trapped to its
     * subtree. An overlay this has not seen is a present: the focused tag and its ring state are pushed as the
     * overlay's invoker, and focus moves to the first focusable, keeping the ring state, as `<dialog>.showModal()`
     * does. An overlay already on the stack with others above it, or zero with a stack, is a dismissal: the
     * overlays above it are popped, and focus returns to the lowest popped invoker when it is still focusable.
     */
    FocusTransition setFocusableTags(std::vector<facebook::react::Tag> focusableTags,
                                     facebook::react::Tag overlayTag = 0);

    /**
     * Tab and Shift+Tab. With nothing focused, forward starts at the first focusable and backward at the last,
     * which is where a wrap from outside the list lands.
     */
    FocusTransition move(FocusDirection direction);

    /**
     * Click-to-focus, and the blur that a click on anything else produces. A tag that is not focusable — the
     * surface background included, which arrives as zero — clears focus rather than leaving it where it was.
     */
    FocusTransition focusTag(facebook::react::Tag tag, FocusOrigin origin);

    /**
     * Programmatic `focus({ focusVisible })`, for the caller that names the ring state explicitly rather than
     * leaving it to `FocusOrigin`. `focusTag` is `focusTagWithVisibility(tag, origin == FocusOrigin::Keyboard)`;
     * this is the other caller of the same rule, for `focus({ focusVisible: false })` on a control that still
     * wants the ring off, or `focus({ focusVisible: true })` on one that wants it on regardless of how the call
     * was triggered.
     */
    FocusTransition focusTagWithVisibility(facebook::react::Tag tag, bool isFocusVisible);

    /** The device the compositor delivered last, which `showsRingOnProgrammaticFocus` reads. */
    void noteInput(FocusOrigin origin) noexcept;

    /**
     * Whether a `focus()` that names no ring draws one, by the browsers' `:focus-visible` rule: the focused node
     * shows one, or the last input was a key. After a click or a touch, and before any input, it draws none.
     */
    bool showsRingOnProgrammaticFocus() const noexcept;

    /** Whether `overlayTag` is on the stack of presented overlays, so that seeing it again is not a present. */
    bool isPresented(facebook::react::Tag overlayTag) const;

    facebook::react::Tag focusedTag() const noexcept;
    bool isFocusVisible() const noexcept;

private:
    bool isFocusable(facebook::react::Tag tag) const;
    FocusTransition transitionTo(facebook::react::Tag tag, bool isFocusVisible);

    struct PresentedOverlay {
        facebook::react::Tag overlayTag;
        facebook::react::Tag invokerTag;
        bool wasFocusVisible;
    };

    std::vector<PresentedOverlay>::const_iterator findPresented(facebook::react::Tag overlayTag) const;

    std::vector<facebook::react::Tag> focusableTags_;
    std::vector<PresentedOverlay> presentedOverlays_;
    facebook::react::Tag focusedTag_{0};
    bool isFocusVisible_{false};
    FocusOrigin lastInput_{FocusOrigin::Pointer};
};

/**
 * Which way a key moves focus, or nothing when it is not a traversal key. Shift is what reverses Tab, and
 * xkbcommon reports the Shift+Tab keysym as `ISO_Left_Tab`, which `domKeyName` has already turned back into
 * `Tab` by the time this sees it.
 */
std::optional<FocusDirection> focusDirectionForKey(const std::string& key, bool isShiftDown);

/**
 * Whether a key activates a focused control that declares `accessibilityRole`.
 *
 * Enter and Space are what react-native-macos#1622 asked for and what every desktop toolkit does for a button,
 * and the platform turns either into the same synthetic click a press and a release on one target produce, so
 * `Pressability` needs no keyboard path of its own. `role="link"` is the one exception every browser agrees on:
 * Enter activates a link and Space scrolls the page instead, which is web#2681 and web#2560 read as one table
 * rather than two bugs. Every other role, including the empty string `Pressable` leaves when no `role` is given,
 * activates on both — the react-native-macos#1622 behaviour this narrows rather than replaces.
 */
bool isActivationKey(const std::string& role, const std::string& key);

/**
 * The role `isActivationKey` reads, resolved the way #259 leaves it split across two props: the
 * `accessibilityRole` string when a node sets one, otherwise `toString(role)` for a non-default `role` enum —
 * `role="link"` alone reaches here with the string empty and only the enum set, since only the literal
 * `accessibilityRole` raw prop ever populates the string (`AccessibilityProps`' constructor). A node with
 * neither, or with `role="none"`, resolves to the empty string `isActivationKey` already treats as "every key
 * activates".
 */
std::string effectiveAccessibilityRole(const std::string& accessibilityRole, facebook::react::Role role);

/**
 * The minimal new scroll offset that brings `[targetOffset, targetOffset + targetExtent)` fully inside
 * `[viewportOffset, viewportOffset + viewportExtent)`, or nothing if it already is.
 *
 * This is one axis of `Element.scrollIntoView({block: "nearest"})`: a target above or left of the viewport is
 * revealed by scrolling exactly to its start, and one below or right of it by scrolling exactly enough that its
 * end lands on the viewport's far edge — never further, and never when it is already visible, which is what
 * keeps a Tab press from re-centring a list that already shows the next control. A target wider or taller than
 * the viewport reveals its start rather than oscillating between the two rules, because there is no offset that
 * satisfies both.
 */
std::optional<double> computeScrollIntoViewOffset(double viewportOffset, double viewportExtent, double targetOffset,
                                                  double targetExtent);

/**
 * Whether a focused component owns a text cursor, and therefore whether the compositor's text input is enabled
 * while it holds focus. `src/TextInputComponent.h` registers this name, and this is the whole of what it has to
 * satisfy. See *Focus and keyboard* and *TextInput* in docs/cpp-toolchain.md.
 */
bool isTextInputComponent(const std::string& componentName);

} // namespace react_native_linux
