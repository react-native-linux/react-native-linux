#include "LinuxMountingManager.h"
#include "ReactNativeFeatureFlagsOverridesLinux.h"
#include "ShadowTreeTestSupport.h"

#include <algorithm>
#include <cstdint>
#include <folly/dynamic.h>
#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <utility>
#include <vector>

#include <react/featureflags/ReactNativeFeatureFlags.h>
#include <react/featureflags/ReactNativeFeatureFlagsDefaults.h>
#include <react/renderer/animationbackend/AnimatedPropsBuilder.h>
#include <react/renderer/animationbackend/AnimationBackend.h>
#include <react/renderer/core/PropsParserContext.h>
#include <react/renderer/core/RawProps.h>
#include <react/renderer/uimanager/UIManagerCommitHook.h>
#include <react/renderer/uimanager/UIManagerDelegate.h>

// Issue #1023: an animation frame with no layout prop goes straight to the scene, which paints only `opacity`,
// `backgroundColor` and `transform`. These drive upstream's `AnimationBackend` over a real `UIManager` and shadow
// tree, so what a frame commits, and what that commit does to a value painted without one, are both observed.

namespace {

using facebook::react::AnimatedProps;
using facebook::react::AnimatedPropsBuilder;
using facebook::react::AnimationBackend;
using facebook::react::AnimationChoreographer;
using facebook::react::AnimationMutation;
using facebook::react::AnimationMutations;
using facebook::react::AnimationTimestamp;
using facebook::react::PointerEventsMode;
using facebook::react::ShadowNodeWrapper;
using react_native_linux::LinuxMountingManager;

constexpr SurfaceId kSurfaceId = 1;
constexpr Tag kBoxTag = 2;
constexpr Tag kOtherTag = 3;
constexpr int32_t kBlueArgb = static_cast<int32_t>(0xFF0000FFU);
constexpr int32_t kRedArgb = static_cast<int32_t>(0xFFFF0000U);
constexpr Point kInsideBox{.x = 50, .y = 50};

class MountingDelegate final : public facebook::react::UIManagerDelegate {
public:
    explicit MountingDelegate(LinuxMountingManager& mountingManager) : mountingManager_(mountingManager) {}

    int mountedTransactions() const { return mountedTransactions_; }

    void uiManagerDidFinishTransaction(std::shared_ptr<const MountingCoordinator> mountingCoordinator,
                                       bool /*mountSynchronously*/) override {
        auto transaction = mountingCoordinator->pullTransaction();

        if (transaction.has_value()) {
            mountedTransactions_++;
            mountingManager_.executeMount(kSurfaceId, std::move(transaction.value()));
        }
    }

    void uiManagerShouldSynchronouslyUpdateViewOnUIThread(Tag tag, const folly::dynamic& props) override {
        mountingManager_.synchronouslyUpdateViewOnUIThread(tag, props);
    }

    void uiManagerDidCreateShadowNode(const ShadowNode& /*shadowNode*/) override {}

    void uiManagerDidDispatchCommand(const std::shared_ptr<const ShadowNode>& /*shadowNode*/,
                                     const std::string& /*commandName*/, const folly::dynamic& /*args*/) override {}

    void uiManagerDidSendAccessibilityEvent(const std::shared_ptr<const ShadowNode>& /*shadowNode*/,
                                            const std::string& /*eventType*/) override {}

    void uiManagerDidSetIsJSResponder(const std::shared_ptr<const ShadowNode>& /*shadowNode*/, bool /*isJSResponder*/,
                                      bool /*blockNativeResponder*/) override {}

    void uiManagerDidUpdateShadowTree(const std::unordered_map<Tag, folly::dynamic>& /*tagToProps*/) override {}

    void uiManagerShouldAddEventListener(std::shared_ptr<const facebook::react::EventListener> /*listener*/) override {}

    void uiManagerShouldRemoveEventListener(
        const std::shared_ptr<const facebook::react::EventListener>& /*listener*/) override {}

    void uiManagerDidStartSurface(const ShadowTree& /*shadowTree*/) override {}

    void uiManagerDidFinishReactCommit(const ShadowTree& /*shadowTree*/) override {}

    void uiManagerDidPromoteReactRevision(const ShadowTree& /*shadowTree*/) override {}

