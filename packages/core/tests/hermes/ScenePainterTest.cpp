#include "ScenePainter.h"

#include "../SceneTestSupport.h"
#include "SvgContent.h"
#include "SvgPainter.h"
#include "TextGeometry.h"
#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkImage.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPicture.h"
#include "include/core/SkPictureRecorder.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkPoint.h"
#include "include/core/SkSurface.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yoga/enums/Overflow.h>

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

// The scene damages a focused link's paragraph and the ring's width beside it, so no ring may be drawn below that.
TEST(ScenePainterTest, TheRingOfALinkStaysInsideWhatItsParagraphDamages) {
    const sk_sp<SkSurface> surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(120, 120));
    ASSERT_NE(surface, nullptr);
    SceneSnapshot scene(1);
    ScenePrimitive& primitive = scene.front();
    primitive.frame = {{10, 10}, {70, 40}};
    primitive.focusRing = true;
    primitive.focusedTextTags = {0};
    SceneTextContent& text = primitive.text.emplace();
    text.frame = primitive.frame;

    facebook::react::AttributedString attributedString = *coloredText(SK_ColorRED);
    attributedString.getFragments().front().string = "Color Color Color";
    text.attributedString = std::make_shared<const facebook::react::AttributedString>(std::move(attributedString));
    ASSERT_EQ(textLineRects(text, primitive.focusedTextTags).size(), 3U);

    paintScene(*surface->getCanvas(), scene, {});

    // The column left of the paragraph holds nothing but the rings' left edges.
    SkPixmap pixels;
    ASSERT_TRUE(surface->peekPixels(&pixels));
    EXPECT_NE(pixels.getColor(8, 20), kSceneBackgroundColor);

    for (int y = 50; y < pixels.height(); ++y) {
        EXPECT_EQ(pixels.getColor(8, y), kSceneBackgroundColor) << y;
    }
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
    // Every page stays alive, as a list's rows do while they are scrolled out of view.
    std::vector<SceneSnapshot> pages(3);

    registerApplicationFonts("");
    for (SceneSnapshot& page : pages) {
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

    // Two pages fill the cache, so the third is kept from its second frame on.
    paintScene(*surface->getCanvas(), pages.back(), {});

    const uint64_t layoutsBeforeRepaint = paragraphLayoutCount();
    paintScene(*surface->getCanvas(), pages.back(), {});
    EXPECT_EQ(paragraphLayoutCount(), layoutsBeforeRepaint);
}

/** A paragraph whose text wants more room than `frame` gives it, so its glyphs land outside. */
ShadowView overhangingText(Tag tag, Rect frame, const std::string& string, float fontSize, float lineHeight) {
    ShadowView view = makeParagraph(tag, frame, string);
    facebook::react::ParagraphState state =
        std::static_pointer_cast<const facebook::react::ConcreteState<facebook::react::ParagraphState>>(view.state)
            ->getData();

    for (facebook::react::AttributedString::Fragment& fragment : state.attributedString.getFragments()) {
        fragment.textAttributes.fontSize = fontSize;
        fragment.textAttributes.lineHeight = lineHeight;
        fragment.textAttributes.foregroundColor = red();
    }

    view.state = std::make_shared<const facebook::react::ConcreteState<facebook::react::ParagraphState>>(
        std::make_shared<const facebook::react::ParagraphState>(state), facebook::react::ShadowNodeFamily::Weak{});

    return view;
}

