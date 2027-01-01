#include "DimensionsSource.h"
#include "InputDispatcher.h"
#include "InputPipeline.h"
#include "LinuxMountingManager.h"
#include "ModalHostComponent.h"
#include "RecordingEventDispatcher.h"
#include "ScrollController.h"
#include "ShadowTreeTestSupport.h"
#include "SwitchComponent.h"
#include "TextInputComponent.h"

#include <algorithm>
#include <folly/dynamic.h>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <react/renderer/components/scrollview/ScrollViewComponentDescriptor.h>
#include <react/renderer/components/view/ViewComponentDescriptor.h>
#include <react/renderer/core/RawEvent.h>
#include <react/renderer/mounting/MountingCoordinator.h>

// ADR-0005's input slice: while a `<Modal>` is presented, the focus trap, the initial focus and its restore, Escape
// as `onRequestClose`, and the wheel and the keyboard's scroll target all answer from the topmost overlay the scene
// presents. Every tree here is committed and then mounted into a real scene, because the scene's overlay list is
// where the topmost modal comes from.

namespace {

using facebook::react::ComponentDescriptorParameters;
using facebook::react::ShadowNode;
using facebook::react::SurfaceId;
using facebook::react::Tag;
using react_native_linux::InputDispatcher;
using react_native_linux::InputEvent;
using react_native_linux::InputEventKind;
using react_native_linux::LinuxMountingManager;
using react_native_linux::ScrollController;

using ChildList = std::vector<std::shared_ptr<const ShadowNode>>;

constexpr SurfaceId kSurfaceId = 1;
constexpr Tag kFieldTag = 20;
constexpr Tag kInvokerTag = 21;
constexpr Tag kPageScrollViewTag = 30;
constexpr Tag kModalTag = 40;
constexpr Tag kFirstButtonTag = 41;
constexpr Tag kContainerTag = 60;
constexpr Tag kSecondButtonTag = 42;
constexpr Tag kModalFieldTag = 43;
constexpr Tag kModalScrollViewTag = 44;
constexpr Tag kNestedModalTag = 50;
constexpr Tag kNestedButtonTag = 51;

InputEvent keyPress(const std::string& key, bool isShiftDown = false) {
    return InputEvent{.kind = InputEventKind::KeyPress, .key = key, .modifiers = {.shift = isShiftDown}};
}

InputEvent keyRepeat(const std::string& key) {
    return InputEvent{.kind = InputEventKind::KeyPress, .key = key, .repeat = true};
}

class ModalFocusTest : public ::testing::Test {
protected:
    void SetUp() override {
        dimensions_->configure(800, 600, 1);
        contextContainer_->insert(react_native_linux::kDimensionsSourceContextKey,
                                  std::shared_ptr<const react_native_linux::DimensionsSource>(dimensions_));
        uiManager_ = react_native_linux::makeTaskDroppingUIManager(contextContainer_);
        shadowTree_ = react_native_linux::addRegisteredShadowTree(*uiManager_, shadowTreeDelegate_, *contextContainer_,
                                                                  kSurfaceId);
        mountingManager_->startSurface(kSurfaceId, {.width = 800, .height = 600});
        dispatcher_ = std::make_unique<InputDispatcher>(uiManager_, mountingManager_, kSurfaceId,
                                                        [this]() { ++hardwareBackPresses_; });
    }

    void TearDown() override { react_native_linux::removeShadowTree(*uiManager_, kSurfaceId); }

    /** Commits `children` under the root and mounts the transaction, as the JavaScript thread does. */
    void present(ChildList children) {
        commit(std::move(children));
        mount();
    }

    /** The first half of `present`: the frame thread can run between a commit and its mount. */
    void commit(ChildList children) {
        react_native_linux::commitChildren(*shadowTree_, std::make_shared<const ChildList>(std::move(children)));
    }

    void mount() {
        std::optional<facebook::react::MountingTransaction> transaction =
            shadowTree_->getMountingCoordinator()->pullTransaction();

        mountingManager_->executeMount(kSurfaceId, std::move(transaction.value()));
    }

    void presentModalOverInvoker() {
        present({button(kInvokerTag), modal(kModalTag, {})});
        dispatcher_->dispatch({});
    }

    static InputEvent press(float x, float y) {
        return InputEvent{.kind = InputEventKind::PointerButtonPress, .surfacePoint = {.x = x, .y = y}};
    }

    static InputEvent wheelAt(float x, float y) {
        return InputEvent{.kind = InputEventKind::PointerScrollDiscrete,
                          .surfacePoint = {.x = x, .y = y},
                          .scrollAxis = react_native_linux::ScrollAxisKind::Vertical,
                          .scrollAmount = 1.0};
    }

    void focus(Tag tag) {
        dispatcher_->dispatchCommands({{.tag = tag, .name = "focus", .args = folly::dynamic::object()}});
    }

    bool drawsFocusRing(Tag tag) {
        const react_native_linux::SceneSnapshot scene = mountingManager_->snapshotScene();

        return std::ranges::any_of(
            scene, [tag](const auto& primitive) { return primitive.tag == tag && primitive.focusRing; });
    }

    /** Every `tag:type` the emitters produced since the last call. */
    std::vector<std::string> takeEvents() { return std::exchange(*events_, {}); }

    /** The tags that took focus since the last call, in order. */
    std::vector<Tag> takeFocusedTags() {
        std::vector<Tag> focused;

        for (const std::string& event : takeEvents()) {
            const size_t separator = event.find(':');

            if (event.substr(separator + 1) == "topFocus") {
                focused.push_back(std::stoi(event.substr(0, separator)));
            }
        }

        return focused;
    }

    std::shared_ptr<const ShadowNode> node(auto& descriptor, Tag tag, folly::dynamic props, ChildList children = {}) {
        return react_native_linux::makeConfiguredShadowNode(descriptor, tag, kSurfaceId, contextContainer_,
                                                            std::move(props),
                                                            std::make_shared<const ChildList>(std::move(children)));
    }

