#include "ScenePainter.h"

#include "SvgContent.h"
#include "SvgPainter.h"
#include "TextGeometry.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkPoint.h"
#include "include/core/SkSurface.h"

#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace react_native_linux {
namespace {

std::shared_ptr<const facebook::react::AttributedString> coloredText(SkColor color) {
    facebook::react::AttributedString attributedString;
    facebook::react::AttributedString::Fragment fragment;

    fragment.string = "Color";
    fragment.textAttributes = facebook::react::TextAttributes::defaultTextAttributes();
    fragment.textAttributes.fontSize = 24;
    fragment.textAttributes.foregroundColor =
        facebook::react::colorFromRGBA(SkColorGetR(color), SkColorGetG(color), SkColorGetB(color), SkColorGetA(color));
    attributedString.appendFragment(std::move(fragment));

    return std::make_shared<const facebook::react::AttributedString>(std::move(attributedString));
}

std::optional<SkIPoint> redInk(const SkPixmap& pixels) {
    for (int y = 0; y < pixels.height(); ++y) {
        for (int x = 0; x < pixels.width(); ++x) {
            if (SkColorGetR(pixels.getColor(x, y)) > 128) {
                return SkIPoint::Make(x, y);
            }
        }
    }

    return std::nullopt;
}

TEST(ScenePainterTest, ReusesMovingParagraphAndInvalidatesWhenLayoutInputsChange) {
    const sk_sp<SkSurface> surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(224, 80));
    ASSERT_NE(surface, nullptr);
    SceneSnapshot scene(1);
    ScenePrimitive& primitive = scene.front();
    primitive.tag = 1;
    primitive.frame = {{4, 4}, {96, 36}};
    SceneTextContent& text = primitive.text.emplace();
    text.frame = primitive.frame;
    text.attributedString = coloredText(SK_ColorRED);

    const uint64_t layoutsBefore = paragraphLayoutCount();
    const auto paintAndCountLayouts = [&]() {
        paintScene(*surface->getCanvas(), scene, {});

        return paragraphLayoutCount() - layoutsBefore;
    };

    EXPECT_EQ(paintAndCountLayouts(), 1U);
    SkPixmap pixels;
    ASSERT_TRUE(surface->peekPixels(&pixels));
    const std::optional<SkIPoint> ink = redInk(pixels);
    ASSERT_TRUE(ink.has_value());
    const SkColor inkColor = pixels.getColor(ink->x(), ink->y());

    constexpr int shift = 104;
    primitive.frame.origin.x += shift;
    text.frame = primitive.frame;
    EXPECT_EQ(paintAndCountLayouts(), 1U);
    ASSERT_TRUE(surface->peekPixels(&pixels));
    EXPECT_EQ(pixels.getColor(ink->x(), ink->y()), kSceneBackgroundColor);
    EXPECT_EQ(pixels.getColor(ink->x() + shift, ink->y()), inkColor);

    text.attributedString = coloredText(SK_ColorRED);
    EXPECT_EQ(paintAndCountLayouts(), 2U);

    text.attributedString = coloredText(SK_ColorGREEN);
    EXPECT_EQ(paintAndCountLayouts(), 3U);
    ASSERT_TRUE(surface->peekPixels(&pixels));
    EXPECT_GT(SkColorGetG(pixels.getColor(ink->x() + shift, ink->y())), 128U);

    text.frame.size.width -= 8;
    EXPECT_EQ(paintAndCountLayouts(), 4U);

    text.paragraphAttributes.maximumNumberOfLines = 1;
    EXPECT_EQ(paintAndCountLayouts(), 5U);

    registerApplicationFonts("");
    EXPECT_EQ(paintAndCountLayouts(), 6U);
}

TEST(ScenePainterTest, ReusesCurrentParagraphsAfterScrollingPastEarlierPages) {
    const sk_sp<SkSurface> surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(96, 36));
    ASSERT_NE(surface, nullptr);
    constexpr size_t paragraphsPerPage = 256;
    SceneSnapshot page;

    registerApplicationFonts("");
    for (int pageNumber = 0; pageNumber < 3; ++pageNumber) {
        page.clear();
        page.resize(paragraphsPerPage);
        for (ScenePrimitive& primitive : page) {
            primitive.frame = {{0, 0}, {96, 36}};
            SceneTextContent& text = primitive.text.emplace();
            text.frame = primitive.frame;
            text.attributedString = coloredText(SK_ColorRED);
        }

        const uint64_t layoutsBefore = paragraphLayoutCount();
        paintScene(*surface->getCanvas(), page, {});
        EXPECT_EQ(paragraphLayoutCount() - layoutsBefore, paragraphsPerPage);
    }

    const uint64_t layoutsBeforeRepaint = paragraphLayoutCount();
    paintScene(*surface->getCanvas(), page, {});
    EXPECT_EQ(paragraphLayoutCount(), layoutsBeforeRepaint);
}

