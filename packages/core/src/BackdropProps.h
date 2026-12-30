#pragma once

#include <react/renderer/components/view/ViewProps.h>

namespace react_native_linux {

struct BackdropProps : facebook::react::ViewProps {
    using facebook::react::ViewProps::ViewProps;
    float backdropSigma{};
};

} // namespace react_native_linux