TEST(ScenePainterTest, SkippingWhatTheViewportHidesChangesNoPixel) {
    constexpr int kRows = 48;
    constexpr float kRowHeight = 40;
    constexpr Size kViewport{.width = 200, .height = 120};
    RetainedScene scene;

    registerApplicationFonts("");
    scene.createSurfaceRoot(kSurfaceTag, kViewport);
    addChild(scene, kSurfaceTag,
             makeScrollView(2, Rect{.origin = {}, .size = kViewport}, {},
                            makeRect(0, 0, kViewport.width, kRows * kRowHeight)));
    addChild(scene, 2, makeView(3, makeRect(0, 0, kViewport.width, kRows * kRowHeight)));

    for (int row = 0; row < kRows; ++row) {
        const Tag tag = 10 + (row * 3);
        const std::shared_ptr<ViewProps> props = propsWithBackground(row % 2 == 0 ? blue() : SharedColor{});
        const auto addRow = [&] {
            addChild(scene, 3, makeStyledView(tag, makeRect(20, row * kRowHeight, 150, kRowHeight - 10), props));
        };

        switch (row % 8) {
        case 0:
            props->boxShadow = {facebook::react::BoxShadow{
                .offsetX = 4, .offsetY = 50, .blurRadius = 20, .spreadDistance = 3, .color = red()}};
            addRow();
            break;
        case 1:
            props->backgroundColor = red();
            props->transform = Transform::RotateZ(1);
            addRow();
            break;
        case 2:
            addRow();
            addChild(scene, tag, makePaintedView(tag + 1, makeRect(-10, 130, 30, 30), red()));
            break;
        case 3:
            addRow();
            addChild(scene, tag,
                     overhangingText(tag + 1, makeRect(0, 0, 40, 10), "tall jgÅ over several lines", 20, 22));
            break;
        case 4:
            addRow();
            addChild(scene, tag, overhangingText(tag + 1, makeRect(0, 10, 100, 4), "ÅÊjg", 48, 4));
            break;
        case 5:
            props->opacity = 0.5F;
            props->backgroundColor = red();
            addRow();
            addChild(scene, tag, makePaintedView(tag + 1, makeRect(100, -90, 40, 40), blue()));
            addChild(scene, tag, overhangingText(tag + 2, makeRect(0, 0, 60, 20), "Unbreakabletoken", 24, 30));
            break;
        case 6:
            props->yogaStyle.setOverflow(facebook::yoga::Overflow::Hidden);
            addRow();
            addChild(scene, tag, makePaintedView(tag + 1, makeRect(0, 20, 50, 200), red()));
            break;
        default:
            addChild(scene, 3,
                     makeScrollView(tag, makeRect(20, row * kRowHeight, 100, 30), {.x = 0, .y = 60},
                                    makeRect(0, 0, 100, 200)));
            addChild(scene, tag, makePaintedView(tag + 1, makeRect(0, 70, 60, 10), red()));
            break;
        }
    }

    const SkImageInfo info = SkImageInfo::MakeN32Premul(kViewport.width, kViewport.height);
    const sk_sp<SkSurface> fullSurface = SkSurfaces::Raster(info);
    const sk_sp<SkSurface> visibleSurface = SkSurfaces::Raster(info);
    SkPixmap fullPixels;
    SkPixmap visiblePixels;

    ASSERT_TRUE(fullSurface->peekPixels(&fullPixels));
    ASSERT_TRUE(visibleSurface->peekPixels(&visiblePixels));

    for (float offset = 0; offset < kRows * kRowHeight; offset += 7.3F) {
        scene.setScrollOffset(2, {.x = 0, .y = offset});

        const SceneSnapshot full = scene.snapshot();
        const SceneSnapshot visible = scene.snapshot(SceneWalk::Visible);

        EXPECT_LT(visible.size(), full.size() / 2);
        paintScene(*fullSurface->getCanvas(), full, {});
        paintScene(*visibleSurface->getCanvas(), visible, {});
        ASSERT_EQ(std::memcmp(fullPixels.addr(), visiblePixels.addr(), fullPixels.computeByteSize()), 0)
            << "at offset " << offset;
    }
}

