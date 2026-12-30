#include "NativePlatform.h"

namespace react_native_linux {

NativePlatform::Snapshot NativePlatform::getMiniRuntime() {
    const auto metrics = dimensions_->metrics();
    const bool landscape = metrics.width > metrics.height;
    return Snapshot(getColorScheme(), unistyles::Dimensions(metrics.width, metrics.height), getContentSizeCategory(),
                    getInsets(), metrics.scale, metrics.fontScale, getPrefersRtlDirection(), getStatusBarDimensions(),
                    getNavigationBarDimensions(), !landscape, landscape);
}

void NativePlatform::notify(const std::vector<unistyles::UnistyleDependency>& dependencies) {
    const std::scoped_lock lock(notificationMutex_);
    if (platformListener_) {
        platformListener_(dependencies, getMiniRuntime());
    }
}

} // namespace react_native_linux
