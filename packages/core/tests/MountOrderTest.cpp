#include "LinuxMountingManager.h"
#include "ShadowTreeTestSupport.h"

#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

// Commits from the JavaScript and frame threads must reach the scene in revision order (#843).
namespace {

using react_native_linux::LinuxMountingManager;
using react_native_linux::PassThroughShadowTreeDelegate;
using ChildList = std::vector<std::shared_ptr<const ShadowNode>>;

constexpr SurfaceId kSurfaceId = 1;
constexpr Tag kViewTag = 2;
constexpr float kInitialSurfaceWidth = 800.0F;
constexpr float kSurfaceHeight = 600.0F;
constexpr float kInitialViewHeight = 50.0F;
constexpr Point kPointInsideTheView{.x = 10, .y = 10};

/**
 * Runs `beforePush` once, where `ShadowTree::tryCommit` has numbered a revision but not yet handed it to the
 * coordinator. That is the window another thread's newer commit overtakes it in.
 */
class OvertakenCommitDelegate final : public PassThroughShadowTreeDelegate {
public:
    void shadowTreeDidCommit(const ShadowTree& /*shadowTree*/, const RootShadowNode::Shared& /*rootShadowNode*/,
                             const std::vector<const LayoutableShadowNode*>& /*affectedNodes*/) const override {
        std::exchange(beforePush, [] {})();
    }

    mutable std::function<void()> beforePush{[] {}};
};

class MountOrderTest : public ::testing::Test {
protected:
    void SetUp() override {
        mountingManager_->startSurface(kSurfaceId, Size{.width = kInitialSurfaceWidth, .height = kSurfaceHeight});
        resizeTo(kInitialSurfaceWidth);
        commitView(kInitialViewHeight);
        mountPending();
    }

    void resizeTo(float width) {
        const PropsParserContext propsParserContext{kSurfaceId, *contextContainer_};

        shadowTree_.commit(
            [&](const RootShadowNode& oldRootShadowNode) {
                return oldRootShadowNode.clone(
                    propsParserContext,
                    react_native_linux::exactSurfaceConstraints(Size{.width = width, .height = kSurfaceHeight}),
                    LayoutContext{});
            },
            {});
    }

    /** The view is always the same family, half as wide as the surface, so a resize and a new style both move it. */
    void commitView(float height) {
        const PropsParserContext propsParserContext{kSurfaceId, *contextContainer_};
        const facebook::react::Props::Shared props = viewDescriptor_.cloneProps(
            propsParserContext, view_->getProps(), RawProps{folly::dynamic::object("height", height)});

        view_ = view_->clone(ShadowNodeFragment{.props = props});
        react_native_linux::commitChildren(shadowTree_, std::make_shared<const ChildList>(ChildList{view_}));
    }

    void removeView() { react_native_linux::commitChildren(shadowTree_, std::make_shared<const ChildList>()); }

    void mountPending() {
        std::optional<MountingTransaction> transaction = coordinator_->pullTransaction();

        ASSERT_TRUE(transaction.has_value());
        mountingManager_->executeMount(kSurfaceId, std::move(*transaction));
    }

    void expectViewIsGone() const {
        EXPECT_FALSE(mountingManager_->visualTreeNodes().contains(kViewTag));
        EXPECT_NE(mountingManager_->findNodeAtPoint(kSurfaceId, kPointInsideTheView).tag, kViewTag);
        EXPECT_EQ(mountingManager_->mountDiagnostics().unknownTagOperations, 0U);
    }

    std::shared_ptr<const ContextContainer> contextContainer_{std::make_shared<ContextContainer>()};
    ViewComponentDescriptor viewDescriptor_{makeViewComponentDescriptor(contextContainer_)};
    std::shared_ptr<const ShadowNode> view_{react_native_linux::makeConfiguredShadowNode(
        viewDescriptor_, kViewTag, kSurfaceId, contextContainer_,
        folly::dynamic::object("backgroundColor", static_cast<int32_t>(0xFF3366CCU))("width", "50%"),
        std::make_shared<const ChildList>())};
    OvertakenCommitDelegate shadowTreeDelegate_;
    ShadowTree shadowTree_{kSurfaceId, LayoutConstraints{}, LayoutContext{}, shadowTreeDelegate_, *contextContainer_};
    std::shared_ptr<const MountingCoordinator> coordinator_{shadowTree_.getMountingCoordinator()};
    std::shared_ptr<LinuxMountingManager> mountingManager_{std::make_shared<LinuxMountingManager>()};
};

// The case of https://github.com/facebook/react-native/pull/59468, driven through `ShadowTree`.
TEST_F(MountOrderTest, ALateRevisionDoesNotRecreateAViewANewerOneRemoved) {
    const auto removalNumber = shadowTree_.getCurrentRevision().number + 2;

    shadowTreeDelegate_.beforePush = [this] {
        removeView();
        mountPending();
    };
    commitView(kInitialViewHeight * 2);

    EXPECT_FALSE(coordinator_->pullTransaction().has_value());
    EXPECT_EQ(coordinator_->getBaseRevision().number, removalNumber);
    expectViewIsGone();

    commitView(kInitialViewHeight);
    mountPending();

    EXPECT_EQ(mountingManager_->findNodeAtPoint(kSurfaceId, kPointInsideTheView).tag, kViewTag);
}

// Resuming a suspended tree pushes its current revision again, which is the one already mounted when nothing changed.
TEST_F(MountOrderTest, TheRevisionAlreadyMountedIsStillAccepted) {
    shadowTree_.setCommitMode(ShadowTree::CommitMode::Suspended);
    shadowTree_.setCommitMode(ShadowTree::CommitMode::Normal);

    const std::optional<MountingTransaction> transaction = coordinator_->pullTransaction();

    ASSERT_TRUE(transaction.has_value());
    EXPECT_TRUE(transaction->getMutations().empty());
}

} // namespace
