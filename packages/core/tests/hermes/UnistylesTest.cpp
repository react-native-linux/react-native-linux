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
function compare(method, actual, expected) {
  if (actual !== expected) throw new Error(`${method} returned ${actual}, expected ${expected}`);
}
compare('getThemeName', runtime.themeName, 'light');
compare('getBreakpoint', runtime.breakpoint, 'large');
compare('getBreakpoints', runtime.breakpoints.large, 600);
compare('getPixelRatio', runtime.pixelRatio, 1);
compare('getFontScale', runtime.fontScale, 1);
compare('getOrientation', runtime.orientation, 'landscape');
compare('getIsLandscape', runtime.isLandscape, true);
compare('getIsPortrait', runtime.isPortrait, false);
compare('getContentSizeCategory', runtime.contentSizeCategory, 'Default');
compare('getInsets', runtime.insets.ime, 0);
compare('getRtl', runtime.rtl, globalThis.nativeModuleProxy.I18nManager.getConstants().isRTL);
compare('getMiniRuntime', runtime.miniRuntime.screen.width, 800);
compare('getHairlineWidth', sheet.hairlineWidth, 1);
compare('create', styles.box.opacity, 0.5);
compare('getScopedTheme', shadows.getScopedTheme(), 'dark');
compare('statusBar.getWidth', status.width, 0);
compare('statusBar.getHeight', status.height, 0);
compare('navigationBar.getWidth', navigation.width, 0);
compare('navigationBar.getHeight', navigation.height, 0);
shadows.setScopedTheme(undefined);
compare('getScopedTheme', shadows.getScopedTheme(), undefined);
runtime.setTheme('dark');
compare('setTheme', runtime.themeName, 'dark');
runtime.updateTheme('dark', theme => ({spacing: theme.spacing + 1}));
compare('updateTheme', runtime.getTheme('dark').spacing, 9);
runtime.setAdaptiveThemes(true);
compare('getHasAdaptiveThemes', runtime.hasAdaptiveThemes, true);
compare('setAdaptiveThemes', runtime.themeName, 'light');
const unsubscribe = sheet.addChangeListener(dependencies => {
  if (dependencies.includes(6)) {
    compare('getScreen', runtime.screen.width, 420);
    compare('getBreakpoint', runtime.breakpoint, 'small');
    globalThis.resized = 'small';
  }
  if (dependencies.includes(5)) {
    compare('getColorScheme', runtime.colorScheme, 'dark');
    compare('getThemeName', runtime.themeName, 'dark');
    compare('getTheme', runtime.getTheme().spacing, 9);
    unsubscribe();
    globalThis.changed = 'dark';
  }
});
globalThis.initial = 'ready';
)JAVASCRIPT"), "UnistylesTest.js");
        ASSERT_EQ(awaitGlobalString(host, "initial"), "ready");
        host.dimensions()->configure(420, 800, 1);
        host.publishPendingDimensions();
        EXPECT_EQ(awaitGlobalString(host, "resized"), "small");
        host.appearance().onPortalColorSchemeChanged(ColorScheme::Dark);
        EXPECT_EQ(awaitGlobalString(host, "changed"), "dark");
        EXPECT_FALSE(host.hasReportedFatalError());
    }
}

} // namespace
} // namespace react_native_linux
