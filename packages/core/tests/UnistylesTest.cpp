#include "Appearance.h"
#include "AsyncStorage.h"
#include "DimensionsSource.h"
#include "I18n.h"
#include "unistyles/NativePlatform.h"

#include <barrier>
#include <gtest/gtest.h>
#include <memory>
#include <thread>
#include <vector>

namespace react_native_linux {
namespace {

using margelo::nitro::unistyles::Dimensions;
using margelo::nitro::unistyles::Insets;
using margelo::nitro::unistyles::Orientation;
using margelo::nitro::unistyles::UnistyleDependency;
using margelo::nitro::unistyles::UnistylesNativeMiniRuntime;
using Scheme = margelo::nitro::unistyles::ColorScheme;

class UnistylesTest : public testing::Test {
protected:
    const std::shared_ptr<DimensionsSource> dimensions_ = std::make_shared<DimensionsSource>();
    const std::shared_ptr<AppearanceModel> appearance_ = std::make_shared<AppearanceModel>(ColorScheme::Light);
    const std::shared_ptr<I18nModel> direction_ =
        std::make_shared<I18nModel>("en_US", std::make_shared<KeyValueStore>());
    NativePlatform platform_{dimensions_, appearance_, direction_};
};

TEST_F(UnistylesTest, MiniRuntimeTracksTheLiveWindowAndEffectivePreferences) {
    EXPECT_EQ(platform_.getColorScheme(), Scheme::LIGHT);
    EXPECT_FALSE(platform_.getPrefersRtlDirection());
    EXPECT_EQ(platform_.getOrientation(), Orientation::LANDSCAPE);
    dimensions_->configure(640, 640, 1.5);
    EXPECT_EQ(platform_.getOrientation(), Orientation::PORTRAIT);
    dimensions_->configure(480, 720, 1.5);
    appearance_->onPortalColorSchemeChanged(ColorScheme::Dark);
    direction_->forceRightToLeft(true);
    EXPECT_EQ(platform_.getScreenDimensions(), Dimensions(480, 720));
    EXPECT_EQ(platform_.getPixelRatio(), 1.5);
    EXPECT_EQ(platform_.getFontScale(), 1);
    EXPECT_EQ(platform_.getContentSizeCategory(), "Default");
    EXPECT_EQ(platform_.getMiniRuntime(),
              UnistylesNativeMiniRuntime(Scheme::DARK, Dimensions(480, 720), "Default", Insets(0, 0, 0, 0, 0), 1.5, 1,
                                         true, Dimensions(0, 0), Dimensions(0, 0), true, false));
    appearance_->setColorScheme(ColorScheme::Light);
    EXPECT_EQ(platform_.getMiniRuntime().colorScheme, Scheme::LIGHT);
}

TEST_F(UnistylesTest, MobileWindowControlsDoNotChangeDesktopMetrics) {
    const auto initial = platform_.getMiniRuntime();
    platform_.setRootViewBackgroundColor(0xFF123456);
    platform_.setStatusBarHidden(true);
    platform_.setNavigationBarHidden(true);
    platform_.setImmersiveMode(true);
    EXPECT_EQ(platform_.getInsets(), Insets(0, 0, 0, 0, 0));
    EXPECT_EQ(platform_.getStatusBarDimensions(), Dimensions(0, 0));
    EXPECT_EQ(platform_.getNavigationBarDimensions(), Dimensions(0, 0));
    EXPECT_EQ(platform_.getMiniRuntime(), initial);
}

TEST_F(UnistylesTest, DeliversOnlyPlatformChangesAndReleasesBothListeners) {
    using enum UnistyleDependency;
    std::vector<std::vector<UnistyleDependency>> changes;
    const auto capture = std::make_shared<int>();
    platform_.registerImeListener([capture](const auto&) { ++*capture; });
    platform_.registerPlatformListener([&](const auto& dependencies, const auto& snapshot) {
        changes.push_back(dependencies);
        EXPECT_EQ(snapshot, platform_.getMiniRuntime());
    });
    EXPECT_EQ(capture.use_count(), 2);
    dimensions_->configure(320, 640, 2);
    platform_.dimensionsChanged();
    appearance_->onPortalColorSchemeChanged(ColorScheme::Dark);
    platform_.appearanceChanged();
    direction_->forceRightToLeft(true);
    platform_.directionChanged();
    platform_.unregisterPlatformListeners();
    platform_.unregisterPlatformListeners();
    platform_.dimensionsChanged();
    platform_.appearanceChanged();
    platform_.directionChanged();
    const std::vector<std::vector<UnistyleDependency>> expected{
        {DIMENSIONS, BREAKPOINTS, ORIENTATION, PIXELRATIO}, {COLORSCHEME}, {RTL}};
    EXPECT_EQ(changes, expected);
    EXPECT_EQ(*capture, 0);
    EXPECT_EQ(capture.use_count(), 1);
}

TEST_F(UnistylesTest, FrameAndJavaScriptNotificationsReadOneConsistentSetOfWindowMetrics) {
    constexpr int kUpdates = 129;
    int notifications = 0;
    UnistylesNativeMiniRuntime last{};
    platform_.registerPlatformListener([&](const auto&, const auto& snapshot) {
        EXPECT_EQ(snapshot.screen.width * snapshot.pixelRatio, 800);
        EXPECT_EQ(snapshot.isLandscape, snapshot.screen.width > snapshot.screen.height);
        EXPECT_NE(snapshot.isLandscape, snapshot.isPortrait);
        last = snapshot;
        ++notifications;
    });
    std::barrier start(2);
    std::thread frame([&] {
        start.arrive_and_wait();
        for (int index = 0; index < kUpdates; ++index) {
            const double scale = index % 2 == 0 ? 2 : 1;
            dimensions_->configure(800 / scale, 600, scale);
            platform_.dimensionsChanged();
        }
    });
    start.arrive_and_wait();
    for (int index = 0; index < kUpdates; ++index) {
        appearance_->setColorScheme(index % 2 == 0 ? ColorScheme::Dark : ColorScheme::Light);
        platform_.appearanceChanged();
    }
    frame.join();
    platform_.unregisterPlatformListeners();
    EXPECT_EQ(notifications, 2 * kUpdates);
    EXPECT_EQ(last, platform_.getMiniRuntime());
}

} // namespace
} // namespace react_native_linux
