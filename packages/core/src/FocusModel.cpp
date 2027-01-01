#include "FocusModel.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <react/renderer/components/view/accessibilityPropsConversions.h>

namespace react_native_linux {

namespace {

constexpr char kTabKey[] = "Tab";
constexpr char kEnterKey[] = "Enter";
constexpr char kSpaceKey[] = " ";
constexpr char kTextInputComponentName[] = "TextInput";
constexpr char kLinkRole[] = "link";
constexpr facebook::react::Tag kNoTag = 0;

} // namespace

FocusTransition FocusModel::setFocusableTags(std::vector<facebook::react::Tag> focusableTags,
                                             facebook::react::Tag overlayTag) {
    focusableTags_ = std::move(focusableTags);

    const auto presented = findPresented(overlayTag);

    if (overlayTag != kNoTag && presented == presentedOverlays_.cend()) {
        presentedOverlays_.push_back(
            PresentedOverlay{.overlayTag = overlayTag, .invokerTag = focusedTag_, .wasFocusVisible = isFocusVisible_});

        return focusableTags_.empty() ? transitionTo(kNoTag, false)
                                      : transitionTo(focusableTags_.front(), isFocusVisible_);
    }

    const auto firstDismissed = presented == presentedOverlays_.cend() ? presentedOverlays_.cbegin() : presented + 1;

    if (firstDismissed != presentedOverlays_.cend()) {
        const PresentedOverlay dismissed = *firstDismissed;

        presentedOverlays_.erase(firstDismissed, presentedOverlays_.end());

        if (isFocusable(dismissed.invokerTag)) {
            return transitionTo(dismissed.invokerTag, dismissed.wasFocusVisible);
        }
    }

    if (focusedTag_ == kNoTag || isFocusable(focusedTag_)) {
        return {};
    }

    return transitionTo(kNoTag, false);
}

FocusTransition FocusModel::move(FocusDirection direction) {
    if (focusableTags_.empty()) {
        return {};
    }

    const size_t count = focusableTags_.size();
    const auto current = std::find(focusableTags_.begin(), focusableTags_.end(), focusedTag_);

    if (current == focusableTags_.end()) {
        return transitionTo(direction == FocusDirection::Forward ? focusableTags_.front() : focusableTags_.back(),
                            true);
    }

    const size_t index = static_cast<size_t>(current - focusableTags_.begin());
    const size_t next = direction == FocusDirection::Forward ? (index + 1) % count : (index + count - 1) % count;

    return transitionTo(focusableTags_[next], true);
}

FocusTransition FocusModel::focusTag(facebook::react::Tag tag, FocusOrigin origin) {
    return focusTagWithVisibility(tag, origin == FocusOrigin::Keyboard);
}

FocusTransition FocusModel::focusTagWithVisibility(facebook::react::Tag tag, bool isFocusVisible) {
    if (!isFocusable(tag)) {
        return transitionTo(kNoTag, false);
    }

    return transitionTo(tag, isFocusVisible);
}

void FocusModel::noteInput(FocusOrigin origin) noexcept { lastInput_ = origin; }

bool FocusModel::showsRingOnProgrammaticFocus() const noexcept {
    return isFocusVisible_ || lastInput_ == FocusOrigin::Keyboard;
}

bool FocusModel::isPresented(facebook::react::Tag overlayTag) const {
    return findPresented(overlayTag) != presentedOverlays_.end();
}

std::vector<FocusModel::PresentedOverlay>::const_iterator
FocusModel::findPresented(facebook::react::Tag overlayTag) const {
    return std::find_if(presentedOverlays_.begin(), presentedOverlays_.end(),
                        [overlayTag](const PresentedOverlay& overlay) { return overlay.overlayTag == overlayTag; });
}

facebook::react::Tag FocusModel::focusedTag() const noexcept { return focusedTag_; }

bool FocusModel::isFocusVisible() const noexcept { return isFocusVisible_; }

bool FocusModel::isFocusable(facebook::react::Tag tag) const {
    return std::find(focusableTags_.begin(), focusableTags_.end(), tag) != focusableTags_.end();
}

FocusTransition FocusModel::transitionTo(facebook::react::Tag tag, bool isFocusVisible) {
    if (tag == focusedTag_ && isFocusVisible == isFocusVisible_) {
        return {};
    }

    FocusTransition transition;

    if (tag != focusedTag_) {
        transition.blurredTag = focusedTag_;
        transition.focusedTag = tag;
    }

    transition.hasChanged = true;
    focusedTag_ = tag;
    isFocusVisible_ = isFocusVisible;

    return transition;
}

std::optional<FocusDirection> focusDirectionForKey(const std::string& key, bool isShiftDown) {
    if (key != kTabKey) {
        return std::nullopt;
    }

    return isShiftDown ? FocusDirection::Backward : FocusDirection::Forward;
}

bool isActivationKey(const std::string& role, const std::string& key) {
    if (key != kEnterKey && key != kSpaceKey) {
        return false;
    }

    return role != kLinkRole || key == kEnterKey;
}

std::string effectiveAccessibilityRole(const std::string& accessibilityRole, facebook::react::Role role) {
    if (!accessibilityRole.empty()) {
        return accessibilityRole;
    }

    return role == facebook::react::Role::None ? std::string{} : facebook::react::toString(role);
}

bool isTextInputComponent(const std::string& componentName) { return componentName == kTextInputComponentName; }

std::optional<double> computeScrollIntoViewOffset(double viewportOffset, double viewportExtent, double targetOffset,
                                                  double targetExtent) {
    if (targetOffset < viewportOffset) {
        return targetOffset;
    }

    const double targetEnd = targetOffset + targetExtent;
    const double viewportEnd = viewportOffset + viewportExtent;

    if (targetEnd > viewportEnd) {
        // A target taller or wider than the viewport has no offset that satisfies both edges; the start is the
        // one every browser's `scrollIntoView({block: "nearest"})` picks, because the alternative hides where the
        // target begins reading from.
        return targetExtent > viewportExtent ? targetOffset : targetEnd - viewportExtent;
    }

    return std::nullopt;
}

} // namespace react_native_linux
