#include "LinuxMountingManager.h"
#include "SerializedSchedulerDelegate.h"
#include "ShadowTreeTestSupport.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <gtest/gtest.h>
#include <latch>
#include <memory>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#include <react/renderer/components/view/ConcreteViewShadowNode.h>
#include <react/renderer/core/ConcreteComponentDescriptor.h>

// Commits from the JavaScript and frame threads must reach the scene in revision order (#843).
namespace {

using facebook::react::ShadowTreeRevision;
using react_native_linux::LinuxMountingManager;
using react_native_linux::PassThroughShadowTreeDelegate;
using ChildList = std::vector<std::shared_ptr<const ShadowNode>>;

constexpr SurfaceId kSurfaceId = 1;
constexpr Tag kViewTag = 2;
constexpr float kInitialSurfaceWidth = 800.0F;
constexpr float kResizedSurfaceWidth = 400.0F;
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

/**
 * Holds the first transaction between its pull and its application until a second one has been applied, or, once
 * the newer revision is committed, for `kHoldBudget` when the delegate rightly keeps the second one waiting.
 */
class HoldingMountingManager final : public facebook::react::IMountingManager {
public:
    explicit HoldingMountingManager(std::shared_ptr<LinuxMountingManager> mountingManager)
        : mountingManager_(std::move(mountingManager)) {}

    void executeMount(SurfaceId surfaceId, MountingTransaction&& transaction) override {
        const bool isFirst = !hasPulledFirst_.exchange(true);

        if (isFirst) {
            firstPulled.count_down();
            newerCommitted.wait();
            secondApplied_.get_future().wait_for(kHoldBudget);
        }

        mountingManager_->executeMount(surfaceId, std::move(transaction));

        if (!isFirst) {
            secondApplied_.set_value();
        }
    }

    void dispatchCommand(const facebook::react::ShadowView& /*shadowView*/, const std::string& /*commandName*/,
                         const folly::dynamic& /*args*/) override {}

    std::latch firstPulled{1};
    std::latch newerCommitted{1};

private:
    static constexpr std::chrono::milliseconds kHoldBudget{200};

