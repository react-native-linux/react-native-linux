#include "NativePlatform.h"
#include "TurboModuleRegistry.h"

#include <HybridShadowRegistry.h>
#include <HybridStyleSheet.h>
#include <NitroModules/HybridObjectRegistry.hpp>
#include <ReactCommon/CallInvoker.h>
#include <utility>

namespace react_native_linux {
namespace {

using margelo::nitro::HybridObjectRegistry;
using unistyles::core::UnistylesRegistry;

void unregisterConstructors() {
    HybridObjectRegistry::unregisterHybridObjectConstructor("UnistylesRuntime");
    HybridObjectRegistry::unregisterHybridObjectConstructor("UnistylesStyleSheet");
    HybridObjectRegistry::unregisterHybridObjectConstructor("UnistylesShadowRegistry");
}

} // namespace

void TurboModuleRegistry::installUnistyles() {
    auto& registry = UnistylesRegistry::get();
    unistylesGeneration_ = registry.takeOwnership();
    // A resize can precede the JS import that calls StyleSheet.init().
    registry.createState();
    unregisterConstructors();
    unistylesPlatform_ = std::make_shared<NativePlatform>(dimensionsSource_, appearanceModel_, i18nModel_);
    auto runOnJS = [invoker = jsInvoker_](auto&& callback) { invoker->invokeAsync(std::move(callback)); };
    auto runtime = std::make_shared<unistyles::HybridUnistylesRuntime>(unistylesPlatform_, runOnJS, unistylesGeneration_);
    unistylesStyleSheet_ = std::make_shared<HybridStyleSheet>(runtime);
    HybridObjectRegistry::registerHybridObjectConstructor("UnistylesRuntime", [runtime] { return runtime; });
    HybridObjectRegistry::registerHybridObjectConstructor("UnistylesStyleSheet",
                                                           [sheet = unistylesStyleSheet_] { return sheet; });
    HybridObjectRegistry::registerHybridObjectConstructor(
        "UnistylesShadowRegistry", [runtime] { return std::make_shared<unistyles::HybridShadowRegistry>(runtime); });
}

void TurboModuleRegistry::releaseUnistyles() {
    auto& registry = UnistylesRegistry::get();
    if (registry.isCurrent(unistylesGeneration_)) {
        unregisterConstructors();
    }
    registry.releaseOwnership(unistylesGeneration_);
}

void TurboModuleRegistry::notifyUnistylesDimensions() { unistylesPlatform_->dimensionsChanged(); }

void TurboModuleRegistry::notifyUnistylesAppearance() { unistylesPlatform_->appearanceChanged(); }

} // namespace react_native_linux