TEST(ScenePainterTest, AnOpacityLayerCutToWhatItsSubtreePaintsChangesNoPixel) {
    constexpr Size kViewport{.width = 240, .height = 200};
    constexpr Tag kCard = 2;
    const Rect frame = makeRect(70.3F, 60.7F, 80, 50);
    const auto card = [&](const auto& style) {
        const std::shared_ptr<ViewProps> props = propsWithBackground(blue());
        props->opacity = 0.5F;
        style(*props);
        return makeStyledView(kCard, frame, props);
    };
    const auto shadowed = [](ViewProps& props) {
        props.boxShadow = {facebook::react::BoxShadow{
            .offsetX = -30, .offsetY = 25, .blurRadius = 12, .spreadDistance = 4, .color = red()}};
    };
    const auto transformed = [](const Transform& transform) {
        return [transform](ViewProps& props) { props.transform = transform; };
    };
    const auto plain = [](ViewProps&) {};
    const auto clippedList = [&](RetainedScene& scene, float angle) {
        const std::shared_ptr<ViewProps> clip = propsWithBackground(red());
        clip->yogaStyle.setOverflow(facebook::yoga::Overflow::Hidden);
        clip->transform = Transform::RotateZ(angle);
        addChild(scene, kSurfaceTag, makeStyledView(5, makeRect(40, 40, 100.5F, 90.5F), clip));
        addChild(scene, 5, card(shadowed));
        addChild(scene, kCard, makeScrollView(3, makeRect(10, 10, 60, 90), {.x = 0, .y = 40}, makeRect(0, 0, 60, 300)));
        addChild(scene, 3, makePaintedView(4, makeRect(0, 30, 90, 200), blue()));
    };
    // Skia rounds the antialiased edge of a rotated clip differently on a canvas that does not hold all of it.
    constexpr std::string_view kRotatedClip = "rotated clip";
    constexpr int kRotatedClipTolerance = 12;
    const auto cards = std::to_array<std::pair<std::string_view, std::function<void(RetainedScene&)>>>({
        {"shadow", [&](RetainedScene& scene) { addChild(scene, kSurfaceTag, card(shadowed)); }},
        {"rotated child outside",
         [&](RetainedScene& scene) {
             addChild(scene, kSurfaceTag, card(transformed(Transform::RotateZ(0.6F))));
             addChild(scene, kCard, makePaintedView(3, makeRect(60, 30, 50, 40), red()));
         }},
        {"scaled",
         [&](RetainedScene& scene) {
             addChild(scene, kSurfaceTag, card(transformed(Transform::Scale(1.7F, 0.6F, 1))));
         }},
        {"nested",
         [&](RetainedScene& scene) {
             addChild(scene, kSurfaceTag, card(plain));
             ShadowView inner = card(shadowed);
             inner.tag = 3;
             addChild(scene, kCard, inner);
         }},
        {"text",
         [&](RetainedScene& scene) {
             addChild(scene, kSurfaceTag, card(plain));
             addChild(scene, kCard, overhangingText(3, makeRect(0, 10, 60, 4), "ÅÊjg Unbreakabletoken", 32, 30));
         }},
        {"focus ring",
         [&](RetainedScene& scene) {
             addChild(scene, kSurfaceTag, card([](ViewProps& props) { props.backgroundColor = {}; }));
             scene.setFocus(kCard, true);
         }},
        {"blurred image",
         [&](RetainedScene& scene) {
             const sk_sp<SkSurface> picture = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(8, 8));
             picture->getCanvas()->clear(SK_ColorGREEN);
             const auto frames = std::make_shared<DecodedImageFrames>(
                 DecodedImageFrames{.frames = {{picture->makeImageSnapshot().release(),
                                                [](void* image) { SkSafeUnref(static_cast<SkImage*>(image)); }}},
                                    .frameDurationsMilliseconds = {0}});
             scene.setDecodedImageProvider([frames](const std::string&) { return frames; });
             addChild(scene, kSurfaceTag, card(plain));
             addChild(scene, kCard,
                      makeImage(3, makeRect(-20, -20, 60, 40), "tile.png", facebook::react::ImageResizeMode::Contain,
                                SharedColor{}, 9));
         }},
        {"clipped list with an indicator", [&](RetainedScene& scene) { clippedList(scene, 0); }},
        {kRotatedClip, [&](RetainedScene& scene) { clippedList(scene, 0.3F); }},
    });

    registerApplicationFonts("");

    for (const auto& [name, build] : cards) {
        RetainedScene scene;
        scene.createSurfaceRoot(kSurfaceTag, kViewport);
        build(scene);
        const SceneSnapshot cut = scene.snapshot();
        SceneSnapshot whole = cut;
        for (ScenePrimitive& primitive : whole) {
            for (SceneOpacityLayer& layer : primitive.opensLayers) {
                layer.bounds = Rect{.origin = {}, .size = kViewport};
            }
        }

        for (const float scale : {1.0F, 1.25F, 2.0F}) {
            for (const SceneDamage& damage :
                 {SceneDamage{}, SceneDamage{makeRect(90, 20, 40, 70), makeRect(20, 100, 60, 60)}}) {
                SCOPED_TRACE(testing::Message() << name << " at " << scale << (damage.empty() ? "" : " damaged"));
                const auto paint = [&](const SceneSnapshot& snapshot) {
                    const sk_sp<SkSurface> surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(
                        static_cast<int>(kViewport.width * scale), static_cast<int>(kViewport.height * scale)));
                    surface->getCanvas()->clear(SK_ColorWHITE);
                    surface->getCanvas()->scale(scale, scale);
                    paintScene(*surface->getCanvas(), snapshot, damage);
                    SkPixmap pixels;
                    EXPECT_TRUE(surface->peekPixels(&pixels));
                    const auto* bytes = static_cast<const uint8_t*>(pixels.addr());
                    return std::vector<uint8_t>(bytes, bytes + pixels.computeByteSize());
                };
                const std::vector<uint8_t> expected = paint(whole);
                EXPECT_NE(expected, paint({}));
                const std::vector<uint8_t> actual = paint(cut);
                int difference = 0;
                for (size_t index = 0; index < expected.size(); ++index) {
                    difference = std::max(difference, std::abs(expected[index] - actual[index]));
                }
                EXPECT_LE(difference, name == kRotatedClip ? kRotatedClipTolerance : 0);
            }
        }
    }
}

TEST(ScenePainterTest, LinesThatMixFontSizesAreKeptThoughTheyOutgrowTheirLineHeight) {
    constexpr int kLines = 40;
    constexpr float kLineHeight = 90;
    constexpr Size kViewport{.width = 200, .height = 120};
    const Rect frame = makeRect(0, 0, 4000, 10);
    ShadowView text = makeParagraph(3, frame, "");
    facebook::react::ParagraphState state;
    RetainedScene scene;

    for (int line = 0; line < kLines; ++line) {
        for (const auto& [string, fontSize] : {std::pair{"a", 14.0F}, std::pair{"A\n", 100.0F}}) {
            facebook::react::AttributedString::Fragment fragment;

            fragment.string = string;
            fragment.textAttributes.fontSize = fontSize;
            fragment.textAttributes.lineHeight = kLineHeight;
            fragment.textAttributes.foregroundColor = red();
            state.attributedString.appendFragment(std::move(fragment));
        }
    }

    text.state = std::make_shared<const facebook::react::ConcreteState<facebook::react::ParagraphState>>(
        std::make_shared<const facebook::react::ParagraphState>(state), facebook::react::ShadowNodeFamily::Weak{});

    registerApplicationFonts("");
    scene.createSurfaceRoot(kSurfaceTag, kViewport);
    // Lines of 123 points put the last one here; lines of 90 would end 1200 points above.
    addChild(scene, kSurfaceTag,
             makeScrollView(2, Rect{.origin = {}, .size = kViewport}, {.x = 0, .y = 4813}, makeRect(0, 0, 200, 5000)));
    addChild(scene, 2, text);

    const sk_sp<SkSurface> surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(kViewport.width, kViewport.height));
    SkPixmap pixels;

    ASSERT_TRUE(surface->peekPixels(&pixels));
    paintScene(*surface->getCanvas(), scene.snapshot(), {});
    ASSERT_TRUE(redInk(pixels).has_value());

    paintScene(*surface->getCanvas(), scene.snapshot(SceneWalk::Visible), {});
    EXPECT_TRUE(redInk(pixels).has_value());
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