    std::shared_ptr<LinuxMountingManager> mountingManager_;
    std::atomic<bool> hasPulledFirst_{false};
    std::promise<void> secondApplied_;
};

// `LinuxMountingManager` reports the frame of a view with this name, so every test's view has an event to send.
constexpr char kProviderName[] = "RNCSafeAreaProvider";
using ProviderDescriptor =
    facebook::react::ConcreteComponentDescriptor<facebook::react::ConcreteViewShadowNode<kProviderName>>;

class MountOrderTest : public ::testing::Test {
protected:
    void SetUp() override {
        mountingManager_->startSurface(kSurfaceId, Size{.width = kInitialSurfaceWidth, .height = kSurfaceHeight});
        resizeTo(kInitialSurfaceWidth);
        commitView(kInitialViewHeight);
        mountPending();
        mountingManager_->finishMount([] {});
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

    void render(facebook::react::SchedulerDelegate& delegate) {
        delegate.schedulerShouldRenderTransactions(coordinator_);
    }

    /** Commits and mounts `older` on another thread, and `newer` here while `older` is pulled but not applied. */
    void mountOverlapping(const std::function<void()>& older, const std::function<void()>& newer) {
        const auto holdingManager = std::make_shared<HoldingMountingManager>(mountingManager_);
        react_native_linux::SerializedSchedulerDelegate delegate{holdingManager, [](SurfaceId) {}};
        std::thread olderThread([&] {
            older();
            render(delegate);
        });

        holdingManager->firstPulled.wait();
        newer();
        holdingManager->newerCommitted.count_down();
        render(delegate);
        olderThread.join();
    }

    /** Mounts a resize on another thread and, while its event or report is held in `holdOnce_`, a newer one here. */
    void mountDuringAFollowUp(facebook::react::SchedulerDelegate& delegate) {
        std::latch olderIsHeld{1};
        std::latch newerIsMounted{1};

        holdOnce_ = [&] {
            olderIsHeld.count_down();
            newerIsMounted.wait();
        };

        std::thread olderThread([&] {
            resizeTo(kResizedSurfaceWidth);
            render(delegate);
        });

        olderIsHeld.wait();
        resizeTo(kInitialSurfaceWidth);
        render(delegate);
        newerIsMounted.count_down();
        olderThread.join();
    }

    Size mountedViewSize() const { return mountingManager_->visualTreeNodes().at(kViewTag).layoutMetrics.frame.size; }

    void expectViewIsGone() const {
        EXPECT_FALSE(mountingManager_->visualTreeNodes().contains(kViewTag));
        EXPECT_NE(mountingManager_->findNodeAtPoint(kSurfaceId, kPointInsideTheView).tag, kViewTag);
        EXPECT_EQ(mountingManager_->mountDiagnostics().unknownTagOperations, 0U);
    }

    std::shared_ptr<const ContextContainer> contextContainer_{std::make_shared<ContextContainer>()};
    std::function<void(double)> onInsetsChange_{[](double) {}};
    std::vector<double> reportedWidths_;
    std::function<void()> holdOnce_;
    std::shared_ptr<const EventDispatcher> eventDispatcher_{
        react_native_linux::makeListeningEventDispatcher([this](const facebook::react::RawEvent& event) {
            onInsetsChange_(event.eventPayload->extractValue({"frame", "width"}).value_or(-1));

            return true;
        })};
    ProviderDescriptor viewDescriptor_{ComponentDescriptorParameters{
        .eventDispatcher = eventDispatcher_, .contextContainer = contextContainer_, .flavor = nullptr}};
    std::shared_ptr<const ShadowNode> view_{react_native_linux::makeConfiguredShadowNode(
        viewDescriptor_, kViewTag, kSurfaceId, contextContainer_,
        folly::dynamic::object("backgroundColor", static_cast<int32_t>(0xFF3366CCU))("width", "50%"),
        std::make_shared<const ChildList>())};
    OvertakenCommitDelegate shadowTreeDelegate_;
    ShadowTree shadowTree_{kSurfaceId, LayoutConstraints{}, LayoutContext{}, shadowTreeDelegate_, *contextContainer_};
    std::shared_ptr<const MountingCoordinator> coordinator_{shadowTree_.getMountingCoordinator()};
    std::shared_ptr<LinuxMountingManager> mountingManager_{std::make_shared<LinuxMountingManager>()};
    react_native_linux::SerializedSchedulerDelegate eventSendingDelegate_{
        mountingManager_, [this](SurfaceId) { mountingManager_->finishMount([] {}); }};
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

TEST_F(MountOrderTest, AResizeThatOvertakesAJavaScriptCommitIsAppliedAfterIt) {
    mountOverlapping([this] { commitView(kInitialViewHeight * 2); }, [this] { resizeTo(kResizedSurfaceWidth); });

    EXPECT_EQ(mountedViewSize(), (Size{.width = kResizedSurfaceWidth / 2, .height = kInitialViewHeight * 2}));
}

TEST_F(MountOrderTest, AJavaScriptRemovalThatOvertakesAResizeIsAppliedAfterIt) {
    mountOverlapping([this] { resizeTo(kResizedSurfaceWidth); }, [this] { removeView(); });

    expectViewIsGone();
}

// Commits and mounts on another thread, which deadlocks if the callback runs under the mount mutex.
TEST_F(MountOrderTest, TheAfterMountCallbackMayCommitAndHearsOnlyTransactionsThatMountSomething) {
    std::vector<Size> reportedSizes;
    std::function<void()> renderAgain;
    const auto recordMount = [&](SurfaceId surfaceId) {
        EXPECT_EQ(surfaceId, kSurfaceId);
        reportedSizes.push_back(mountedViewSize());
        std::exchange(renderAgain, [] {})();
    };
    react_native_linux::SerializedSchedulerDelegate delegate{mountingManager_, recordMount};

    renderAgain = [&] {
        std::thread([&] {
            resizeTo(kResizedSurfaceWidth);
            render(delegate);
        }).join();
    };
    commitView(kInitialViewHeight * 2);
    render(delegate);
    render(delegate);
    react_native_linux::commitChildren(
        shadowTree_, std::make_shared<const ChildList>(shadowTree_.getCurrentRevision().rootShadowNode->getChildren()));
    render(delegate);

    EXPECT_EQ(reportedSizes,
              (std::vector<Size>{{.width = kInitialSurfaceWidth / 2, .height = kInitialViewHeight * 2},
                                 {.width = kResizedSurfaceWidth / 2, .height = kInitialViewHeight * 2}}));
}

// Both writes hang if the event is sent under the scene lock, and the commit also if it is sent under the mount mutex
// (#969). The commit mounts a second event, which has to follow the first.
TEST_F(MountOrderTest, AnInsetsListenerMayWriteAViewAndMountACommit) {
    std::function<void()> commitOnce = [this] {
        resizeTo(kInitialSurfaceWidth);
        render(eventSendingDelegate_);
    };

    onInsetsChange_ = [&](double width) {
        mountingManager_->synchronouslyUpdateViewOnUIThread(kViewTag, folly::dynamic::object("opacity", 0.5));
        std::exchange(commitOnce, [] {})();
        reportedWidths_.push_back(width);
    };
    resizeTo(kResizedSurfaceWidth);
    render(eventSendingDelegate_);

    EXPECT_EQ(reportedWidths_, (std::vector<double>{kResizedSurfaceWidth / 2, kInitialSurfaceWidth / 2}));
    EXPECT_EQ(mountingManager_->visualTreeNodes().at(kViewTag).opacity, 0.5F);
}

TEST_F(MountOrderTest, AnEventMountedWhileAnotherThreadSendsIsSentAfterIt) {
    onInsetsChange_ = [&](double width) {
        std::exchange(holdOnce_, [] {})();
        reportedWidths_.push_back(width);
    };
    mountDuringAFollowUp(eventSendingDelegate_);

    EXPECT_EQ(reportedWidths_, (std::vector<double>{kResizedSurfaceWidth / 2, kInitialSurfaceWidth / 2}));
}

// `UIManager::reportMount` reads the mounted tree and then runs the hooks with it, so an overlapping report could hand
// them an older tree last (#965).
TEST_F(MountOrderTest, OverlappingMountsReportTheNewestTreeLast) {
    std::vector<ShadowTreeRevision::Number> reportedRevisions;
    const auto reportMount = [&] {
        const ShadowTreeRevision::Number mountedRevision = coordinator_->getBaseRevision().number;

        std::exchange(holdOnce_, [] {})();
        reportedRevisions.push_back(mountedRevision);
    };
    react_native_linux::SerializedSchedulerDelegate delegate{
        mountingManager_, [&](SurfaceId) { mountingManager_->finishMount(reportMount); }};
    const ShadowTreeRevision::Number firstRevision = coordinator_->getBaseRevision().number;

    mountDuringAFollowUp(delegate);

    EXPECT_EQ(reportedRevisions, (std::vector<ShadowTreeRevision::Number>{firstRevision + 1, firstRevision + 2}));
}

TEST_F(MountOrderTest, EventsBehindAThrowingListenerAreSentByTheNextCall) {
    onInsetsChange_ = [](double) { throw std::runtime_error{"listener"}; };
    resizeTo(kResizedSurfaceWidth);
    mountPending();
    resizeTo(kInitialSurfaceWidth);
    mountPending();

    EXPECT_THROW(mountingManager_->finishMount([] {}), std::runtime_error);

    onInsetsChange_ = [this](double width) { reportedWidths_.push_back(width); };
    mountingManager_->finishMount([] {});

    EXPECT_EQ(reportedWidths_, std::vector<double>{kInitialSurfaceWidth / 2});
}

} // namespace
