#include "FabricHost.h"
#include "I18n.h"
#include "OnJavaScriptThread.h"
#include "ReactHost.h"

#include <chrono>
#include <cxxreact/JSBigString.h>
#include <exception>
#include <gtest/gtest.h>
#include <memory>
#include <string>

#include <react/renderer/components/view/ViewShadowNode.h>
#include <react/renderer/uimanager/UIManagerBinding.h>

namespace react_native_linux {
namespace {

constexpr facebook::react::Tag kPanelTag = 2;
constexpr facebook::react::Size kInitialSize{.width = 400, .height = 300};
constexpr int kThemeChanges = 63;

constexpr char kLinkedPanel[] = R"JAVASCRIPT(
const error = globalThis.nativeModuleProxy.NitroModules.install();
if (error !== undefined) throw new Error(error);
const nitro = globalThis.NitroModulesProxy;
const styles = nitro.createHybridObject('UnistylesStyleSheet');
const themes = nitro.createHybridObject('UnistylesRuntime');
const registry = nitro.createHybridObject('UnistylesShadowRegistry');
styles.jsMethods = {processColor: color => color, parseBoxShadowString: () => []};
styles.init({trackDependencies: true});
styles.configure({
  themes: {day: {height: 40, opacity: 0.25}, night: {height: 80, opacity: 0.75}},
  settings: {initialTheme: 'day'},
});
const panel = styles.create(panelStyles).panel;
const fabric = globalThis.nativeFabricUIManager;
globalThis.handle = {stateNode: {}};
const view = fabric.createNode(2, 'View', 1, {
  collapsable: false, height: panel.height, opacity: panel.opacity,
}, globalThis.handle);
globalThis.handle.stateNode.node = view;
const children = fabric.createChildSet();
fabric.appendChildToSet(children, view);
fabric.completeRoot(1, children);
registry.link(view, [panel]);
globalThis.toggleTheme = () => {
  themes.setTheme(themes.themeName === 'day' ? 'night' : 'day');
  return themes.themeName === 'night';
};
globalThis.toggleDirection = () => {
  globalThis.nativeModuleProxy.I18nManager.forceRTL(!themes.rtl);
  return themes.rtl;
};
globalThis.checkRegistry = () => {
  const report = registry.verify();
  if (report.linked !== 1 || report.checked !== 1 || report.errors.length || report.mismatches.length) {
    throw new Error(JSON.stringify(report));
  }
  if (!registry.takeCommittedInstanceHandles().includes(globalThis.handle)) throw new Error('Missing panel handle');
  if (registry.takeCommittedInstanceHandles().length !== 0) throw new Error('Handles were not drained');
  registry.refreshReactNodes([view], true);
  const nodes = [view, fabric.createNode(4, 'View', 1, {}, {stateNode: {}})];
  const skipped = registry.refreshReactNodes(nodes, false);
  if (skipped.length !== 1 || skipped[0] !== 1) throw new Error('Expected only the unmounted node to be skipped');
  if (registry.refreshReactNodes(nodes, true).length !== 0) throw new Error('Expected no skipped nodes');
  registry.suspend(view);
  if (registry.verify().suspended !== 1) throw new Error('Panel was not suspended');
  registry.setScopedTheme(themes.themeName);
  registry.link(view, [panel]);
  registry.setScopedTheme(undefined);
  if (registry.verify().pendingUpdates !== 1) throw new Error('Missing scoped update');
  registry.flush();
  if (registry.verify().pendingUpdates !== 0) throw new Error('Scoped update was not flushed');
  registry.unlink(view);
  if (registry.verify().linked !== 0) throw new Error('Panel was not unlinked');
  return true;
};
)JAVASCRIPT";

struct CommittedPanel {
    facebook::react::Tag tag;
    facebook::react::Rect frame;
    float opacity;
};

class UnistylesStressTest : public testing::Test {
protected:
    void loadPanel(const std::string& styles) {
        host_.dimensions()->configure(kInitialSize.width, kInitialSize.height, 1);
        const auto script = "const panelStyles = " + styles + ";\n" + kLinkedPanel;
        host_.loadScript(std::make_unique<facebook::react::JSBigStdString>(script), "UnistylesStressTest.js");
    }

    bool call(const char* name) {
        return onJavaScriptThread<bool>(host_, [name](facebook::jsi::Runtime& runtime) {
            try {
                return runtime.global().getPropertyAsFunction(runtime, name).call(runtime).asBool();
            } catch (const std::exception& error) {
                ADD_FAILURE() << error.what();
                return false;
            }
        });
    }

