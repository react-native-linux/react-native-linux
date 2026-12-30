#pragma once

#include <optional>

#include <react/renderer/components/view/ViewProps.h>

namespace react_native_linux {

/** A blur at full strength from one edge of the box through `plateau` of its height, gone at the other edge. */
struct BackdropRamp {
    bool isBottom{};
    float plateau{};

    bool operator==(const BackdropRamp&) const = default;
};

struct BackdropProps : facebook::react::ViewProps {
    using facebook::react::ViewProps::ViewProps;
    float backdropSigma{};
    std::optional<BackdropRamp> backdropRamp;
};

} // namespace react_native_linux