ScenePrimitive fullImage(SkColorType format, SkAlphaType alpha = kOpaque_SkAlphaType) {
    SkBitmap bitmap;
    bitmap.allocPixels(SkImageInfo::Make(8, 8, format, alpha));
    bitmap.eraseColor(alpha == kOpaque_SkAlphaType ? SK_ColorRED : 0x80FF0000);
    ScenePrimitive primitive{.frame = {{0, 0}, {8, 8}}};
    primitive.image.emplace().pixels =
        std::shared_ptr<void>(bitmap.asImage().release(), [](SkImage* image) { image->unref(); });
    return primitive;
}

SkColor firstPaint(const SceneSnapshot& scene, const SceneDamage& damage = {}, bool transparent = false,
                   const SkMatrix& base = SkMatrix::I()) {
    struct StopAfterClear final : SkPicture::AbortCallback {
        SkBitmap pixels;

        bool abort() override { return pixels.getColor(1, 1) != SK_ColorGREEN; }
    } stop;

    SkPictureRecorder recorder;
    auto* recording = recorder.beginRecording(8, 8);
    recording->setMatrix(base);
    paintScene(*recording, scene, damage, transparent);
    stop.pixels.allocN32Pixels(8, 8);
    stop.pixels.eraseColor(SK_ColorGREEN);
    SkCanvas canvas(stop.pixels);
    recorder.finishRecordingAsPicture()->playback(&canvas, &stop);
    return stop.pixels.getColor(1, 1);
}

TEST(ScenePainterTest, FullOpaqueImageAllowsBlackClearAndKeepsOverlaysAndUndamagedPixels) {
    const ScenePrimitive overlay{.frame = {{0, 0}, {2, 2}}, .backgroundColorArgb = SK_ColorBLUE};
    for (auto format : {kRGBA_8888_SkColorType, kBGRA_8888_SkColorType}) {
        const SceneSnapshot scene{fullImage(format), overlay};
        EXPECT_EQ(firstPaint(scene), SK_ColorBLACK);
        EXPECT_EQ(firstPaint(scene, {{{0, 0}, {4, 8}}, {{4, 0}, {4, 8}}}), SK_ColorBLACK);
        EXPECT_EQ(firstPaint({overlay, scene.front()}), kSceneBackgroundColor);
        const SceneDamage partial{{{0, 0}, {4, 4}}};
        EXPECT_EQ(firstPaint(scene, partial), kSceneBackgroundColor);
        EXPECT_EQ(firstPaint(scene, {{{0, 0}, {2, 2}}, {{6, 6}, {2, 2}}}), kSceneBackgroundColor);

        SkBitmap pixels;
        pixels.allocN32Pixels(8, 8);
        SkCanvas canvas(pixels);
        paintScene(canvas, scene, {});
        EXPECT_EQ(pixels.getColor(1, 1), SK_ColorBLUE);
        EXPECT_EQ(pixels.getColor(7, 7), SK_ColorRED);
        canvas.clear(SK_ColorGREEN);
        paintScene(canvas, scene, partial);
        EXPECT_EQ(pixels.getColor(3, 3), SK_ColorRED);
        EXPECT_EQ(pixels.getColor(7, 7), SK_ColorGREEN);
    }
}

