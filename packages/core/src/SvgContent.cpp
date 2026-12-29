#include "SvgContent.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <folly/String.h>
#include <iostream>
#include <mutex>
#include <unordered_set>

namespace react_native_linux {

void warnSvg(std::string_view feature) {
    static std::mutex mutex;
    static std::unordered_set<std::string> reported;
    const std::lock_guard lock(mutex);
    if (reported.emplace(feature).second) {
        std::cerr << "react-native-svg: unsupported " << feature << '\n';
    }
}

float svgLength(const folly::dynamic& value, float reference) {
    float length = 0;
    if (value.isNumber()) {
        length = static_cast<float>(value.asDouble());
    } else if (value.isString()) {
        std::string_view text = folly::trimWhitespace(value.getString());
        if (text.starts_with('+') && !text.starts_with("+-")) {
            text.remove_prefix(1);
        }
        if (text.ends_with('%')) {
            reference /= 100;
            text.remove_suffix(1);
        } else {
            reference = 1;
            if (text.ends_with("px")) {
                text.remove_suffix(2);
            }
        }
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), length);
        if (error != std::errc{} || end != text.data() + text.size()) {
            warnSvg("length (expected a number, px or %)");
            return 0;
        }
        length *= reference;
    }
    return std::isfinite(length) ? length : 0;
}

std::optional<uint32_t> svgColor(const folly::dynamic& value, std::string_view property) {
    if (value.isNull()) {
        return 0;
    }
    const auto* payload = &value;
    if (value.isObject()) {
        const auto type = value.getDefault("type", -1);
        if (type == 2) {
            return std::nullopt;
        }
        if (type == 1 || type == 3 || type == 4) {
            warnSvg(std::string(property) + (type == 1   ? " brushRef"
                                             : type == 3 ? " context-fill"
                                                         : " context-stroke"));
            return 0;
        }
        payload = type == 0 ? value.get_ptr("payload") : nullptr;
    }
    if (payload && payload->isNumber()) {
        const auto color = payload->asDouble();
        if (color >= INT32_MIN && color <= UINT32_MAX) {
            return static_cast<uint32_t>(static_cast<int64_t>(color));
        }
    }
    warnSvg(property);
    return 0;
}

SvgStyle svgStyle(const SvgNode& node, SvgStyle inherited) {
    const auto& style = node.style;
    if (style.color) {
        inherited.color = style.color;
    }
    for (const auto& name : node.propList) {
        if (name == "fill") {
            inherited.fill = style.fill;
        } else if (name == "stroke") {
            inherited.stroke = style.stroke;
        } else if (name == "fillOpacity") {
            inherited.fillOpacity = style.fillOpacity;
        } else if (name == "strokeOpacity") {
            inherited.strokeOpacity = style.strokeOpacity;
        } else if (name == "fillRule") {
            inherited.fillRule = style.fillRule;
        } else if (name == "strokeWidth") {
            inherited.strokeWidth = style.strokeWidth;
        } else if (name == "strokeLinecap") {
            inherited.strokeLinecap = style.strokeLinecap;
        } else if (name == "strokeLinejoin") {
            inherited.strokeLinejoin = style.strokeLinejoin;
        } else if (name == "strokeDasharray") {
            inherited.strokeDasharray = style.strokeDasharray;
        } else if (name == "strokeDashoffset") {
            inherited.strokeDashoffset = style.strokeDashoffset;
        } else if (name == "strokeMiterlimit") {
            inherited.strokeMiterlimit = style.strokeMiterlimit;
        }
    }
    return inherited;
}

SvgViewport svgViewport(const SvgNode& root, float width, float height) {
    if (width <= 0 || height <= 0 || !std::isfinite(width) || !std::isfinite(height)) {
        return {};
    }
    if (root.align.empty()) {
        return {1, 1, 0, 0};
    }
    if (root.vbWidth <= 0 || root.vbHeight <= 0) {
        return {};
    }
    float horizontal = width / root.vbWidth;
    float vertical = height / root.vbHeight;
    if (root.align != "none") {
        horizontal = vertical = root.meetOrSlice == 1 ? std::max(horizontal, vertical) : std::min(horizontal, vertical);
    }
    const auto offset = [](std::string_view align, float extra) {
        return align.starts_with("Mid") ? extra / 2 : align.starts_with("Max") ? extra : 0.0F;
    };
    const std::string_view align(root.align);
    const float x = offset(align.substr(1), width - root.vbWidth * horizontal) - root.minX * horizontal;
    const float y = offset(align.substr(std::min<size_t>(5, align.size())), height - root.vbHeight * vertical) -
                    root.minY * vertical;
    const auto values = {root.vbWidth, root.vbHeight, horizontal, vertical, x, y};
    if (horizontal <= 0 || vertical <= 0 ||
        !std::ranges::all_of(values, [](float value) { return std::isfinite(value); })) {
        return {};
    }
    return {horizontal, vertical, x, y};
}

} // namespace react_native_linux
