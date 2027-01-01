#include "LinuxMountingManager.h"

#include <gtest/gtest.h>

#include <react/renderer/mounting/MountingTransaction.h>

namespace {

using facebook::react::MountingTransaction;
using facebook::react::ShadowView;
using facebook::react::ShadowViewMutation;
using react_native_linux::LinuxMountingManager;
using react_native_linux::SceneEditorState;

constexpr facebook::react::SurfaceId kSurfaceId = 1;
constexpr facebook::react::Tag kTag = 2;

MountingTransaction transactionOf(ShadowViewMutation::List&& mutations) {
    return MountingTransaction{kSurfaceId, 1, std::move(mutations), facebook::react::TransactionTelemetry{}};
}

ShadowView taggedView() {
    ShadowView shadowView;

    shadowView.tag = kTag;

    return shadowView;
}

void mountTaggedView(LinuxMountingManager& mountingManager) {
    ShadowViewMutation::List mutations;

    mutations.push_back(ShadowViewMutation::CreateMutation(taggedView()));
    mountingManager.executeMount(kSurfaceId, transactionOf(std::move(mutations)));
}

TEST(LinuxMountingManagerPendingDamageTest, StartsWithNoPendingDamage) {
    LinuxMountingManager mountingManager;

    EXPECT_FALSE(mountingManager.hasPendingDamage());
}

TEST(LinuxMountingManagerPendingDamageTest, AnEmptyTransactionLeavesItUnset) {
    LinuxMountingManager mountingManager;

    mountingManager.executeMount(kSurfaceId, transactionOf({}));

    EXPECT_FALSE(mountingManager.hasPendingDamage());
}

TEST(LinuxMountingManagerPendingDamageTest, ANonEmptyTransactionSetsItUntilTheFrameIsTaken) {
    LinuxMountingManager mountingManager;

    mountTaggedView(mountingManager);

    EXPECT_TRUE(mountingManager.hasPendingDamage());

    mountingManager.takeFrame();

    EXPECT_FALSE(mountingManager.hasPendingDamage());
}

TEST(LinuxMountingManagerPendingDamageTest, AnImageDecodeSetsIt) {
    LinuxMountingManager mountingManager;

    mountingManager.damageImageSource("https://example.test/image.png", nullptr);

    EXPECT_TRUE(mountingManager.hasPendingDamage());
}

TEST(LinuxMountingManagerPendingDamageTest, AFocusChangeSetsIt) {
    LinuxMountingManager mountingManager;

    mountingManager.setFocus(kTag, true);

    EXPECT_TRUE(mountingManager.hasPendingDamage());
}

// Every commit marks the focused node again, which must not cost a frame of its own.
TEST(LinuxMountingManagerPendingDamageTest, AnUnchangedFocusLeavesItClear) {
    LinuxMountingManager mountingManager;

    mountingManager.setFocus(kTag, true, {kTag});
    mountingManager.takeFrame();
    mountingManager.setFocus(kTag, true, {kTag});

    EXPECT_FALSE(mountingManager.hasPendingDamage());
}

TEST(LinuxMountingManagerPendingDamageTest, AnEditorStateThatMovedSetsIt) {
    LinuxMountingManager mountingManager;

    mountTaggedView(mountingManager);
    mountingManager.takeFrame();
    mountingManager.setEditorState(kTag, SceneEditorState{.caretUtf16 = 1, .isCaretVisible = true});

    EXPECT_TRUE(mountingManager.hasPendingDamage());
}

TEST(LinuxMountingManagerPendingDamageTest, AnUnchangedEditorStateLeavesItClear) {
    LinuxMountingManager mountingManager;

    mountTaggedView(mountingManager);
    mountingManager.takeFrame();
    mountingManager.setEditorState(kTag, SceneEditorState{});

    EXPECT_FALSE(mountingManager.hasPendingDamage());
}

// #1005: a turn early in the refresh draws only for a rectangle to repaint, not for the flag a mount raises.
TEST(LinuxMountingManagerPendingDamageTest, AMountThatShowsNothingLeavesNoSceneDamage) {
    LinuxMountingManager mountingManager;

    mountTaggedView(mountingManager);

    EXPECT_TRUE(mountingManager.hasPendingDamage());
    EXPECT_FALSE(mountingManager.hasSceneDamage());
}

TEST(LinuxMountingManagerPendingDamageTest, ADecodedImageAloneLeavesNoSceneDamage) {
    LinuxMountingManager mountingManager;

    mountingManager.damageImageSource("https://example.test/image.png", nullptr);

    EXPECT_FALSE(mountingManager.hasSceneDamage());
}

TEST(LinuxMountingManagerPendingDamageTest, ANewSurfaceLeavesSceneDamageUntilTheFrameIsTaken) {
    LinuxMountingManager mountingManager;

    mountingManager.startSurface(kSurfaceId, {.width = 10, .height = 10});

    EXPECT_TRUE(mountingManager.hasSceneDamage());

    mountingManager.takeFrame();

    EXPECT_FALSE(mountingManager.hasSceneDamage());
}

} // namespace
