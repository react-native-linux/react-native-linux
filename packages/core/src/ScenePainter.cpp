#include "ScenePainter.h"

#include "ActivityIndicatorContent.h"
#include "GradientShader.h"
#include "ImageContent.h"
#include "ProgressiveBlur.h"
#include "SvgPainter.h"
#include "SwitchContent.h"
#include "TextGeometry.h"
#include "TextPipeline.h"
#include "include/core/SkBlendMode.h"
#include "include/core/SkBlurTypes.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorFilter.h"
#include "include/core/SkImage.h"
#include "include/core/SkMaskFilter.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkPathTypes.h"
#include "include/core/SkPoint.h"
#include "include/core/SkRRect.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkRegion.h"
#include "include/core/SkSamplingOptions.h"
#include "include/core/SkScalar.h"
#include "include/core/SkShader.h"
#include "include/core/SkTileMode.h"
#include "include/effects/SkBlenders.h"
#include "include/effects/SkColorMatrix.h"
#include "include/effects/SkDashPathEffect.h"
#include "include/effects/SkImageFilters.h"
#include "modules/skparagraph/include/Paragraph.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <ranges>
#include <unordered_map>

namespace react_native_linux {

namespace {

constexpr facebook::react::Float kCompositionUnderlineHeight = 1.0F;

SkMatrix toSkMatrix(const SceneMatrix& matrix) {
    return SkMatrix::MakeAll(matrix.scaleX, matrix.skewX, matrix.translateX, matrix.skewY, matrix.scaleY,
                             matrix.translateY, 0, 0, 1);
}

SkRect toSkRect(const facebook::react::Rect& frame) {
    return SkRect::MakeXYWH(frame.origin.x, frame.origin.y, frame.size.width, frame.size.height);
}

SkRect toSkRect(const SceneRoundedBox& box) { return toSkRect(box.bounds); }

/**
 * The one `SkRRect` every consumer of a node's shape draws with: the fill, the ring's two edges, the
 * `overflow: hidden` clip, the content clip and — through `roundedBoxContainsPoint` rather than this — the hit
 * region. Nothing in this file computes a rounded rect of its own; issue #99 is that rule.
 */
SkRRect toSkRRect(const SceneRoundedBox& box) {
    const facebook::react::BorderRadii& radii = box.radii;
    const std::array<SkVector, 4> corners{SkVector{radii.topLeft.horizontal, radii.topLeft.vertical},
                                          SkVector{radii.topRight.horizontal, radii.topRight.vertical},
                                          SkVector{radii.bottomRight.horizontal, radii.bottomRight.vertical},
                                          SkVector{radii.bottomLeft.horizontal, radii.bottomLeft.vertical}};
    SkRRect roundedRect;

    roundedRect.setRectRadii(toSkRect(box), corners.data());

    return roundedRect;
}

/**
 * How far each mitre is pushed into the neighbouring side, in the primitive's own coordinates.
 *
 * Two anti-aliased wedges that merely abut leave the diagonal half-covered by each: composited one after the
 * other, a quarter of the background survives between two opaque sides. That is the hairline seam
 * [core#33950](https://github.com/facebook/react-native/issues/33950) reports and that this file used to have.
 * Overlapping them instead means the later side is drawn at full coverage over the earlier one, so the mitre is a
 * colour boundary rather than a gap, at the cost of displacing the diagonal by at most this much.
 */
constexpr SkScalar kMitreOverlap = 1.0F;

/**
 * The wedge one border side owns: its own outer edge, its own inner edge, and the two diagonals between them, so
 * each corner is split on the diagonal and the four wedges tile the ring. Clipping the ring by one isolates one
 * side.
 */
SkPath edgeWedge(const SkPoint& firstOuter, const SkPoint& secondOuter, const SkPoint& secondInner,
                 const SkPoint& firstInner) {
    SkPathBuilder wedge;

    wedge.moveTo(firstOuter);
    wedge.lineTo(secondOuter);
    wedge.lineTo(secondInner);
    wedge.lineTo(firstInner);
    wedge.close();

    return wedge.detach();
}

/**
 * The four wedges, in paint order: top, right, bottom, left. Each is grown by `kMitreOverlap` along its own
 * tangential axis, which pushes both of its mitres into its neighbours; the clip is intersected with the ring
 * either way, so growing past the frame draws nothing extra.
 */
std::array<SkPath, 4> edgeWedges(const SkRect& outer, const SkRect& inner) {
    return {edgeWedge({outer.fLeft - kMitreOverlap, outer.fTop}, {outer.fRight + kMitreOverlap, outer.fTop},
                      {inner.fRight + kMitreOverlap, inner.fTop}, {inner.fLeft - kMitreOverlap, inner.fTop}),
            edgeWedge({outer.fRight, outer.fTop - kMitreOverlap}, {outer.fRight, outer.fBottom + kMitreOverlap},
                      {inner.fRight, inner.fBottom + kMitreOverlap}, {inner.fRight, inner.fTop - kMitreOverlap}),
            edgeWedge({outer.fRight + kMitreOverlap, outer.fBottom}, {outer.fLeft - kMitreOverlap, outer.fBottom},
                      {inner.fLeft - kMitreOverlap, inner.fBottom}, {inner.fRight + kMitreOverlap, inner.fBottom}),
            edgeWedge({outer.fLeft, outer.fBottom + kMitreOverlap}, {outer.fLeft, outer.fTop - kMitreOverlap},
                      {inner.fLeft, inner.fTop - kMitreOverlap}, {inner.fLeft, inner.fBottom + kMitreOverlap})};
}

void paintEdge(SkCanvas& canvas, const SkRRect& outer, const SkRRect& inner, const SkPath& wedge, uint32_t colorArgb) {
    if (SkColorGetA(colorArgb) == 0) {
        return;
    }

    SkPaint paint;

    paint.setAntiAlias(true);
    paint.setColor(colorArgb);

    const SkAutoCanvasRestore restore(&canvas, true);

    canvas.clipPath(wedge, true);
    canvas.drawDRRect(outer, inner, paint);
}

/**
 * The dash pattern one side's style asks for, or nothing when it is solid.
 *
 * CSS and both React Native platforms draw a dash as a run of the border's own width and a dot as a round cap on
 * a zero-length run, so both patterns are expressed in multiples of that width rather than in absolute points: a
 * four-point dashed border and a one-point one look like the same border at two sizes, which is what an author
 * means by `dashed`.
 */
constexpr SkScalar kDashLengthInWidths = 3.0F;
constexpr SkScalar kDashGapInWidths = 2.0F;
constexpr SkScalar kDotGapInWidths = 2.0F;

sk_sp<SkPathEffect> toDashEffect(facebook::react::BorderStyle borderStyle, SkScalar borderWidth) {
    if (borderStyle == facebook::react::BorderStyle::Dashed) {
        const std::array<SkScalar, 2> pattern{kDashLengthInWidths * borderWidth, kDashGapInWidths * borderWidth};

        return SkDashPathEffect::Make(pattern, 0.0F);
    }

    if (borderStyle == facebook::react::BorderStyle::Dotted) {
        // A zero-length on-interval under a round cap is a dot, which is what every other platform draws.
        const std::array<SkScalar, 2> pattern{0.0F, kDotGapInWidths * borderWidth};

        return SkDashPathEffect::Make(pattern, 0.0F);
    }

    return nullptr;
}

/**
 * Whether a ring can be drawn as one dashed stroke: the four widths have to be the same, because a stroke has one
 * width and a ring with four is four different strokes that no dash phase can be continuous across. A dashed
 * border with uneven widths therefore draws solid, which is the deviation *View props fidelity* records.
 */
bool isUniformWidth(const facebook::react::BorderWidths& widths) {
    return widths.left == widths.top && widths.left == widths.right && widths.left == widths.bottom && widths.left > 0;
}

/**
 * The dashed or dotted ring: one stroke down the middle of the band, so the dash phase runs continuously around
 * the corners instead of restarting on each side. `drawDRRect` cannot do this — it fills the difference between
 * two rounded rects and has no path to dash along — so this is the one place the ring is a stroke.
 *
 * The per-side colours still come from the wedge clips the solid path uses, and each side is a clipped portion of
 * the *same* stroked path, so a four-colour dashed border keeps one phase rather than four.
 */
void paintDashedBorder(SkCanvas& canvas, const ScenePrimitive& primitive, const SceneRoundedBox& borderBox,
                       sk_sp<SkPathEffect> dashEffect) {
    const SkScalar borderWidth = static_cast<SkScalar>(primitive.borderWidths.left);
    const facebook::react::BorderWidths halfWidths{.left = primitive.borderWidths.left / 2,
                                                   .top = primitive.borderWidths.top / 2,
                                                   .right = primitive.borderWidths.right / 2,
                                                   .bottom = primitive.borderWidths.bottom / 2};
    const SkRRect centreLine = toSkRRect(roundedContentBox(borderBox, halfWidths));
    const facebook::react::RectangleEdges<uint32_t>& colors = primitive.borderColorsArgb;
    const std::array<uint32_t, 4> sideColors{colors.top, colors.right, colors.bottom, colors.left};
    SkPaint paint;

    paint.setAntiAlias(true);
    paint.setStyle(SkPaint::kStroke_Style);
    paint.setStrokeWidth(borderWidth);
    paint.setStrokeCap(SkPaint::kRound_Cap);
    paint.setPathEffect(std::move(dashEffect));

    if (colors.left == colors.top && colors.left == colors.right && colors.left == colors.bottom) {
        if (SkColorGetA(colors.left) == 0) {
            return;
        }

        paint.setColor(colors.left);
        canvas.drawRRect(centreLine, paint);

        return;
    }

    const std::array<SkPath, 4> wedges =
        edgeWedges(toSkRect(borderBox), toSkRect(roundedContentBox(borderBox, primitive.borderWidths)));

    for (size_t side = 0; side < wedges.size(); side++) {
        if (SkColorGetA(sideColors[side]) == 0) {
            continue;
        }

        const SkAutoCanvasRestore restore(&canvas, true);

        paint.setColor(sideColors[side]);
        canvas.clipPath(wedges[side], true);
        canvas.drawRRect(centreLine, paint);
    }
}

constexpr SkScalar kInsetShadowMargin = 256.0F;

/**
 * A Gaussian sigma from a CSS blur radius. CSS defines the blur as the full width of the transition, which is two
 * standard deviations; Skia's mask filter wants one. Zero blur is a hard-edged shadow, and Skia draws that with
 * no mask filter at all rather than with a zero sigma.
 */
constexpr SkScalar kSigmasPerBlurRadius = 2.0F;

sk_sp<SkMaskFilter> toBlur(float blurRadius) {
    if (blurRadius <= 0.0F) {
        return nullptr;
    }

    return SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, blurRadius / kSigmasPerBlurRadius);
}

/**
 * The same CSS-to-Gaussian conversion as `toBlur`, for an `<Image>`'s `blurRadius` instead of a shadow's: both are
 * `kSigmasPerBlurRadius` because both are Skia asking for a sigma where React Native's prop is the CSS full width.
 * `nullptr` for zero keeps `blurRadius: 0` exactly the paint calls a plain image made before this filter existed.
 */
sk_sp<SkImageFilter> toImageBlur(float blurRadius) {
    if (blurRadius <= 0.0F) {
        return nullptr;
    }

    const SkScalar sigma = blurRadius / kSigmasPerBlurRadius;

    return SkImageFilters::Blur(sigma, sigma, SkTileMode::kDecal, nullptr);
}

SkRRect spreadAndOffset(const SkRRect& box, const SceneShadow& shadow) {
    SkRRect spread;

    // A negative spread shrinks the box and can turn it inside out; `outset` with a negative amount is the
    // documented way to inset and clamps the radii itself.
    box.outset(shadow.spreadDistance, shadow.spreadDistance, &spread);
    spread.offset(shadow.offsetX, shadow.offsetY);

    return spread;
}

/**
 * The shadows a node casts outside itself, drawn before anything of the node is, last one first: CSS paints the
 * shadow written first on top of the ones after it, so the list is drawn back to front.
 *
 * The node's own rounded box is clipped *out* first, which is the CSS rule: an outset shadow is never painted
 * where the box is, so a translucent box does not darken over its own shadow. The ancestors' clips are already
 * on the canvas, so a shadow that reaches past an `overflow: hidden` ancestor is cut where the ancestor cuts —
 * inside the ancestor's clip and outside the node's own is issue #67's fourth requirement.
 */
void paintOutsetShadows(SkCanvas& canvas, const ScenePrimitive& primitive, const SkRRect& outer) {
    const SkAutoCanvasRestore restore(&canvas, true);

    canvas.clipRRect(outer, SkClipOp::kDifference, true);

    for (const SceneShadow& shadow : std::ranges::reverse_view(primitive.shadows)) {
        if (shadow.isInset || SkColorGetA(shadow.colorArgb) == 0) {
            continue;
        }

        SkPaint paint;

        paint.setAntiAlias(true);
        paint.setColor(shadow.colorArgb);
        paint.setMaskFilter(toBlur(shadow.blurRadius));
        canvas.drawRRect(spreadAndOffset(outer, shadow), paint);
    }
}

/**
 * The shadows a node casts inside itself, back to front like the outset ones, drawn over its fill and under its
 * content: the blurred ring between
 * the box and the box inset by the spread and moved by the offset, clipped to the box so nothing leaks out.
 * A rectangle far larger than the box carries the ring's outside as an even-odd fill, so the blur has something
 * to fade from on every side.
 */
void paintInsetShadows(SkCanvas& canvas, const ScenePrimitive& primitive, const SkRRect& outer) {
    const SkAutoCanvasRestore restore(&canvas, true);

    canvas.clipRRect(outer, SkClipOp::kIntersect, true);

    for (const SceneShadow& shadow : std::ranges::reverse_view(primitive.shadows)) {
        if (!shadow.isInset || SkColorGetA(shadow.colorArgb) == 0) {
            continue;
        }

        SkRRect hole;
        const SceneShadow inwards{.offsetX = shadow.offsetX,
                                  .offsetY = shadow.offsetY,
                                  .blurRadius = shadow.blurRadius,
                                  .spreadDistance = -shadow.spreadDistance,
                                  .colorArgb = shadow.colorArgb,
                                  .isInset = true};
        SkPathBuilder ring;

        hole = spreadAndOffset(outer, inwards);
        ring.setFillType(SkPathFillType::kEvenOdd);
        ring.addRect(outer.rect().makeOutset(kInsetShadowMargin, kInsetShadowMargin));
        ring.addRRect(hole);

        SkPaint paint;

        paint.setAntiAlias(true);
        paint.setColor(shadow.colorArgb);
        paint.setMaskFilter(toBlur(shadow.blurRadius));
        canvas.drawPath(ring.detach(), paint);
    }
}

/**
 * The border ring: the difference between the node's rounded border box and the content box the per-side widths
 * leave inside it, painted in each side's own colour.
 *
 * `drawDRRect` rather than four filled trapezoids, because the ring is where the two rounded rects differ and
 * Skia already has that primitive: building the outer arc, the inner arc and the two mitres into a path per side
 * would re-derive by hand the geometry `SceneRoundedBox` already carries, and would have to re-derive the CSS
 * inner-radius rule with it. Four identical colours skip the clips entirely and draw the whole ring at once,
 * which is both the common case and the only way an entirely mitre-free ring is drawn.
 *
 * A side whose colour is fully transparent draws nothing and takes nothing away from its neighbours, which is the
 * [core#34722](https://github.com/facebook/react-native/issues/34722) case: one transparent side must not erase
 * the other three. The ring is drawn straight onto the canvas with no layer, so a translucent border composites
 * against whatever is already there — [core#39286](https://github.com/facebook/react-native/issues/39286) — and
 * a translucent border on a rounded box is no different from an opaque one:
 * [core#49606](https://github.com/facebook/react-native/issues/49606).
 */
void paintBorder(SkCanvas& canvas, const ScenePrimitive& primitive, const SceneRoundedBox& borderBox,
                 const SkRRect& outer) {
    if (isUniformWidth(primitive.borderWidths)) {
        sk_sp<SkPathEffect> dashEffect =
            toDashEffect(primitive.borderStyles.left, static_cast<SkScalar>(primitive.borderWidths.left));

        if (dashEffect != nullptr) {
            paintDashedBorder(canvas, primitive, borderBox, std::move(dashEffect));

            return;
        }
    }

    const SceneRoundedBox contentBox = roundedContentBox(borderBox, primitive.borderWidths);
    const SkRRect inner = toSkRRect(contentBox);
    const facebook::react::RectangleEdges<uint32_t>& colors = primitive.borderColorsArgb;

    if (colors.left == colors.top && colors.left == colors.right && colors.left == colors.bottom) {
        if (SkColorGetA(colors.left) == 0) {
            return;
        }

        SkPaint paint;

        paint.setAntiAlias(true);
        paint.setColor(colors.left);
        canvas.drawDRRect(outer, inner, paint);

        return;
    }

    const std::array<SkPath, 4> wedges = edgeWedges(toSkRect(borderBox), toSkRect(contentBox));
    const std::array<uint32_t, 4> sideColors{colors.top, colors.right, colors.bottom, colors.left};

    for (size_t side = 0; side < wedges.size(); side++) {
        paintEdge(canvas, outer, inner, wedges[side], sideColors[side]);
    }
}

struct CachedParagraph {
    std::weak_ptr<const facebook::react::AttributedString> attributedString;
    facebook::react::ParagraphAttributes attributes;
    float width;
    std::unique_ptr<skia::textlayout::Paragraph> paragraph;
    uint64_t lastFrame;
};

using ParagraphCache = std::unordered_map<const facebook::react::AttributedString*, CachedParagraph>;
constexpr size_t kMaximumCachedParagraphs = 512;

/**
 * A `<Paragraph>` in the content box the scene resolved, laid out against that box's width.
 *
 * That width is the one Yoga laid the node out with, and the paragraph is laid out from the same
 * `AttributedString` through the same `layoutParagraph` the measurement used, so the lines drawn here are the
 * lines that were measured — including the truncation, which is inside that function.
 *
 * The box is clipped when `ellipsizeMode` is `clip`. The line limit already drops the lines that do not fit, so
 * the clip only ever cuts one thing: a token with no break opportunity in it, which SkParagraph lays past the end
 * of the line because there is nowhere to break it. `clip` is the mode that says to cut that mid-glyph rather
 * than to ellipsize it, which is what a null `TextUtils.TruncateAt` does on Android. Every other mode draws
 * unclipped, because a line box with a tall ascender legitimately overflows its frame — see *Vertical metrics
 * (#110)* in docs/cpp-toolchain.md.
 */
void paintParagraph(SkCanvas& canvas, const SceneTextContent& text, ParagraphCache& cache, uint64_t frame) {
    const bool isClipped = clipsToFrame(text.paragraphAttributes);
    const SkAutoCanvasRestore restore(&canvas, isClipped);

    if (isClipped) {
        canvas.clipRect(toSkRect(text.frame), false);
    }

    const float width = static_cast<float>(text.frame.size.width);
    const auto* attributedString = text.attributedString.get();
    const auto cached = cache.find(attributedString);
    const bool found = cached != cache.end();
    std::unique_ptr<skia::textlayout::Paragraph> uncachedParagraph;
    skia::textlayout::Paragraph* paragraph;

    if (found && cached->second.attributedString.lock() == text.attributedString &&
        cached->second.attributes == text.paragraphAttributes && cached->second.width == width) {
        paragraph = cached->second.paragraph.get();
        cached->second.lastFrame = frame;
    } else {
        uncachedParagraph = layoutParagraph(*attributedString, text.paragraphAttributes, width);
        paragraph = uncachedParagraph.get();
        if (found || cache.size() < kMaximumCachedParagraphs) {
            cache.insert_or_assign(attributedString, CachedParagraph{.attributedString = text.attributedString,
                                                                     .attributes = text.paragraphAttributes,
                                                                     .width = width,
                                                                     .paragraph = std::move(uncachedParagraph),
                                                                     .lastFrame = frame});
        }
    }

    paragraph->paint(&canvas, text.frame.origin.x, text.frame.origin.y);
}

void fillRect(SkCanvas& canvas, const facebook::react::Rect& rect, uint32_t colorArgb) {
    SkPaint paint;

    paint.setAntiAlias(false);
    paint.setColor(colorArgb);
    canvas.drawRect(toSkRect(rect), paint);
}

facebook::react::Rect offsetRect(const facebook::react::Rect& rect, facebook::react::Point origin) {
    return facebook::react::Rect{.origin = rect.origin + origin, .size = rect.size};
}

/**
 * A `<TextInput>`: the selection behind the text, the text, the composing run's underline, and the caret.
 *
 * All four are clipped to the field's content box and shifted by the field's own scroll offset, which is the
 * whole of horizontal scrolling for a single-line field — a caret that walked past the right edge moves the
 * paragraph left instead of drawing outside the box. react-native-macos#2905 is the same feature missing.
 *
 * The geometry is measured through `measureEditorGeometry`, which lays the paragraph out exactly as the paint
 * below does. That is two layouts of one string per frame, and it is deliberate for now: the alternative is a
 * second paragraph type crossing the Skia-free header boundary, and SkParagraph's own shaped-run cache absorbs
 * the repeat. It belongs with the rest of the frame-time work in issue #20.
 *
 * Both layouts go through `layoutEditorParagraph`, which never truncates by search, so the caret and selection
 * offsets the geometry was measured with address the very characters painted here (#251).
 */
void paintEditor(SkCanvas& canvas, const SceneTextContent& text, const SceneEditorContent& editor) {
    const SkAutoCanvasRestore restore(&canvas, true);
    const EditorGeometry geometry = measureEditorGeometry(text, editor);

    canvas.clipRect(toSkRect(text.frame), false);
    canvas.translate(-editor.state.scrollOffsetX, -editor.state.scrollOffsetY);

    for (const facebook::react::Rect& selection : geometry.selection) {
        fillRect(canvas, offsetRect(selection, text.frame.origin), editor.selectionColorArgb);
    }

    const std::unique_ptr<skia::textlayout::Paragraph> paragraph =
        layoutEditorParagraph(*text.attributedString, text.paragraphAttributes, geometry.layoutWidth);

    paragraph->paint(&canvas, text.frame.origin.x, text.frame.origin.y);

    for (const facebook::react::Rect& composition : geometry.composition) {
        const facebook::react::Rect underline{
            .origin = facebook::react::Point{.x = composition.origin.x + text.frame.origin.x,
                                             .y = composition.origin.y + text.frame.origin.y + composition.size.height -
                                                  kCompositionUnderlineHeight},
            .size = facebook::react::Size{.width = composition.size.width, .height = kCompositionUnderlineHeight}};

        fillRect(canvas, underline, editor.caretColorArgb);
    }

    if (editor.state.isCaretVisible) {
        fillRect(canvas, offsetRect(geometry.caret, text.frame.origin), editor.caretColorArgb);
    }
}

/**
 * Draws the decoded image inside the node's border box, clipped to the same rounded rectangle the background is
 * filled with, so a rounded `<Image>` is cut by its own corners and a `cover` fit is cut by its own frame.
 *
 * A source that has not finished decoding draws nothing. That is not an error state: the decode damages the frame
 * when it completes, so the next frame draws it.
 *
 * `repeat` is the one mode that is not a single `drawImageRect`: the placement rectangle is the first tile, and a
 * repeating shader anchored at it fills the frame.
 *
 * `blurRadius` is an image filter on the same paint, so the canvas clip above cuts its output exactly like the
 * unblurred pixels: the blur never reaches past the node's border box, and the node damages nothing more than its
 * frame for having one.
 */
void paintImage(SkCanvas& canvas, const ScenePrimitive& primitive, const SceneImageContent& image,
                const SkRRect& outer) {
    // The node's own pixels, not a lookup by URI: the scene attached them when it mounted the node or when the
    // decode reported, so an eviction since then cannot blank a node this frame was snapshotted with (#108).
    SkImage* const decoded = static_cast<SkImage*>(image.pixels.get());

    if (decoded == nullptr) {
        return;
    }

    const facebook::react::Size imageSize{.width = static_cast<facebook::react::Float>(decoded->width()),
                                          .height = static_cast<facebook::react::Float>(decoded->height())};
    const facebook::react::Rect placement = imagePlacement(image.resizeMode, primitive.frame, imageSize);
    const SkAutoCanvasRestore restore(&canvas, true);
    const SkSamplingOptions sampling{SkFilterMode::kLinear, SkMipmapMode::kNone};
    SkPaint paint;

    canvas.clipRRect(outer, true);
    paint.setAntiAlias(true);
    paint.setImageFilter(toImageBlur(image.blurRadius));

    // A tint carries the inherited opacity in its own alpha, because `SkSrcIn` multiplies the constant colour by
    // the image's coverage; setting the paint alpha as well would apply it twice.
    if (SkColorGetA(image.tintColorArgb) != 0) {
        paint.setColorFilter(SkColorFilters::Blend(image.tintColorArgb, SkBlendMode::kSrcIn));
    } else {
        paint.setAlphaf(image.opacity);
    }

    // Nine-slice takes priority over `resizeMode`, exactly as iOS' `resizableImage` does: a capped image is
    // always "resizable", and `resizeMode` has nothing left to place once the four edges and the centre are each
    // stretched to fit their own share of the frame.
    if (hasCapInsets(image.capInsets)) {
        const facebook::react::Rect center = capInsetsCenter(imageSize, image.capInsets);
        const SkIRect centerPixels = SkIRect::MakeXYWH(static_cast<int32_t>(std::lround(center.origin.x)),
                                                       static_cast<int32_t>(std::lround(center.origin.y)),
                                                       static_cast<int32_t>(std::lround(center.size.width)),
                                                       static_cast<int32_t>(std::lround(center.size.height)));

        canvas.drawImageNine(decoded, centerPixels, toSkRect(primitive.frame), SkFilterMode::kLinear, &paint);

        return;
    }

    if (image.resizeMode == SceneImageResizeMode::Repeat) {
        paint.setShader(decoded->makeShader(SkTileMode::kRepeat, SkTileMode::kRepeat, sampling,
                                            SkMatrix::Translate(placement.origin.x, placement.origin.y)));
        canvas.drawRect(toSkRect(primitive.frame), paint);

        return;
    }

    canvas.drawImageRect(decoded, toSkRect(placement), sampling, &paint);
}

/**
 * The track and the thumb of a `<Switch>`, in that order.
 *
 * Every number here comes from `switchGeometry` and `switchTrackColorArgb`, which live in a translation unit that
 * links no Skia and is inside the coverage gate: this function turns two shapes and two colours into three Skia
 * calls and computes nothing. The thumb is drawn over the track without a clip, because the geometry already
 * keeps it a whole inset inside the pill at both ends.
 */
void paintSwitch(SkCanvas& canvas, const ScenePrimitive& primitive, const SceneSwitchContent& content) {
    const SwitchGeometry geometry = switchGeometry(primitive.frame, content.thumbProgress);
    SkPaint paint;

    paint.setAntiAlias(true);
    paint.setColor(switchTrackColorArgb(content));
    canvas.drawRRect(toSkRRect(geometry.track), paint);
    paint.setColor(content.thumbColorArgb);
    canvas.drawCircle(geometry.thumbCenter.x, geometry.thumbCenter.y, geometry.thumbRadius, paint);
}

/**
 * The arc of an `<ActivityIndicator>`, at the angle its own elapsed time has reached.
 *
 * A stopped indicator with `hidesWhenStopped` draws nothing at all rather than drawing at zero alpha, so the
 * pixels behind it are the ones the previous frame left there.
 */
void paintActivityIndicator(SkCanvas& canvas, const ScenePrimitive& primitive,
                            const SceneActivityIndicatorContent& content) {
    if (!isActivityIndicatorVisible(content)) {
        return;
    }

    const ActivityIndicatorGeometry geometry = activityIndicatorGeometry(primitive.frame, content);
    SkPaint paint;

    paint.setAntiAlias(true);
    paint.setStyle(SkPaint::kStroke_Style);
    paint.setStrokeCap(SkPaint::kRound_Cap);
    paint.setStrokeWidth(geometry.strokeWidth);
    paint.setColor(content.colorArgb);
    canvas.drawArc(toSkRect(geometry.bounds), geometry.startAngleDegrees, geometry.sweepAngleDegrees, false, paint);
}

/**
 * The focus ring, stroked on the inside edge of the node's own rounded border box.
 *
 * Inside rather than around it, which is the one place this departs from the macOS ring: an outset ring would
 * paint outside the frame the scene damages for that node, and every damage rectangle in this renderer is a
 * primitive's own transformed frame. A ring the damage math already covers needs no term of its own, and
 * react-native-macos#2063 is what an outset ring that disagrees with its own geometry looks like.
 */
void paintFocusRing(SkCanvas& canvas, const SceneRoundedBox& borderBox) {
    // Half the stroke, because a stroke is centred on its path: the ring then occupies exactly the outermost
    // kFocusRingWidth points of the frame and not one point outside it.
    constexpr facebook::react::Float kRingInset = kFocusRingWidth / 2;
    const facebook::react::BorderWidths ringWidths{
        .left = kRingInset, .top = kRingInset, .right = kRingInset, .bottom = kRingInset};
    const SkRRect ring = toSkRRect(roundedContentBox(borderBox, ringWidths));

    SkPaint paint;

    paint.setAntiAlias(true);
    paint.setStyle(SkPaint::kStroke_Style);
    paint.setStrokeWidth(kFocusRingWidth);
    paint.setColor(kFocusRingColor);
    canvas.drawRRect(ring, paint);
}

/**
 * Fills the node's own rounded border box, which is the one geometry the solid background colour and every
 * gradient layer share, so a rounded corner cuts all of them identically.
 */
void fillBorderBox(SkCanvas& canvas, const SkRRect& outer, const SkPaint& paint) {
    // drawRRect is documented to accept a square-cornered rrect, but not documented to route it to drawRect.
    // Saying so here keeps the pre-radius goldens byte-identical instead of relying on an internal fast path.
    if (outer.isRect()) {
        canvas.drawRect(outer.rect(), paint);
    } else {
        canvas.drawRRect(outer, paint);
    }
}

/**
 * The `experimental_backgroundImage` gradient layers, over the solid background colour and under everything else.
 *
 * Back to front, because CSS paints the first background image nearest the viewer — which is why React Native's
 * Android drawable walks the same list in reverse. The node's opacity is the paint alpha rather than something
 * multiplied into every stop.
 */
void paintBackgroundImages(SkCanvas& canvas, const ScenePrimitive& primitive, const SkRRect& outer) {
    for (size_t remaining = primitive.backgroundImage.size(); remaining > 0; remaining--) {
        const sk_sp<SkShader> shader = makeGradientShader(primitive.backgroundImage[remaining - 1], primitive.frame);

        if (shader == nullptr) {
            continue;
        }

        SkPaint paint;

        paint.setAntiAlias(true);
        paint.setAlphaf(primitive.backgroundImageOpacity);
        paint.setShader(shader);
        fillBorderBox(canvas, outer, paint);
    }
}

void paintPrimitive(SkCanvas& canvas, const ScenePrimitive& primitive, ParagraphCache& paragraphCache, uint64_t frame,
                    const SkIRect& content) {
    const SceneRoundedBox borderBox = roundedBorderBox(primitive.frame, primitive.borderRadii);
    const SkRRect outer = toSkRRect(borderBox);

    paintOutsetShadows(canvas, primitive, outer);

    const float sigma = primitive.backdropSigma;
    if (sigma > 0) {
        const SkAutoCanvasRestore restore(&canvas, true);
        const auto& ramp = primitive.backdropRamp;
        sk_sp<SkImageFilter> filter;
        if (!ramp) {
            SkColorMatrix saturation;
            saturation.setSaturation(1.8F);
            filter = SkImageFilters::ColorFilter(SkColorFilters::Matrix(saturation), nullptr);
        }
        const auto inverse = canvas.getLocalToDeviceAs3x3().invert();
        if ((ramp || content.top() > 0) && inverse && inverse->isScaleTranslate()) {
            filter =
                SkImageFilters::Crop(inverse->mapRect(SkRect::Make(content)), SkTileMode::kClamp, std::move(filter));
        }
        SkPaint composite;
        if (ramp) {
            filter = makeProgressiveBlur(sigma, *ramp, toSkRect(primitive.frame), std::move(filter));
        } else {
            filter = SkImageFilters::Blur(sigma, sigma, SkTileMode::kClamp, std::move(filter));
            composite.setBlendMode(SkBlendMode::kSrc);
        }
        canvas.clipRRect(outer, true);
        canvas.saveLayer(SkCanvas::SaveLayerRec(nullptr, &composite, filter.get(), 0));
        canvas.drawColor(primitive.backgroundColorArgb);
    } else if (SkColorGetA(primitive.backgroundColorArgb) != 0) {
        SkPaint paint;

        paint.setAntiAlias(true);
        paint.setColor(primitive.backgroundColorArgb);
        fillBorderBox(canvas, outer, paint);
    }

    paintBackgroundImages(canvas, primitive, outer);
    paintInsetShadows(canvas, primitive, outer);

    // Before the border, because React Native draws borders inside the frame and therefore over the content.
    if (primitive.image.has_value()) {
        paintImage(canvas, primitive, primitive.image.value(), outer);
    }

    if (primitive.svg) {
        paintSvg(canvas, *primitive.svg, primitive.frame);
    }

    if (primitive.switchControl.has_value()) {
        paintSwitch(canvas, primitive, primitive.switchControl.value());
    }

    if (primitive.activityIndicator.has_value()) {
        paintActivityIndicator(canvas, primitive, primitive.activityIndicator.value());
    }

    paintBorder(canvas, primitive, borderBox, outer);

    if (primitive.text.has_value() && primitive.editor.has_value()) {
        paintEditor(canvas, primitive.text.value(), primitive.editor.value());
    } else if (primitive.text.has_value()) {
        paintParagraph(canvas, primitive.text.value(), paragraphCache, frame);
    }

    // Last, so the ring is never covered by the node's own content.
    if (primitive.text.has_value() && !primitive.focusedTextTags.empty()) {
        // Text can overflow its paragraph, and `primitiveDamageBounds` reports the paragraph.
        for (const facebook::react::Rect& line : textLineRects(primitive.text.value(), primitive.focusedTextTags)) {
            const facebook::react::Rect visible = facebook::react::Rect::intersect(line, primitive.frame);

            if (visible.size.height > 0) {
                paintFocusRing(canvas,
                               {.bounds = outsetBy(visible, facebook::react::EdgeInsets{.left = kFocusRingWidth,
                                                                                        .right = kFocusRingWidth})});
            }
        }
    } else if (primitive.focusRing) {
        paintFocusRing(canvas, borderBox);
    }
}

bool imageCoversCanvas(const SkCanvas& canvas, const SkMatrix& baseMatrix, const ScenePrimitive& primitive) {
    if (!primitive.image || !primitive.clips.empty() || !primitive.opensLayers.empty() ||
        primitive.backdropSigma != 0 || !toSkMatrix(primitive.matrix).isIdentity() || !baseMatrix.isScaleTranslate() ||
        baseMatrix.getScaleX() <= 0 || baseMatrix.getScaleY() <= 0) {
        return false;
    }

    const auto& image = *primitive.image;
    const auto* pixels = static_cast<const SkImage*>(image.pixels.get());
    const SkIRect bounds = SkIRect::MakeSize(canvas.getBaseLayerSize());
    return pixels && pixels->isOpaque() && image.opacity == 1 && image.resizeMode == SceneImageResizeMode::Stretch &&
           SkColorGetA(image.tintColorArgb) == 0 && image.blurRadius == 0 && !hasCapInsets(image.capInsets) &&
           toSkRRect(roundedBorderBox(primitive.frame, primitive.borderRadii)).isRect() && canvas.isClipRect() &&
           canvas.getDeviceClipBounds() == bounds &&
           baseMatrix.mapRect(toSkRect(primitive.frame)) == SkRect::Make(bounds);
}

} // namespace

