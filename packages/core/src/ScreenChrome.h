#pragma once

#include "BackdropProps.h"

#include <algorithm>
#include <cmath>
#include <string>

#include <react/renderer/components/view/ConcreteViewShadowNode.h>
#include <react/renderer/core/ConcreteComponentDescriptor.h>
#include <react/renderer/core/propsConversions.h>

namespace facebook::react {

/** The progressive blur view of `@rnw-community/react-native-screen-chrome`, with its Android defaults. */
struct ScreenChromeProps final : react_native_linux::BackdropProps {
    std::string position{"top"};
    float radius{18};
    float plateau{};

    ScreenChromeProps() = default;

    ScreenChromeProps(const PropsParserContext& context, const ScreenChromeProps& source, const RawProps& raw)
        : BackdropProps(context, source, raw),
          position(convertRawProp(context, raw, "position", source.position, "top")),
          radius(convertRawProp(context, raw, "radius", source.radius, 18.0F)),
          plateau(convertRawProp(context, raw, "plateau", source.plateau, 0.0F)) {
        backdropSigma = std::isfinite(radius) ? std::clamp(radius, 0.0F, 200.0F) : 0;
        backdropRamp = react_native_linux::BackdropRamp{
            .isBottom = position == "bottom", .plateau = std::isfinite(plateau) ? std::clamp(plateau, 0.0F, 1.0F) : 0};
    }
};

inline constexpr char kScreenChromeName[] = "ViewManagerAdapter_ScreenChrome";

using ScreenChromeComponentDescriptor =
    ConcreteComponentDescriptor<ConcreteViewShadowNode<kScreenChromeName, ScreenChromeProps>>;

} // namespace facebook::react
