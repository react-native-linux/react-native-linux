#pragma once

#include "Appearance.h"
#include "DimensionsSource.h"
#include "I18n.h"

#include <HybridNativePlatformSpec.hpp>
#include <memory>
#include <mutex>

namespace react_native_linux {

namespace unistyles = margelo::nitro::unistyles;

/** The host registers listeners before frame and JS delivery starts and clears them after both stop.
 * The mutex serializes frame and JS snapshots through the listener's enqueue of JS work. */
class NativePlatform final : public unistyles::HybridNativePlatformSpec {
    using Snapshot = unistyles::UnistylesNativeMiniRuntime;
    using enum unistyles::UnistyleDependency;
    using PlatformListener = std::function<void(const std::vector<unistyles::UnistyleDependency>&, const Snapshot&)>;
    using ImeListener = std::function<void(const Snapshot&)>;

public:
    NativePlatform(const std::shared_ptr<DimensionsSource>& dimensions,
                   const std::shared_ptr<AppearanceModel>& appearance, const std::shared_ptr<I18nModel>& direction)
        : HybridObject(TAG), dimensions_(dimensions), appearance_(appearance), direction_(direction) {}

    unistyles::Insets getInsets() override { return {}; }

    unistyles::ColorScheme getColorScheme() override {
        using enum unistyles::ColorScheme;
        return appearance_->colorScheme() == ColorScheme::Dark ? DARK : LIGHT;
    }

    double getFontScale() override { return dimensions_->metrics().fontScale; }

    double getPixelRatio() override { return dimensions_->metrics().scale; }

    unistyles::Orientation getOrientation() override {
        const auto size = getScreenDimensions();
        return size.width > size.height ? unistyles::Orientation::LANDSCAPE : unistyles::Orientation::PORTRAIT;
    }

    std::string getContentSizeCategory() override { return "Default"; }

    unistyles::Dimensions getScreenDimensions() override {
        const auto metrics = dimensions_->metrics();
        return unistyles::Dimensions(metrics.width, metrics.height);
    }

    unistyles::Dimensions getStatusBarDimensions() override { return {}; }

    unistyles::Dimensions getNavigationBarDimensions() override { return {}; }

    bool getPrefersRtlDirection() override { return direction_->isRightToLeft(); }

    void setRootViewBackgroundColor(double) override {}

    void setNavigationBarHidden(bool) override {}

    void setStatusBarHidden(bool) override {}

    void setImmersiveMode(bool) override {}

    Snapshot getMiniRuntime() override {
        const auto metrics = dimensions_->metrics();
        const bool landscape = metrics.width > metrics.height;
        return Snapshot(getColorScheme(), unistyles::Dimensions(metrics.width, metrics.height),
                        getContentSizeCategory(), getInsets(), metrics.scale, metrics.fontScale,
                        getPrefersRtlDirection(), getStatusBarDimensions(), getNavigationBarDimensions(), !landscape,
                        landscape);
    }

    void registerPlatformListener(const PlatformListener& listener) override { platformListener_ = listener; }

    void registerImeListener(const ImeListener& listener) override { imeListener_ = listener; }

    void unregisterPlatformListeners() override {
        platformListener_ = {};
        imeListener_ = {};
    }

    void dimensionsChanged() { notify({DIMENSIONS, BREAKPOINTS, ORIENTATION, PIXELRATIO}); }

    void appearanceChanged() { notify({COLORSCHEME}); }

    void directionChanged() { notify({RTL}); }

private:
    void notify(const std::vector<unistyles::UnistyleDependency>& dependencies) {
        const std::scoped_lock lock(notificationMutex_);
        if (platformListener_) {
            platformListener_(dependencies, getMiniRuntime());
        }
    }

    const std::shared_ptr<DimensionsSource> dimensions_;
    const std::shared_ptr<AppearanceModel> appearance_;
    const std::shared_ptr<I18nModel> direction_;
    std::mutex notificationMutex_;
    PlatformListener platformListener_;
    ImeListener imeListener_;
};

} // namespace react_native_linux