    std::shared_ptr<const ShadowNode> view(Tag tag, folly::dynamic props, ChildList children = {}) {
        return node(viewDescriptor_, tag, std::move(props), std::move(children));
    }

    std::shared_ptr<const ShadowNode> button(Tag tag) {
        return node(viewDescriptor_, tag, folly::dynamic::object("accessible", true)("width", 100)("height", 40));
    }

    std::shared_ptr<const ShadowNode>
    field(Tag tag, folly::dynamic props = folly::dynamic::object("accessible", true)("width", 200)("height", 40)) {
        return node(fieldDescriptor_, tag, std::move(props));
    }

    void presentSettled(std::shared_ptr<const ShadowNode> root) {
        present({std::move(root)});
        dispatcher_->dispatch({});
        takeEvents();
    }

    std::shared_ptr<const ShadowNode> modal(Tag tag, ChildList children) {
        return node(modalDescriptor_, tag, folly::dynamic::object(), std::move(children));
    }

    std::shared_ptr<const ShadowNode> toggle(Tag tag) { return node(switchDescriptor_, tag, folly::dynamic::object()); }

    /** The modal two buttons are in, with whatever is nested after them. */
    std::shared_ptr<const ShadowNode> outerModal(ChildList nested) {
        ChildList children{button(kFirstButtonTag), button(kSecondButtonTag)};

        children.insert(children.end(), nested.begin(), nested.end());

        return modal(kModalTag, std::move(children));
    }

    /** A 100x100 `<ScrollView>` at the top left over 1000 points of content, which is what a wheel can move. */
    std::shared_ptr<const ShadowNode> scrollView(Tag tag, ChildList content = {}) {
        content.push_back(node(viewDescriptor_, tag + 1, folly::dynamic::object("width", 100)("height", 1000)));

        return node(scrollViewDescriptor_, tag, folly::dynamic::object("width", 100)("height", 100),
                    std::move(content));
    }

    std::shared_ptr<react_native_linux::DimensionsSource> dimensions_{
        std::make_shared<react_native_linux::DimensionsSource>()};
    std::shared_ptr<const facebook::react::ContextContainer> contextContainer_{
        std::make_shared<facebook::react::ContextContainer>()};
    std::shared_ptr<facebook::react::UIManager> uiManager_;
    std::shared_ptr<LinuxMountingManager> mountingManager_{std::make_shared<LinuxMountingManager>()};
    std::unique_ptr<InputDispatcher> dispatcher_;
    int hardwareBackPresses_{0};

private:
    std::shared_ptr<std::vector<std::string>> events_{std::make_shared<std::vector<std::string>>()};
    std::shared_ptr<const facebook::react::EventDispatcher> eventDispatcher_{
        react_native_linux::makeListeningEventDispatcher([events = events_](const facebook::react::RawEvent& event) {
            const std::shared_ptr<const facebook::react::ShadowNodeFamily> family = event.shadowNodeFamily.lock();

            events->push_back(std::to_string(family->getTag()) + ":" + event.type);

            return true;
        })};
    ComponentDescriptorParameters parameters_{
        .eventDispatcher = eventDispatcher_, .contextContainer = contextContainer_, .flavor = nullptr};

protected:
    facebook::react::ViewComponentDescriptor viewDescriptor_{parameters_};
    facebook::react::ShadowTree* shadowTree_{nullptr};

private:
    react_native_linux::SwitchComponentDescriptor switchDescriptor_{parameters_};
    react_native_linux::TextInputComponentDescriptor fieldDescriptor_{parameters_};
    react_native_linux::ModalHostComponentDescriptor modalDescriptor_{parameters_};
    facebook::react::ScrollViewComponentDescriptor scrollViewDescriptor_{parameters_};
    react_native_linux::PassThroughShadowTreeDelegate shadowTreeDelegate_;
};

TEST_F(ModalFocusTest, PresentingMovesFocusInsideAndTabCyclesOnlyThere) {
    present({field(kFieldTag), button(kInvokerTag)});
    focus(kInvokerTag);
    takeEvents();

    present(
        {field(kFieldTag), button(kInvokerTag), modal(kModalTag, {button(kFirstButtonTag), button(kSecondButtonTag)})});
    dispatcher_->dispatch({keyPress("Tab"), keyPress("Tab"), keyPress("Tab", true), keyPress("Tab", true)});

    EXPECT_EQ(takeFocusedTags(), (std::vector<Tag>{kFirstButtonTag, kSecondButtonTag, kFirstButtonTag, kSecondButtonTag,
                                                   kFirstButtonTag}));
}

/** Everything a commit alone can do to focus, with no input in the frame that notices it (#994). */
class FocusAcrossCommitsTest : public ModalFocusTest {
protected:
    std::shared_ptr<const ShadowNode> container(ChildList children, folly::dynamic props = folly::dynamic::object()) {
        return node(viewDescriptor_, kContainerTag, std::move(props), std::move(children));
    }

    /** Focuses the button inside the container, then commits `children` and runs a frame without input. */
    void replaceFocusedTreeWith(ChildList children) {
        present({container({button(kInvokerTag)})});
        focus(kInvokerTag);
        takeEvents();
        present(std::move(children));
        dispatcher_->dispatch({});
    }

    /** As `replaceFocusedTreeWith`, but as React commits a prop change: the same families, cloned. */
    void cloneFocusedTreeWith(folly::dynamic containerProps, folly::dynamic buttonProps) {
        present({container({button(kInvokerTag)})});
        focus(kInvokerTag);
        takeEvents();

        const auto mounted = shadowTree_->getCurrentRevision().rootShadowNode->getChildren().front();
        const auto clone = cloneWithProps(*mounted->getChildren().front(), std::move(buttonProps));

        present(
            {cloneWithProps(*mounted, std::move(containerProps), std::make_shared<const ChildList>(ChildList{clone}))});
        dispatcher_->dispatch({});
    }