    void TearDown() override {
        fabric_.stopSurface();
        host_.drainJavaScriptThread();
    }

    ReactHost host_;
    FabricHost fabric_{host_, kInitialSize};
};

TEST_F(UnistylesStressTest, ForcedDirectionUpdatesAMountedStyleThatOnlyReadsRtl) {
    host_.i18n().allowRightToLeft(false);
    loadPanel("(_, rt) => ({panel: {height: rt.rtl ? 80 : 40, opacity: rt.rtl ? 0.75 : 0.25}})");
    ASSERT_TRUE(host_.runUntilQuiescent(std::chrono::seconds(5)));
    ASSERT_FALSE(host_.hasReportedFatalError());
    const auto initial = fabric_.visualTreeNodes();
    ASSERT_TRUE(initial.contains(kPanelTag));
    EXPECT_EQ(initial.at(kPanelTag).opacity, 0.25F);

    for (const bool rtl : {true, false}) {
        ASSERT_EQ(call("toggleDirection"), rtl);
        ASSERT_TRUE(host_.runUntilQuiescent(std::chrono::seconds(5)));
        ASSERT_FALSE(host_.hasReportedFatalError());
        const auto mounted = fabric_.visualTreeNodes();
        ASSERT_TRUE(mounted.contains(kPanelTag));
        const auto& panel = mounted.at(kPanelTag);
        EXPECT_EQ(panel.layoutMetrics.frame.size.height, rtl ? 80.0F : 40.0F);
        EXPECT_EQ(panel.opacity, rtl ? 0.75F : 0.25F);
    }
    host_.i18n().allowRightToLeft(true);
}

TEST_F(UnistylesStressTest, ResizingDuringThemeCommitsLeavesTheMountedViewAtTheFinalShadowRevision) {
    loadPanel("theme => ({panel: {height: theme.height, opacity: theme.opacity}})");
    ASSERT_TRUE(host_.runUntilQuiescent(std::chrono::seconds(5)));
    ASSERT_FALSE(host_.hasReportedFatalError());
    const auto initial = fabric_.visualTreeNodes();
    ASSERT_TRUE(initial.contains(kPanelTag));
    ASSERT_EQ(initial.at(kPanelTag).opacity, 0.25F);

    // setTheme queues the stylesheet commit on JS. Resize on the frame thread without waiting for that commit.
    for (int step = 1; step <= kThemeChanges; ++step) {
        ASSERT_EQ(call("toggleTheme"), step % 2 == 1);
        const float width = kInitialSize.width + static_cast<float>(step);
        host_.dimensions()->configure(width, kInitialSize.height, 1);
        fabric_.setSurfaceSize({.width = width, .height = kInitialSize.height}, 1.0F);
        host_.publishPendingDimensions();
    }

    ASSERT_TRUE(host_.runUntilQuiescent(std::chrono::seconds(5)));
    ASSERT_FALSE(host_.hasReportedFatalError());
    const auto committed = onJavaScriptThread<CommittedPanel>(host_, [](facebook::jsi::Runtime& runtime) {
        CommittedPanel result{};
        const auto binding = facebook::react::UIManagerBinding::getBinding(runtime);
        const auto& trees = binding->getUIManager().getShadowTreeRegistry();
        trees.visit(1, [&result](const facebook::react::ShadowTree& tree) {
            const auto root = tree.getCurrentRevision().rootShadowNode;
            ASSERT_EQ(root->getChildren().size(), 1U);
            const auto* view = dynamic_cast<const facebook::react::ViewShadowNode*>(root->getChildren().front().get());
            ASSERT_NE(view, nullptr);
            result = {view->getTag(), view->getLayoutMetrics().frame, view->getConcreteProps().opacity};
        });
        return result;
    });
    const facebook::react::Rect expected{.size = {.width = kInitialSize.width + kThemeChanges, .height = 80}};
    ASSERT_EQ(committed.tag, kPanelTag);
    EXPECT_EQ(committed.frame, expected);
    EXPECT_EQ(committed.opacity, 0.75F);

    const auto mounted = fabric_.visualTreeNodes();
    ASSERT_TRUE(mounted.contains(kPanelTag));
    const auto& panel = mounted.at(kPanelTag);
    EXPECT_EQ(panel.layoutMetrics.frame, committed.frame);
    EXPECT_EQ(panel.opacity, committed.opacity);

    EXPECT_TRUE(call("checkRegistry"));
}

} // namespace
} // namespace react_native_linux
