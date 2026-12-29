#include "SvgContent.h"

#if RNL_HAS_SVG
#include <react/renderer/components/rnsvg/Props.h>
#include <react/renderer/mounting/ShadowView.h>
#endif

namespace react_native_linux {

#if RNL_HAS_SVG
namespace {

void readRenderable(SvgNode& node, const auto& props) {
    node.opacity = props.display == "none" ? 0 : props.opacity;
    node.matrix = props.matrix;
    node.propList = props.propList;
    auto& style = node.style;
    style.color = static_cast<uint32_t>(*props.color);
    style.fill = svgColor(props.fill, "fill");
    style.stroke = svgColor(props.stroke, "stroke");
    style.fillOpacity = props.fillOpacity;
    style.strokeOpacity = props.strokeOpacity;
    style.fillRule = props.fillRule;
    style.strokeWidth = props.strokeWidth;
    style.strokeLinecap = props.strokeLinecap;
    style.strokeLinejoin = props.strokeLinejoin;
    style.strokeDashoffset = props.strokeDashoffset;
    style.strokeMiterlimit = props.strokeMiterlimit;
    if (props.strokeDasharray.isArray()) {
        style.strokeDasharray = std::make_shared<const folly::dynamic>(props.strokeDasharray);
    }
    if (!props.clipPath.empty())
        warnSvg("clipPath");
    if (props.clipRule)
        warnSvg("clipRule");
    if (!props.mask.empty())
        warnSvg("mask");
    if (!props.filter.empty())
        warnSvg("filter");
    if (!props.markerStart.empty())
        warnSvg("markerStart");
    if (!props.markerMid.empty())
        warnSvg("markerMid");
    if (!props.markerEnd.empty())
        warnSvg("markerEnd");
    if (props.responsible)
        warnSvg("responsible (per-shape events)");
    if (!props.pointerEvents.empty())
        warnSvg("pointerEvents on a descendant");
    if (props.vectorEffect)
        warnSvg("vectorEffect");
}

} // namespace

std::shared_ptr<const SvgNode> readSvgNode(const facebook::react::ShadowView& view) {
    namespace react = facebook::react;
    if (!view.componentName || !std::string_view(view.componentName).starts_with("RNSVG")) {
        return nullptr;
    }
    auto node = std::make_shared<SvgNode>();
    node->component = view.componentName;
    const auto* props = view.props.get();
    if (const auto* root = dynamic_cast<const react::RNSVGSvgViewProps*>(props)) {
        node->isRoot = true;
        node->bbWidth = root->bbWidth;
        node->bbHeight = root->bbHeight;
        node->opacity = root->opacity;
        node->minX = root->minX;
        node->minY = root->minY;
        node->vbWidth = root->vbWidth;
        node->vbHeight = root->vbHeight;
        node->align = root->align;
        node->meetOrSlice = root->meetOrSlice;
        node->style.color = static_cast<uint32_t>(*root->color);
    } else if (const auto* group = dynamic_cast<const react::RNSVGGroupProps*>(props)) {
        readRenderable(*node, *group);
        if (!group->font.isNull())
            warnSvg("font");
        if (!group->fontSize.isNull())
            warnSvg("fontSize");
        if (!group->fontWeight.isNull())
            warnSvg("fontWeight");
    } else if (const auto* path = dynamic_cast<const react::RNSVGPathProps*>(props)) {
        readRenderable(*node, *path);
        node->path = path->d;
    } else if (const auto* circle = dynamic_cast<const react::RNSVGCircleProps*>(props)) {
        readRenderable(*node, *circle);
        node->x = circle->cx;
        node->y = circle->cy;
        node->radiusX = circle->r;
    } else if (const auto* ellipse = dynamic_cast<const react::RNSVGEllipseProps*>(props)) {
        readRenderable(*node, *ellipse);
        node->x = ellipse->cx;
        node->y = ellipse->cy;
        node->radiusX = ellipse->rx;
        node->radiusY = ellipse->ry;
    } else if (const auto* rect = dynamic_cast<const react::RNSVGRectProps*>(props)) {
        readRenderable(*node, *rect);
        node->x = rect->x;
        node->y = rect->y;
        node->width = rect->width;
        node->height = rect->height;
        node->radiusX = rect->rx;
        node->radiusY = rect->ry;
    } else if (const auto* line = dynamic_cast<const react::RNSVGLineProps*>(props)) {
        readRenderable(*node, *line);
        node->x = line->x1;
        node->y = line->y1;
        node->width = line->x2;
        node->height = line->y2;
    } else {
        warnSvg(node->component);
        node->opacity = 0;
    }
    return node;
}
#else
std::shared_ptr<const SvgNode> readSvgNode(const facebook::react::ShadowView&) { return nullptr; }
#endif

} // namespace react_native_linux