    std::shared_ptr<const ShadowNode> cloneWithProps(const ShadowNode& shadowNode, folly::dynamic props,
                                                     std::shared_ptr<const ChildList> children = nullptr) {
        return shadowNode.clone(
            {.props = viewDescriptor_.cloneProps(facebook::react::PropsParserContext{kSurfaceId, *contextContainer_},
                                                 shadowNode.getProps(), facebook::react::RawProps{std::move(props)}),
             .children = std::move(children)});
    }

    static constexpr Tag kContainerTag = 60;
    const std::vector<std::string> blurOnly_{"21:topBlur"};
};

TEST_F(FocusAcrossCommitsTest, UnmountingTheFocusedNodeBlursIt) {
    replaceFocusedTreeWith({container({})});

    EXPECT_EQ(takeEvents(), blurOnly_);
}

TEST_F(FocusAcrossCommitsTest, HidingTheFocusedNodeBlursIt) {
    cloneFocusedTreeWith(folly::dynamic::object(), folly::dynamic::object("display", "none"));

    EXPECT_EQ(takeEvents(), blurOnly_);
}

TEST_F(FocusAcrossCommitsTest, HidingAnAncestorOfTheFocusedNodeBlursIt) {
    cloneFocusedTreeWith(folly::dynamic::object("display", "none"), folly::dynamic::object());

    EXPECT_EQ(takeEvents(), blurOnly_);
}

TEST_F(FocusAcrossCommitsTest, DisablingTheFocusedNodeBlursIt) {
    cloneFocusedTreeWith(folly::dynamic::object(),
                         folly::dynamic::object("accessibilityState", folly::dynamic::object("disabled", true)));

    EXPECT_EQ(takeEvents(), blurOnly_);
}

TEST_F(FocusAcrossCommitsTest, MovingTheFocusedNodeToAnotherParentKeepsItsFocus) {
    replaceFocusedTreeWith({container({}), button(kInvokerTag)});
    dispatcher_->dispatch({keyPress("Enter")});

    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"21:topKeyDown", "21:topClick"}));
}

/** Space activates a button and not a link, so a stale clone would still click. */
TEST_F(FocusAcrossCommitsTest, TheFocusedNodeAnswersWithItsNewestProps) {
    cloneFocusedTreeWith(folly::dynamic::object(), folly::dynamic::object("accessibilityRole", "link"));
    dispatcher_->dispatch({keyPress(" ")});

    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"21:topKeyDown"}));
}

TEST_F(FocusAcrossCommitsTest, TabFollowsTheOrderOfTheNewestCommit) {
    const std::shared_ptr<const ShadowNode> first = button(kFirstButtonTag);
    const std::shared_ptr<const ShadowNode> focused = button(kInvokerTag);
    const std::shared_ptr<const ShadowNode> second = button(kSecondButtonTag);

    present({first, focused, second});
    focus(kInvokerTag);
    present({second, focused, first});
    dispatcher_->dispatch({});
    takeEvents();

    dispatcher_->dispatch({keyPress("Tab")});

    EXPECT_EQ(takeFocusedTags(), (std::vector<Tag>{kFirstButtonTag}));
}

TEST_F(FocusAcrossCommitsTest, APressFocusesANodeFromTheNewestCommit) {
    present({button(kFirstButtonTag)});
    dispatcher_->dispatch({});
    present({button(kFirstButtonTag), button(kSecondButtonTag)});
    dispatcher_->dispatch({press(50, 60)});

    EXPECT_EQ(takeFocusedTags(), (std::vector<Tag>{kSecondButtonTag}));
}

TEST_F(FocusAcrossCommitsTest, TheFirstKeyReachesAFieldTheSameFrameMounted) {
    present({button(kInvokerTag)});
    dispatcher_->dispatch({});
    present({field(kFieldTag), button(kInvokerTag)});
    dispatcher_->dispatch({keyPress("Tab"), keyPress("a")});
    dispatcher_->finishInputFrame();

    const std::vector<std::string> events = takeEvents();

    EXPECT_EQ(std::count(events.begin(), events.end(), "20:topChange"), 1);
}

/** The focusable list must not keep the previous tree's nodes alive until something reads it again. */
TEST_F(FocusAcrossCommitsTest, ACommitReleasesTheListOfTheTreeBeforeIt) {
    const std::shared_ptr<const ShadowNode> focused = button(kFirstButtonTag);

    present({focused, button(kSecondButtonTag)});
    dispatcher_->dispatch({keyPress("Tab")});

    const std::weak_ptr<const ShadowNode> dropped =
        shadowTree_->getCurrentRevision().rootShadowNode->getChildren().back();

    present({focused});
    dispatcher_->dispatch({});

    EXPECT_TRUE(dropped.expired());
}

/** A native stack hides the screen below with `display: none` and shows the same views again on a pop (#1025). */
class FocusAcrossScreensTest : public FocusAcrossCommitsTest {
protected:
    static constexpr Tag kFirstScreenTag = 70;
    static constexpr Tag kSecondScreenTag = 71;
    static constexpr Tag kThirdScreenTag = 72;

    std::shared_ptr<const ShadowNode> screen(Tag tag, ChildList children) {
        return view(tag, folly::dynamic::object(), std::move(children));
    }

    std::shared_ptr<const ShadowNode> covered(const std::shared_ptr<const ShadowNode>& shadowNode) {
        return cloneWithProps(*shadowNode, folly::dynamic::object("display", "none"));
    }

    std::shared_ptr<const ShadowNode> shown(const std::shared_ptr<const ShadowNode>& shadowNode) {
        return cloneWithProps(*shadowNode, folly::dynamic::object("display", "flex"));
    }

    std::vector<Tag> commitAndTakeFocusedTags(ChildList children) {
        present(std::move(children));
        dispatcher_->dispatch({});

        return takeFocusedTags();
    }

