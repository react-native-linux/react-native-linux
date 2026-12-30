#pragma once

#include "BackdropProps.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <string_view>

#include <react/renderer/components/view/ConcreteViewShadowNode.h>
#include <react/renderer/core/ConcreteComponentDescriptor.h>
#include <react/renderer/core/propsConversions.h>

namespace facebook::react {

inline constexpr char kExpoBlurName[] = "ViewManagerAdapter_ExpoBlur_ExpoBlurView";

struct ExpoBlurProps final : react_native_linux::BackdropProps {
    float intensity{50};
    std::string tint{"default"};

    ExpoBlurProps() = default;

    ExpoBlurProps(const PropsParserContext& context, const ExpoBlurProps& source, const RawProps& raw)
        : BackdropProps(context, source, raw),
          intensity(convertRawProp(context, raw, "intensity", source.intensity, 50.0F)),
          tint(convertRawProp(context, raw, "tint", source.tint, "default")) {
        struct Tint {
            std::string_view name;
            uint8_t grey;
            float alpha;
        };

        static constexpr Tint tints[] = {{"default", 255, 0.30F},
                                         {"prominent", 255, 0.30F},
                                         {"systemMaterial", 255, 0.30F},
                                         {"dark", 25, 0.78F},
                                         {"systemMaterialDark", 25, 0.78F},
                                         {"light", 249, 0.78F},
                                         {"extraLight", 249, 0.78F},
                                         {"systemMaterialLight", 249, 0.78F},
                                         {"systemUltraThinMaterialLight", 249, 0.78F},
                                         {"systemThickMaterialLight", 249, 0.78F},
                                         {"regular", 179, 0.82F},
                                         {"systemThinMaterial", 199, 0.97F},
                                         {"systemThinMaterialLight", 199, 0.78F},
                                         {"systemChromeMaterial", 255, 0.75F},
                                         {"systemChromeMaterialLight", 255, 0.97F},
                                         {"systemChromeMaterialDark", 0, 0.75F},
                                         {"systemUltraThinMaterial", 191, 0.44F},
                                         {"systemThickMaterial", 191, 0.44F},
                                         {"systemThickMaterialDark", 37, 0.90F},
                                         {"systemThinMaterialDark", 37, 0.70F},
                                         {"systemUltraThinMaterialDark", 37, 0.55F}};
        const Tint* material = std::ranges::find(tints, tint, &Tint::name);
        if (material == std::end(tints)) {
            std::cerr << "[expo-blur] Unsupported tint " << tint << ", using default\n";
            material = tints;
        }
        intensity = std::isfinite(intensity) ? std::clamp(intensity, 0.0F, 100.0F) : 0;
        backdropSigma = intensity * 0.2F;
        const auto grey = material->grey;
        const auto alpha = static_cast<uint8_t>(std::lround(255 * material->alpha * (intensity / 100)));
        backgroundColor = colorFromRGBA(grey, grey, grey, alpha);
        collapsable = false;
    }
};

using ExpoBlurComponentDescriptor = ConcreteComponentDescriptor<ConcreteViewShadowNode<kExpoBlurName, ExpoBlurProps>>;

} // namespace facebook::react
