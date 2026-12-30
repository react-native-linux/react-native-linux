#include "OnJavaScriptThread.h"
#include "ReactHost.h"

#include <NitroModules/HybridObjectRegistry.hpp>
#include <chrono>
#include <cxxreact/JSBigString.h>
#include <gtest/gtest.h>
#include <memory>

namespace react_native_linux {
namespace {

using margelo::nitro::HybridObjectRegistry;

TEST(UnistylesTest, ResizesAndReloadsWithoutImportingUnistyles) {
    for (int generation = 0; generation < 2; ++generation) {
        ReactHost host;
        ASSERT_TRUE(HybridObjectRegistry::hasHybridObject("UnistylesRuntime"));
        ASSERT_TRUE(HybridObjectRegistry::hasHybridObject("UnistylesStyleSheet"));
        ASSERT_TRUE(HybridObjectRegistry::hasHybridObject("UnistylesShadowRegistry"));
        host.loadScript(std::make_unique<facebook::react::JSBigStdString>("void 0;"), "WithoutUnistyles.js");
        host.dimensions()->configure(420, 800, 2);
        host.publishPendingDimensions();
        host.appearance().onPortalColorSchemeChanged(ColorScheme::Dark);
        ASSERT_TRUE(host.runUntilQuiescent(std::chrono::seconds(5)));
        EXPECT_FALSE(host.hasReportedFatalError());
    }
    EXPECT_FALSE(HybridObjectRegistry::hasHybridObject("UnistylesRuntime"));
    EXPECT_FALSE(HybridObjectRegistry::hasHybridObject("UnistylesStyleSheet"));
    EXPECT_FALSE(HybridObjectRegistry::hasHybridObject("UnistylesShadowRegistry"));
}

TEST(UnistylesTest, ForwardsPlatformChangesToFreshHybridObjectsAcrossReload) {
    for (int generation = 0; generation < 2; ++generation) {
        ReactHost host;
        host.loadScript(std::make_unique<facebook::react::JSBigStdString>(R"JAVASCRIPT(
const error = globalThis.nativeModuleProxy.NitroModules.install();
if (error !== undefined) throw new Error(error);
const runtime = globalThis.NitroModulesProxy.createHybridObject('UnistylesRuntime');
const sheet = globalThis.NitroModulesProxy.createHybridObject('UnistylesStyleSheet');
const shadows = globalThis.NitroModulesProxy.createHybridObject('UnistylesShadowRegistry');
sheet.jsMethods = {processColor: color => color, parseBoxShadowString: () => []};
sheet.init({trackDependencies: true});
sheet.configure({
  themes: {light: {spacing: 4}, dark: {spacing: 8}},
  settings: {initialTheme: 'light'},
  breakpoints: {small: 0, large: 600},
});
const styles = sheet.create({box: {opacity: 0.5}});
const status = runtime.createHybridStatusBar();
const navigation = runtime.createHybridNavigationBar();
status.setHiddenNative(true);
navigation.setHidden(true);
runtime.setImmersiveModeNative(true);
runtime.nativeSetRootViewBackgroundColor(0);
shadows.setScopedTheme('dark');
globalThis.initial = [
  runtime.themeName, runtime.breakpoint, runtime.breakpoints.large, runtime.pixelRatio, runtime.fontScale,
  runtime.orientation, runtime.isLandscape, runtime.isPortrait, runtime.contentSizeCategory, runtime.insets.ime,
  runtime.rtl === runtime.miniRuntime.rtl, sheet.hairlineWidth, styles.box.opacity, shadows.getScopedTheme(),
  status.width, status.height, navigation.width, navigation.height,
].join(',');
shadows.setScopedTheme(undefined);
runtime.setTheme('dark');
runtime.updateTheme('dark', theme => ({spacing: theme.spacing + 1}));
runtime.setAdaptiveThemes(true);
const unsubscribe = sheet.addChangeListener(dependencies => {
  if (dependencies.includes(6)) globalThis.resized = [runtime.screen.width, runtime.breakpoint].join(',');
  if (dependencies.includes(5)) {
    globalThis.changed = [runtime.colorScheme, runtime.themeName, runtime.getTheme().spacing,
      runtime.hasAdaptiveThemes].join(',');
    unsubscribe();
  }
});
)JAVASCRIPT"), "UnistylesTest.js");
        ASSERT_EQ(awaitGlobalString(host, "initial"), "light,large,600,1,1,landscape,true,false,Default,0,true,1,"
                                                     "0.5,dark,0,0,0,0");
        host.dimensions()->configure(420, 800, 1);
        host.publishPendingDimensions();
        EXPECT_EQ(awaitGlobalString(host, "resized"), "420,small");
        host.appearance().onPortalColorSchemeChanged(ColorScheme::Dark);
        EXPECT_EQ(awaitGlobalString(host, "changed"), "dark,dark,9,true");
        EXPECT_FALSE(host.hasReportedFatalError());
    }
}

} // namespace
} // namespace react_native_linux