    const std::shared_ptr<const ShadowNode> first_{screen(kFirstScreenTag, {field(kFieldTag)})};
    const std::shared_ptr<const ShadowNode> second_{screen(kSecondScreenTag, {field(kModalFieldTag)})};
};

TEST_F(FocusAcrossScreensTest, EachScreenGetsItsFocusBackAsTheStackPops) {
    const auto third = screen(kThirdScreenTag, {button(kSecondButtonTag)});

    present({first_});
    focus(kFieldTag);
    present({covered(first_), second_});
    focus(kModalFieldTag);
    present({covered(first_), covered(second_), third});
    dispatcher_->dispatch({});
    takeEvents();

    EXPECT_EQ(commitAndTakeFocusedTags({covered(first_), shown(second_)}), (std::vector<Tag>{kModalFieldTag}));
    EXPECT_EQ(commitAndTakeFocusedTags({shown(first_)}), (std::vector<Tag>{kFieldTag}));
    EXPECT_EQ(commitAndTakeFocusedTags({shown(first_)}), (std::vector<Tag>{}));
}

TEST_F(FocusAcrossScreensTest, TheHolderLeavingInTheSameCommitDoesNotKeepFocusFromTheScreenBelow) {
    const auto above = screen(kSecondScreenTag, {button(kSecondButtonTag)});

    present({first_});
    focus(kFieldTag);
    present({covered(first_), above});
    focus(kSecondButtonTag);
    takeEvents();
    present({shown(first_)});
    dispatcher_->dispatch({keyPress("a")});

    const std::vector<std::string> events = takeEvents();

    EXPECT_EQ(std::count(events.begin(), events.end(), "20:topFocus"), 1);
    EXPECT_EQ(std::count(events.begin(), events.end(), "20:topKeyPress"), 1);
}

TEST_F(FocusAcrossScreensTest, ANodeShownWhileSomethingElseHoldsFocusIsNotFocusedLater) {
    const auto bar = button(kInvokerTag);

    present({first_, bar});
    focus(kFieldTag);
    present({covered(first_), bar});
    focus(kInvokerTag);
    takeEvents();

    EXPECT_EQ(commitAndTakeFocusedTags({shown(first_), bar}), (std::vector<Tag>{}));

    dispatcher_->dispatchCommands({{.tag = kInvokerTag, .name = "blur", .args = folly::dynamic::array()}});

    EXPECT_EQ(commitAndTakeFocusedTags({shown(first_), bar}), (std::vector<Tag>{}));
}

TEST_F(FocusAcrossScreensTest, ABlurFromTheApplicationForgetsAHiddenNode) {
    present({first_});
    focus(kFieldTag);
    present({covered(first_)});
    dispatcher_->dispatchCommands({{.tag = kFieldTag, .name = "blur", .args = folly::dynamic::array()}});
    takeEvents();

    EXPECT_EQ(commitAndTakeFocusedTags({shown(first_)}), (std::vector<Tag>{}));
}

TEST_F(FocusAcrossScreensTest, AnUnmountedNodeIsForgotten) {
    present({first_, second_});
    focus(kFieldTag);
    present({covered(first_), second_});
    dispatcher_->dispatch({});
    present({second_});
    dispatcher_->dispatch({});
    takeEvents();

    EXPECT_EQ(commitAndTakeFocusedTags({shown(first_), second_}), (std::vector<Tag>{}));
}

TEST_F(FocusAcrossScreensTest, AFocusCommandForAHiddenNodeLeavesTheHolderAlone) {
    present({first_});
    focus(kFieldTag);
    present({covered(first_), second_});
    focus(kModalFieldTag);
    takeEvents();
    focus(kFieldTag);

    EXPECT_EQ(takeEvents(), (std::vector<std::string>{}));
}

TEST_F(FocusAcrossScreensTest, TheRingComesBackAsItWas) {
    present({first_});
    dispatcher_->dispatch({keyPress("Tab")});
    present({covered(first_)});
    dispatcher_->dispatch({});
    present({shown(first_)});
    dispatcher_->dispatch({});

    EXPECT_TRUE(drawsFocusRing(kFieldTag));

    dispatcher_->dispatch({press(10, 10)});
    present({covered(first_)});
    dispatcher_->dispatch({});
    present({shown(first_)});
    dispatcher_->dispatch({});

    EXPECT_FALSE(drawsFocusRing(kFieldTag));
}

TEST_F(FocusAcrossScreensTest, RestoringDoesNotScrollTheNodeIntoView) {
    const auto below = view(kContainerTag, folly::dynamic::object("width", 100)("height", 500));
    const auto page = screen(kFirstScreenTag, {scrollView(kPageScrollViewTag, {below, button(kInvokerTag)})});

    present({page});
    dispatcher_->dispatchCommands(
        {{.tag = kInvokerTag, .name = "focus", .args = folly::dynamic::object("preventScroll", true)}});
    present({covered(page)});
    dispatcher_->dispatch({});
    mountingManager_->takeCommands();
    takeEvents();

    EXPECT_EQ(commitAndTakeFocusedTags({shown(page)}), (std::vector<Tag>{kInvokerTag}));
    EXPECT_TRUE(mountingManager_->takeCommands().empty());
}

class ProgrammaticFocusRingTest : public ModalFocusTest {
protected:
    void SetUp() override {
        ModalFocusTest::SetUp();
        present({button(kInvokerTag), button(kFirstButtonTag), field(kFieldTag)});
        dispatcher_->dispatch({});
    }

    bool ringsAfterFocusing(Tag tag) {
        focus(tag);

        return drawsFocusRing(tag);
    }
};

TEST_F(ProgrammaticFocusRingTest, NoInputYetDrawsNoRing) { EXPECT_FALSE(ringsAfterFocusing(kFirstButtonTag)); }

TEST_F(ProgrammaticFocusRingTest, AClickOrATouchAfterAKeyDrawsNoRing) {
    dispatcher_->dispatch({keyPress("a"), press(700, 500)});

    EXPECT_FALSE(ringsAfterFocusing(kFirstButtonTag));

    dispatcher_->dispatch({keyPress("a"), InputEvent{.kind = InputEventKind::TouchDown, .surfacePoint = {700, 500}}});

    EXPECT_FALSE(ringsAfterFocusing(kInvokerTag));
}