TEST(ScenePainterTest, PreservesTheWindowClearWhenAnImageCannotGuaranteeOpaqueCoverage) {
    const auto full = fullImage(kRGBA_8888_SkColorType);
    const auto changed = [&](auto change) {
        auto first = full;
        change(first);
        return firstPaint({first});
    };
    EXPECT_EQ(firstPaint({}), kSceneBackgroundColor);
    EXPECT_EQ(firstPaint({full}, {}, true), SK_ColorTRANSPARENT);
    EXPECT_EQ(changed([](auto& first) { first.image->pixels.reset(); }), kSceneBackgroundColor);
    EXPECT_EQ(changed([](auto& first) { first.image->opacity = 0.5F; }), kSceneBackgroundColor);
    EXPECT_EQ(changed([](auto& first) { first.image->tintColorArgb = 0x80FFFFFF; }), kSceneBackgroundColor);
    EXPECT_EQ(changed([](auto& first) { first.image->blurRadius = 1; }), kSceneBackgroundColor);
    EXPECT_EQ(changed([](auto& first) { first.image->resizeMode = SceneImageResizeMode::Contain; }),
              kSceneBackgroundColor);
    EXPECT_EQ(changed([](auto& first) { first.image->capInsets.left = 1; }), kSceneBackgroundColor);
    EXPECT_EQ(changed([](auto& first) { first.borderRadii.topLeft = {2, 2}; }), kSceneBackgroundColor);
    EXPECT_EQ(changed([](auto& first) { first.clips = {{.frame = {{1, 1}, {6, 6}}}}; }), kSceneBackgroundColor);
    EXPECT_EQ(changed([](auto& first) { first.matrix.translateX = 0.25F; }), kSceneBackgroundColor);
    EXPECT_EQ(changed([](auto& first) { first.backdropSigma = 1; }), kSceneBackgroundColor);
    EXPECT_EQ(changed([](auto& first) { first.frame.size.width = 7; }), kSceneBackgroundColor);
    EXPECT_EQ(changed([](auto& first) { first.frame.origin.y = 0.25F; }), kSceneBackgroundColor);
    EXPECT_EQ(changed([](auto& first) {
                  first.opensLayers = {{.opacity = 0.5F, .bounds = first.frame}};
                  first.closesLayers = 1;
              }),
              kSceneBackgroundColor);
    EXPECT_EQ(firstPaint({full}, {}, false, SkMatrix::Translate(0, 1)), kSceneBackgroundColor);
    EXPECT_EQ(firstPaint({full}, {}, false, SkMatrix::Scale(0.5F, 0.5F)), kSceneBackgroundColor);
    const auto skew = SkMatrix::MakeAll(0.75F, 0.25F, 0, 0, 1, 0, 0, 0, 1);
    EXPECT_EQ(firstPaint({full}, {}, false, skew), kSceneBackgroundColor);
    const auto reflectX = SkMatrix::MakeAll(-1, 0, 8, 0, 1, 0, 0, 0, 1);
    const auto reflectY = SkMatrix::MakeAll(1, 0, 0, 0, -1, 8, 0, 0, 1);
    EXPECT_EQ(firstPaint({full}, {}, false, reflectX), kSceneBackgroundColor);
    EXPECT_EQ(firstPaint({full}, {}, false, reflectY), kSceneBackgroundColor);
    auto scaled = full;
    scaled.frame.size = {4, 4};
    EXPECT_EQ(firstPaint({scaled}, {}, false, SkMatrix::Scale(2, 2)), SK_ColorBLACK);
}

TEST(ScenePainterTest, TransparentPixelsStillBlendWithTheWindowBackground) {
    const SceneSnapshot scene{fullImage(kBGRA_8888_SkColorType, kPremul_SkAlphaType)};
    EXPECT_EQ(firstPaint(scene), kSceneBackgroundColor);
    SkBitmap pixels;
    pixels.allocN32Pixels(8, 8);
    SkCanvas canvas(pixels);
    paintScene(canvas, scene, {});
    EXPECT_EQ(pixels.getColor(1, 1), 0xFF8A0B0D);
}

TEST(ScenePainterTest, BackdropBlursOnlyEarlierPaintInsideItsRoundedBox) {
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(64, 40));
    SceneSnapshot scene{{.frame = {{0, 0}, {64, 40}}, .backgroundColorArgb = SK_ColorBLACK},
                        {.frame = {{0, 0}, {24, 40}}, .backgroundColorArgb = SK_ColorWHITE},
                        {.frame = {{12, 4}, {40, 32}}, .borderRadii = {.topLeft = {12, 12}}},
                        {.frame = {{24, 16}, {2, 8}}, .backgroundColorArgb = SK_ColorRED}};
    SkPixmap pixels;
    ASSERT_TRUE(surface->peekPixels(&pixels));
    paintScene(*surface->getCanvas(), scene, {});
    EXPECT_EQ(pixels.getColor(24, 12), SK_ColorBLACK);

    scene[2].backdropSigma = 6;
    paintScene(*surface->getCanvas(), scene, {});
    EXPECT_GT(SkColorGetR(pixels.getColor(24, 12)), 0U);
    EXPECT_LT(SkColorGetR(pixels.getColor(23, 12)), 255U);
    EXPECT_EQ(pixels.getColor(12, 4), SK_ColorWHITE);
    EXPECT_EQ(pixels.getColor(24, 3), SK_ColorBLACK);
    EXPECT_EQ(pixels.getColor(24, 16), SK_ColorRED);
}

TEST(ScenePainterTest, BackdropSaturatesWithoutDoublingAlphaOrFadingAtTheWindowEdge) {
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(64, 40));
    SceneSnapshot scene{{.frame = {{0, 0}, {64, 40}}, .backgroundColorArgb = 0x80806060},
                        {.frame = {{0, 0}, {64, 40}}}};
    SkPixmap pixels;
    ASSERT_TRUE(surface->peekPixels(&pixels));
    paintScene(*surface->getCanvas(), scene, {}, true);
    const SkColor unfiltered = pixels.getColor(0, 0);
    EXPECT_EQ(SkColorGetR(unfiltered), 128U);
    scene.back().backdropSigma = 4;
    paintScene(*surface->getCanvas(), scene, {}, true);
    const SkColor filtered = pixels.getColor(0, 0);
    EXPECT_EQ(SkColorGetA(filtered), 128U);
    EXPECT_GT(SkColorGetR(filtered), SkColorGetR(unfiltered));
    EXPECT_EQ(filtered, pixels.getColor(32, 20));
}