    void uiManagerShouldAddOnSurfaceStartCallback(OnSurfaceStartCallback&& /*callback*/) override {}

    void uiManagerDidCaptureViewSnapshot(Tag /*tag*/, SurfaceId /*surfaceId*/) override {}

    void uiManagerDidSetViewSnapshot(Tag /*sourceTag*/, Tag /*targetTag*/, SurfaceId /*surfaceId*/) override {}

    void uiManagerDidClearPendingSnapshots() override {}

private:
    LinuxMountingManager& mountingManager_;
    int mountedTransactions_{0};
};

// `UIManager::completeSurface` clears the backend's registry only with the flag the platform turns on.
class SharedBackendFeatureFlags final : public facebook::react::ReactNativeFeatureFlagsDefaults {
public:
    bool useSharedAnimatedBackend() override { return true; }
};

/** Runs one animation frame after React's commit is published and before `completeSurface` returns. */
class FrameDuringReactCommit final : public facebook::react::UIManagerCommitHook {
public:
    explicit FrameDuringReactCommit(std::function<void()> frame) : frame_(std::move(frame)) {}

    void commitHookWasRegistered(const facebook::react::UIManager& /*uiManager*/) noexcept override {}

    void commitHookWasUnregistered(const facebook::react::UIManager& /*uiManager*/) noexcept override {}

    void shadowTreeDidCommit(
        const ShadowTree& /*shadowTree*/, const facebook::react::RootShadowNode::Shared& /*rootShadowNode*/,
        const std::vector<const facebook::react::LayoutableShadowNode*>& /*affectedLayoutableNodes*/) noexcept
        override {
        if (const auto frame = std::exchange(frame_, nullptr)) {
            frame();
        }
    }

private:
    std::function<void()> frame_;
};

class StillChoreographer final : public AnimationChoreographer {
public:
    void resume() override {}

    void pause() override {}
};

class AnimationCommitTest : public ::testing::Test {
protected:
    void SetUp() override {
        uiManager_ = react_native_linux::makeTaskDroppingUIManager(contextContainer_);
        uiManager_->setDelegate(&delegate_);
        shadowTree_ =
            react_native_linux::addRegisteredShadowTree(*uiManager_, *uiManager_, *contextContainer_, kSurfaceId);
        backend_ = std::make_shared<AnimationBackend>(std::make_shared<StillChoreographer>(), uiManager_);
        box_ = makeBox(kBoxTag);
        other_ = makeBox(kOtherTag);
        react_native_linux::commitChildren(*shadowTree_,
                                           std::make_shared<const std::vector<std::shared_ptr<const ShadowNode>>>(
                                               std::vector<std::shared_ptr<const ShadowNode>>{box_, other_}));
    }

    void TearDown() override {
        react_native_linux::removeShadowTree(*uiManager_, kSurfaceId);
        uiManager_->setDelegate(nullptr);
    }

    std::shared_ptr<const ShadowNode> makeBox(Tag tag) {
        return react_native_linux::makeConfiguredShadowNode(
            descriptor_, tag, kSurfaceId, contextContainer_,
            folly::dynamic::object("width", 100)("height", 100)("backgroundColor", kBlueArgb)("collapsable", false),
            std::make_shared<const std::vector<std::shared_ptr<const ShadowNode>>>());
    }

    void animate(const std::shared_ptr<const ShadowNode>& node, AnimatedPropsBuilder& builder) {
        backend_->pushAnimationMutations([&node, &builder](AnimationTimestamp /*timestamp*/) {
            AnimationMutations mutations;
            mutations.batch.push_back(
                AnimationMutation{.tag = node->getTag(), .family = node->getFamilyShared(), .props = builder.get()});

            return mutations;
        });
    }

    void animateRaw(folly::dynamic props) {
        AnimatedPropsBuilder builder;
        builder.storeDynamic(props);
        animate(box_, builder);
    }

    void animateOpacity(float opacity) {
        AnimatedPropsBuilder builder;
        builder.setOpacity(opacity);
        animate(box_, builder);
    }

    void animatePointerEvents(const std::shared_ptr<const ShadowNode>& node, PointerEventsMode mode) {
        AnimatedPropsBuilder builder;
        builder.setPointerEvents(mode);
        animate(node, builder);
    }