TEST(ScenePainterTest, RepaintsDamageUnionAndPreservesPixelsOutsideIt) {
    const sk_sp<SkSurface> surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(64, 40));
    ASSERT_NE(surface, nullptr);
    SkCanvas& canvas = *surface->getCanvas();
    canvas.clear(SK_ColorBLUE);

    const facebook::react::Rect partialDamage{{8.25F, 8.25F}, {15.5F, 15.5F}};
    paintScene(canvas, {}, {partialDamage});
    SkPixmap pixels;
    ASSERT_TRUE(surface->peekPixels(&pixels));
    EXPECT_EQ(pixels.getColor(7, 7), kSceneBackgroundColor);
    EXPECT_EQ(pixels.getColor(6, 7), SK_ColorBLUE);

    canvas.clear(SK_ColorBLUE);
    SceneDamage damage{partialDamage, {{16, 16}, {16, 16}}, {{48, 8}, {8, 8}}};
    paintScene(canvas, {}, damage);
    ASSERT_TRUE(surface->peekPixels(&pixels));
    EXPECT_EQ(pixels.getColor(7, 7), kSceneBackgroundColor);
    EXPECT_EQ(pixels.getColor(20, 20), kSceneBackgroundColor);
    EXPECT_EQ(pixels.getColor(30, 30), kSceneBackgroundColor);
    EXPECT_EQ(pixels.getColor(52, 12), kSceneBackgroundColor);
    EXPECT_EQ(pixels.getColor(6, 7), SK_ColorBLUE);
    EXPECT_EQ(pixels.getColor(40, 16), SK_ColorBLUE);

    damage.push_back({{0, 0}, {64, 40}});
    paintScene(canvas, {}, damage);
    ASSERT_TRUE(surface->peekPixels(&pixels));
    EXPECT_EQ(pixels.getColor(6, 7), kSceneBackgroundColor);
    EXPECT_EQ(pixels.getColor(40, 16), kSceneBackgroundColor);
}

TEST(ScenePainterTest, SvgRejectsMalformedPathsAndClipsTransformedGroupsAtTheViewport) {
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(32, 32));
    ASSERT_NE(surface, nullptr);
    auto& canvas = *surface->getCanvas();
    canvas.clear(SK_ColorWHITE);
    auto path = std::make_shared<SvgNode>();
    path->component = "RNSVGPath";
    auto group = std::make_shared<SvgNode>();
    group->component = "RNSVGGroup";
    group->children = {path, path};
    group->opacity = 0.5F;
    group->matrix = {1, 0, 0, 1, 2, 0};
    SvgNode root;
    root.isRoot = true;
    root.children = {group};
    const facebook::react::Rect frame{{4, 4}, {12, 12}};
    for (const auto& data : std::vector<std::string>{"", "M0 0 L20 0 L20 20 Z invalid", "M0 0 L20 0 L20 20 Z L",
                                                     std::string("M0 0 H20 V20 H0 Z") + '\0' + "L"}) {
        path->path = data;
        paintSvg(canvas, root, frame);
    }
    SkPixmap pixels;
    ASSERT_TRUE(surface->peekPixels(&pixels));
    EXPECT_EQ(pixels.getColor(10, 6), SK_ColorWHITE);

    path->path = "m0 0 h20 a1 1 0 0 1 1 1 v20 h-21 z";
    paintSvg(canvas, root, frame);
    canvas.saveLayerAlphaf(nullptr, 0.5F);
    canvas.drawRect(SkRect::MakeWH(2, 2), SkPaint{});
    canvas.restore();
    const SkColor singleLayer = pixels.getColor(0, 0);
    EXPECT_NE(singleLayer, SK_ColorWHITE);
    EXPECT_NE(singleLayer, SK_ColorBLACK);
    EXPECT_EQ(pixels.getColor(5, 6), SK_ColorWHITE);
    EXPECT_EQ(pixels.getColor(6, 6), singleLayer);
    EXPECT_EQ(pixels.getColor(15, 15), singleLayer);
    EXPECT_EQ(pixels.getColor(16, 15), SK_ColorWHITE);
    EXPECT_EQ(pixels.getColor(15, 16), SK_ColorWHITE);
    EXPECT_EQ(canvas.getSaveCount(), 1);
}

} // namespace
} // namespace react_native_linux