TEST(ScenePainterTest, ABackdropAtTheContentEdgeNeverSamplesTheTitleBar) {
    const SceneSnapshot scene{{.frame = {{0, 0}, {96, 64}}, .backgroundColorArgb = SK_ColorWHITE},
                              {.frame = {{0, 0}, {96, 24}}, .backdropSigma = 6}};
    for (const auto& [scale, firstRow] : {std::pair{1.0F, 32}, std::pair{1.2F, 39}}) {
        auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(96, 96));
        auto& canvas = *surface->getCanvas();
        canvas.scale(scale, scale);
        SkPixmap pixels;
        ASSERT_TRUE(surface->peekPixels(&pixels));
        paintScene(canvas, scene, {});
        const SkColor bare = pixels.getColor(48, 0);
        ASSERT_EQ(bare, SK_ColorWHITE);
        canvas.translate(0, 32);
        paintScene(canvas, scene, {});
        EXPECT_EQ(pixels.getColor(48, firstRow), bare);
        paintScene(canvas, scene, {{{48, 1}, {1, 1}}});
        EXPECT_EQ(pixels.getColor(48, firstRow), bare);
    }
}

TEST(ScenePainterTest, ABackdropInAnOpacityLayerFiltersPaintOutsideItAndTheLayerCompositesOnce) {
    const auto info = SkImageInfo::MakeN32Premul(64, 40);
    auto surface = SkSurfaces::Raster(info);
    SkPixmap pixels;
    ASSERT_TRUE(surface->peekPixels(&pixels));
    for (const bool isTransparent : {false, true}) {
        const SceneSnapshot behind{{.frame = {{0, 0}, {64, 40}}, .backgroundColorArgb = 0x80000000},
                                   {.frame = {{0, 0}, {32, 40}}, .backgroundColorArgb = 0x80FFFFFF}};
        SceneSnapshot grouped = behind;
        grouped.push_back({.frame = {{12, 4}, {40, 32}}, .backdropSigma = 6});
        grouped.push_back({.frame = {{36, 8}, {10, 20}}, .backgroundColorArgb = SK_ColorRED});
        grouped.push_back({.frame = {{42, 8}, {10, 20}}, .backgroundColorArgb = SK_ColorGREEN, .closesLayers = 1});
        const auto render = [&](const SceneSnapshot& scene) {
            paintScene(*surface->getCanvas(), scene, {}, isTransparent);
            const auto* bytes = static_cast<const uint8_t*>(pixels.addr());
            return std::vector<uint8_t>(bytes, bytes + pixels.computeByteSize());
        };
        const std::vector<uint8_t> absent = render(behind);
        grouped[2].backdropLayers = 1;
        grouped[2].opensLayers = {{.opacity = 1.0F}};
        const std::vector<uint8_t> opaque = render(grouped);
        grouped[2].opensLayers = {{.opacity = 0.5F}};
        const std::vector<uint8_t> half = render(grouped);
        const size_t edge = (20 * 64 + 31) * 4 + 1;
        ASSERT_NE(opaque[edge], absent[edge]);
        for (size_t index = 0; index < half.size(); ++index) {
            ASSERT_NEAR(half[index], (absent[index] + opaque[index]) / 2.0, 2) << index;
        }
        paintScene(*surface->getCanvas(), grouped, {{{40, 20}, {1, 1}}}, isTransparent);
        EXPECT_EQ(render(grouped), half);
    }
}

TEST(ScenePainterTest, AProgressiveBackdropFadesFromOneEdgeToSharpAtTheOther) {
    for (const int scale : {1, 2}) {
        for (const bool isBottom : {false, true}) {
            SCOPED_TRACE(testing::Message() << scale << "x bottom " << isBottom);
            auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(80 * scale, 64 * scale));
            surface->getCanvas()->scale(static_cast<float>(scale), static_cast<float>(scale));
            SceneSnapshot scene{
                {.frame = {{0, 0}, {80, 64}}, .backgroundColorArgb = SK_ColorBLACK},
                {.frame = {{0, 0}, {40, 64}}, .backgroundColorArgb = SK_ColorWHITE},
                {.frame = {{0, 8}, {80, 48}}, .backdropSigma = 8, .backdropRamp = BackdropRamp{.isBottom = isBottom}}};
            paintScene(*surface->getCanvas(), scene, {});
            SkPixmap pixels;
            ASSERT_TRUE(surface->peekPixels(&pixels));
            const int strong = (isBottom ? 54 : 9) * scale;
            const int sharp = (isBottom ? 8 : 55) * scale;
            const auto red = [&](int x, int y) { return SkColorGetR(pixels.getColor(x, y)); };
            EXPECT_LT(red(38 * scale, strong), 220U);
            EXPECT_GT(red(42 * scale, strong), 30U);
            EXPECT_EQ(red(0, strong), 255U);
            EXPECT_NEAR(red(40 * scale - 1, sharp), 255, 1);
            EXPECT_NEAR(red(40 * scale, sharp), 0, 1);
            EXPECT_EQ(red(40 * scale, 2 * scale), 0U);

            const std::vector<SkColor> full{pixels.getColor(38 * scale, strong), pixels.getColor(42 * scale, strong)};
            paintScene(*surface->getCanvas(), scene, {{{42, static_cast<float>(strong / scale)}, {1, 1}}});
            EXPECT_EQ(full,
                      (std::vector<SkColor>{pixels.getColor(38 * scale, strong), pixels.getColor(42 * scale, strong)}));
        }
    }
}

