#include "FocusModel.h"

#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <vector>

#include <react/renderer/components/view/AccessibilityPrimitives.h>
#include <react/renderer/core/ReactPrimitives.h>

namespace {

using facebook::react::Role;
using facebook::react::Tag;
using react_native_linux::computeScrollIntoViewOffset;
using react_native_linux::effectiveAccessibilityRole;
using react_native_linux::FocusDirection;
using react_native_linux::focusDirectionForKey;
using react_native_linux::FocusModel;
using react_native_linux::FocusOrigin;
using react_native_linux::FocusTransition;
using react_native_linux::isActivationKey;
using react_native_linux::isTextInputComponent;

constexpr Tag kAlpha = 10;
constexpr Tag kBeta = 11;
constexpr Tag kGamma = 12;
constexpr Tag kUnmounted = 99;
constexpr Tag kNoTag = 0;

FocusModel modelWithThreeFocusables() {
    FocusModel model;

    model.setFocusableTags({kAlpha, kBeta, kGamma});

    return model;
}

void expectTransition(const FocusTransition& transition, Tag blurredTag, Tag focusedTag) {
    EXPECT_EQ(transition.blurredTag, blurredTag);
    EXPECT_EQ(transition.focusedTag, focusedTag);
    EXPECT_TRUE(transition.hasChanged);
}

void expectNoTransition(const FocusTransition& transition) {
    EXPECT_EQ(transition.blurredTag, kNoTag);
    EXPECT_EQ(transition.focusedTag, kNoTag);
    EXPECT_FALSE(transition.hasChanged);
}

TEST(FocusModelTest, TabTraversesInMountOrderAndWrapsAtTheEnd) {
    FocusModel model = modelWithThreeFocusables();

    expectTransition(model.move(FocusDirection::Forward), kNoTag, kAlpha);
    expectTransition(model.move(FocusDirection::Forward), kAlpha, kBeta);
    expectTransition(model.move(FocusDirection::Forward), kBeta, kGamma);
    expectTransition(model.move(FocusDirection::Forward), kGamma, kAlpha);
    EXPECT_EQ(model.focusedTag(), kAlpha);
}

TEST(FocusModelTest, ShiftTabTraversesBackwardsAndWrapsAtTheStart) {
    FocusModel model = modelWithThreeFocusables();

    expectTransition(model.move(FocusDirection::Backward), kNoTag, kGamma);
    expectTransition(model.move(FocusDirection::Backward), kGamma, kBeta);
    expectTransition(model.move(FocusDirection::Backward), kBeta, kAlpha);
    expectTransition(model.move(FocusDirection::Backward), kAlpha, kGamma);
}

TEST(FocusModelTest, TraversalWithoutAnyFocusableChangesNothing) {
    FocusModel model;

    expectNoTransition(model.move(FocusDirection::Forward));
    expectNoTransition(model.move(FocusDirection::Backward));
    EXPECT_EQ(model.focusedTag(), kNoTag);
    EXPECT_FALSE(model.isFocusVisible());
}

TEST(FocusModelTest, TabOnASingleFocusableStaysOnItAndEmitsNothingTwice) {
    FocusModel model;

    model.setFocusableTags({kAlpha});

    expectTransition(model.move(FocusDirection::Forward), kNoTag, kAlpha);
    expectNoTransition(model.move(FocusDirection::Forward));
    EXPECT_EQ(model.focusedTag(), kAlpha);
}

TEST(FocusModelTest, AClickOnAFocusableMovesFocusWithoutShowingTheRing) {
    FocusModel model = modelWithThreeFocusables();

    expectTransition(model.focusTag(kBeta, FocusOrigin::Pointer), kNoTag, kBeta);
    EXPECT_EQ(model.focusedTag(), kBeta);
    EXPECT_FALSE(model.isFocusVisible());
}

TEST(FocusModelTest, AKeyboardFocusShowsTheRingAndAPointerFocusHidesItAgain) {
    FocusModel model = modelWithThreeFocusables();

    model.move(FocusDirection::Forward);

    EXPECT_TRUE(model.isFocusVisible());

    expectNoTransition(model.setFocusableTags({kAlpha, kBeta, kGamma}));

    const FocusTransition clicked = model.focusTag(kAlpha, FocusOrigin::Pointer);

    EXPECT_EQ(clicked.blurredTag, kNoTag);
    EXPECT_EQ(clicked.focusedTag, kNoTag);
    EXPECT_TRUE(clicked.hasChanged);
    EXPECT_EQ(model.focusedTag(), kAlpha);
    EXPECT_FALSE(model.isFocusVisible());
}

TEST(FocusModelTest, AProgrammaticFocusDrawsTheRingAfterAKeyOrWhileTheFocusedNodeShowsOne) {
    FocusModel model = modelWithThreeFocusables();

    EXPECT_FALSE(model.showsRingOnProgrammaticFocus());

    model.noteInput(FocusOrigin::Keyboard);

    EXPECT_TRUE(model.showsRingOnProgrammaticFocus());

    model.noteInput(FocusOrigin::Pointer);

    EXPECT_FALSE(model.showsRingOnProgrammaticFocus());

    model.focusTagWithVisibility(kAlpha, true);

    EXPECT_TRUE(model.showsRingOnProgrammaticFocus());
}

struct FocusVisibilityCase {
    bool requestedVisibility;
};

class FocusTagWithVisibilityTest : public ::testing::TestWithParam<FocusVisibilityCase> {};

TEST_P(FocusTagWithVisibilityTest, TheRequestedVisibilityWinsRegardlessOfOrigin) {
    FocusModel model = modelWithThreeFocusables();

    const FocusTransition transition = model.focusTagWithVisibility(kBeta, GetParam().requestedVisibility);

    expectTransition(transition, kNoTag, kBeta);
    EXPECT_EQ(model.focusedTag(), kBeta);
    EXPECT_EQ(model.isFocusVisible(), GetParam().requestedVisibility);
}

INSTANTIATE_TEST_SUITE_P(FocusCommand, FocusTagWithVisibilityTest,
                         ::testing::Values(FocusVisibilityCase{.requestedVisibility = true},
                                           FocusVisibilityCase{.requestedVisibility = false}));

TEST(FocusModelTest, FocusTagWithVisibilityStillBlursOnATagThatIsNotFocusable) {
    FocusModel model = modelWithThreeFocusables();

    model.focusTag(kBeta, FocusOrigin::Keyboard);

    expectTransition(model.focusTagWithVisibility(kUnmounted, true), kBeta, kNoTag);
    EXPECT_FALSE(model.isFocusVisible());
}

TEST(FocusModelTest, TabAfterAClickOnTheSameNodeOnlyTurnsTheRingOn) {
    FocusModel model;

    model.setFocusableTags({kAlpha});
    model.focusTag(kAlpha, FocusOrigin::Pointer);

    const FocusTransition tabbed = model.move(FocusDirection::Forward);

    EXPECT_EQ(tabbed.blurredTag, kNoTag);
    EXPECT_EQ(tabbed.focusedTag, kNoTag);
    EXPECT_TRUE(tabbed.hasChanged);
    EXPECT_TRUE(model.isFocusVisible());
}

TEST(FocusModelTest, AClickOnAnythingUnfocusableBlursTheFocusedNode) {
    FocusModel model = modelWithThreeFocusables();

    model.move(FocusDirection::Forward);

    expectTransition(model.focusTag(kNoTag, FocusOrigin::Pointer), kAlpha, kNoTag);
    EXPECT_EQ(model.focusedTag(), kNoTag);
    EXPECT_FALSE(model.isFocusVisible());
}

TEST(FocusModelTest, AClickOnTheBackgroundWithNothingFocusedChangesNothing) {
    FocusModel model = modelWithThreeFocusables();

    expectNoTransition(model.focusTag(kNoTag, FocusOrigin::Pointer));
}

TEST(FocusModelTest, AClickOnANodeThatIsNotFocusableBlursRatherThanMoves) {
    FocusModel model = modelWithThreeFocusables();

    model.focusTag(kBeta, FocusOrigin::Keyboard);

    expectTransition(model.focusTag(kUnmounted, FocusOrigin::Pointer), kBeta, kNoTag);
}

TEST(FocusModelTest, UnmountingTheFocusedNodeBlursIt) {
    FocusModel model = modelWithThreeFocusables();

    model.move(FocusDirection::Forward);

    expectTransition(model.setFocusableTags({kBeta, kGamma}), kAlpha, kNoTag);
    EXPECT_EQ(model.focusedTag(), kNoTag);
    EXPECT_FALSE(model.isFocusVisible());
}

TEST(FocusModelTest, ACommitThatKeepsTheFocusedNodeKeepsTheFocus) {
    FocusModel model = modelWithThreeFocusables();

    model.move(FocusDirection::Forward);

    expectNoTransition(model.setFocusableTags({kAlpha, kBeta}));
    EXPECT_EQ(model.focusedTag(), kAlpha);
    EXPECT_TRUE(model.isFocusVisible());
}

TEST(FocusModelTest, ACommitWithNothingFocusedChangesNothing) {
    FocusModel model;

    expectNoTransition(model.setFocusableTags({kAlpha}));
}

TEST(FocusModelTest, FocusSurvivesReorderingIntoANewTraversalPosition) {
    FocusModel model = modelWithThreeFocusables();

    model.focusTag(kGamma, FocusOrigin::Keyboard);

    expectNoTransition(model.setFocusableTags({kGamma, kAlpha, kBeta}));
    expectTransition(model.move(FocusDirection::Forward), kGamma, kAlpha);
}

constexpr Tag kOverlay = 40;
constexpr Tag kNestedOverlay = 50;
constexpr Tag kInsideOverlay = 41;
constexpr Tag kInsideNestedOverlay = 51;

/** ADR-0005: a present focuses the overlay's first focusable with the ring the invoker had, as `showModal()`. */
TEST(FocusModelTest, APresentFocusesTheFirstFocusableAndADismissalRestoresTheInvoker) {
    FocusModel model = modelWithThreeFocusables();

    model.focusTag(kBeta, FocusOrigin::Keyboard);

    expectTransition(model.setFocusableTags({kInsideOverlay, kGamma}, kOverlay), kBeta, kInsideOverlay);
    EXPECT_TRUE(model.isFocusVisible());
    expectNoTransition(model.setFocusableTags({kInsideOverlay, kGamma}, kOverlay));
    expectTransition(model.setFocusableTags({kAlpha, kBeta, kGamma}), kInsideOverlay, kBeta);
    EXPECT_TRUE(model.isFocusVisible());
}

/** A present with nothing focusable blurs; the dismissal still restores the invoker, with its ring state. */
TEST(FocusModelTest, AnOverlayWithNothingFocusableBlursAndStillRestores) {
    FocusModel model = modelWithThreeFocusables();

    model.focusTag(kAlpha, FocusOrigin::Pointer);

    expectTransition(model.setFocusableTags({}, kOverlay), kAlpha, kNoTag);
    expectTransition(model.setFocusableTags({kAlpha}), kNoTag, kAlpha);
    EXPECT_FALSE(model.isFocusVisible());
}

TEST(FocusModelTest, APresentWithNothingFocusedFocusesNothingUntilThereIsAFocusable) {
    FocusModel model;

    expectNoTransition(model.setFocusableTags({}, kOverlay));
    expectNoTransition(model.setFocusableTags({kAlpha}));
}

TEST(FocusModelTest, NestedOverlaysRestoreOneAtATimeOrAllAtOnceToTheFirstInvoker) {
    FocusModel model = modelWithThreeFocusables();

    model.focusTag(kAlpha, FocusOrigin::Keyboard);
    model.setFocusableTags({kInsideOverlay}, kOverlay);
    expectTransition(model.setFocusableTags({kInsideNestedOverlay}, kNestedOverlay), kInsideOverlay,
                     kInsideNestedOverlay);
    expectTransition(model.setFocusableTags({kInsideOverlay}, kOverlay), kInsideNestedOverlay, kInsideOverlay);
    model.setFocusableTags({kInsideNestedOverlay}, kNestedOverlay);
    expectTransition(model.setFocusableTags({kAlpha, kBeta}), kInsideNestedOverlay, kAlpha);
}

TEST(FocusModelTest, AnOverlayIsPresentedFromItsPresentUntilItsDismissal) {
    FocusModel model = modelWithThreeFocusables();

    EXPECT_FALSE(model.isPresented(kOverlay));

    model.setFocusableTags({kInsideOverlay}, kOverlay);
    model.setFocusableTags({kInsideNestedOverlay}, kNestedOverlay);

    EXPECT_TRUE(model.isPresented(kOverlay));
    EXPECT_TRUE(model.isPresented(kNestedOverlay));

    model.setFocusableTags({kInsideOverlay}, kOverlay);

    EXPECT_FALSE(model.isPresented(kNestedOverlay));
}

TEST(FocusModelTest, AnInvokerUnmountedWhileTheOverlayWasOpenIsNotRestored) {
    FocusModel model = modelWithThreeFocusables();

    model.focusTag(kAlpha, FocusOrigin::Keyboard);
    model.setFocusableTags({kInsideOverlay}, kOverlay);

    expectTransition(model.setFocusableTags({kBeta}), kInsideOverlay, kNoTag);
}

TEST(FocusKeyTest, TabAndShiftTabAreTheOnlyTraversalKeys) {
    const std::optional<FocusDirection> forward = focusDirectionForKey("Tab", false);
    const std::optional<FocusDirection> backward = focusDirectionForKey("Tab", true);

    ASSERT_TRUE(forward.has_value());
    EXPECT_TRUE(forward.value() == FocusDirection::Forward);
    ASSERT_TRUE(backward.has_value());
    EXPECT_TRUE(backward.value() == FocusDirection::Backward);
    EXPECT_FALSE(focusDirectionForKey("Enter", false).has_value());
    EXPECT_FALSE(focusDirectionForKey("ArrowRight", false).has_value());
}

TEST(FocusKeyTest, EnterAndSpaceActivateAButtonAndNothingElseDoes) {
    EXPECT_TRUE(isActivationKey("button", "Enter"));
    EXPECT_TRUE(isActivationKey("button", " "));
    EXPECT_FALSE(isActivationKey("button", "Tab"));
    EXPECT_FALSE(isActivationKey("button", "a"));
}

TEST(FocusKeyTest, TheEmptyRolePressableLeavesActivatesOnBoth) {
    EXPECT_TRUE(isActivationKey("", "Enter"));
    EXPECT_TRUE(isActivationKey("", " "));
}

TEST(FocusKeyTest, ALinkActivatesOnEnterAndNotOnSpace) {
    EXPECT_TRUE(isActivationKey("link", "Enter"));
    EXPECT_FALSE(isActivationKey("link", " "));
    EXPECT_FALSE(isActivationKey("link", "Tab"));
}

TEST(FocusKeyTest, EffectiveRolePrefersTheAccessibilityRoleStringOverTheEnum) {
    EXPECT_EQ(effectiveAccessibilityRole("button", Role::Link), "button");
}

TEST(FocusKeyTest, EffectiveRoleFallsBackToTheRoleEnumWhenTheStringIsEmpty) {
    EXPECT_EQ(effectiveAccessibilityRole("", Role::Link), "link");
}

TEST(FocusKeyTest, EffectiveRoleIsEmptyWhenNeitherPropIsSet) {
    EXPECT_EQ(effectiveAccessibilityRole("", Role::None), "");
}

TEST(FocusKeyTest, RoleLinkAloneActivatesLikeAccessibilityRoleLinkDoes) {
    EXPECT_TRUE(isActivationKey(effectiveAccessibilityRole("", Role::Link), "Enter"));
    EXPECT_FALSE(isActivationKey(effectiveAccessibilityRole("", Role::Link), " "));
}

TEST(FocusKeyTest, OnlyATextInputComponentAsksForTheCompositorsTextInput) {
    EXPECT_TRUE(isTextInputComponent("TextInput"));
    EXPECT_FALSE(isTextInputComponent("View"));
    EXPECT_FALSE(isTextInputComponent("Paragraph"));
}

TEST(ScrollIntoViewTest, ATargetAlreadyInsideTheViewportMovesNothing) {
    EXPECT_FALSE(computeScrollIntoViewOffset(100.0, 200.0, 150.0, 40.0).has_value());
}

TEST(ScrollIntoViewTest, ATargetAboveTheViewportScrollsExactlyToItsStart) {
    const std::optional<double> offset = computeScrollIntoViewOffset(100.0, 200.0, 40.0, 30.0);

    ASSERT_TRUE(offset.has_value());
    EXPECT_DOUBLE_EQ(offset.value(), 40.0);
}

TEST(ScrollIntoViewTest, ATargetBelowTheViewportScrollsExactlyEnoughToRevealItsEnd) {
    const std::optional<double> offset = computeScrollIntoViewOffset(0.0, 200.0, 250.0, 30.0);

    ASSERT_TRUE(offset.has_value());
    EXPECT_DOUBLE_EQ(offset.value(), 80.0);
}

TEST(ScrollIntoViewTest, ATargetExactlyFlushWithBothEdgesMovesNothing) {
    EXPECT_FALSE(computeScrollIntoViewOffset(0.0, 200.0, 0.0, 200.0).has_value());
}

TEST(ScrollIntoViewTest, ATargetTallerThanTheViewportAlignsToItsStart) {
    const std::optional<double> offset = computeScrollIntoViewOffset(0.0, 100.0, 40.0, 300.0);

    ASSERT_TRUE(offset.has_value());
    EXPECT_DOUBLE_EQ(offset.value(), 40.0);
}

TEST(ScrollIntoViewTest, ATargetStartingBeforeTheViewportWinsOverItsOwnOverflowingEnd) {
    const std::optional<double> offset = computeScrollIntoViewOffset(100.0, 50.0, 40.0, 300.0);

    ASSERT_TRUE(offset.has_value());
    EXPECT_DOUBLE_EQ(offset.value(), 40.0);
}

} // namespace
