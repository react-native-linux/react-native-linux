#include "InputDispatcher.h"

#include "SwitchComponent.h"
#include "TextGeometry.h"

#include <algorithm>
#include <cstddef>
#include <folly/dynamic.h>
#include <iostream>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <react/renderer/components/FBReactNativeSpec/EventEmitters.h>
#include <react/renderer/components/FBReactNativeSpec/Props.h>
#include <react/renderer/components/modal/ModalHostViewShadowNode.h>
#include <react/renderer/components/scrollview/ScrollViewShadowNode.h>
#include <react/renderer/components/scrollview/ScrollViewState.h>
#include <react/renderer/components/text/ParagraphShadowNode.h>
#include <react/renderer/components/text/TextProps.h>
#include <react/renderer/components/view/TouchEvent.h>
#include <react/renderer/components/view/TouchEventEmitter.h>
#include <react/renderer/components/view/ViewProps.h>
#include <react/renderer/components/view/accessibilityPropsConversions.h>
#include <react/renderer/core/LayoutMetrics.h>
#include <react/renderer/core/LayoutPrimitives.h>
#include <react/renderer/core/LayoutableShadowNode.h>
#include <react/renderer/core/RawEvent.h>
#include <react/renderer/core/ShadowNodeFamily.h>
#include <react/renderer/graphics/Point.h>
#include <react/renderer/graphics/Rect.h>
#include <react/renderer/graphics/Size.h>
#include <react/renderer/mounting/ShadowTree.h>
#include <react/renderer/mounting/ShadowView.h>