TEST(ScenePainterTest, RoundedBackdropAndTintShareOneCoverageMask) {
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(48, 48));
    const SceneSnapshot scene{{.frame = {{0, 0}, {48, 48}}, .backgroundColorArgb = SK_ColorBLACK},
                              {.frame = {{14, 0}, {34, 48}}, .backgroundColorArgb = SK_ColorBLUE},
                              {.frame = {{8, 8}, {32, 32}},
                               .borderRadii = {.topLeft = {12, 12}},
                               .backdropSigma = 6,
                               .backgroundColorArgb = SK_ColorRED}};
    paintScene(*surface->getCanvas(), scene, {});
    SkPixmap pixels;
    ASSERT_TRUE(surface->peekPixels(&pixels));
    const SkColor edge = pixels.getColor(11, 11);
    EXPECT_GT(SkColorGetR(edge), 0U);
    EXPECT_LT(SkColorGetR(edge), 255U);
    EXPECT_EQ(SkColorGetB(edge), 0U);
}

TEST(ScenePainterTest, AFullWidthBackdropBelowTheTitleBarKeepsARectangularDamageClip) {
    SkCanvas canvas(1280, 720);
    canvas.translate(0, 32);
    const SceneSnapshot scene{{.frame = {{0, 608}, {1280, 80}}, .backdropSigma = 16}};
    clipToDamage(canvas, expandBackdropDamage(scene, {{{0, 0}, {1280, 688}}}));
    EXPECT_TRUE(canvas.isClipRect());
    EXPECT_EQ(canvas.getDeviceClipBounds(), SkIRect::MakeLTRB(0, 31, 1280, 720));
}

TEST(ScenePainterTest, FractionalOutputScaleRepaintsTheOutermostBackdropSample) {
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(64, 48));
    auto& canvas = *surface->getCanvas();
    canvas.clear(SK_ColorBLACK);
    canvas.scale(1.1F, 1.1F);
    const SceneSnapshot scene{{.frame = {{0, 0}, {56, 40}}, .backgroundColorArgb = SK_ColorWHITE},
                              {.frame = {{19, 8}, {20, 20}}, .backdropSigma = 1}};
    paintScene(canvas, scene, {{{22, 16}, {1, 1}}});
    SkPixmap pixels;
    ASSERT_TRUE(surface->peekPixels(&pixels));
    EXPECT_EQ(pixels.getColor(20, 18), SK_ColorWHITE);
    EXPECT_EQ(pixels.getColor(16, 18), SK_ColorWHITE);
}

TEST(ScenePainterTest, PartialBackdropRepaintsMatchFreshFramesAcrossOverlappingBlurs) {
    const auto info = SkImageInfo::MakeN32Premul(96, 48);
    auto reused = SkSurfaces::Raster(info);
    auto full = SkSurfaces::Raster(info);
    SceneSnapshot scene{{.frame = {{0, 0}, {96, 48}}, .backgroundColorArgb = SK_ColorBLACK},
                        {.frame = {{15, 8}, {4, 32}}, .backgroundColorArgb = SK_ColorWHITE},
                        {.frame = {{20, 6}, {28, 36}}, .matrix = {.translateX = 0.25F}, .backdropSigma = 4},
                        {.frame = {{42, 4}, {28, 36}}, .backdropSigma = 5}};
    paintScene(*reused->getCanvas(), scene, {});
    SkPixmap actual;
    SkPixmap expected;
    ASSERT_TRUE(reused->peekPixels(&actual));
    ASSERT_TRUE(full->peekPixels(&expected));
    ASSERT_GT(SkColorGetR(actual.getColor(21, 20)), 0U);
    for (const SkColor color : {SK_ColorBLUE, SK_ColorWHITE, SK_ColorBLACK}) {
        scene[1].backgroundColorArgb = color;
        paintScene(*reused->getCanvas(), scene, {scene[1].frame});
        paintScene(*full->getCanvas(), scene, {});
        for (int y = 0; y < info.height(); ++y) {
            for (int x = 0; x < info.width(); ++x) {
                ASSERT_EQ(actual.getColor(x, y), expected.getColor(x, y)) << x << "," << y;
            }
        }
    }
}

