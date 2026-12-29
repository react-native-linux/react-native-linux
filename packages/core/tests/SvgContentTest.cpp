#include "SvgContent.h"

#include <gtest/gtest.h>
#include <limits>

#if RNL_HAS_SVG
#include <react/renderer/components/rnsvg/Props.h>
#include <react/renderer/mounting/ShadowView.h>
#endif

namespace react_native_linux {
namespace {

using folly::dynamic;

TEST(SvgContentTest, ResolvesNumbersPercentagesAndRejectsBadLengths) {
    EXPECT_EQ(svgLength(12, 50), 12);
    EXPECT_EQ(svgLength("-1.5", 50), -1.5F);
    EXPECT_EQ(svgLength("20%", 50), 10);
    EXPECT_EQ(svgLength(" +10% ", 50), 5);
    EXPECT_EQ(svgLength("\t+2px\n", 50), 2);
    EXPECT_EQ(svgLength("2px", 50), 2);
    EXPECT_EQ(svgLength(nullptr, 50), 0);
    EXPECT_EQ(svgLength(true, 50), 0);
    testing::internal::CaptureStderr();
    EXPECT_EQ(svgLength("1em", 50), 0);
    EXPECT_EQ(testing::internal::GetCapturedStderr(),
              "react-native-svg: unsupported length (expected a number, px or %)\n");
    EXPECT_EQ(svgLength("++2", 50), 0);
    EXPECT_EQ(svgLength("+-2", 50), 0);
    EXPECT_EQ(svgLength("", 50), 0);
    EXPECT_EQ(svgLength("bad", 50), 0);
    EXPECT_EQ(svgLength("nan", 50), 0);
    EXPECT_EQ(svgLength(std::numeric_limits<double>::infinity(), 50), 0);
}

TEST(SvgContentTest, ResolvesSolidCurrentAndAbsentBrushes) {
    const auto brush = [](int type) -> dynamic { return dynamic::object("type", type); };
    EXPECT_EQ(svgColor(nullptr, "fill"), 0U);
    EXPECT_EQ(svgColor(-1, "fill"), 0xffffffffU);
    EXPECT_EQ(svgColor(4294967295.0, "fill"), 0xffffffffU);
    EXPECT_EQ(svgColor(dynamic::object("type", 0)("payload", 12), "fill"), 12U);
    EXPECT_EQ(svgColor(brush(2), "fill"), std::nullopt);
    EXPECT_EQ(svgColor(brush(0), "fill"), 0U);
    testing::internal::CaptureStderr();
    EXPECT_EQ(svgColor(brush(1), "stroke"), 0U);
    EXPECT_EQ(svgColor(brush(3), "stroke"), 0U);
    EXPECT_EQ(svgColor(brush(4), "stroke"), 0U);
    EXPECT_EQ(testing::internal::GetCapturedStderr(), "react-native-svg: unsupported stroke brushRef\n"
                                                      "react-native-svg: unsupported stroke context-fill\n"
                                                      "react-native-svg: unsupported stroke context-stroke\n");
    EXPECT_EQ(svgColor(dynamic::object("type", "bad"), "stroke"), 0U);
    EXPECT_EQ(svgColor("bad", "fill"), 0U);
    EXPECT_EQ(svgColor(-2147483649.0, "fill"), 0U);
    EXPECT_EQ(svgColor(4294967296.0, "fill"), 0U);
}

TEST(SvgContentTest, OnlyExplicitPropsReplaceInheritedValues) {
    SvgNode child;
    SvgStyle parent;
    parent.fill = std::nullopt;
    parent.stroke = -1;
    parent.color = 42;
    EXPECT_EQ(svgStyle(child, parent).fill, parent.fill);
    EXPECT_EQ(svgStyle(child, parent).color, 42U);
    child.style.color = 56;
    child.style.fill = 0;
    child.style.stroke = 13;
    child.style.fillOpacity = 0.1F;
    child.style.strokeOpacity = 0.2F;
    child.style.fillRule = 0;
    child.style.strokeWidth = 2;
    child.style.strokeLinecap = 1;
    child.style.strokeLinejoin = 2;
    child.style.strokeDasharray = std::make_shared<dynamic>(dynamic::array(1, 2));
    child.style.strokeDashoffset = 3;
    child.style.strokeMiterlimit = 5;
    child.propList = {
        "fill",          "stroke",         "fillOpacity",     "strokeOpacity",    "fillRule",         "strokeWidth",
        "strokeLinecap", "strokeLinejoin", "strokeDasharray", "strokeDashoffset", "strokeMiterlimit", "unknown"};
    const auto style = svgStyle(child, parent);
    EXPECT_EQ(style.fill, 0U);
    EXPECT_EQ(style.color, 56U);
    EXPECT_EQ(style.stroke, 13);
    EXPECT_EQ(style.fillOpacity, 0.1F);
    EXPECT_EQ(style.strokeOpacity, 0.2F);
    EXPECT_EQ(style.fillRule, 0);
    EXPECT_EQ(style.strokeWidth, 2);
    EXPECT_EQ(style.strokeLinecap, 1);
    EXPECT_EQ(style.strokeLinejoin, 2);
    EXPECT_EQ(style.strokeDasharray, child.style.strokeDasharray);
    EXPECT_EQ(style.strokeDashoffset, 3);
    EXPECT_EQ(style.strokeMiterlimit, 5);
}

TEST(SvgContentTest, AlignsMeetSliceAndStretchedViewBoxes) {
    SvgNode root;
    EXPECT_EQ(svgViewport(root, 30, 40).scaleX, 1);
    root.align = "xMidYMid";
    EXPECT_EQ(svgViewport(root, 30, 40).scaleX, 0);
    root.vbWidth = 10;
    EXPECT_EQ(svgViewport(root, 30, 40).scaleY, 0);
    root.vbHeight = 10;
    root.minX = -1;
    root.minY = 2;
    const auto meet = svgViewport(root, 30, 40);
    EXPECT_EQ(meet.scaleX, 3);
    EXPECT_EQ(meet.scaleY, 3);
    EXPECT_EQ(meet.translateX, 3);
    EXPECT_EQ(meet.translateY, -1);
    root.align = "xMaxYMax";
    root.meetOrSlice = 1;
    EXPECT_EQ(svgViewport(root, 0, 40).scaleY, 0);
    const auto slice = svgViewport(root, 30, 40);
    EXPECT_EQ(slice.scaleX, 4);
    EXPECT_EQ(slice.translateX, -6);
    EXPECT_EQ(slice.translateY, -8);
    root.align = "xMinYMin";
    EXPECT_EQ(svgViewport(root, 30, 40).translateX, 4);
    root.align = "none";
    const auto stretch = svgViewport(root, 30, 40);
    EXPECT_EQ(stretch.scaleX, 3);
    EXPECT_EQ(stretch.scaleY, 4);
    root.align = "xMidYMid";
    root.meetOrSlice = 2;
    EXPECT_EQ(svgViewport(root, 30, 40).scaleY, 3);
}

TEST(SvgContentTest, RejectsNonPositiveScalesAndOverflowInEitherPartOfTheTransform) {
    SvgNode root;
    EXPECT_EQ(svgViewport(root, std::numeric_limits<float>::quiet_NaN(), 10).scaleY, 0);
    EXPECT_EQ(svgViewport(root, 10, std::numeric_limits<float>::infinity()).scaleX, 0);
    root.align = "none";
    root.vbWidth = 1;
    root.vbHeight = 1;
    EXPECT_EQ(svgViewport(root, -1, 10).scaleY, 0);
    EXPECT_EQ(svgViewport(root, 10, 0).scaleX, 0);
    const float largest = std::numeric_limits<float>::max();
    const float smallest = std::numeric_limits<float>::min();
    root.vbWidth = root.vbHeight = largest;
    EXPECT_EQ(svgViewport(root, smallest, largest).scaleY, 0);
    EXPECT_EQ(svgViewport(root, largest, smallest).scaleX, 0);
    root.vbHeight = 1;
    root.vbWidth = 0.5F;
    EXPECT_EQ(svgViewport(root, largest, 10).scaleX, 0);
    root.vbWidth = 1;
    root.vbHeight = 0.5F;
    EXPECT_EQ(svgViewport(root, 10, largest).scaleY, 0);
    root.minX = largest;
    EXPECT_EQ(svgViewport(root, 2, 1).scaleX, 0);
    root.minX = 0;
    root.minY = -largest;
    EXPECT_EQ(svgViewport(root, 1, 1).scaleY, 0);
    root.minY = std::numeric_limits<float>::infinity();
    EXPECT_EQ(svgViewport(root, 1, 1).scaleX, 0);
    root.minY = 0;
    root.minX = -std::numeric_limits<float>::infinity();
    EXPECT_EQ(svgViewport(root, 1, 1).scaleY, 0);
    root.minX = 0;
    root.align = "xMinYMin";
    root.meetOrSlice = 1;
    root.vbWidth = std::numeric_limits<float>::infinity();
    EXPECT_EQ(svgViewport(root, 1, 1).scaleX, 0);
}

#if RNL_HAS_SVG
namespace react = facebook::react;

TEST(SvgContentTest, DistinguishesRootsUnsupportedSubtreesAndOrdinaryViews) {
    react::ShadowView view;
    view.componentName = nullptr;
    EXPECT_EQ(readSvgNode(view), nullptr);
    view.componentName = "View";
    EXPECT_EQ(readSvgNode(view), nullptr);
    view.componentName = "RNSVGDefs";
    view.props = std::make_shared<react::RNSVGDefsProps>();
    EXPECT_EQ(readSvgNode(view)->opacity, 0);
    view.componentName = "RNSVGSvgView";
    auto root = std::make_shared<react::RNSVGSvgViewProps>();
    root->vbWidth = 12;
    root->vbHeight = 24;
    root->bbWidth = "50%";
    root->bbHeight = 30;
    root->opacity = 0.4F;
    root->align = "xMidYMid";
    root->color = react::colorFromRGBA(1, 2, 3, 255);
    view.props = root;
    const auto node = readSvgNode(view);
    ASSERT_TRUE(node->isRoot);
    EXPECT_EQ(node->bbWidth, "50%");
    EXPECT_EQ(node->bbHeight, 30);
    EXPECT_EQ(node->opacity, 0.4F);
    EXPECT_EQ(node->style.color, 0xff010203U);
    EXPECT_EQ(svgViewport(*node, 48, 48).translateX, 12);
}

TEST(SvgContentTest, ReportsUnsupportedComponentsOncePerName) {
    react::ShadowView mask;
    mask.componentName = "RNSVGMask";
    mask.props = std::make_shared<react::RNSVGMaskProps>();
    react::ShadowView use;
    use.componentName = "RNSVGUse";
    use.props = std::make_shared<react::RNSVGUseProps>();

    testing::internal::CaptureStderr();
    readSvgNode(mask);
    readSvgNode(use);
    readSvgNode(mask);
    readSvgNode(use);
    EXPECT_EQ(testing::internal::GetCapturedStderr(), "react-native-svg: unsupported RNSVGMask\n"
                                                      "react-native-svg: unsupported RNSVGUse\n");
}

template <typename Props>
std::shared_ptr<const SvgNode> renderable(const char* component, const std::shared_ptr<Props>& props) {
    react::ShadowView view;
    view.componentName = component;
    view.props = props;
    props->opacity = 0.25F;
    props->fill = dynamic::object("type", 2);
    props->stroke = dynamic::object("type", 0)("payload", -1);
    props->propList = {"stroke", "fill"};
    props->matrix = {1, 0, 0, 1, 3, 4};
    const auto node = readSvgNode(view);
    EXPECT_EQ(node->matrix, props->matrix);
    EXPECT_EQ(node->opacity, 0.25F);
    EXPECT_EQ(node->style.strokeDasharray, nullptr);
    const auto style = svgStyle(*node, {});
    EXPECT_EQ(style.stroke, 0xffffffffU);
    EXPECT_EQ(style.fill, std::nullopt);
    props->display = "none";
    props->strokeDasharray = dynamic::array(2, 3);
    props->mask = props->filter = props->clipPath = "id";
    props->markerStart = props->markerMid = props->markerEnd = "marker";
    props->clipRule = props->vectorEffect = 1;
    props->pointerEvents = "none";
    props->responsible = true;
    const auto hidden = readSvgNode(view);
    EXPECT_EQ(hidden->opacity, 0);
    EXPECT_NE(hidden->style.strokeDasharray, nullptr);
    if (hidden->style.strokeDasharray) {
        EXPECT_EQ(*hidden->style.strokeDasharray, dynamic::array(2, 3));
    }
    return node;
}

TEST(SvgContentTest, ReadsGeneratedRenderablePropsAndPreservesMissingCornerRadii) {
    testing::internal::CaptureStderr();
    auto group = std::make_shared<react::RNSVGGroupProps>();
    EXPECT_EQ(renderable("RNSVGGroup", group)->component, "RNSVGGroup");
    group = std::make_shared<react::RNSVGGroupProps>();
    group->font = dynamic::object("fontSize", 12);
    group->fontSize = 12;
    group->fontWeight = "bold";
    renderable("RNSVGGroup", group);
    const auto warnings = testing::internal::GetCapturedStderr();
    for (const std::string name : {"clipPath", "clipRule", "mask", "filter", "markerStart", "markerMid", "markerEnd",
                                   "responsible (per-shape events)", "pointerEvents on a descendant", "vectorEffect",
                                   "font", "fontSize", "fontWeight"}) {
        const auto message = "react-native-svg: unsupported " + name + "\n";
        EXPECT_NE(warnings.find(message), std::string::npos) << name;
        EXPECT_EQ(warnings.find(message), warnings.rfind(message)) << name;
    }

    auto path = std::make_shared<react::RNSVGPathProps>();
    path->d = "M0 0 H10";
    EXPECT_EQ(renderable("RNSVGPath", path)->path, path->d);
    auto circle = std::make_shared<react::RNSVGCircleProps>();
    circle->r = "30%";
    EXPECT_EQ(renderable("RNSVGCircle", circle)->radiusX, circle->r);
    auto ellipse = std::make_shared<react::RNSVGEllipseProps>();
    ellipse->ry = 3;
    EXPECT_EQ(renderable("RNSVGEllipse", ellipse)->radiusY, 3);
    auto line = std::make_shared<react::RNSVGLineProps>();
    line->x2 = 9;
    EXPECT_EQ(renderable("RNSVGLine", line)->width, 9);
    auto rect = std::make_shared<react::RNSVGRectProps>();
    rect->rx = 5;
    EXPECT_TRUE(renderable("RNSVGRect", rect)->radiusY.isNull());
    rect = std::make_shared<react::RNSVGRectProps>();
    rect->ry = 3;
    EXPECT_TRUE(renderable("RNSVGRect", rect)->radiusX.isNull());
    rect = std::make_shared<react::RNSVGRectProps>();
    rect->rx = 5;
    rect->ry = 9;
    const auto rectangle = renderable("RNSVGRect", rect);
    EXPECT_EQ(rectangle->radiusX, 5);
    EXPECT_EQ(rectangle->radiusY, 9);
}
#endif

} // namespace
} // namespace react_native_linux