TEST_F(ProgrammaticFocusRingTest, AKeyAsTheLastInputDrawsTheRing) {
    dispatcher_->dispatch({press(700, 500), keyPress("a")});

    EXPECT_TRUE(ringsAfterFocusing(kFirstButtonTag));
}

TEST_F(ProgrammaticFocusRingTest, ALoneModifierAfterAClickDrawsNoRing) {
    dispatcher_->dispatch({press(700, 500), keyPress("Shift"), keyPress("Control"), keyPress("Alt"), keyPress("Meta")});

    EXPECT_FALSE(ringsAfterFocusing(kFirstButtonTag));
}

TEST_F(ProgrammaticFocusRingTest, TheRingOfTheFocusedViewCarriesOver) {
    dispatcher_->dispatchCommands(
        {{.tag = kInvokerTag, .name = "focus", .args = folly::dynamic::object("focusVisible", true)}});

    EXPECT_TRUE(ringsAfterFocusing(kFirstButtonTag));
}

TEST_F(ProgrammaticFocusRingTest, AnExplicitFocusVisibleStillWins) {
    dispatcher_->dispatch({keyPress("a")});
    dispatcher_->dispatchCommands(
        {{.tag = kInvokerTag, .name = "focus", .args = folly::dynamic::object("focusVisible", false)}});

    EXPECT_FALSE(drawsFocusRing(kInvokerTag));
}

TEST_F(ProgrammaticFocusRingTest, OptionsInTheCommandHelpersListCount) {
    dispatcher_->dispatch({keyPress("a")});
    dispatcher_->dispatchCommands({{.tag = kInvokerTag,
                                    .name = "focus",
                                    .args = folly::dynamic::array(folly::dynamic::object("focusVisible", false))}});

    EXPECT_EQ(takeFocusedTags(), (std::vector<Tag>{kInvokerTag}));
    EXPECT_FALSE(drawsFocusRing(kInvokerTag));

    dispatcher_->dispatchCommands({{.tag = kFirstButtonTag, .name = "focus", .args = folly::dynamic::array()}});

    EXPECT_TRUE(drawsFocusRing(kFirstButtonTag));
}

TEST_F(ProgrammaticFocusRingTest, TabAfterwardsDrawsTheRing) {
    dispatcher_->dispatch({press(700, 500)});
    focus(kInvokerTag);
    dispatcher_->dispatch({keyPress("Tab")});

    EXPECT_TRUE(drawsFocusRing(kFirstButtonTag));
}

TEST_F(ProgrammaticFocusRingTest, ATextFieldKeepsItsRingAfterAClick) {
    dispatcher_->dispatch({press(700, 500)});

    EXPECT_TRUE(ringsAfterFocusing(kFieldTag));
}

/** `onShow`'s `ref.focus()` and `autoFocus` arrive as commands, which drain after the present and so win. */
TEST_F(ModalFocusTest, AnApplicationFocusAfterThePresentWins) {
    present({button(kInvokerTag), modal(kModalTag, {button(kFirstButtonTag), button(kSecondButtonTag)})});
    focus(kSecondButtonTag);

    EXPECT_EQ(takeFocusedTags(), (std::vector<Tag>{kFirstButtonTag, kSecondButtonTag}));

    focus(kInvokerTag);

    EXPECT_TRUE(takeFocusedTags().empty());
}

TEST_F(ModalFocusTest, DismissingRestoresFocusToTheInvokerThroughANestedModal) {
    present({button(kInvokerTag)});
    focus(kInvokerTag);
    present({button(kInvokerTag), modal(kModalTag, {button(kFirstButtonTag), button(kSecondButtonTag)})});
    dispatcher_->dispatch({keyPress("Tab")});
    present({button(kInvokerTag), modal(kModalTag, {button(kFirstButtonTag), button(kSecondButtonTag),
                                                    modal(kNestedModalTag, {button(kNestedButtonTag)})})});
    dispatcher_->dispatch({});
    present({button(kInvokerTag), modal(kModalTag, {button(kFirstButtonTag), button(kSecondButtonTag)})});
    dispatcher_->dispatch({});
    present({button(kInvokerTag)});
    dispatcher_->dispatch({});

    EXPECT_EQ(takeFocusedTags(), (std::vector<Tag>{kInvokerTag, kFirstButtonTag, kSecondButtonTag, kNestedButtonTag,
                                                   kSecondButtonTag, kInvokerTag}));
}

/** The trap filters focus only: the field beneath is still a mounted field, so its draft survives the modal. */
TEST_F(ModalFocusTest, AFieldBeneathKeepsItsBufferAcrossPresentAndDismiss) {
    present({field(kFieldTag)});
    focus(kFieldTag);
    dispatcher_->dispatch({keyPress("a"), keyPress("b")});
    dispatcher_->finishInputFrame();

    present({field(kFieldTag), modal(kModalTag, {button(kFirstButtonTag)})});
    dispatcher_->dispatch({});
    present({field(kFieldTag)});
    dispatcher_->dispatch({});
    takeEvents();

    // An emptied buffer would have nothing to delete, and a deletion that changes nothing emits no `change`.
    dispatcher_->dispatch({keyPress("Backspace")});
    dispatcher_->finishInputFrame();

    EXPECT_EQ(takeEvents(),
              (std::vector<std::string>{"20:topKeyDown", "20:topKeyPress", "20:topChange", "20:topSelectionChange"}));
}

