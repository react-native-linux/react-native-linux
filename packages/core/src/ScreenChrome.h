#pragma once

#include "BackdropProps.h"

#include <algorithm>
#include <cmath>
#include <folly/dynamic.h>
#include <string>
#include <utility>

#include <react/renderer/components/view/ConcreteViewShadowNode.h>
#include <react/renderer/core/ConcreteComponentDescriptor.h>
#include <react/renderer/core/propsConversions.h>

namespace facebook::react {

/** The progressive blur view of `@rnw-community/react-native-screen-chrome`, with its Android defaults. */
struct ScreenChromeProps final : react_native_linux::BackdropProps {
    std::string bandEdge{"top"};
    float radius{18};
    float plateau{};

    ScreenChromeProps() = default;

    ScreenChromeProps(const PropsParserContext& context, const ScreenChromeProps& source, const RawProps& raw)
        : BackdropProps(context, source, raw),
          bandEdge(convertRawProp(context, raw, "bandEdge", source.bandEdge, "top")),
          radius(convertRawProp(context, raw, "radius", source.radius, 18.0F)),
          plateau(convertRawProp(context, raw, "plateau", source.plateau, 0.0F)) {
        backdropSigma = std::isfinite(radius) ? std::clamp(radius, 0.0F, 200.0F) : 0;
        backdropRamp = react_native_linux::BackdropRamp{
            .isBottom = bandEdge == "bottom", .plateau = std::isfinite(plateau) ? std::clamp(plateau, 0.0F, 1.0F) : 0};
    }
};

inline constexpr char kScreenChromeName[] = "ViewManagerAdapter_ScreenChrome";

/**
 * The package's `position` prop arrives under the same key as the `position` style, so a band edge is renamed before
 * yoga can try to parse it. Every other value is the style's.
 */
class ScreenChromeComponentDescriptor final
    : public ConcreteComponentDescriptor<ConcreteViewShadowNode<kScreenChromeName, ScreenChromeProps>> {
public:
    using ConcreteComponentDescriptor::ConcreteComponentDescriptor;

    Props::Shared cloneProps(const PropsParserContext& context, const Props::Shared& props,
                             RawProps rawProps) const override {
        auto values = rawProps.toDynamic();
        const folly::dynamic edge = values.getDefault("position");
        if (edge != "top" && edge != "bottom") {
            return ConcreteComponentDescriptor::cloneProps(context, props, std::move(rawProps));
        }
        values.erase("position");
        values["bandEdge"] = edge;
        return ConcreteComponentDescriptor::cloneProps(context, props, RawProps(std::move(values)));
    }
};

} // namespace facebook::react