TEST(ScenePainterTest, SvgPercentagesUseViewBoxAxesEvenWhenLetterboxed) {
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(80, 80));
    ASSERT_NE(surface, nullptr);
    auto& canvas = *surface->getCanvas();
    auto rect = std::make_shared<SvgNode>();
    rect->component = "RNSVGRect";
    rect->x = rect->y = "25%";
    rect->width = rect->height = "50%";
    SvgNode root;
    root.isRoot = true;
    root.children = {rect};
    root.align = "xMidYMid";
    root.vbWidth = root.vbHeight = 20;
    SkPixmap pixels;
    ASSERT_TRUE(surface->peekPixels(&pixels));
    canvas.clear(SK_ColorWHITE);
    paintSvg(canvas, root, {{0, 0}, {80, 40}});
    EXPECT_EQ(pixels.getColor(30, 10), SK_ColorBLACK);
    EXPECT_EQ(pixels.getColor(50, 10), SK_ColorWHITE);
    canvas.clear(SK_ColorWHITE);
    paintSvg(canvas, root, {{0, 0}, {40, 80}});
    EXPECT_EQ(pixels.getColor(10, 30), SK_ColorBLACK);
    EXPECT_EQ(pixels.getColor(10, 50), SK_ColorWHITE);

    auto circle = std::make_shared<SvgNode>();
    circle->component = "RNSVGCircle";
    circle->x = circle->y = 10;
    circle->radiusX = "50%";
    root.children = {circle};
    canvas.clear(SK_ColorWHITE);
    paintSvg(canvas, root, {{0, 0}, {80, 40}});
    EXPECT_EQ(pixels.getColor(15, 20), SK_ColorBLACK);
    EXPECT_EQ(pixels.getColor(5, 20), SK_ColorWHITE);

    canvas.clear(SK_ColorWHITE);
    root.children = {rect};
    root.align.clear();
    paintSvg(canvas, root, {{0, 0}, {80, 40}});
    EXPECT_EQ(pixels.getColor(20, 10), SK_ColorBLACK);
    EXPECT_EQ(pixels.getColor(60, 10), SK_ColorWHITE);
}

TEST(ScenePainterTest, NestedSvgClipsItsViewBoxAndInheritsFillUnderItsOwnOpacity) {
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(40, 40));
    ASSERT_NE(surface, nullptr);
    auto& canvas = *surface->getCanvas();
    canvas.clear(SK_ColorWHITE);
    auto rect = std::make_shared<SvgNode>();
    rect->component = "RNSVGRect";
    rect->x = 5;
    rect->y = 6;
    rect->width = rect->height = 20;
    auto inner = std::make_shared<SvgNode>();
    inner->isRoot = true;
    inner->bbWidth = "50%";
    inner->bbHeight = 20;
    inner->minX = 2;
    inner->minY = 3;
    inner->vbWidth = inner->vbHeight = 10;
    inner->align = "xMidYMid";
    inner->opacity = 0.5F;
    inner->children = {rect};
    SvgNode root;
    root.isRoot = true;
    root.propList = {"fill"};
    root.style.fill = SK_ColorRED;
    root.children = {inner};
    paintSvg(canvas, root, {{0, 0}, {40, 40}});
    SkPixmap pixels;
    ASSERT_TRUE(surface->peekPixels(&pixels));
    const SkColor color = pixels.getColor(6, 6);
    EXPECT_EQ(SkColorGetR(color), 255);
    EXPECT_NEAR(SkColorGetG(color), 127, 1);
    EXPECT_EQ(pixels.getColor(5, 6), SK_ColorWHITE);
    EXPECT_EQ(pixels.getColor(19, 19), color);
    EXPECT_EQ(pixels.getColor(20, 19), SK_ColorWHITE);
    EXPECT_EQ(pixels.getColor(19, 20), SK_ColorWHITE);
}

TEST(ScenePainterTest, SvgRectMirrorsTheResolvedRadiusAndClampsNegativeValues) {
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(80, 40));
    ASSERT_NE(surface, nullptr);
    auto& canvas = *surface->getCanvas();
    auto rect = std::make_shared<SvgNode>();
    rect->component = "RNSVGRect";
    rect->width = 80;
    rect->height = 40;
    SvgNode root;
    root.isRoot = true;
    root.children = {rect};
    const facebook::react::Rect frame{{0, 0}, {80, 40}};
    SkPixmap pixels;
    ASSERT_TRUE(surface->peekPixels(&pixels));
    canvas.clear(SK_ColorWHITE);
    rect->radiusX = "25%";
    paintSvg(canvas, root, frame);
    EXPECT_EQ(pixels.getColor(2, 8), SK_ColorWHITE);
    EXPECT_EQ(pixels.getColor(10, 10), SK_ColorBLACK);
    canvas.clear(SK_ColorWHITE);
    rect->radiusX = nullptr;
    rect->radiusY = "25%";
    paintSvg(canvas, root, frame);
    EXPECT_EQ(pixels.getColor(0, 0), SK_ColorWHITE);
    EXPECT_EQ(pixels.getColor(5, 2), SK_ColorBLACK);
    canvas.clear(SK_ColorWHITE);
    rect->radiusX = -2;
    paintSvg(canvas, root, frame);
    EXPECT_EQ(pixels.getColor(0, 0), SK_ColorBLACK);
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

    canvas.clear(SK_ColorWHITE);
    root.children = {path};
    path->path = "M4 10 V4 H10";
    path->propList = {"stroke", "strokeWidth", "strokeMiterlimit"};
    path->style.stroke = SK_ColorBLACK;
    path->style.strokeWidth = 6;
    path->style.strokeMiterlimit = 0.5F;
    paintSvg(canvas, root, frame);
    EXPECT_EQ(pixels.getColor(5, 5), SK_ColorBLACK);
}

} // namespace
} // namespace react_native_linux