TEST_F(ModalFocusTest, EscapeIsTheTopmostModalsCloseRequestAndNotABackPress) {
    present({modal(kModalTag, {field(kModalFieldTag), modal(kNestedModalTag, {button(kNestedButtonTag)})})});
    dispatcher_->dispatch({});
    takeEvents();

    dispatcher_->dispatch({keyPress("Escape"), InputEvent{.kind = InputEventKind::KeyRelease, .key = "Escape"}});

    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"51:topKeyDown", "50:topRequestClose", "51:topKeyUp"}));
    EXPECT_EQ(hardwareBackPresses_, 0);
}

/** A focused field inside the modal does not blur on Escape: the modal takes it, as Android's dialog takes back. */
TEST_F(ModalFocusTest, EscapeInAFieldInsideTheModalClosesTheModalAndKeepsTheField) {
    present({modal(kModalTag, {field(kModalFieldTag)})});
    dispatcher_->dispatch({});
    takeEvents();

    dispatcher_->dispatch({keyPress("Escape")});

    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"43:topKeyDown", "40:topRequestClose"}));
}

TEST_F(ModalFocusTest, EscapeWhileComposingDoesNotCloseTheModal) {
    present({modal(kModalTag, {field(kModalFieldTag)})});
    dispatcher_->dispatch({InputEvent{.kind = InputEventKind::ImePreedit, .text = "k"}});
    dispatcher_->finishInputFrame();
    takeEvents();

    dispatcher_->dispatch({keyPress("Escape")});

    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"43:topKeyDown"}));
}

TEST_F(ModalFocusTest, PresentingCancelsATouchBeneathAndIgnoresItsRelease) {
    present({button(kInvokerTag)});
    dispatcher_->dispatch({{.kind = InputEventKind::TouchDown, .surfacePoint = {10, 10}, .touchId = 2}});
    takeEvents();

    presentModalOverInvoker();
    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"21:topPointerCancel", "21:topTouchCancel"}));

    dispatcher_->dispatch({{.kind = InputEventKind::TouchUp, .touchId = 2}});
    EXPECT_TRUE(takeEvents().empty());
}

TEST_F(ModalFocusTest, PresentingCancelsAPressBeneath) {
    present({button(kInvokerTag)});
    dispatcher_->dispatch({InputEvent{.kind = InputEventKind::PointerButtonPress, .surfacePoint = {.x = 10, .y = 10}}});
    takeEvents();

    presentModalOverInvoker();

    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"21:topTouchCancel", "21:topBlur"}));
}

/** Enter clicks its control again while it is held, as in browsers; Space clicks once. */
TEST_F(ModalFocusTest, AHeldKeyRepeatsItsClickForEnterOnly) {
    present({button(kInvokerTag)});
    focus(kInvokerTag);
    takeEvents();

    dispatcher_->dispatch({keyPress("Enter"), keyRepeat("Enter")});
    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"21:topKeyDown", "21:topClick", "21:topKeyDown", "21:topClick"}));

    dispatcher_->dispatch({keyPress(" "), keyRepeat(" ")});
    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"21:topKeyDown", "21:topClick", "21:topKeyDown"}));
}

/** The key that opened a modal, or unmounted its button, stays down over a control that took focus since (#861). */
TEST_F(ModalFocusTest, AHeldKeyActivatesNothingThatTookFocusSinceItWentDown) {
    for (const std::string key : {"Enter", " "}) {
        present({button(kInvokerTag)});
        focus(kInvokerTag);
        takeEvents();
        dispatcher_->dispatch({keyPress(key)});
        EXPECT_EQ(takeEvents(), (std::vector<std::string>{"21:topKeyDown", "21:topClick"}));

        present({modal(kModalTag, {toggle(kFirstButtonTag)})});
        dispatcher_->dispatch({keyRepeat(key), keyPress("Shift"), keyRepeat(key),
                               InputEvent{.kind = InputEventKind::KeyRelease, .key = key}});
        EXPECT_EQ(takeEvents(), (std::vector<std::string>{"21:topBlur", "41:topFocus", "41:topKeyDown", "41:topKeyDown",
                                                          "41:topKeyDown", "41:topKeyUp"}));

        dispatcher_->dispatch({keyPress(key)});
        EXPECT_EQ(takeEvents(), (std::vector<std::string>{"41:topKeyDown", "41:topClick", "41:topChange"}));
    }
}

/** A button held through a modal's present and dismissal clicks nothing when it is released over its control. */
TEST_F(ModalFocusTest, APressHeldThroughAModalClicksNothingOnRelease) {
    present({button(kInvokerTag)});
    dispatcher_->dispatch({press(10, 10)});
    presentModalOverInvoker();
    present({button(kInvokerTag)});
    dispatcher_->dispatch({});
    takeEvents();

    dispatcher_->dispatch(
        {InputEvent{.kind = InputEventKind::PointerButtonRelease, .surfacePoint = {.x = 10, .y = 10}}});

    const std::vector<std::string> events = takeEvents();

    EXPECT_EQ(std::count(events.begin(), events.end(), "21:topPointerUp"), 1);
    EXPECT_EQ(std::count(events.begin(), events.end(), "21:topClick"), 0);
}

/** A modal declared inside the page's `<ScrollView>` still never scrolls it, by key or by focus. */
TEST_F(ModalFocusTest, KeysScrollOnlyInsideTheTopmostModal) {
    present({scrollView(kPageScrollViewTag, {modal(kModalTag, {button(kFirstButtonTag)})})});
    dispatcher_->dispatch({});
    mountingManager_->takeCommands();

    dispatcher_->dispatch({keyPress("PageDown")});

    EXPECT_TRUE(mountingManager_->takeCommands().empty());

    present({scrollView(kPageScrollViewTag), modal(kModalTag, {scrollView(kModalScrollViewTag)})});
    dispatcher_->dispatch({keyPress("PageDown")});

    const std::vector<react_native_linux::SceneCommand> commands = mountingManager_->takeCommands();

    ASSERT_EQ(commands.size(), 1U);
    EXPECT_EQ(commands[0].tag, kModalScrollViewTag);
}

