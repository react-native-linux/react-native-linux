#pragma once

#include <ReactCommon/CallInvoker.h>
#include <cstdint>
#include <memory>

struct HybridStyleSheet;

namespace react_native_linux {

class AppearanceModel;
class DimensionsSource;
class I18nModel;
class NativePlatform;

/** Owns the stylesheet listeners from before frame and JS delivery until both stop. */
class UnistylesHost final {
public:
    UnistylesHost(const std::shared_ptr<facebook::react::CallInvoker>& invoker,
                  const std::shared_ptr<DimensionsSource>& display, const std::shared_ptr<AppearanceModel>& appearance,
                  const std::shared_ptr<I18nModel>& direction);
    UnistylesHost(const UnistylesHost&) = delete;
    ~UnistylesHost();
    void dimensionsChanged();
    void appearanceChanged();
    void directionChanged();

private:
    const std::uint64_t generation_;
    const std::shared_ptr<NativePlatform> platform_;
    std::shared_ptr<HybridStyleSheet> styleSheet_;
};

} // namespace react_native_linux
