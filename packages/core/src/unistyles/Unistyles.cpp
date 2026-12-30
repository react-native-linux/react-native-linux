#include "NativePlatform.h"
#include "UnistylesHost.h"

#include <HybridShadowRegistry.h>
#include <HybridStyleSheet.h>
#include <NitroModules/HybridObjectRegistry.hpp>
#include <utility>

namespace react_native_linux {

using margelo::nitro::HybridObjectRegistry;
using unistyles::core::UnistylesRegistry;

UnistylesHost::UnistylesHost(const std::shared_ptr<facebook::react::CallInvoker>& invoker,
                             const std::shared_ptr<DimensionsSource>& display,
                             const std::shared_ptr<AppearanceModel>& appearance,
                             const std::shared_ptr<I18nModel>& direction)
    : generation_(UnistylesRegistry::get().takeOwnership()),
      platform_(std::make_shared<NativePlatform>(display, appearance, direction)) {
    auto& registry = UnistylesRegistry::get();
    // A resize can precede the JS import that calls StyleSheet.init().
    registry.createState();
    registry.shouldUsePointsForBreakpoints = false;
    auto runOnJS = [invoker](auto&& callback) { invoker->invokeAsync(std::move(callback)); };
    auto runtime = std::make_shared<unistyles::HybridUnistylesRuntime>(platform_, runOnJS, generation_);
    styleSheet_ = std::make_shared<HybridStyleSheet>(runtime);
    HybridObjectRegistry::registerHybridObjectConstructor("UnistylesRuntime", [runtime] { return runtime; });
    HybridObjectRegistry::registerHybridObjectConstructor("UnistylesStyleSheet",
                                                          [sheet = styleSheet_] { return sheet; });
    HybridObjectRegistry::registerHybridObjectConstructor(
        "UnistylesShadowRegistry", [runtime] { return std::make_shared<unistyles::HybridShadowRegistry>(runtime); });
}

UnistylesHost::~UnistylesHost() {
    HybridObjectRegistry::unregisterHybridObjectConstructor("UnistylesRuntime");
    HybridObjectRegistry::unregisterHybridObjectConstructor("UnistylesStyleSheet");
    HybridObjectRegistry::unregisterHybridObjectConstructor("UnistylesShadowRegistry");
    UnistylesRegistry::get().releaseOwnership(generation_);
}

void UnistylesHost::dimensionsChanged() { platform_->dimensionsChanged(); }

void UnistylesHost::appearanceChanged() { platform_->appearanceChanged(); }

void UnistylesHost::directionChanged() { platform_->directionChanged(); }

} // namespace react_native_linux