namespace react_native_linux {

namespace {
bool isModifierKey(std::string_view key) { return key == "Shift" || key == "Control" || key == "Alt" || key == "Meta"; }

/** The content purpose as the `[rnl-ime]` trace spells it, which is what an e2e scenario asserts on. */
std::string_view describeContentPurpose(TextInputContentPurpose contentPurpose) {
    switch (contentPurpose) {
    case TextInputContentPurpose::Digits:
        return "digits";
    case TextInputContentPurpose::Number:
        return "number";
    case TextInputContentPurpose::Phone:
        return "phone";
    case TextInputContentPurpose::Url:
        return "url";
    case TextInputContentPurpose::Email:
        return "email";
    case TextInputContentPurpose::Password:
        return "password";
    case TextInputContentPurpose::Normal:
        break;
    }

    return "normal";
}

constexpr char kKeyDownEventType[] = "keyDown";
constexpr char kKeyUpEventType[] = "keyUp";
constexpr char kFocusCommandName[] = "focus";
constexpr char kScrollToCommandName[] = "scrollTo";
constexpr char kPreventScrollArgument[] = "preventScroll";
constexpr char kFocusVisibleArgument[] = "focusVisible";
constexpr char kEnterKey[] = "Enter";
constexpr char kEscapeKey[] = "Escape";
constexpr facebook::react::Tag kNoTag = 0;

/**
 * The options of a `focus` command. A ref's own `dispatchCommand` passes the object itself; the helper
 * `codegenNativeCommands` builds passes the list of its arguments, with the object first.
 */
const folly::dynamic& focusOptions(const folly::dynamic& args) {
    return args.isArray() && !args.empty() ? args[0] : args;
}

/**
 * Whether a `focus` command asked to skip the scroll-into-view every other focus change gets. Missing or
 * malformed arguments read as `false`, the same tolerance `ScrollController::routeCommand` applies to a
 * `scrollTo` command's own arguments: a command arrives from JavaScript, and the frame thread is not where a
 * third-party library's mistake should be fatal.
 */
bool readPreventScroll(const folly::dynamic& args) {
    if (!args.isObject()) {
        return false;
    }

    const folly::dynamic* preventScroll = args.get_ptr(kPreventScrollArgument);

    return preventScroll != nullptr && preventScroll->isBool() && preventScroll->asBool();
}

/**
 * The `focusVisible` a `focus` command named, or nothing when it is missing or malformed; `dispatchCommands` then
 * decides.
 */
std::optional<bool> readFocusVisible(const folly::dynamic& args) {
    if (!args.isObject()) {
        return std::nullopt;
    }

    const folly::dynamic* focusVisible = args.get_ptr(kFocusVisibleArgument);

    if (focusVisible == nullptr || !focusVisible->isBool()) {
        return std::nullopt;
    }

    return focusVisible->asBool();
}

/**
 * The payload shape both react-native-macos and react-native-windows already agree on, plus `code`, which only
 * Windows carries and which a Wayland client gets for free from the evdev keycode. `repeat` is false for a
 * physical press and true for a `keyDown` this platform synthesized from `wl_keyboard.repeat_info`. `isComposing`
 * is true for a key the input method is still composing, which is how a handler tells a real Enter from the Enter
 * that commits an IME candidate (react-native-windows#5821); see *Focus and keyboard* in docs/cpp-toolchain.md.
 */
folly::dynamic makeKeyPayload(const InputEvent& event, bool isComposing) {
    folly::dynamic payload = folly::dynamic::object("key", event.key)("code", event.code);

    payload["ctrlKey"] = event.modifiers.control;
    payload["shiftKey"] = event.modifiers.shift;
    payload["altKey"] = event.modifiers.alt;
    payload["metaKey"] = event.modifiers.meta;
    payload["repeat"] = event.repeat;
    payload["isComposing"] = isComposing;

    return payload;
}

/** Where a `keyDownEvents` claim stops the platform's own answer to a key: nowhere, before the focused field's
 * editor, or after it. */
enum class KeyClaim : uint8_t { None, AfterEditor, BeforeEditor };

bool claimsKey(const facebook::react::HandledKeyEvent& claim, const InputEvent& event) {
    return claim.code == event.code && claim.altKey == event.modifiers.alt &&
           claim.ctrlKey == event.modifiers.control && claim.metaKey == event.modifiers.meta &&
           claim.shiftKey == event.modifiers.shift;
}

bool claimsKey(const facebook::react::ShadowNode& node, const InputEvent& event) {
    const auto viewProps = std::dynamic_pointer_cast<const facebook::react::ViewProps>(node.getProps());

    return viewProps != nullptr && std::ranges::any_of(viewProps->keyDownEvents,
                                                       [&event](const auto& claim) { return claimsKey(claim, event); });
}

/** Linux's own rule, not react-native-windows' routing: the focused node's claim comes before a field's editor, an
 * ancestor's after it. */
KeyClaim keyClaim(const facebook::react::ShadowNode& focused, const facebook::react::ShadowNode& root,
                  const InputEvent& event) {
    if (claimsKey(focused, event)) {
        return KeyClaim::BeforeEditor;
    }
    const auto ancestors = focused.getFamily().getAncestors(root);

    return std::ranges::any_of(ancestors,
                               [&event](const auto& ancestor) { return claimsKey(ancestor.first.get(), event); })
               ? KeyClaim::AfterEditor
               : KeyClaim::None;
}

bool isKeyEvent(const InputEvent& event) {
    return event.kind == InputEventKind::KeyPress || event.kind == InputEventKind::KeyRelease;
}

/** A bare, unrepeated Escape press: what hardware back is, and what closes a `<Modal>` (ADR-0005). */
bool isBareEscapePress(const InputEvent& event) {
    const InputModifiers& modifiers = event.modifiers;

    return event.kind == InputEventKind::KeyPress && event.key == kEscapeKey && !event.repeat && !modifiers.control &&
           !modifiers.shift && !modifiers.alt && !modifiers.meta;
}

bool isImeEvent(const InputEvent& event) {
    return event.kind == InputEventKind::ImePreedit || event.kind == InputEventKind::ImeCommit ||
           event.kind == InputEventKind::ImeDeleteSurrounding;
}

/**
 * Whether Yoga took a node off screen. Its descendants keep their own `display`, so they answer `Flex` here even
 * though Yoga zeroed their layout along with it: the caller carries the answer down the subtree.
 */
bool isDisplayNone(const facebook::react::ShadowNode& shadowNode) {
    const facebook::react::LayoutableShadowNode* layoutable =
        dynamic_cast<const facebook::react::LayoutableShadowNode*>(&shadowNode);

    return layoutable != nullptr && layoutable->getLayoutMetrics().displayType == facebook::react::DisplayType::None;
}

/** The claim a chord with nothing focused goes to: the last in sibling z-order, and of two nested ones the inner. */
std::shared_ptr<const facebook::react::ShadowNode> topmostClaimant(const facebook::react::ShadowNode& shadowNode,
                                                                   const InputEvent& event) {
    auto children = shadowNode.getChildren();

    std::ranges::stable_sort(children, {}, [](const auto& child) { return child->getOrderIndex(); });

    for (const auto& child : std::views::reverse(children)) {
        if (isDisplayNone(*child)) {
            continue;
        }
        if (auto claimant = topmostClaimant(*child, event); claimant != nullptr) {
            return claimant;
        }
        if (claimsKey(*child, event)) {
            return child;
        }
    }

    return nullptr;
}

/** The props of a `<Text>` inside another one, or null: the outer one is a `<Paragraph>`, which has `ViewProps`. */
std::shared_ptr<const facebook::react::TextProps> nestedTextProps(const facebook::react::ShadowNode& shadowNode) {
    return std::dynamic_pointer_cast<const facebook::react::TextProps>(shadowNode.getProps());
}

/**
 * Whether a node can hold focus.
 *
 * The `cxx` platform has no `focusable` prop — Android and tvOS add one on their own `HostPlatformViewProps` and
 * the shared `BaseViewProps` has none — so the signal is `accessible`, which is the prop `Pressable` already sets
 * on every control it renders and the one an out-of-tree platform can read without forking a vendored header.
 * `accessibilityState.disabled` removes it again, which is react-native-macos#1655. A nested `<Text>` has no such prop
 * and is focusable when it is pressable, which `Text.js` says only while it is not disabled (#266). A `display: none`
 * subtree is `isDisplayNone`'s, because the rule is about ancestors and this function sees one node.
 */
bool isFocusableNode(const facebook::react::ShadowNode& shadowNode) {
    // A `<Switch>` is focusable because it is a control, not because the app remembered to say so: `Switch.js`
    // sets `accessibilityRole` and never `accessible`, so the prop this function otherwise reads is false on
    // every switch React Native itself renders. `disabled` takes it back out, which is the same rule
    // `accessibilityState.disabled` applies to everything else here.
    const std::shared_ptr<const facebook::react::SwitchProps> switchProps =
        std::dynamic_pointer_cast<const facebook::react::SwitchProps>(shadowNode.getProps());

    if (switchProps != nullptr) {
        return !switchProps->disabled;
    }

    if (const auto textProps = nestedTextProps(shadowNode); textProps != nullptr) {
        return textProps->textAttributes.isPressable.value_or(false);
    }

    const std::shared_ptr<const facebook::react::ViewProps> viewProps =
        std::dynamic_pointer_cast<const facebook::react::ViewProps>(shadowNode.getProps());

    if (viewProps == nullptr || !viewProps->accessible) {
        return false;
    }

    return !viewProps->accessibilityState.has_value() || !viewProps->accessibilityState.value().disabled;
}

/** The committed offset is behind the scene's while JavaScript is busy, and is all there is before the mount. */
facebook::react::Point scrollOffsetOnScreen(const LinuxMountingManager& mountingManager,
                                            const facebook::react::ScrollViewShadowNode& scrollView) {
    return mountingManager.scrollOffset(scrollView.getTag()).value_or(scrollView.getStateData().contentOffset);
}

/**
 * The committed shadow node a scene tag names. Node identity is the Fabric tag on both sides, so this is the whole
 * translation from "what was painted here" to "what can receive an event"; a tag the scene holds and this tree
 * does not is a node from another surface or from a revision this thread has not seen, and the caller falls back
 * to the shadow-tree hit test for it.
 */
std::shared_ptr<const facebook::react::ShadowNode>
shadowNodeWithTag(const std::shared_ptr<const facebook::react::ShadowNode>& shadowNode, facebook::react::Tag tag) {
    if (shadowNode->getTag() == tag) {
        return shadowNode;
    }

    for (const std::shared_ptr<const facebook::react::ShadowNode>& child : shadowNode->getChildren()) {
        const std::shared_ptr<const facebook::react::ShadowNode> found = shadowNodeWithTag(child, tag);

        if (found != nullptr) {
            return found;
        }
    }

    return nullptr;
}

/** The nested `<Text>` drawn at the point: it is never mounted, so the scene hit stops at its paragraph (#984). */
std::shared_ptr<const facebook::react::ShadowNode>
nestedTextAtPoint(const std::shared_ptr<const facebook::react::ShadowNode>& painted,
                  [[maybe_unused]] const SceneHit& hit, [[maybe_unused]] const PointerTargetTransform& transform,
                  [[maybe_unused]] facebook::react::Point surfacePoint) {
#ifdef RNL_ENABLE_TEXT_GEOMETRY
    const auto isNested = [&](const facebook::react::AttributedString::Fragment& fragment) {
        return !fragment.isAttachment() && fragment.parentShadowView.tag != hit.tag;
    };

    if (hit.text.has_value() && std::ranges::any_of(hit.text->attributedString->getFragments(), isNested)) {
        const facebook::react::Point point = hit.frameOrigin + pointerOffsetWithinTarget(transform, surfacePoint);
        const auto nested = shadowNodeWithTag(painted, textTagAtPoint(hit.text.value(), point));

        if (nested != nullptr) {
            return nested;
        }
    }
#endif

    return painted;
}

/**
 * The role a focused node declares, resolved through `effectiveAccessibilityRole` so `role="link"` and
 * `accessibilityRole="link"` reach `isActivationKey` the same way (#320) — `AccessibilityProps`' constructor
 * only ever populates the `accessibilityRole` string from the literal `accessibilityRole` raw prop (#259), so
 * `role` alone would otherwise reach here as the empty string `isActivationKey` treats as a button. Only
 * `ViewProps` and a nested `<Text>` carry either prop, so any other node activates on both keys too.
 */
std::string accessibilityRoleOf(const facebook::react::ShadowNode& shadowNode) {
    if (const auto textProps = nestedTextProps(shadowNode); textProps != nullptr) {
        const facebook::react::TextAttributes& attributes = textProps->textAttributes;

        return effectiveAccessibilityRole(
            attributes.accessibilityRole.has_value() ? toString(attributes.accessibilityRole.value()) : std::string{},
            attributes.role.value_or(facebook::react::Role::None));
    }

    const std::shared_ptr<const facebook::react::ViewProps> viewProps =
        std::dynamic_pointer_cast<const facebook::react::ViewProps>(shadowNode.getProps());

    return viewProps == nullptr ? std::string{}
                                : effectiveAccessibilityRole(viewProps->accessibilityRole, viewProps->role);
}

std::vector<facebook::react::Tag> tagsOfSubtree(const facebook::react::ShadowNode& shadowNode) {
    std::vector<facebook::react::Tag> tags{shadowNode.getTag()};

    for (const std::shared_ptr<const facebook::react::ShadowNode>& child : shadowNode.getChildren()) {
        const std::vector<facebook::react::Tag> childTags = tagsOfSubtree(*child);

        tags.insert(tags.end(), childTags.begin(), childTags.end());
    }

    return tags;
}

/** The box around a link's lines, given its paragraph's frame, or that frame when the link has no lines to show. */
facebook::react::Rect linkFrame([[maybe_unused]] const facebook::react::ShadowNode& paragraph,
                                [[maybe_unused]] const facebook::react::ShadowNode& link,
                                const facebook::react::LayoutMetrics& paragraphMetrics) {
#ifdef RNL_ENABLE_TEXT_GEOMETRY
    const auto& state = dynamic_cast<const facebook::react::ParagraphShadowNode&>(paragraph).getStateData();
    const std::vector<facebook::react::Rect> lines = textLineRects(
        {.attributedString = std::make_shared<const facebook::react::AttributedString>(state.attributedString),
         .paragraphAttributes = state.paragraphAttributes,
         .frame = insetBy(paragraphMetrics.frame, paragraphMetrics.contentInsets)},
        tagsOfSubtree(link));

    if (!lines.empty()) {
        facebook::react::Rect frame = lines.front();

        for (const facebook::react::Rect& line : lines) {
            frame.unionInPlace(line);
        }

        return frame;
    }
#endif

    return paragraphMetrics.frame;
}

/**
 * The nearest ancestor of `shadowNode`, deepest first, whose child `predicate` accepts — the shape both
 * `InputDispatcher::focusableAncestorTag` and the scroll-into-view geometry below need, since a click's target
 * and a focused node's `<ScrollView>` are both "the nearest ancestor with some property" read off the same
 * `getAncestors` path, just with a different predicate over it.
 *
 * `getAncestors` hands the path back as (parent, child index) pairs ordered from the root down, so walking it
 * backwards visits the node closest to `shadowNode` first.
 */
template <typename Predicate>
std::shared_ptr<const facebook::react::ShadowNode>
deepestAncestorMatching(const facebook::react::ShadowNode& shadowNode, const facebook::react::ShadowNode& rootNode,
                        Predicate&& predicate) {
    const facebook::react::ShadowNodeFamily::AncestorList ancestors = shadowNode.getFamily().getAncestors(rootNode);

    for (size_t depth = ancestors.size(); depth > 0; --depth) {
        const facebook::react::ShadowNode& parent = ancestors[depth - 1].first.get();
        const std::shared_ptr<const facebook::react::ShadowNode>& child =
            parent.getChildren()[static_cast<size_t>(ancestors[depth - 1].second)];

        if (predicate(child)) {
            return child;
        }
    }

    return nullptr;
}

/**
 * The first `<ScrollView>` in a pre-order walk of `shadowNode`'s subtree, which is the outermost one on the
 * leftmost path — what a key scrolls when nothing at all is focused.
 */
std::shared_ptr<const facebook::react::ScrollViewShadowNode>
firstScrollView(const facebook::react::ShadowNode& shadowNode) {
    for (const std::shared_ptr<const facebook::react::ShadowNode>& child : shadowNode.getChildren()) {
        const std::shared_ptr<const facebook::react::ScrollViewShadowNode> scrollView =
            std::dynamic_pointer_cast<const facebook::react::ScrollViewShadowNode>(child);

        if (scrollView != nullptr) {
            return scrollView;
        }

        const std::shared_ptr<const facebook::react::ScrollViewShadowNode> nested = firstScrollView(*child);

        if (nested != nullptr) {
            return nested;
        }
    }

    return nullptr;
}

PointerTargetTransform identityTransformAt(facebook::react::Point origin) {
    return PointerTargetTransform{.translateX = origin.x, .translateY = origin.y};
}

constexpr int kTouchButton = 0;

void emitPointerDispatch(const facebook::react::TouchEventEmitter& emitter, const PointerDispatch& dispatch) {
    switch (dispatch.type) {
    case PointerDispatchType::Move:
        emitter.onPointerMove(dispatch.event);
        break;
    case PointerDispatchType::Down:
        emitter.onPointerDown(dispatch.event);
        break;
    case PointerDispatchType::Up:
        emitter.onPointerUp(dispatch.event);
        break;
    case PointerDispatchType::Leave:
        emitter.onPointerLeave(dispatch.event);
        break;
    case PointerDispatchType::Click:
        emitter.onClick(dispatch.event);
        break;
    }
}

} // namespace

InputDispatcher::InputDispatcher(std::shared_ptr<facebook::react::UIManager> uiManager,
                                 std::shared_ptr<LinuxMountingManager> mountingManager,
                                 facebook::react::SurfaceId surfaceId, std::function<void()> onHardwareBackPress)
    : uiManager_(std::move(uiManager)), mountingManager_(std::move(mountingManager)), surfaceId_(surfaceId),
      textInputController_(uiManager_, mountingManager_, surfaceId),
      onHardwareBackPress_(std::move(onHardwareBackPress)) {}

void InputDispatcher::dispatch(const std::vector<InputEvent>& events) {
    // Before the events rather than with them: a commit that unmounted the focused node has to blur it even on a
    // frame the compositor sent nothing at all, and the frame loop calls this every frame for that reason.
    syncFocusables();

    for (const InputEvent& event : events) {
        // A release, a motion or a wheel says nothing new about what the user is holding. Nor does a modifier press:
        // the Super or Alt of a window switch arrives alone from someone who is using the mouse.
        if (event.kind == InputEventKind::KeyPress && !isModifierKey(event.key)) {
            focusModel_.noteInput(FocusOrigin::Keyboard);
        } else if (event.kind == InputEventKind::PointerButtonPress || event.kind == InputEventKind::TouchDown) {
            focusModel_.noteInput(FocusOrigin::Pointer);
        }

        if (isKeyEvent(event)) {
            dispatchKeyEvent(event);

            continue;
        }

        if (isImeEvent(event)) {
            if (event.imeFieldTag == kNoTag || event.imeFieldTag == focusModel_.focusedTag()) {
                deliverImeEvent(event, textInputController_);
            }

            continue;
        }

        // A scroll ends a press the wheel moved out from under — see *A scroll cancels the press it started
        // under* — and, over a multiline `<TextInput>`, is the field's own rather than the ScrollController's;
        // see *Inner scrolling* in docs/cpp-toolchain.md.
        if (isScrollEvent(event)) {
            router_.cancelPressForScroll(event);
            if (event.scrollAmount != 0.0) {
                dispatchContact({.kind = InputEventKind::TouchCancel,
                                 .surfacePoint = event.surfacePoint,
                                 .eventTime = event.eventTime});
            }
            textInputController_.handleScroll(event);

            continue;
        }

        if (event.kind == InputEventKind::TouchCancel) {
            cancelTouches();
        } else if (isTouchEvent(event)) {
            dispatchContact(event, event.kind == InputEventKind::TouchDown ? resolveTarget(event) : PointerTarget{});
        } else {
            dispatchPointerEvent(event);
        }
    }

    textInputController_.reconcileFields();
}

void InputDispatcher::dispatchCommands(const std::vector<SceneCommand>& commands) {
    if (std::ranges::none_of(commands, [](const SceneCommand& command) {
            return command.name == kFocusCommandName || command.name == "blur" || command.name == "setTextAndSelection";
        })) {
        return;
    }

    syncFocusables();

    for (const SceneCommand& command : commands) {
        if (command.name == "blur") {
            std::erase_if(hiddenFocus_,
                          [&command](const HiddenFocus& hidden) { return hidden.family->getTag() == command.tag; });

            if (focusModel_.focusedTag() == command.tag) {
                applyFocusTransition(focusModel_.focusTag(0, FocusOrigin::Keyboard), true);
            }

            continue;
        }

        if (command.name != kFocusCommandName) {
            textInputController_.dispatchCommand(command);
            continue;
        }

        refreshFocusables();

        // A hidden view refuses focus, so a `focus()` from its own `onBlur` must not take it from the screen over it.
        const auto target = syncedRoot_ == nullptr ? nullptr : shadowNodeWithTag(syncedRoot_, command.tag);
        if (target != nullptr && mountedNode(target->getFamily()).isHidden) {
            continue;
        }

        const folly::dynamic& options = focusOptions(command.args);

        // A text field shows its ring however it was focused, as browsers match `:focus-visible` on one.
        const bool isRingVisible = readFocusVisible(options).value_or(
            (target != nullptr && isTextInputComponent(target->getComponentName())) ||
            focusModel_.showsRingOnProgrammaticFocus());

        applyFocusTransition(focusModel_.focusTagWithVisibility(command.tag, isRingVisible),
                             readPreventScroll(options));
    }
}

void InputDispatcher::finishInputFrame() {
    // focusField clears pending state, so report the field before publishing its surrounding text and caret.
    updateTextInput();
    textInputController_.publishFields();

    if (textInputFocusSink_ != nullptr) {
        textInputFocusSink_->flushTextInput();
    }
}

void InputDispatcher::setTextInputFocusSink(TextInputFocusSink* textInputFocusSink) noexcept {
    textInputFocusSink_ = textInputFocusSink;
    textInputController_.setTextInputFocusSink(textInputFocusSink);

    // Forget what was last reported: a field could have been focused (and cached into reportedTextInputField_)
    // while no sink was installed, and swapping in a sink now must still replay that field's focusField() rather
    // than finding the cached value unchanged and staying silent — the next updateTextInput() has to be told
    // there is nothing to compare against.
    reportedTextInputField_.reset();
}

bool InputDispatcher::canFieldScroll(facebook::react::Tag tag) const { return textInputController_.canScroll(tag); }

bool InputDispatcher::advanceCaretBlink(double frameMilliseconds, bool isWindowActive) {
    return textInputController_.advanceCaretBlink(frameMilliseconds, isWindowActive);
}

std::optional<double> InputDispatcher::millisecondsUntilCaretBlink() const {
    return textInputController_.millisecondsUntilCaretBlink();
}

std::shared_ptr<const facebook::react::ShadowNode> InputDispatcher::rootShadowNode() const {
    std::shared_ptr<const facebook::react::ShadowNode> root;

    uiManager_->getShadowTreeRegistry().visit(surfaceId_, [&root](const facebook::react::ShadowTree& shadowTree) {
        root = shadowTree.getCurrentRevision().rootShadowNode;
    });

    return root;
}

PointerTarget InputDispatcher::resolveTarget(const InputEvent& event) const {
    if (isOverlaySettling_ &&
        (event.kind == InputEventKind::TouchDown || event.kind == InputEventKind::PointerButtonPress)) {
        return {};
    }
    const auto root = isOverlaySettling_ ? rootShadowNode() : syncedRoot_;
    if (root == nullptr) {
        return {};
    }

    if (event.kind != InputEventKind::PointerLeave) {
        const SceneHit paintedHit = mountingManager_->findNodeAtPoint(surfaceId_, event.surfacePoint);
        const std::shared_ptr<const facebook::react::ShadowNode> painted = shadowNodeWithTag(root, paintedHit.tag);

        if (painted != nullptr) {
            const PointerTargetTransform transform = transformOfHit(paintedHit);

            return PointerTarget{.shadowNode = nestedTextAtPoint(painted, paintedHit, transform, event.surfacePoint),
                                 .transform = transform};
        }

        const std::shared_ptr<const facebook::react::ShadowNode> hit =
            facebook::react::LayoutableShadowNode::findNodeAtPoint(root, event.surfacePoint);

        if (hit != nullptr) {
            return PointerTarget{.shadowNode = hit, .transform = identityTransformAt(absoluteOrigin(*hit))};
        }
    }

    return PointerTarget{.shadowNode = root, .transform = identityTransformAt(absoluteOrigin(*root))};
}

facebook::react::Point InputDispatcher::absoluteOrigin(const facebook::react::ShadowNode& shadowNode) const {
    return uiManager_->getRelativeLayoutMetrics(shadowNode, nullptr, {.includeTransform = true}).frame.origin;
}

void InputDispatcher::dispatchPointerEvent(const InputEvent& event) {
    const PointerTarget target = resolveTarget(event);

    if (target.shadowNode == nullptr) {
        return;
    }

    // A press is what moves focus, not a release: that is when a desktop control takes it, and it is what makes a
    // click on the empty background blur the focused node — react-native-macos#999.
    if (event.kind == InputEventKind::PointerButtonPress) {
        applyFocusTransition(focusModel_.focusTag(focusableAncestorTag(*target.shadowNode), FocusOrigin::Pointer));
    }

    // After the focus transition, so a press that focuses a field also places its caret, and a drag that started
    // inside it keeps extending the selection wherever the pointer goes.
    textInputController_.handlePointer(event);

    // The router advances its press/button state for every button event regardless of whether today's target can
    // receive it — issue #247. The node a press started on can unmount before its release arrives, and the
    // release is then resolved against whatever is under the pointer now, which is never that node again: a
    // `route` call gated on the *new* target's emitter would skip updating `pressedTag_`/`pressedButtons_` for a
    // frame whose new target happens to carry no `TouchEventEmitter`, and the state a real button-up already
    // cleared on every other target would be left set for the gesture after it. `route` itself already forgets a
    // press whose release lands on a different tag — this only makes sure it is always asked to.
    const std::vector<PointerDispatch> dispatches = router_.route(
        event, target.shadowNode->getTag(), pointerOffsetWithinTarget(target.transform, event.surfacePoint));

    const std::shared_ptr<const facebook::react::TouchEventEmitter> emitter =
        std::dynamic_pointer_cast<const facebook::react::TouchEventEmitter>(target.shadowNode->getEventEmitter());
    const bool isSurfaceRoot = target.shadowNode->getTag() == surfaceId_;

    if (isSurfaceRoot && hoveredEmitter_ != nullptr) {
        hoveredEmitter_->onPointerLeave(dispatches.front().event);
    }

    hoveredEmitter_ = isSurfaceRoot ? nullptr : emitter;
    if (emitter != nullptr) {
        for (const PointerDispatch& pointerDispatch : dispatches) {
            emitPointerDispatch(*emitter, pointerDispatch);

            if (pointerDispatch.type == PointerDispatchType::Click) {
                emitSwitchChange(*target.shadowNode);
            }
        }
    }

    // After the pointer events, as Android's ReactRootView sends them: a gesture the pointer move activates has
    // claimed the responder before the touch move that would otherwise keep a Pressable pressed (#168).
    InputEvent mouse = event;
    if (event.kind == InputEventKind::PointerButtonPress && event.button == kTouchButton) {
        mouse.kind = InputEventKind::TouchDown;
    } else if (event.kind == InputEventKind::PointerMotion) {
        mouse.kind = InputEventKind::TouchMove;
    } else if (event.kind == InputEventKind::PointerButtonRelease && event.button == kTouchButton) {
        mouse.kind = InputEventKind::TouchUp;
    } else if (event.kind == InputEventKind::PointerLeave) {
        mouse.kind = InputEventKind::TouchCancel;
    } else {
        return;
    }
    dispatchContact(mouse, target);
}

void InputDispatcher::cancelTouches() {
    for (auto current = contacts_.begin(); current != contacts_.end();) {
        const int id = current++->first;
        if (id != 0) {
            dispatchContact({.kind = InputEventKind::TouchCancel, .touchId = id});
        }
    }
}

void InputDispatcher::retargetUnmountedContacts(const std::shared_ptr<const facebook::react::ShadowNode>& root) {
    if (root == nullptr || syncedRoot_ == nullptr) {
        return;
    }
    for (auto& [id, contact] : contacts_) {
        if (shadowNodeWithTag(root, contact.touch.target) != nullptr) {
            continue;
        }
        const auto previous = shadowNodeWithTag(syncedRoot_, contact.touch.target);
        if (previous == nullptr) {
            continue;
        }
        const auto ancestors = previous->getFamily().getAncestors(*syncedRoot_);
        for (size_t depth = ancestors.size(); depth > 1; --depth) {
            const auto live = shadowNodeWithTag(root, ancestors[depth - 1].first.get().getTag());
            if (live == nullptr) {
                continue;
            }
            auto emitter = std::dynamic_pointer_cast<const facebook::react::TouchEventEmitter>(live->getEventEmitter());
            if (emitter != nullptr) {
                contact.emitter = std::move(emitter);
                contact.touch.target = live->getTag();
                contact.transform = identityTransformAt(absoluteOrigin(*live));
                contact.touch.offsetPoint = pointerOffsetWithinTarget(contact.transform, contact.touch.pagePoint);
                break;
            }
        }
    }
}

void InputDispatcher::dispatchContact(InputEvent event, const PointerTarget& downTarget) {
    const bool mouse = event.touchId == 0;
    const bool down = event.kind == InputEventKind::TouchDown;
    const bool move = event.kind == InputEventKind::TouchMove;
    const bool cancel = event.kind == InputEventKind::TouchCancel;
    if (down) {
        if (!mouse && contacts_.contains(event.touchId)) {
            dispatchContact({.kind = InputEventKind::TouchCancel, .touchId = event.touchId});
        }
        if (downTarget.shadowNode == nullptr) {
            return;
        }
        auto emitter = std::dynamic_pointer_cast<const facebook::react::TouchEventEmitter>(
            downTarget.shadowNode->getEventEmitter());
        if (emitter == nullptr) {
            return;
        }
        const bool primary = mouse || contacts_.size() == contacts_.count(0);
        contacts_[event.touchId] =
            Contact{.touch = {.identifier = event.touchId, .target = downTarget.shadowNode->getTag()},
                    .emitter = emitter,
                    .transform = downTarget.transform,
                    .primary = primary,
                    .downTag = downTarget.shadowNode->getTag(),
                    .focusTag = mouse ? kNoTag : focusableAncestorTag(*downTarget.shadowNode)};
    }

    const auto found = contacts_.find(event.touchId);
    if (found == contacts_.end()) {
        return;
    }
    auto& [touch, emitter, transform, primary, downTag, focusTag, hasMoved] = found->second;
    hasMoved = hasMoved || move;
    if (!mouse && !down && !move) {
        event.surfacePoint = touch.pagePoint;
    } else {
        touch.pagePoint = touch.screenPoint = event.surfacePoint;
        touch.offsetPoint = pointerOffsetWithinTarget(transform, event.surfacePoint);
    }
    touch.timeStamp = event.eventTime.value_or(facebook::react::HighResTimeStamp::now());

    if (!mouse) {
        auto pointer = makeTouchPointer(event, touch.offsetPoint, primary);
        if (down) {
            emitter->onPointerDown(pointer);
        } else if (move) {
            emitter->onPointerMove(pointer);
        } else if (cancel) {
            emitter->onPointerCancel(pointer);
        } else {
            finishTouch(event, found->second, pointer);
        }
    }

    facebook::react::Touches active;
    for (const auto& [id, contact] : contacts_) {
        active.insert(contact.touch);
    }
    // A gesture that activated by a timer has no move to take React's responder with, and React negotiates it on no
    // event between that and the release (#946).
    if (event.kind == InputEventKind::TouchUp && !hasMoved) {
        emitter->onTouchMove(makeTouchEvent(touch, active, true));
    }
    auto payload = makeTouchEvent(touch, std::move(active), down || move);
    if (down) {
        emitter->onTouchStart(payload);
    } else if (move) {
        emitter->onTouchMove(payload);
    } else {
        if (cancel) {
            emitter->onTouchCancel(payload);
        } else {
            emitter->onTouchEnd(payload);
        }
        contacts_.erase(found);
    }
}

void InputDispatcher::finishTouch(const InputEvent& event, const Contact& contact,
                                  facebook::react::PointerEvent pointer) {
    contact.emitter->onPointerUp(pointer);
    if (!contact.primary || isOverlaySettling_) {
        return;
    }
    const auto released = resolveTarget(event).shadowNode;
    if (released == nullptr) {
        return;
    }

    if (focusableAncestorTag(*released) == contact.focusTag) {
        applyFocusTransition(focusModel_.focusTag(contact.focusTag, FocusOrigin::Pointer));
        if (focusedNode_ != nullptr && isTextInputComponent(focusedNode_->getComponentName())) {
            textInputController_.handlePointer(
                {.kind = InputEventKind::PointerButtonPress, .surfacePoint = event.surfacePoint});
            textInputController_.handlePointer({.kind = InputEventKind::PointerButtonRelease});
        }
    }
    if (released->getTag() == contact.downTag) {
        pointer.detail = 1;
        contact.emitter->onClick(pointer);
        emitSwitchChange(*released);
    }
}

void InputDispatcher::dispatchKeyEvent(const InputEvent& event) {
    const bool isComposing = textInputController_.isComposing();

    if (event.kind == InputEventKind::KeyPress && !event.repeat && isActivationKey({}, event.key)) {
        activationKeyDownTag_ = focusModel_.focusedTag();
    }

    const facebook::react::SharedEventEmitter unfocusedTarget = unfocusedKeyTarget(event);

    // The key reaches React before anything else, so a Tab is visible to the node that had focus rather than
    // swallowed by the platform, and a composing key is visible with `isComposing` set — react-native-windows
    // #5821 needs a handler to tell a real Enter from the one that commits an IME candidate. There is no return
    // channel from JavaScript on this path, so only a `keyDownEvents` claim stops what follows; `preventDefault` is
    // the deferral in docs/cpp-toolchain.md. An edit earlier in this frame reaches React before the next keyDown, so a
    // handler that reads its draft on that key sees the change; a keyUp drives nothing and keeps the frame's order.
    if (event.kind == InputEventKind::KeyPress) {
        textInputController_.publishPendingChange();
    }
    emitKeyEvent(event, isComposing,
                 unfocusedTarget != nullptr ? unfocusedTarget
                 : focusedNode_ != nullptr  ? focusedNode_->getEventEmitter()
                                            : nullptr);

    // A composing key is not editor input: the commit is the text, and letting the key edit the buffer too would
    // insert every character twice. That is the react-native-macos#683 and #2312 ordering rule from *IME* in
    // docs/cpp-toolchain.md, with the key now visible to React and the edit withheld.
    if (isComposing) {
        return;
    }

    // While a dismissal is committed but not yet mounted, the Escape is no one's: the modal is already closing, and
    // going back as well would act on the screen beneath it.
    if (isBareEscapePress(event) && isOverlaySettling_) {
        return;
    }

    // A claim taken with nothing focused stops the platform's own answer too.
    if (unfocusedTarget != nullptr) {
        return;
    }

    // A claim around a `<Modal>` stops at it, as the focus trap does.
    const KeyClaim claim = focusedNode_ == nullptr
                               ? KeyClaim::None
                               : keyClaim(*focusedNode_, overlayNode_ == nullptr ? *syncedRoot_ : *overlayNode_, event);
    if (claim == KeyClaim::BeforeEditor) {
        return;
    }

    if (claim == KeyClaim::None && isBareEscapePress(event) && overlayNode_ != nullptr) {
        overlayNode_->getConcreteEventEmitter().onRequestClose({});

        return;
    }

    const TextInputKeyResult editorResult = textInputController_.handleKey(event);

    if (editorResult == TextInputKeyResult::ConsumedAndBlurred) {
        applyFocusTransition(focusModel_.focusTag(kNoTag, FocusOrigin::Keyboard));

        return;
    }

    if (editorResult == TextInputKeyResult::Consumed) {
        return;
    }

    if (event.kind != InputEventKind::KeyPress || claim == KeyClaim::AfterEditor) {
        return;
    }

    const std::optional<FocusDirection> direction = focusDirectionForKey(event.key, event.modifiers.shift);

    if (direction.has_value()) {
        refreshFocusables();
        applyFocusTransition(focusModel_.move(direction.value()));

        return;
    }

    if (focusedNode_ != nullptr && isActivationKey(accessibilityRoleOf(*focusedNode_), event.key)) {
        // As in browsers, a held Enter clicks its control again and a held Space does not.
        if (!event.repeat || (event.key == kEnterKey && focusModel_.focusedTag() == activationKeyDownTag_)) {
            emitActivation(event);
        }

        return;
    }

    if (isBareEscapePress(event)) {
        onHardwareBackPress_();

        return;
    }

    scrollByKey(event);
}

facebook::react::SharedEventEmitter InputDispatcher::unfocusedKeyTarget(const InputEvent& event) {
    if (event.kind == InputEventKind::KeyRelease) {
        const auto pressed = unfocusedKeyTargets_.extract(event.code);

        return pressed.empty() ? nullptr : pressed.mapped();
    }

    // A repeat is the press's: searching again could hand it, and the release, to a view mounted since.
    if (event.repeat) {
        const auto pressed = unfocusedKeyTargets_.find(event.code);

        return pressed == unfocusedKeyTargets_.end() ? nullptr : pressed->second;
    }

    // A press whose release never came, as when the window lost the keyboard, must not claim this key's next release.
    unfocusedKeyTargets_.erase(event.code);

    const std::shared_ptr<const facebook::react::ShadowNode> scope =
        overlayNode_ != nullptr ? overlayNode_ : syncedRoot_;
    // A plain key stays the platform's: a wrapper's Tab or Enter claim must not swallow the key that starts focus.
    const bool isChord = event.modifiers.control || event.modifiers.alt || event.modifiers.meta;

    if (!isChord || focusedNode_ != nullptr || scope == nullptr) {
        return nullptr;
    }

    const auto claimant = topmostClaimant(*scope, event);

    if (claimant == nullptr) {
        return nullptr;
    }

    return unfocusedKeyTargets_[event.code] = claimant->getEventEmitter();
}

void InputDispatcher::emitKeyEvent(const InputEvent& event, bool isComposing,
                                   const facebook::react::SharedEventEmitter& emitter) {
    if (emitter == nullptr) {
        return;
    }

    emitter->dispatchEvent(event.kind == InputEventKind::KeyPress ? kKeyDownEventType : kKeyUpEventType,
                           makeKeyPayload(event, isComposing), facebook::react::RawEvent::Category::Discrete);
}

void InputDispatcher::emitActivation(const InputEvent& event) const {
    const std::shared_ptr<const facebook::react::TouchEventEmitter> emitter =
        std::dynamic_pointer_cast<const facebook::react::TouchEventEmitter>(focusedNode_->getEventEmitter());

    if (emitter == nullptr) {
        return;
    }

    const std::shared_ptr<const facebook::react::ShadowNode> paragraph = paragraphOfFocusedLink();

    emitter->dispatchEvent(
        "click", makeActivationPayload(event, absoluteOrigin(paragraph == nullptr ? *focusedNode_ : *paragraph)),
        facebook::react::RawEvent::Category::Discrete);

    // The same click a press produces, and therefore the same toggle: Space and Enter on a focused switch go
    // through one emission rather than through a keyboard path of their own.
    emitSwitchChange(*focusedNode_);
}

/**
 * The `onChange` a `<Switch>` fires when it is clicked or activated, carrying the value it would move to.
 *
 * `!props.value` rather than a value this platform holds: the control is fully controlled, so the press is a
 * request and the picture does not change until React commits the answer. That is what react-native-windows'
 * `SwitchComponentView::toggle` sends and what iOS' `RCTSwitchComponentView` de-dupes against, and it is what
 * makes an `onValueChange` handler that ignores the press leave the thumb where it was.
 *
 * A disabled switch emits nothing. It is not focusable either, so this is the pointer half of one rule.
 */
void InputDispatcher::emitSwitchChange(const facebook::react::ShadowNode& shadowNode) const {
    const std::shared_ptr<const facebook::react::SwitchProps> switchProps =
        std::dynamic_pointer_cast<const facebook::react::SwitchProps>(shadowNode.getProps());

    if (switchProps == nullptr || switchProps->disabled) {
        return;
    }

    const std::shared_ptr<const facebook::react::SwitchEventEmitter> emitter =
        std::dynamic_pointer_cast<const facebook::react::SwitchEventEmitter>(shadowNode.getEventEmitter());

    if (emitter == nullptr) {
        return;
    }

    emitter->onChange(
        facebook::react::SwitchEventEmitter::OnChange{.value = !switchProps->value, .target = shadowNode.getTag()});
}

/** `ViewEventEmitter::onFocus` and `onBlur`, sent through the base class because a link's emitter is no view's. */
void InputDispatcher::emitFocusEvent(const facebook::react::ShadowNode& shadowNode, bool isFocused) const {
    const facebook::react::SharedEventEmitter& emitter = shadowNode.getEventEmitter();

    if (emitter != nullptr) {
        emitter->dispatchEvent(isFocused ? "focus" : "blur");
    }
}

void InputDispatcher::syncFocusables() {
    // The scene's tag before the committed root: a mount follows its commit, so a tag this root does not hold is a
    // dismissal still to be mounted, never a present the root has not seen.
    const facebook::react::Tag overlayTag = mountingManager_->topmostOverlayTag(surfaceId_);
    const std::shared_ptr<const facebook::react::ShadowNode> root = rootShadowNode();

    if (root == syncedRoot_ && overlayTag == syncedOverlayTag_) {
        return;
    }

    const std::shared_ptr<const facebook::react::ModalHostViewShadowNode> overlay =
        root == nullptr || overlayTag == kNoTag
            ? nullptr
            : std::dynamic_pointer_cast<const facebook::react::ModalHostViewShadowNode>(
                  shadowNodeWithTag(root, overlayTag));

    retargetUnmountedContacts(root);

    // The scene still presents an overlay the committed tree no longer holds: its dismissal is committed and not yet
    // mounted. Nothing is re-read until the mount settles it, so a nested dismissal restores one level, not all.
    isOverlaySettling_ = overlayTag != kNoTag && overlay == nullptr;

    if (isOverlaySettling_) {
        return;
    }

    // A press in progress beneath a `<Modal>` that is presenting ends: its touch as a cancel, and its click never,
    // even if the modal is dismissed before the button is released over the node it started on. An overlay
    // uncovered by a dismissal above it is not presenting.
    if (overlay != nullptr && !focusModel_.isPresented(overlayTag)) {
        cancelTouches();
        if (const auto mouse = contacts_.find(0); mouse != contacts_.end()) {
            dispatchContact({.kind = InputEventKind::TouchCancel, .surfacePoint = mouse->second.touch.pagePoint});
        }
        router_.cancelPress();
    }

    // Before the focus transition below, so a commit that dropped the focused field finds the new field set
    // already in place, and so every mounted field has a buffer before anything can be typed into one.
    if (root != nullptr) {
        adoptChangedFields(*root, syncedRoot_.get());
    }

    textInputController_.reconcileFields();

    const bool isSameOverlay = overlayTag == syncedOverlayTag_;

    syncedRoot_ = root;
    syncedOverlayTag_ = overlayTag;
    overlayNode_ = overlay;
    focusableNodes_.clear();
    areFocusablesStale_ = true;

    rememberHiddenFocus();

    const bool hasFocus = focusModel_.focusedTag() != kNoTag;
    std::shared_ptr<const facebook::react::ShadowNode> focused =
        isSameOverlay && hasFocus ? newestFocusedNode() : nullptr;

    // The focused node survived the commit as a new clone. Holding the old one would measure the activation
    // click against a frame that is no longer mounted.
    if (focused != nullptr) {
        focusedNode_ = std::move(focused);
        markFocus();
    } else if (!isSameOverlay || hasFocus) {
        refreshFocusables();
    }

    restoreShownFocus();
}

void InputDispatcher::rememberHiddenFocus() {
    if (focusModel_.focusedTag() != kNoTag && mountedNode(focusedNode_->getFamily()).isHidden) {
        hiddenFocus_.push_back(
            {.family = focusedNode_->getFamilyShared(), .isFocusVisible = focusModel_.isFocusVisible()});
    }
}

void InputDispatcher::restoreShownFocus() {
    for (size_t index = hiddenFocus_.size(); index > 0; index--) {
        const HiddenFocus hidden = hiddenFocus_[index - 1];
        const MountedNode mounted = mountedNode(*hidden.family);

        if (mounted.isHidden) {
            continue;
        }

        hiddenFocus_.erase(hiddenFocus_.begin() + static_cast<std::ptrdiff_t>(index - 1));

        if (mounted.node != nullptr && focusModel_.focusedTag() == kNoTag) {
            refreshFocusables();
            applyFocusTransition(focusModel_.focusTagWithVisibility(hidden.family->getTag(), hidden.isFocusVisible),
                                 true);
        }
    }
}

void InputDispatcher::adoptChangedFields(const facebook::react::ShadowNode& shadowNode,
                                         const facebook::react::ShadowNode* previous) {
    static const std::vector<std::shared_ptr<const facebook::react::ShadowNode>> kNoChildren;
    const auto& previousChildren = previous == nullptr ? kNoChildren : previous->getChildren();
    auto unmatched = previousChildren.begin();

    for (const std::shared_ptr<const facebook::react::ShadowNode>& child : shadowNode.getChildren()) {
        const auto match = std::find_if(unmatched, previousChildren.end(), [&child](const auto& candidate) {
            return candidate->getTag() == child->getTag();
        });
        const facebook::react::ShadowNode* previousChild = nullptr;

        if (match != previousChildren.end()) {
            previousChild = match->get();
            unmatched = match + 1;
        }

        if (previousChild == child.get()) {
            continue;
        }

        if (const auto field = std::dynamic_pointer_cast<const TextInputShadowNode>(child); field != nullptr) {
            textInputController_.adoptField(field);
        }

        adoptChangedFields(*child, previousChild);
    }
}

InputDispatcher::MountedNode InputDispatcher::mountedNode(const facebook::react::ShadowNodeFamily& family) const {
    MountedNode mounted{.node = nullptr, .isHidden = false};

    if (syncedRoot_ == nullptr) {
        return mounted;
    }

    for (const auto& [parent, index] : family.getAncestors(*syncedRoot_)) {
        mounted.node = parent.get().getChildren()[static_cast<size_t>(index)];
        mounted.isHidden = mounted.isHidden || isDisplayNone(*mounted.node);
    }

    return mounted;
}

std::shared_ptr<const facebook::react::ShadowNode> InputDispatcher::newestFocusedNode() const {
    const MountedNode mounted = mountedNode(focusedNode_->getFamily());

    return mounted.node != nullptr && !mounted.isHidden && isFocusableNode(*mounted.node) ? mounted.node : nullptr;
}

void InputDispatcher::refreshFocusables() {
    if (!areFocusablesStale_) {
        return;
    }

    areFocusablesStale_ = false;

    if (syncedRoot_ != nullptr) {
        collectFocusables(*syncedRoot_, false, overlayNode_ != nullptr);
    }

    std::vector<facebook::react::Tag> focusableTags;

    focusableTags.reserve(focusableNodes_.size());

    for (const std::shared_ptr<const facebook::react::ShadowNode>& focusable : focusableNodes_) {
        focusableTags.push_back(focusable->getTag());
    }

    const FocusTransition transition = focusModel_.setFocusableTags(std::move(focusableTags), syncedOverlayTag_);

    if (transition.hasChanged) {
        applyFocusTransition(transition);

        return;
    }

    if (focusModel_.focusedTag() != kNoTag) {
        focusedNode_ = focusableNode(focusModel_.focusedTag());
        markFocus();
    }
}

void InputDispatcher::collectFocusables(const facebook::react::ShadowNode& shadowNode, bool isHidden,
                                        bool isOutsideOverlay) {
    for (const std::shared_ptr<const facebook::react::ShadowNode>& child : shadowNode.getChildren()) {
        const bool isChildHidden = isHidden || isDisplayNone(*child);
        const bool isChildOutsideOverlay = isOutsideOverlay && child != overlayNode_;

        if (!isChildHidden && !isChildOutsideOverlay && isFocusableNode(*child)) {
            focusableNodes_.push_back(child);
        }

        // The text inside a field is its value, not links beside it.
        const bool isField = std::dynamic_pointer_cast<const TextInputShadowNode>(child) != nullptr;

        collectFocusables(*child, isChildHidden || isField, isChildOutsideOverlay);
    }
}

/**
 * Where a key's scroll and a focus change's scroll-into-view look for a `<ScrollView>`: the topmost presented
 * `<Modal>`, so neither moves the page beneath it, or the surface root.
 */
std::shared_ptr<const facebook::react::ShadowNode> InputDispatcher::scopeRoot() const {
    return overlayNode_ != nullptr ? overlayNode_ : rootShadowNode();
}

void InputDispatcher::applyFocusTransition(const FocusTransition& transition, bool preventScroll) {
    if (!transition.hasChanged) {
        return;
    }

    if (transition.blurredTag != kNoTag && focusedNode_ != nullptr) {
        textInputController_.publishPendingChange();
        emitFocusEvent(*focusedNode_, false);
    }

    if (transition.focusedTag != kNoTag || transition.blurredTag != kNoTag) {
        focusedNode_ = focusableNode(transition.focusedTag);
    }

    if (transition.focusedTag != kNoTag && focusedNode_ != nullptr) {
        emitFocusEvent(*focusedNode_, true);
    }

    markFocus();
    textInputController_.setFocusedNode(focusedNode_);
    updateTextInput();

    if (transition.focusedTag != kNoTag && !preventScroll) {
        scrollFocusedNodeIntoView();
    }
}

/** The paragraph a focused link is part of, or null when the focused node is no nested `<Text>`. */
std::shared_ptr<const facebook::react::ShadowNode> InputDispatcher::paragraphOfFocusedLink() const {
    if (focusedNode_ == nullptr || syncedRoot_ == nullptr || nestedTextProps(*focusedNode_) == nullptr) {
        return nullptr;
    }

    return deepestAncestorMatching(
        *focusedNode_, *syncedRoot_, [](const std::shared_ptr<const facebook::react::ShadowNode>& child) {
            return std::dynamic_pointer_cast<const facebook::react::ParagraphShadowNode>(child) != nullptr;
        });
}

/** Marks the focused node in the scene, where a link is not a node: its paragraph is marked, with the link's parts. */
void InputDispatcher::markFocus() const {
    const std::shared_ptr<const facebook::react::ShadowNode> paragraph = paragraphOfFocusedLink();

    if (paragraph == nullptr) {
        mountingManager_->setFocus(focusModel_.focusedTag(), focusModel_.isFocusVisible());

        return;
    }

    mountingManager_->setFocus(paragraph->getTag(), focusModel_.isFocusVisible(), tagsOfSubtree(*focusedNode_));
}

/**
 * Reveals the focused node inside its innermost `<ScrollView>`, if it is inside one and is not already visible.
 *
 * `computeScrollIntoViewOffset` is the whole of the arithmetic and is a pure function `FocusModel` carries so the
 * coverage gate can see every branch of it; this is the geometry it needs, read fresh rather than cached because
 * a commit may have resized either the target or the viewport since the last one. The command this dispatches is
 * the ordinary `scrollTo` `ScrollController::routeCommand` already applies — issue #248 does not touch scroll
 * physics, it only ever asks for the offset that already exists to move to.
 */
void InputDispatcher::scrollFocusedNodeIntoView() const {
    if (focusedNode_ == nullptr) {
        return;
    }

    const std::shared_ptr<const facebook::react::ShadowNode> root = scopeRoot();

    if (root == nullptr) {
        return;
    }

    const std::shared_ptr<const facebook::react::ShadowNode> scrollViewAncestor = deepestAncestorMatching(
        *focusedNode_, *root, [](const std::shared_ptr<const facebook::react::ShadowNode>& child) {
            return std::dynamic_pointer_cast<const facebook::react::ScrollViewShadowNode>(child) != nullptr;
        });

    if (scrollViewAncestor == nullptr) {
        return;
    }

    const std::shared_ptr<const facebook::react::ScrollViewShadowNode> scrollView =
        std::static_pointer_cast<const facebook::react::ScrollViewShadowNode>(scrollViewAncestor);

    const facebook::react::Size viewportSize = scrollView->getLayoutMetrics().frame.size;
    const facebook::react::Point contentOffset = scrollOffsetOnScreen(*mountingManager_, *scrollView);
    const std::shared_ptr<const facebook::react::ShadowNode> paragraph = paragraphOfFocusedLink();
    const facebook::react::LayoutMetrics targetMetrics = uiManager_->getRelativeLayoutMetrics(
        paragraph == nullptr ? *focusedNode_ : *paragraph, scrollView.get(), {.includeTransform = false});
    const facebook::react::Rect targetFrame =
        paragraph == nullptr ? targetMetrics.frame : linkFrame(*paragraph, *focusedNode_, targetMetrics);

    const std::optional<double> nextX =
        computeScrollIntoViewOffset(contentOffset.x, viewportSize.width, targetFrame.origin.x, targetFrame.size.width);
    const std::optional<double> nextY = computeScrollIntoViewOffset(contentOffset.y, viewportSize.height,
                                                                    targetFrame.origin.y, targetFrame.size.height);

    if (!nextX.has_value() && !nextY.has_value()) {
        return;
    }

    const folly::dynamic scrollToArguments =
        folly::dynamic::array(nextX.value_or(contentOffset.x), nextY.value_or(contentOffset.y), false);

    mountingManager_->dispatchCommand(facebook::react::ShadowView(*scrollView), kScrollToCommandName,
                                      scrollToArguments);
}

/**
 * The app half of the text-input session, re-evaluated rather than latched.
 *
 * The compositor is told which field holds the caret and what kind of text it wants; `TextInputSession` is what
 * turns that, together with the seat's keyboard focus, into an `enable` or a `disable`. A focusable node that is
 * not a field blurs the session rather than leaving it enabled over an ordinary control, and a field whose
 * content type changed under the caret is a new field as far as the protocol is concerned, because there is no
 * request that changes a content type in place.
 *
 * The trace line is written on change and only on change: it is what the `text-input-session` e2e scenario reads,
 * and a per-frame line would drown the trace it is read from.
 */
void InputDispatcher::updateTextInput() {
    const std::optional<TextInputContentPurpose> contentPurpose = textInputController_.focusedContentPurpose();
    const std::optional<ReportedTextInputField> currentField =
        contentPurpose.has_value() && focusedNode_ != nullptr
            ? std::optional{ReportedTextInputField{.tag = focusedNode_->getTag(),
                                                   .contentPurpose = contentPurpose.value()}}
            : std::nullopt;

    if (currentField == reportedTextInputField_) {
        return;
    }

    reportedTextInputField_ = currentField;

    if (currentField.has_value()) {
        std::cout << "[rnl-ime] field focused purpose=" << describeContentPurpose(currentField->contentPurpose)
                  << std::endl;
    } else {
        std::cout << "[rnl-ime] field blurred" << std::endl;
    }

    if (textInputFocusSink_ == nullptr) {
        return;
    }

    if (currentField.has_value()) {
        textInputFocusSink_->focusField(currentField->tag, currentField->contentPurpose);

        return;
    }

    textInputFocusSink_->blurField();
}

std::shared_ptr<const facebook::react::ShadowNode> InputDispatcher::focusableNode(facebook::react::Tag tag) const {
    for (const std::shared_ptr<const facebook::react::ShadowNode>& focusable : focusableNodes_) {
        if (focusable->getTag() == tag) {
            return focusable;
        }
    }

    return nullptr;
}

/**
 * The focusable node a click lands on: the deepest focusable on the path from the root down to the hit node,
 * which is the hit node itself when it is focusable and its nearest focusable ancestor otherwise — so clicking
 * the label inside a `<Pressable>` focuses the `<Pressable>`.
 *
 * `deepestAncestorMatching` is the walk, shared with the scroll-into-view geometry's own nearest-`<ScrollView>`
 * search; this call's predicate is "is a focusable tag".
 */
facebook::react::Tag InputDispatcher::focusableAncestorTag(const facebook::react::ShadowNode& shadowNode) {
    refreshFocusables();

    const std::shared_ptr<const facebook::react::ShadowNode> ancestor = deepestAncestorMatching(
        shadowNode, *syncedRoot_, [this](const std::shared_ptr<const facebook::react::ShadowNode>& child) {
            return focusableNode(child->getTag()) != nullptr;
        });

    return ancestor == nullptr ? kNoTag : ancestor->getTag();
}

/**
 * The `<ScrollView>` a scroll key moves: the nearest one enclosing the focused node, or — with nothing focused —
 * the surface's outermost one, so a page of text that contains no focusable node at all still scrolls.
 */
std::shared_ptr<const facebook::react::ScrollViewShadowNode> InputDispatcher::keyboardScrollTarget() const {
    const std::shared_ptr<const facebook::react::ShadowNode> root = scopeRoot();

    if (root == nullptr) {
        return nullptr;
    }

    if (focusedNode_ == nullptr) {
        return firstScrollView(*root);
    }

    return std::dynamic_pointer_cast<const facebook::react::ScrollViewShadowNode>(deepestAncestorMatching(
        *focusedNode_, *root, [](const std::shared_ptr<const facebook::react::ShadowNode>& child) {
            return std::dynamic_pointer_cast<const facebook::react::ScrollViewShadowNode>(child) != nullptr;
        }));
}

/**
 * Issue #441's arbitration, and the last thing a key press can mean.
 *
 * **A scroll key scrolls only what nothing else claimed.** Everything above this in `dispatchKeyEvent` has
 * already had its say, in this order: a composition in progress, then the focused `<TextInput>`'s editor, then
 * Tab traversal, then the activation of the focused node. Scrolling is the fallback, which is why Space types a
 * space in a field and activates a `<Pressable>` before it ever pages a list, and why Home goes to the start of
 * a line rather than to the top of the list the field sits in.
 *
 * A focused `<TextInput>` refuses every scroll key here rather than only the ones its editor consumes. The
 * editor answers `Ignored` for Page Up and Page Down, and for the vertical arrows of a single-line field, and a
 * field that swallowed Home but let Page Down scroll the list out from under its own caret would be a worse
 * contract than either half alone.
 *
 * The movement itself is not performed here: this enqueues the ordinary `scrollTo` that
 * `ScrollController::routeCommand` already clamps, brackets and emits `onScroll` for, exactly as
 * `scrollFocusedNodeIntoView` does, so a keyboard scroll reaches `VirtualizedList` as the same event cadence a
 * wheel does. `scrollEnabled={false}` is refused there rather than tested here, for the same reason.
 *
 * The offset read is the last frame's, so two scroll keys inside a single frame aim at one destination rather than
 * two. Keys arrive one per frame from the compositor.
 */
void InputDispatcher::scrollByKey(const InputEvent& event) const {
    if (focusedNode_ != nullptr && isTextInputComponent(focusedNode_->getComponentName())) {
        return;
    }

    const bool isControlAltOrMetaDown = event.modifiers.control || event.modifiers.alt || event.modifiers.meta;
    const std::optional<KeyboardScrollIntent> intent =
        keyboardScrollIntent(event.key, event.modifiers.shift, isControlAltOrMetaDown);

    if (!intent.has_value()) {
        return;
    }

    const std::shared_ptr<const facebook::react::ScrollViewShadowNode> scrollView = keyboardScrollTarget();

    if (scrollView == nullptr) {
        return;
    }

    const facebook::react::Size viewportSize = scrollView->getLayoutMetrics().frame.size;
    const facebook::react::Size contentSize = scrollView->getStateData().getContentSize();
    const facebook::react::EdgeInsets contentInset = scrollView->getConcreteProps().contentInset;
    const facebook::react::Point contentOffset = scrollOffsetOnScreen(*mountingManager_, *scrollView);

    const ScrollAxisBounds bounds = intent->isHorizontal ? ScrollAxisBounds{.contentLength = contentSize.width,
                                                                            .viewportLength = viewportSize.width,
                                                                            .leadingInset = contentInset.left,
                                                                            .trailingInset = contentInset.right}
                                                         : ScrollAxisBounds{.contentLength = contentSize.height,
                                                                            .viewportLength = viewportSize.height,
                                                                            .leadingInset = contentInset.top,
                                                                            .trailingInset = contentInset.bottom};

    const double destination =
        keyboardScrollDestination(intent.value(), intent->isHorizontal ? contentOffset.x : contentOffset.y, bounds);

    const folly::dynamic scrollToArguments =
        folly::dynamic::array(intent->isHorizontal ? destination : contentOffset.x,
                              intent->isHorizontal ? contentOffset.y : destination, false);

    mountingManager_->dispatchCommand(facebook::react::ShadowView(*scrollView), kScrollToCommandName,
                                      scrollToArguments);
}

} // namespace react_native_linux
