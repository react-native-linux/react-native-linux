#pragma once

#include <cstdint>
#include <folly/dynamic.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace facebook::react {
struct ShadowView;
}

namespace react_native_linux {

struct SvgStyle {
    uint32_t color{};
    std::optional<uint32_t> fill{0xff000000U};
    std::optional<uint32_t> stroke{0};
    float fillOpacity{1};
    float strokeOpacity{1};
    int fillRule{1};
    folly::dynamic strokeWidth = 1;
    int strokeLinecap{};
    int strokeLinejoin{};
    std::shared_ptr<const folly::dynamic> strokeDasharray;
    float strokeDashoffset{};
    float strokeMiterlimit{4};
};

struct SvgNode {
    bool isRoot{};
    std::vector<std::shared_ptr<const SvgNode>> children;
    std::string component;
    std::string path;
    std::string align;
    int meetOrSlice{};
    float minX{}, minY{}, vbWidth{}, vbHeight{};
    folly::dynamic bbWidth, bbHeight;
    folly::dynamic x, y, width, height, radiusX, radiusY;
    float opacity{1};
    std::vector<float> matrix;
    std::vector<std::string> propList;
    SvgStyle style;
};

struct SvgViewport {
    float scaleX{}, scaleY{}, translateX{}, translateY{};
};

std::shared_ptr<const SvgNode> readSvgNode(const facebook::react::ShadowView& view);
void warnSvg(std::string_view feature);
float svgLength(const folly::dynamic& value, float reference);
std::optional<uint32_t> svgColor(const folly::dynamic& value, std::string_view property);
SvgStyle svgStyle(const SvgNode& node, SvgStyle inherited);
SvgViewport svgViewport(const SvgNode& root, float width, float height);

} // namespace react_native_linux