/**
 * Clips to the union of the damage rectangles, in the canvas' current coordinate space.
 *
 * Each rectangle is rounded out to whole pixels and outset by one before it becomes part of the region, and
 * the clip itself is not anti-aliased: a partially covered clip edge would blend the new drawing into whatever
 * the previous frame left there, and a partial pixel is exactly what a full repaint would not produce.
 */
void clipToDamage(SkCanvas& canvas, const SceneDamage& damage) {
    const SkRect localClipBounds = canvas.getLocalClipBounds();
    SkRegion region;

    for (const facebook::react::Rect& rect : damage) {
        SkIRect pixels = toSkRect(rect).roundOut();

        pixels.outset(1, 1);
        region.op(pixels, SkRegion::kUnion_Op);
    }

    region.op(localClipBounds.roundOut(), SkRegion::kIntersect_Op);
    if (region.isRect()) {
        canvas.clipRect(SkRect::Make(region.getBounds()), false);
    } else {
        canvas.clipPath(region.getBoundaryPath(), false);
    }
}

void paintScene(SkCanvas& canvas, const SceneSnapshot& scene, const SceneDamage& damage, bool isBackgroundTransparent) {
    // Paragraph paint may mutate Skia's cached draw records, so reuse stays on the painting thread.
    thread_local ParagraphCache paragraphCache;
    thread_local uint64_t cachedFontGeneration = 0;
    thread_local uint64_t frame = 0;
    const uint64_t fontGeneration = applicationFontGeneration();

    ++frame;

    if (cachedFontGeneration != fontGeneration) {
        paragraphCache.clear();
        cachedFontGeneration = fontGeneration;
    } else if (paragraphCache.size() == kMaximumCachedParagraphs) {
        // Full, so everything the previous frame did not draw makes room for what this one will.
        std::erase_if(paragraphCache, [](const auto& entry) { return entry.second.lastFrame + 1 < frame; });
    }

    // Every matrix in a snapshot is absolute, so the canvas matrix is replaced rather than concatenated. The
    // surface's own matrix is preserved as the base so a scaled or translated canvas still composes correctly.
    const SkMatrix baseMatrix = canvas.getLocalToDeviceAs3x3();
    SkIRect content = canvas.getDeviceClipBounds();
    content.fTop = std::max(content.fTop, SkScalarCeilToInt(baseMatrix.getTranslateY()));
    const SkAutoCanvasRestore damageRestore(&canvas, true);

    if (!damage.empty()) {
        clipToDamage(canvas, expandBackdropDamage(scene, damage));
    }

    if (isBackgroundTransparent) {
        canvas.clear(SK_ColorTRANSPARENT);
    } else if (!scene.empty() && imageCoversCanvas(canvas, baseMatrix, scene.front())) {
        canvas.clear(SK_ColorBLACK);
    } else {
        canvas.clear(kSceneBackgroundColor);
    }

    for (const ScenePrimitive& primitive : scene) {
        // #105: a translucent subtree is one layer, composited once at its alpha, as React Native does.
        for (size_t layer = 0; layer < primitive.opensLayers.size(); ++layer) {
            const auto& [opacity, bounds] = primitive.opensLayers[layer];
            if (layer >= primitive.backdropLayers) {
                const SkRect layerBounds = toSkRect(bounds);
                canvas.saveLayerAlphaf(&layerBounds, opacity);
                continue;
            }
            SkPaint crossfade;
            crossfade.setBlender(SkBlenders::Arithmetic(0, opacity, 1 - opacity, 0, false));
            canvas.saveLayer(SkCanvas::SaveLayerRec(nullptr, &crossfade, SkCanvas::kInitWithPrevious_SaveLayerFlag));
        }

        {
            const SkAutoCanvasRestore restore(&canvas, true);

            for (const SceneClip& clip : primitive.clips) {
                canvas.setMatrix(SkMatrix::Concat(baseMatrix, toSkMatrix(clip.matrix)));
                canvas.clipRRect(toSkRRect(roundedBorderBox(clip.frame, clip.borderRadii)), true);
            }

            canvas.setMatrix(SkMatrix::Concat(baseMatrix, toSkMatrix(primitive.matrix)));
            paintPrimitive(canvas, primitive, paragraphCache, frame, content);
        }

        for (uint32_t closed = 0; closed < primitive.closesLayers; ++closed) {
            canvas.restore();
        }
    }
}

} // namespace react_native_linux