/** The shadow tree's own hit test would find the page's content first, because the modal is declared inside it. */
TEST_F(ModalFocusTest, TheWheelOverAModalScrollsOnlyInsideIt) {
    ScrollController controller(uiManager_, mountingManager_, kSurfaceId, [](Tag) { return false; });
    const InputEvent wheel{.kind = InputEventKind::PointerScrollDiscrete,
                           .surfacePoint = {.x = 50, .y = 50},
                           .scrollAxis = react_native_linux::ScrollAxisKind::Vertical,
                           .scrollAmount = 1.0};

    present({scrollView(kPageScrollViewTag, {modal(kModalTag, {})})});
    controller.dispatch({wheel});
    controller.advance(16.0);

    EXPECT_TRUE(takeEvents().empty());

    present({scrollView(kPageScrollViewTag, {modal(kModalTag, {scrollView(kModalScrollViewTag)})})});
    controller.dispatch({wheel});
    controller.advance(16.0);

    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"44:topScroll", "44:topMomentumScrollBegin"}));
}

/**
 * A nested dismissal committed and not yet mounted: the scene still presents the inner modal, the committed tree no
 * longer holds it. Nothing settles until the mount, which restores one level, and an uncovered modal is no present.
 */
TEST_F(ModalFocusTest, ANestedDismissalSettlesAtItsMountAndRestoresOneLevel) {
    present({button(kInvokerTag)});
    focus(kInvokerTag);
    present({button(kInvokerTag), outerModal({})});
    dispatcher_->dispatch({keyPress("Tab"), press(10, 50)});
    present({button(kInvokerTag), outerModal({modal(kNestedModalTag, {button(kNestedButtonTag)})})});
    dispatcher_->dispatch({press(10, 10)});
    takeEvents();

    commit({button(kInvokerTag), outerModal({})});
    dispatcher_->dispatch({keyPress("Escape")});

    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"51:topKeyDown"}));

    mount();
    dispatcher_->dispatch({});

    EXPECT_EQ(takeFocusedTags(), (std::vector<Tag>{kSecondButtonTag}));
    EXPECT_EQ(hardwareBackPresses_, 0);
}

TEST_F(ModalFocusTest, AReleaseDuringDismissalReachesThePageWithoutActivatingTheRemovedControl) {
    for (const auto& control : ChildList{button(kFirstButtonTag), toggle(kSecondButtonTag)}) {
        present({button(kInvokerTag), modal(kModalTag, {control})});
        dispatcher_->dispatch({press(10, 10)});
        const auto started = takeEvents();
        ASSERT_EQ(std::count(started.begin(), started.end(), std::to_string(control->getTag()) + ":topPointerDown"), 1);

        commit({button(kInvokerTag)});
        dispatcher_->dispatch({{.kind = InputEventKind::PointerMotion, .surfacePoint = {10, 10}},
                               {.kind = InputEventKind::PointerButtonRelease, .surfacePoint = {10, 10}}});
        const auto ended = takeEvents();
        EXPECT_EQ(std::count(ended.begin(), ended.end(), "21:topPointerMove"), 1);
        EXPECT_EQ(std::count(ended.begin(), ended.end(), "21:topPointerUp"), 1);
        for (const auto& event : ended) {
            EXPECT_FALSE(event.ends_with(":topClick") || event.ends_with(":topChange"));
        }
        mount();
        dispatcher_->dispatch({});
        takeEvents();
    }
}

TEST_F(ModalFocusTest, TouchEndsOnTheSurvivingModalBetweenDismissalCommitAndMount) {
    present({outerModal({modal(kNestedModalTag, {button(kNestedButtonTag)})})});
    dispatcher_->dispatch({{.kind = InputEventKind::TouchDown, .surfacePoint = {10, 10}, .touchId = 2}});
    const auto started = takeEvents();
    ASSERT_EQ(std::count(started.begin(), started.end(), "51:topTouchStart"), 1);

    commit({outerModal({})});
    dispatcher_->dispatch({{.kind = InputEventKind::TouchUp, .touchId = 2}});
    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"40:topPointerUp", "40:topTouchMove", "40:topTouchEnd"}));
    dispatcher_->dispatch({{.kind = InputEventKind::TouchDown, .surfacePoint = {10, 10}, .touchId = 2},
                           {.kind = InputEventKind::TouchUp, .touchId = 2},
                           press(10, 10)});
    EXPECT_TRUE(takeEvents().empty());
    mount();
    dispatcher_->dispatch({});
    const auto settled = takeEvents();
    EXPECT_EQ(std::count(settled.begin(), settled.end(), "40:topTouchEnd"), 0);
}

TEST_F(ModalFocusTest, PresentingANestedModalCancelsThePressBeneathItOnceAndItsDismissalCancelsNothing) {
    present({outerModal({})});
    dispatcher_->dispatch({press(10, 50)});
    present({outerModal({modal(kNestedModalTag, {button(kNestedButtonTag)})})});
    dispatcher_->dispatch({press(10, 10)});
    commit({outerModal({})});
    dispatcher_->dispatch({});
    mount();
    dispatcher_->dispatch({});

    const std::vector<std::string> events = takeEvents();

    EXPECT_EQ(std::count(events.begin(), events.end(), "42:topTouchCancel"), 1);
    EXPECT_EQ(std::count(events.begin(), events.end(), "51:topTouchCancel"), 0);
}

/** Between a dismissal's commit and its mount the scene still covers the page: Escape and the wheel reach nothing. */
TEST_F(ModalFocusTest, EscapeAndTheWheelReachNothingBetweenADismissalsCommitAndItsMount) {
    ScrollController controller(uiManager_, mountingManager_, kSurfaceId, [](Tag) { return false; });

    present({scrollView(kPageScrollViewTag, {modal(kModalTag, {button(kFirstButtonTag)})})});
    dispatcher_->dispatch({});
    takeEvents();

    commit({scrollView(kPageScrollViewTag)});
    dispatcher_->dispatch({keyPress("Escape")});
    controller.dispatch({wheelAt(50, 50)});
    controller.advance(16.0);

    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"41:topKeyDown"}));
    EXPECT_EQ(hardwareBackPresses_, 0);

    mount();
    dispatcher_->dispatch({keyPress("Escape")});
    controller.dispatch({wheelAt(50, 50)});
    controller.advance(16.0);

    EXPECT_EQ(hardwareBackPresses_, 1);
    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"41:topBlur", "30:topScroll", "30:topMomentumScrollBegin"}));
}