    /** What React commits when it completes a surface with the nodes it still holds, which carry no animated value. */
    void completeSurfaceAsReact() {
        uiManager_->completeSurface(kSurfaceId,
                                    std::make_shared<std::vector<std::shared_ptr<const ShadowNode>>>(
                                        std::vector<std::shared_ptr<const ShadowNode>>{box_, other_}),
                                    {.source = facebook::react::ShadowTreeCommitSource::React});
    }

    std::vector<float> boxLayers() const {
        for (const auto& primitive : mountingManager_.snapshotScene()) {
            if (primitive.tag == kBoxTag) {
                std::vector<float> opacities;

                for (const react_native_linux::SceneOpacityLayer& layer : primitive.opensLayers) {
                    opacities.push_back(layer.opacity);
                }

                return opacities;
            }
        }

        return {};
    }

    bool isBoxPressable() const {
        // The second box is laid out below the first, so this point is the first box's alone.
        return mountingManager_.findNodeAtPoint(kSurfaceId, kInsideBox).tag == kBoxTag;
    }

    std::shared_ptr<const ContextContainer> contextContainer_{std::make_shared<ContextContainer>()};
    ViewComponentDescriptor descriptor_{makeViewComponentDescriptor(contextContainer_)};
    LinuxMountingManager mountingManager_;
    MountingDelegate delegate_{mountingManager_};
    std::shared_ptr<facebook::react::UIManager> uiManager_;
    ShadowTree* shadowTree_{nullptr};
    std::shared_ptr<AnimationBackend> backend_;
    std::shared_ptr<const ShadowNode> box_;
    std::shared_ptr<const ShadowNode> other_;
};

TEST_F(AnimationCommitTest, ThePropsTheSceneCanPaintCommitNothing) {
    const int mounted = delegate_.mountedTransactions();

    animateOpacity(0.5F);
    animateRaw(folly::dynamic::object("backgroundColor", kRedArgb));
    animateRaw(folly::dynamic::object("transform", folly::dynamic::array()));

    EXPECT_EQ(delegate_.mountedTransactions(), mounted);
    EXPECT_EQ(boxLayers(), std::vector<float>{0.5F});
}

TEST_F(AnimationCommitTest, AnyOtherPropCommitsTheWholeBatchAndChangesHitTesting) {
    const int mounted = delegate_.mountedTransactions();

    ASSERT_TRUE(isBoxPressable());

    AnimatedPropsBuilder mixed;
    mixed.setOpacity(0.5F);
    mixed.setPointerEvents(PointerEventsMode::None);
    animate(box_, mixed);

    EXPECT_EQ(delegate_.mountedTransactions(), mounted + 1);
    EXPECT_EQ(boxLayers(), std::vector<float>{0.5F});
    EXPECT_FALSE(isBoxPressable());

    animatePointerEvents(box_, PointerEventsMode::Auto);
    animateRaw(folly::dynamic::object("zIndex", 1));

    EXPECT_EQ(delegate_.mountedTransactions(), mounted + 3);
    EXPECT_TRUE(isBoxPressable());
}

TEST_F(AnimationCommitTest, ACommitKeepsTheValuesPaintedBeforeIt) {
    animateOpacity(0.5F);
    animatePointerEvents(box_, PointerEventsMode::None);

    EXPECT_EQ(boxLayers(), std::vector<float>{0.5F});

    animateOpacity(0.25F);
    animatePointerEvents(other_, PointerEventsMode::None);

    EXPECT_EQ(boxLayers(), std::vector<float>{0.25F});
    EXPECT_FALSE(isBoxPressable());
}

TEST_F(AnimationCommitTest, AValuePaintedAfterACommitWinsAndStaysThroughTheNextOne) {
    AnimatedPropsBuilder committed;
    committed.setOpacity(0.25F);
    committed.setPointerEvents(PointerEventsMode::None);
    animate(box_, committed);
    animateOpacity(0.75F);

    EXPECT_EQ(boxLayers(), std::vector<float>{0.75F});

    animatePointerEvents(box_, PointerEventsMode::Auto);

    EXPECT_EQ(boxLayers(), std::vector<float>{0.75F});
    EXPECT_TRUE(isBoxPressable());
}

TEST_F(AnimationCommitTest, AFrameThatLandsDuringAReactCommitSurvivesTheNextOne) {
    facebook::react::ReactNativeFeatureFlags::dangerouslyReset();
    facebook::react::ReactNativeFeatureFlags::override(std::make_unique<SharedBackendFeatureFlags>());
    uiManager_->unstable_setAnimationBackend(backend_);
    FrameDuringReactCommit lateFrame{[this] {
        AnimatedPropsBuilder mixed;
        mixed.setOpacity(0.5F);
        mixed.setPointerEvents(PointerEventsMode::None);
        animate(box_, mixed);
        animatePointerEvents(other_, PointerEventsMode::None);
    }};
    uiManager_->registerCommitHook(lateFrame);
    completeSurfaceAsReact();
    uiManager_->unregisterCommitHook(lateFrame);

    completeSurfaceAsReact();

    EXPECT_EQ(boxLayers(), std::vector<float>{0.5F});
    EXPECT_FALSE(isBoxPressable());

    // That commit read the values, so the registry holds them no longer and the old nodes win again.
    completeSurfaceAsReact();

    EXPECT_EQ(boxLayers(), std::vector<float>{});
    EXPECT_TRUE(isBoxPressable());
    facebook::react::ReactNativeFeatureFlags::dangerouslyReset();
}

TEST_F(AnimationCommitTest, ReactHoldsAPaintedValueAfterTheRenderThreadCommittedItsView) {
    facebook::react::ReactNativeFeatureFlags::dangerouslyReset();
    facebook::react::ReactNativeFeatureFlags::override(
        std::make_unique<react_native_linux::ReactNativeFeatureFlagsOverridesLinux>());
    uiManager_->unstable_setAnimationBackend(backend_);
    const auto reactBox = std::make_shared<ShadowNodeWrapper>(box_);
    box_->setRuntimeShadowNodeReference(reactBox);

    // One frame with a prop only a commit can apply, on a thread that is not the JavaScript one.
    AnimatedPropsBuilder opacity;
    opacity.setOpacity(0.5F);
    animate(box_, opacity);
    animatePointerEvents(other_, PointerEventsMode::None);

    ShadowNode::setUseRuntimeShadowNodeReferenceUpdateOnThread(true);
    // A parent that React did not render again hands back the nodes of the tree it was last given.
    uiManager_->completeSurface(kSurfaceId,
                                std::make_shared<std::vector<std::shared_ptr<const ShadowNode>>>(
                                    shadowTree_->getCurrentRevision().rootShadowNode->getChildren()),
                                {.source = facebook::react::ShadowTreeCommitSource::React});
    // Then one it did render again appends the node React holds.
    box_ = reactBox->shadowNode;
    completeSurfaceAsReact();
    ShadowNode::setUseRuntimeShadowNodeReferenceUpdateOnThread(false);

    EXPECT_EQ(boxLayers(), std::vector<float>{0.5F});
    facebook::react::ReactNativeFeatureFlags::dangerouslyReset();
}

TEST_F(AnimationCommitTest, AFrameForOneViewKeepsNothingOfAnotherThatReactHasRead) {
    facebook::react::ReactNativeFeatureFlags::dangerouslyReset();
    facebook::react::ReactNativeFeatureFlags::override(std::make_unique<SharedBackendFeatureFlags>());
    uiManager_->unstable_setAnimationBackend(backend_);
    AnimatedPropsBuilder ended;
    ended.setOpacity(0.5F);
    ended.setPointerEvents(PointerEventsMode::None);
    animate(box_, ended);
    FrameDuringReactCommit lateFrame{[this] { animatePointerEvents(other_, PointerEventsMode::None); }};
    uiManager_->registerCommitHook(lateFrame);
    completeSurfaceAsReact();
    uiManager_->unregisterCommitHook(lateFrame);
    const facebook::react::PropsParserContext parserContext{kSurfaceId, *contextContainer_};
    box_ = box_->clone(
        {.props = descriptor_.cloneProps(parserContext, box_->getProps(),
                                         facebook::react::RawProps(folly::dynamic::object("opacity", 0.75)))});

    completeSurfaceAsReact();

    EXPECT_EQ(boxLayers(), std::vector<float>{0.75F});
    EXPECT_TRUE(isBoxPressable());
    facebook::react::ReactNativeFeatureFlags::dangerouslyReset();
}

} // namespace