/** `onShow` follows a submitted frame: a failed draw leaves it for the next, and it fires once. */
TEST_F(ModalFocusTest, OnShowWaitsForASubmittedFrameAndFiresOnce) {
    present({modal(kModalTag, {})});

    EXPECT_TRUE(mountingManager_->takeShownOverlays().empty());

    mountingManager_->takeFrame();
    mountingManager_->takeFrame();

    EXPECT_EQ(mountingManager_->takeShownOverlays().size(), 1U);
    EXPECT_TRUE(mountingManager_->takeShownOverlays().empty());
}

/**
 * Fabric moves a reordered or reparented node with a remove and an insert. That is no second show, whether the move
 * lands before the modal's first frame or after it.
 */
TEST_F(ModalFocusTest, AMovedModalIsShownOnce) {
    const facebook::react::ShadowView moved{*modal(kModalTag, {})};
    const auto move = [this, &moved]() {
        mountingManager_->executeMount(kSurfaceId,
                                       facebook::react::MountingTransaction{
                                           kSurfaceId,
                                           1,
                                           {facebook::react::ShadowViewMutation::RemoveMutation(kSurfaceId, moved, 0),
                                            facebook::react::ShadowViewMutation::InsertMutation(kSurfaceId, moved, 1)},
                                           facebook::react::TransactionTelemetry{}});
        mountingManager_->takeFrame();
    };

    present({modal(kModalTag, {}), button(kInvokerTag)});
    move();

    EXPECT_EQ(mountingManager_->takeShownOverlays().size(), 1U);

    move();

    EXPECT_TRUE(mountingManager_->takeShownOverlays().empty());
}

TEST_F(ModalFocusTest, AModalDismissedBeforeAnyFrameIsSubmittedIsNeverShown) {
    present({modal(kModalTag, {})});
    present({});
    present({modal(kNestedModalTag, {})});
    mountingManager_->takeFrame();
    present({});

    EXPECT_TRUE(mountingManager_->takeShownOverlays().empty());
}

// #790: `keyDownEvents` claims a key from the platform's own answer to it.

InputEvent claimable(const std::string& key, react_native_linux::InputModifiers modifiers = {}) {
    return InputEvent{.kind = InputEventKind::KeyPress, .key = key, .code = key, .modifiers = modifiers};
}

folly::dynamic claiming(const std::string& code) {
    return folly::dynamic::object("accessible", true)("width", 200)("height", 40)(
        "keyDownEvents", folly::dynamic::array(folly::dynamic::object("code", code)));
}

TEST_F(ModalFocusTest, AClaimedTabStaysAndAnUnclaimedModifierStillTraverses) {
    present({view(kFirstButtonTag, claiming("Tab")), button(kSecondButtonTag)});
    focus(kFirstButtonTag);
    takeEvents();

    dispatcher_->dispatch({claimable("Tab")});

    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"41:topKeyDown"}));

    dispatcher_->dispatch({claimable("Tab", {.control = true})});

    EXPECT_EQ(takeFocusedTags(), (std::vector<Tag>{kSecondButtonTag}));
}

TEST_F(ModalFocusTest, ARemovedClaimGivesTheKeyBackToThePlatform) {
    folly::dynamic props = claiming("Escape");
    props["keyDownEvents"].push_back(false);
    present({view(kFirstButtonTag, std::move(props))});
    focus(kFirstButtonTag);
    dispatcher_->dispatch({claimable("Escape")});

    EXPECT_EQ(hardwareBackPresses_, 0);

    present({button(kFirstButtonTag)});
    dispatcher_->dispatch({claimable("Escape")});

    EXPECT_EQ(hardwareBackPresses_, 1);
}

TEST_F(ModalFocusTest, AnAncestorsClaimKeepsEscapeInsideItFromGoingBack) {
    present({view(kContainerTag, claiming("Escape"), {button(kFirstButtonTag)})});
    focus(kFirstButtonTag);

    dispatcher_->dispatch({claimable("Escape")});

    EXPECT_EQ(hardwareBackPresses_, 0);
}

TEST_F(ModalFocusTest, AClaimedEscapeInsideAModalDoesNotCloseIt) {
    presentSettled(modal(kModalTag, {view(kContainerTag, claiming("Escape"), {button(kFirstButtonTag)})}));
    focus(kFirstButtonTag);
    takeEvents();

    dispatcher_->dispatch({claimable("Escape")});

    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"41:topKeyDown"}));
}

TEST_F(ModalFocusTest, AClaimAroundAModalDoesNotReachInsideIt) {
    presentSettled(view(kContainerTag, claiming("Escape"), {modal(kModalTag, {button(kFirstButtonTag)})}));

    dispatcher_->dispatch({claimable("Escape")});

    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"41:topKeyDown", "40:topRequestClose"}));
}

TEST_F(ModalFocusTest, AFieldEditsBeforeAnAncestorsClaimAndNotBeforeItsOwn) {
    present({view(kContainerTag, claiming("Escape"), {field(kFieldTag)})});
    focus(kFieldTag);
    takeEvents();

    dispatcher_->dispatch({claimable("Escape")});

    const std::vector<std::string> events = takeEvents();

    EXPECT_NE(std::ranges::find(events, "20:topBlur"), events.end());
    EXPECT_EQ(hardwareBackPresses_, 0);

    present({field(kFieldTag, claiming("Escape"))});
    focus(kFieldTag);
    takeEvents();
    dispatcher_->dispatch({claimable("Escape")});

    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"20:topKeyDown"}));
}

} // namespace
