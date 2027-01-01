#include "TextPipeline.h"

#include "AutomationProtocol.h"
#include "DefaultFontFamily.h"
#include "EllipsizeSearch.h"
#include "FontSizeScaling.h"
#include "LineBoxMetrics.h"
#include "ParagraphAttributesSignature.h"
#include "ParagraphLayoutCache.h"
#include "PinnedFontFamilies.h"
#include "ResourceResolver.h"
#include "TextDirection.h"
#include "TextGeometry.h"
#include "TextTransform.h"
#include "include/core/SkColor.h"
#include "include/core/SkFontMgr.h"
#include "include/core/SkFontStyle.h"
#include "include/core/SkFontTypes.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPoint.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkScalar.h"
#include "include/core/SkString.h"
#include "include/core/SkTypeface.h"
#include "include/ports/SkFontMgr_directory.h"
#include "include/ports/SkFontMgr_fontconfig.h"
#include "include/ports/SkFontScanner_FreeType.h"
#include "modules/skparagraph/include/DartTypes.h"
#include "modules/skparagraph/include/FontCollection.h"
#include "modules/skparagraph/include/ParagraphBuilder.h"
#include "modules/skparagraph/include/ParagraphStyle.h"
#include "modules/skparagraph/include/TextStyle.h"
#include "modules/skparagraph/include/TypefaceFontProvider.h"
#include "modules/skunicode/include/SkUnicode.h"
#include "modules/skunicode/include/SkUnicode_icu.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include <react/renderer/attributedstring/TextAttributes.h>
#include <react/renderer/attributedstring/primitives.h>
#include <react/renderer/graphics/Color.h>

namespace react_native_linux {

namespace {

// The family names of the fonts scripts/vendor-fonts.ts writes into packages/core/fonts, and the family
// skparagraph itself names as its default. Every text run asks for all of them, in that order.
constexpr char kBundledFontFamily[] = "Noto Sans";
// SkParagraph consults its dynamic manager before its asset manager for every family in a run.
constexpr std::string_view kApplicationFontPrefix = "rnl-app-font:";
// Noto Sans carries no emoji, so a codepoint outside it needs a second face. Naming that face in the family list
// rather than leaving it to `FontCollection::defaultEmojiFallback` is what makes it the *vendored* file: the
// character-fallback path only ever reaches a font manager's `matchFamilyStyleCharacter`, and the asset manager
// `SkFontMgr_New_Custom_Directory` builds answers nullptr to that, so an emoji resolved by fallback is resolved
// by fontconfig from whatever the machine has installed. A named family goes through `matchFamily` instead,
// which the asset manager does answer. See *Colour emoji and the fallback chain (#249)* in docs/cpp-toolchain.md.
constexpr char kEmojiFontFamily[] = "Noto Color Emoji";
// The right-to-left scripts the vendored Noto Sans does not carry, named for the same reason as the emoji face: a
// codepoint resolved by fallback goes to fontconfig, and a system font makes an Arabic or Hebrew golden depend on
// the machine (#72).
constexpr char kArabicFontFamily[] = "Noto Sans Arabic";
constexpr char kHebrewFontFamily[] = "Noto Sans Hebrew";
constexpr char kFallbackFontFamily[] = DEFAULT_FONT_FAMILY;
// The file `scripts/fonts.lock.json` pins for `kBundledFontFamily`'s regular weight — the face
// `FontFamilyRequestKind::VendoredDefault` resolves to, and what the automation channel of #214 reports as its
// path (see `reportResolvedDefaultFontFamily`).
constexpr char kDefaultFontFamilyFileName[] = "NotoSans-Regular.ttf";
constexpr char kEllipsisUtf8[] = "\xE2\x80\xA6";
constexpr float kDefaultFontSize = 14.0F;
constexpr float kUnlimitedLayoutWidth = 1.0e6F;
constexpr float kCaretWidth = 1.0F;
// The line height of an empty field, where there is no glyph to measure the caret against. It is the ratio
// SkParagraph's own strut uses for a font that reports no metrics, and it is only ever reached before the first
// character is typed.
constexpr float kEmptyLineHeightRatio = 1.2F;
constexpr char kSegmentationLocale[] = "en";

/**
 * `layout` takes a finite width, and React Native expresses "as wide as it wants" as an infinite maximum. A very
 * large finite width produces the same single-line result without feeding an infinity into Skia's arithmetic.
 */
float toLayoutWidth(float maximumWidth) {
    if (!std::isfinite(maximumWidth) || maximumWidth > kUnlimitedLayoutWidth) {
        return kUnlimitedLayoutWidth;
    }

    return std::max(maximumWidth, 0.0F);
}

SkColor toSkColor(facebook::react::SharedColor color) {
    return SkColorSetARGB(facebook::react::alphaFromColor(color), facebook::react::redFromColor(color),
                          facebook::react::greenFromColor(color), facebook::react::blueFromColor(color));
}

float resolvedFontSize(const facebook::react::TextAttributes& attributes) {
    const float fontSize = std::isnan(attributes.fontSize) ? kDefaultFontSize : static_cast<float>(attributes.fontSize);

    return scaledFontSize(fontSize, static_cast<float>(attributes.fontSizeMultiplier),
                          static_cast<float>(attributes.maxFontSizeMultiplier));
}

SkFontStyle::Slant toSlant(const facebook::react::TextAttributes& attributes) {
    if (attributes.fontStyle == facebook::react::FontStyle::Italic) {
        return SkFontStyle::kItalic_Slant;
    }

    if (attributes.fontStyle == facebook::react::FontStyle::Oblique) {
        return SkFontStyle::kOblique_Slant;
    }

    return SkFontStyle::kUpright_Slant;
}

SkFontStyle toFontStyle(const facebook::react::TextAttributes& attributes) {
    const int weight = attributes.fontWeight.has_value() ? static_cast<int>(attributes.fontWeight.value())
                                                         : static_cast<int>(SkFontStyle::kNormal_Weight);

    return SkFontStyle{weight, SkFontStyle::kNormal_Width, toSlant(attributes)};
}

/**
 * Reports a `fontFamily` that resolved to nothing, once per family name.
 *
 * A family nobody registered is substituted by the next one in the list, and a substitution nobody is told about
 * is the whole of react-native-windows [#16308](https://github.com/microsoft/react-native-windows/issues/16308):
 * an icon font that renders blank glyphs with no error anywhere. The text still draws — falling back is the right
 * behaviour, and refusing to draw would be worse — but it says so, and it says which family, which is the one
 * thing an author needs to find the missing asset.
 *
 * Once per name rather than once per paragraph, because a family that is missing is missing on every frame and a
 * line per frame is a line nobody reads. Guarded by the pipeline's own mutex, which every layout already takes.
 */
void reportUnresolvedFontFamily(const std::string& family, const SkString& substitute) {
    static std::unordered_set<std::string> reportedFamilies;

    if (reportedFamilies.insert(family).second) {
        reportNativeError("text", "fontFamily \"" + family + "\" is not registered; drawing \"" +
                                      std::string(substitute.c_str()) + "\" instead");
    }
}

/**
 * Names what a CSS generic family (`serif`, `monospace`, `cursive`, `fantasy`) resolved to, once per name.
 *
 * These are the `FontFamilyRequestKind::FontconfigGeneric` families: there is no vendored face to prefer over
 * the host's own answer, so the resolution is correct rather than a substitution, and is logged rather than
 * reported through the #70 diagnostic. Logging it once is what makes a broken host alias — resolving `monospace`
 * to a proportional face, say — visible without treating a legitimate answer as a failure.
 */
void reportGenericFontFamilyResolution(const std::string& family, const SkString& resolved) {
    static std::unordered_set<std::string> reportedFamilies;

    if (reportedFamilies.insert(family).second) {
        std::cerr << "[rnl-text] fontFamily \"" << family << "\" resolved to \"" << resolved.c_str()
                  << "\" via fontconfig" << std::endl;
    }
}

struct ResolvedFaceNames {
    SkString family;
    SkString postScriptName;
};

/**
 * The names of the face `fontCollection` resolves `attributes.fontFamily` to, both empty if nothing did — shared by
 * `FontconfigGeneric` and `Named` requests, which differ only in what they do with the answer.
 */
ResolvedFaceNames resolveRequestedFace(const facebook::react::TextAttributes& attributes,
                                       skia::textlayout::FontCollection& fontCollection) {
    const std::vector<SkString> requested{SkString{attributes.fontFamily}};
    const std::vector<sk_sp<SkTypeface>> resolved = fontCollection.findTypefaces(requested, toFontStyle(attributes));
    ResolvedFaceNames names;

    if (!resolved.empty() && resolved.front() != nullptr) {
        resolved.front()->getFamilyName(&names.family);
        resolved.front()->getPostScriptName(&names.postScriptName);
    }

    return names;
}

std::vector<SkString> resolveGenericFamily(const facebook::react::TextAttributes& attributes,
                                           skia::textlayout::FontCollection& fontCollection) {
    const SkString resolvedFamily = resolveRequestedFace(attributes, fontCollection).family;

    if (!resolvedFamily.isEmpty()) {
        reportGenericFontFamilyResolution(attributes.fontFamily, resolvedFamily);
    }

    return {SkString{attributes.fontFamily}};
}

SkString applicationFontKey(SkString family) {
    if (family.equals(kBundledFontFamily) || std::string_view(family.c_str()).starts_with(kApplicationFontPrefix)) {
        family.prepend(kApplicationFontPrefix);
    }

    return family;
}

sk_sp<SkTypeface> matchApplicationTypeface(const SkString& key, const SkFontStyle& style);

std::vector<SkString> resolveNamedFamily(const facebook::react::TextAttributes& attributes,
                                         skia::textlayout::FontCollection& fontCollection) {
    const bool usesBundledFamilyName = attributes.fontFamily == kBundledFontFamily;
    const bool usesReservedPrefix = attributes.fontFamily.starts_with(kApplicationFontPrefix);
    const SkString applicationKey = applicationFontKey(SkString{attributes.fontFamily});
    const SkFontStyle requestedStyle = toFontStyle(attributes);
    const sk_sp<SkTypeface> applicationFace = matchApplicationTypeface(applicationKey, requestedStyle);

    if (applicationFace != nullptr) {
        if (usesBundledFamilyName && (attributes.fontWeight.has_value() || attributes.fontStyle.has_value()) &&
            applicationFace->fontStyle() != requestedStyle) {
            return {};
        }

        return {applicationKey};
    }

    if (usesReservedPrefix) {
        reportUnresolvedFontFamily(attributes.fontFamily, SkString{kBundledFontFamily});

        return {};
    }

    const ResolvedFaceNames resolved = resolveRequestedFace(attributes, fontCollection);

    if (!resolved.family.equals(attributes.fontFamily.c_str()) &&
        !resolved.postScriptName.equals(attributes.fontFamily.c_str())) {
        reportUnresolvedFontFamily(attributes.fontFamily, resolved.family);
    }

    return {SkString{attributes.fontFamily}};
}

/**
 * The family list every text run asks for, in order — #372's answer to "what does `fontFamily` mean when it is
 * unset, a CSS generic, or a name nobody registered":
 *
 * 1. The requested family, resolved per `classifyFontFamilyRequest`: nothing, for the vendored default (see
 *    below); fontconfig's own answer, logged once, for a CSS generic other than the default; or the name itself,
 *    diagnosed by #70 if it substitutes, for anything else.
 * 2. `kBundledFontFamily` (the vendored Noto Sans), the vendored Noto Sans Arabic and Hebrew, and `kEmojiFontFamily`
 *    (the vendored Noto Color Emoji).
 * 3. `kFallbackFontFamily`, skparagraph's own default.
 *
 * An unset `fontFamily`, `sans-serif` and `system-ui` add nothing at step 1, so the vendored Noto Sans at step 2
 * is what resolves — never fontconfig's `sans-serif` alias, which is how electron/electron#53499's KDE Wayland
 * interface ended up entirely in monospace. See `DefaultFontFamily.h`.
 */
std::vector<SkString> toFontFamilies(const facebook::react::TextAttributes& attributes,
                                     skia::textlayout::FontCollection& fontCollection) {
    std::vector<SkString> families;

    switch (classifyFontFamilyRequest(attributes.fontFamily)) {
    case FontFamilyRequestKind::VendoredDefault:
        break;
    case FontFamilyRequestKind::FontconfigGeneric:
        families = resolveGenericFamily(attributes, fontCollection);
        break;
    case FontFamilyRequestKind::Named:
        families = resolveNamedFamily(attributes, fontCollection);
        break;
    }

    families.emplace_back(kBundledFontFamily);
    families.emplace_back(kArabicFontFamily);
    families.emplace_back(kHebrewFontFamily);
    families.emplace_back(kEmojiFontFamily);
    families.emplace_back(kFallbackFontFamily);

    return families;
}

skia::textlayout::TextDecoration toDecoration(const facebook::react::TextAttributes& attributes) {
    if (!attributes.textDecorationLineType.has_value()) {
        return skia::textlayout::TextDecoration::kNoDecoration;
    }

    switch (attributes.textDecorationLineType.value()) {
    case facebook::react::TextDecorationLineType::Underline:
        return skia::textlayout::TextDecoration::kUnderline;
    case facebook::react::TextDecorationLineType::Strikethrough:
        return skia::textlayout::TextDecoration::kLineThrough;
    case facebook::react::TextDecorationLineType::UnderlineStrikethrough:
        return static_cast<skia::textlayout::TextDecoration>(skia::textlayout::TextDecoration::kUnderline |
                                                             skia::textlayout::TextDecoration::kLineThrough);
    case facebook::react::TextDecorationLineType::None:
        return skia::textlayout::TextDecoration::kNoDecoration;
    }

    return skia::textlayout::TextDecoration::kNoDecoration;
}

skia::textlayout::TextDecorationStyle toDecorationStyle(const facebook::react::TextAttributes& attributes) {
    if (!attributes.textDecorationStyle.has_value()) {
        return skia::textlayout::TextDecorationStyle::kSolid;
    }

    switch (attributes.textDecorationStyle.value()) {
    case facebook::react::TextDecorationStyle::Solid:
        return skia::textlayout::TextDecorationStyle::kSolid;
    case facebook::react::TextDecorationStyle::Double:
        return skia::textlayout::TextDecorationStyle::kDouble;
    case facebook::react::TextDecorationStyle::Dotted:
        return skia::textlayout::TextDecorationStyle::kDotted;
    case facebook::react::TextDecorationStyle::Dashed:
        return skia::textlayout::TextDecorationStyle::kDashed;
    case facebook::react::TextDecorationStyle::Wavy:
        return skia::textlayout::TextDecorationStyle::kWavy;
    }

    return skia::textlayout::TextDecorationStyle::kSolid;
}

/**
 * `textShadowRadius` follows the same iOS convention as the `<View>` quartet's `shadowRadius`
 * (`RetainedScene.cpp`'s `kSigmasPerBlurRadius` comment): it already *is* the Gaussian sigma SkParagraph's
 * `TextShadow::fBlurSigma` wants, so it crosses with no conversion. A shadow is added only when `textShadowColor`
 * is a colour someone actually set — an offset or a radius with no colour has nothing to paint, and React
 * Native's own default `textShadowColor` is unset, not black.
 */
void applyTextShadow(skia::textlayout::TextStyle& style, const facebook::react::TextAttributes& attributes) {
    if (!facebook::react::isColorMeaningful(attributes.textShadowColor)) {
        return;
    }

    const facebook::react::Size offset = attributes.textShadowOffset.value_or(facebook::react::Size{0.0F, 0.0F});
    const float blurSigma =
        std::isnan(attributes.textShadowRadius) ? 0.0F : static_cast<float>(attributes.textShadowRadius);

    style.addShadow(skia::textlayout::TextShadow{toSkColor(attributes.textShadowColor),
                                                 SkPoint::Make(offset.width, offset.height), blurSigma});
}

/**
 * `fontVariant` is a bitmask (`FontVariant` in `primitives.h`) of every variant `<Text>` can ask for at once;
 * each bit that is one of the four the golden matrix covers becomes the OpenType feature tag SkParagraph passes
 * straight through to HarfBuzz. The remaining sixteen stylistic-set bits are not mapped: nothing in this
 * codebase exercises them and the Prime Directive is to map what is proven, not what is possible.
 */
void applyFontVariant(skia::textlayout::TextStyle& style, const facebook::react::TextAttributes& attributes) {
    if (!attributes.fontVariant.has_value()) {
        return;
    }

    const int variant = static_cast<int>(attributes.fontVariant.value());

    if ((variant & static_cast<int>(facebook::react::FontVariant::SmallCaps)) != 0) {
        style.addFontFeature(SkString("smcp"), 1);
    }

    if ((variant & static_cast<int>(facebook::react::FontVariant::OldstyleNums)) != 0) {
        style.addFontFeature(SkString("onum"), 1);
    }

    if ((variant & static_cast<int>(facebook::react::FontVariant::LiningNums)) != 0) {
        style.addFontFeature(SkString("lnum"), 1);
    }

    if ((variant & static_cast<int>(facebook::react::FontVariant::TabularNums)) != 0) {
        style.addFontFeature(SkString("tnum"), 1);
    }
}

/**
 * `lineHeight` is an absolute point value in React Native and a multiple of the font size in Skia, so the ratio is
 * what crosses the boundary. Half leading splits the extra space above and below the line, which is what both
 * React Native platforms and CSS do; when `lineHeight` is under the font's own ascent plus descent that split is
 * negative and the glyphs overflow their line box rather than being shrunk or clipped. The arithmetic and the
 * policy are `src/LineBoxMetrics.h` and *Vertical metrics (#110)* in docs/cpp-toolchain.md.
 */
void applyLineHeight(skia::textlayout::TextStyle& style, const facebook::react::TextAttributes& attributes,
                     float fontSize) {
    const std::optional<float> ratio = lineHeightRatio(fontSize, static_cast<float>(attributes.lineHeight));

    if (!ratio.has_value()) {
        return;
    }

    style.setHeight(ratio.value());
    style.setHeightOverride(true);
    style.setHalfLeading(true);
}

skia::textlayout::TextStyle toTextStyle(const facebook::react::TextAttributes& attributes,
                                        skia::textlayout::FontCollection& fontCollection) {
    skia::textlayout::TextStyle style;
    const float fontSize = resolvedFontSize(attributes);

    style.setFontFamilies(toFontFamilies(attributes, fontCollection));
    style.setFontStyle(toFontStyle(attributes));
    style.setFontSize(fontSize);
    style.setFontHinting(SkFontHinting::kNone);
    style.setColor(toSkColor(attributes.foregroundColor));
    style.setDecoration(toDecoration(attributes));
    style.setDecorationStyle(toDecorationStyle(attributes));

    if (facebook::react::isColorMeaningful(attributes.textDecorationColor)) {
        style.setDecorationColor(toSkColor(attributes.textDecorationColor));
    } else {
        style.setDecorationColor(toSkColor(attributes.foregroundColor));
    }

    if (!std::isnan(attributes.letterSpacing)) {
        style.setLetterSpacing(static_cast<float>(attributes.letterSpacing));
    }

    if (facebook::react::isColorMeaningful(attributes.backgroundColor)) {
        SkPaint background;

        background.setColor(toSkColor(attributes.backgroundColor));
        style.setBackgroundPaint(background);
    }

    applyLineHeight(style, attributes, fontSize);
    applyTextShadow(style, attributes);
    applyFontVariant(style, attributes);

    return style;
}

skia::textlayout::TextAlign toTextAlign(const facebook::react::TextAttributes& attributes) {
    if (!attributes.alignment.has_value()) {
        return skia::textlayout::TextAlign::kStart;
    }

    switch (attributes.alignment.value()) {
    case facebook::react::TextAlignment::Left:
        return skia::textlayout::TextAlign::kLeft;
    case facebook::react::TextAlignment::Right:
        return skia::textlayout::TextAlign::kRight;
    case facebook::react::TextAlignment::Center:
        return skia::textlayout::TextAlign::kCenter;
    case facebook::react::TextAlignment::Justified:
        return skia::textlayout::TextAlign::kJustify;
    case facebook::react::TextAlignment::End:
        return skia::textlayout::TextAlign::kEnd;
    case facebook::react::TextAlignment::Natural:
    case facebook::react::TextAlignment::Start:
        return skia::textlayout::TextAlign::kStart;
    }

    return skia::textlayout::TextAlign::kStart;
}

/**
 * SkParagraph's own ellipsis is a tail ellipsis and nothing else, so only Tail sets it here. Head and Middle are
 * truncated by `layoutParagraph` instead, which rebuilds the string around a searched cut and inserts the
 * ellipsis as a fragment of its own; setting Skia's ellipsis as well would put a second one at the end of every
 * candidate it measures. Clip truncates with no ellipsis at all and lets the line limit cut the text.
 */
skia::textlayout::ParagraphStyle toParagraphStyle(const facebook::react::AttributedString& attributedString,
                                                  const facebook::react::ParagraphAttributes& paragraphAttributes,
                                                  skia::textlayout::FontCollection& fontCollection) {
    skia::textlayout::ParagraphStyle style;
    const facebook::react::TextAttributes& baseAttributes = attributedString.getBaseTextAttributes();

    style.setTextStyle(toTextStyle(baseAttributes, fontCollection));
    style.setTextAlign(toTextAlign(baseAttributes));
    style.setTextDirection(isRightToLeft(baseAttributes) ? skia::textlayout::TextDirection::kRtl
                                                         : skia::textlayout::TextDirection::kLtr);
    // kAll keeps the first line's ascent and the last line's descent inside the applied height, so every line box
    // in a paragraph is the same size. kDisableFirstAscent/kDisableLastDescent are the asymmetry upstream's two
    // platforms disagree over; see *Vertical metrics (#110)* in docs/cpp-toolchain.md.
    style.setTextHeightBehavior(skia::textlayout::TextHeightBehavior::kAll);

    if (paragraphAttributes.maximumNumberOfLines > 0) {
        style.setMaxLines(static_cast<size_t>(paragraphAttributes.maximumNumberOfLines));

        if (paragraphAttributes.ellipsizeMode == facebook::react::EllipsizeMode::Tail) {
            style.setEllipsis(SkString(kEllipsisUtf8));
        }
    }

    return style;
}

skia::textlayout::PlaceholderStyle toPlaceholderStyle(const facebook::react::AttributedString::Fragment& fragment) {
    const facebook::react::Size& size = fragment.parentShadowView.layoutMetrics.frame.size;

    return skia::textlayout::PlaceholderStyle{static_cast<float>(size.width), static_cast<float>(size.height),
                                              skia::textlayout::PlaceholderAlignment::kAboveBaseline,
                                              skia::textlayout::TextBaseline::kAlphabetic, 0.0F};
}

/**
 * Whether `kBundledFontFamily`'s face for `requestedStyle` is the exact file `scripts/fonts.lock.json` pins for
 * it, not merely some face under that family name. `matchFamily(...)->count() > 0` alone (the check this
 * replaces) passed as long as *any* Noto Sans style resolved. `getResourceName` — the obvious way to name the
 * file backing a typeface — is unimplemented for `SkFontMgr_New_Custom_Directory`'s typefaces (always returns
 * 0), so this asks `matchFamilyStyle` for the exact style being requested instead, the same way text layout
 * does, and checks the *style it actually got back*: `matchFamilyStyle`'s nearest-match fallback does not
 * enforce an exact style, and with the file for `requestedStyle` missing, it silently returns whichever of the
 * other pinned faces is closest — `resolvedStyleMatchesExactly` in `PinnedFontFamilies.cpp` does the actual
 * comparison, kept pure and Skia-free so the wrong-face regression is table-tested without a live `SkFontMgr`.
 */
bool bundledFontFamilyResolvesRequestedStyle(SkFontMgr& assetFontManager, const SkFontStyle& requestedStyle,
                                             int expectedWeight, int expectedWidth, int expectedSlant) {
    const sk_sp<SkTypeface> typeface = assetFontManager.matchFamilyStyle(kBundledFontFamily, requestedStyle);

    if (typeface == nullptr) {
        return false;
    }

    const SkFontStyle style = typeface->fontStyle();

    return resolvedStyleMatchesExactly(style.weight(), style.width(), static_cast<int>(style.slant()), expectedWeight,
                                       expectedWidth, expectedSlant);
}

/**
 * `FontFamilyRequestKind::VendoredDefault`'s own case of `bundledFontFamilyResolvesRequestedStyle`: the
 * `NotoSans-Regular.ttf` regression #372/CodeRabbit measured, where a missing regular face let `matchFamilyStyle`
 * nearest-match to the italic one — weight 400, matching the request, but slant 1, not upright.
 */
bool bundledFontFamilyResolvesPinnedFile(SkFontMgr& assetFontManager) {
    return bundledFontFamilyResolvesRequestedStyle(assetFontManager, SkFontStyle(), SkFontStyle::kNormal_Weight,
                                                   SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant);
}

/**
 * #70 item 3's bold case: whether requesting `SkFontStyle::Bold()` off `kBundledFontFamily` resolves to a face
 * that is *itself* bold (weight 700), i.e. `NotoSans-Bold.ttf`, rather than `matchFamilyStyle` nearest-matching
 * to the regular or italic face and Skia embolding it synthetically — a synthesized face still draws something,
 * but it is not the pinned file, and would drift silently the moment `NotoSans-Bold.ttf` went missing from
 * `packages/core/fonts` the same way #314 found the emoji face could.
 */
bool bundledFontFamilyResolvesPinnedBoldFile(SkFontMgr& assetFontManager) {
    return bundledFontFamilyResolvesRequestedStyle(assetFontManager, SkFontStyle::Bold(), SkFontStyle::kBold_Weight,
                                                   SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant);
}

/**
 * The italic counterpart of `bundledFontFamilyResolvesPinnedBoldFile`: whether `SkFontStyle::Italic()` off
 * `kBundledFontFamily` resolves to `NotoSans-Italic.ttf` itself (slant 1, weight still 400) rather than a
 * nearest-matched upright face Skia slants synthetically.
 */
bool bundledFontFamilyResolvesPinnedItalicFile(SkFontMgr& assetFontManager) {
    return bundledFontFamilyResolvesRequestedStyle(assetFontManager, SkFontStyle::Italic(), SkFontStyle::kNormal_Weight,
                                                   SkFontStyle::kNormal_Width, SkFontStyle::kItalic_Slant);
}

/**
 * Aborts the process when a family `scripts/fonts.lock.json` pins did not resolve from the asset font manager —
 * #314, the resolvable-but-wrong-source sibling of the #70 diagnostic. #307 measured what happens without this:
 * a stale `packages/core/fonts` silently fell through to fontconfig's system emoji face, a different file by
 * sha256, and the golden drifted by hundreds of pixels with no error printed anywhere. Checked once, at
 * `TextPipelineState` construction, because every text run asks for the same two families and a directory
 * missing one of them is missing it on every frame. The bold and italic entries are #70 item 3's extension of
 * the same guard to the two other pinned Noto Sans faces.
 */
void checkPinnedFontFamiliesResolve(SkFontMgr& assetFontManager) {
    const std::vector<PinnedFontFamilyResolution> resolutions{
        {kBundledFontFamily, bundledFontFamilyResolvesPinnedFile(assetFontManager)},
        {"Noto Sans (bold)", bundledFontFamilyResolvesPinnedBoldFile(assetFontManager)},
        {"Noto Sans (italic)", bundledFontFamilyResolvesPinnedItalicFile(assetFontManager)},
        {kArabicFontFamily, assetFontManager.matchFamily(kArabicFontFamily)->count() > 0},
        {kHebrewFontFamily, assetFontManager.matchFamily(kHebrewFontFamily)->count() > 0},
        {kEmojiFontFamily, assetFontManager.matchFamily(kEmojiFontFamily)->count() > 0}};

    const std::optional<std::string> fatalMessage = pinnedFontFamiliesFatalMessage(resolutions);

    if (fatalMessage.has_value()) {
        std::cerr << fatalMessage.value() << std::endl;
        std::abort();
    }
}

/**
 * Traces the family and file `FontFamilyRequestKind::VendoredDefault` resolves to, for a developer or an
 * out-of-process driver asking what an unset, `sans-serif` or `system-ui` `fontFamily` actually drew — #372's
 * whole point is that the answer must not depend on the host. This is informational, not a fault, so it goes
 * through `std::cerr` directly rather than `reportNativeError`: that function also feeds the e2e driver's
 * `ListErrors` automation channel and its trace-substring gate (#233), both of which treat every line they see
 * as a scenario failure. `[rnl-text]` is deliberately not one of `scenario.ts`'s `ERROR_TRACE_PATTERNS`, unlike
 * `[text]`. Called once, at `TextPipelineState` construction, since the answer is the same vendored file for the
 * process's whole lifetime — `scripts/fonts.lock.json` pins the file name alongside the family
 * `checkPinnedFontFamiliesResolve` already confirmed resolves.
 */
void reportResolvedDefaultFontFamily(const std::filesystem::path& fontDirectory) {
    std::cerr << "[rnl-text] default fontFamily resolved to \"" << kBundledFontFamily << "\" (" << fontDirectory << "/"
              << kDefaultFontFamilyFileName << ")" << std::endl;
}

struct TextPipelineState {
    TextPipelineState()
        : fontCollection(sk_make_sp<skia::textlayout::FontCollection>()), unicode(SkUnicodes::ICU::Make()) {
        // One resolution per process: the search reads the environment and the filesystem, and the answer cannot
        // change while the process runs.
        static const std::filesystem::path fontDirectory = react_native_linux::ResourceResolver::runtimeFontDirectory(
            std::optional<std::filesystem::path>(RNL_BUNDLED_FONT_DIR));
        sk_sp<SkFontMgr> assetFontManager = SkFontMgr_New_Custom_Directory(fontDirectory.string().c_str());

        checkPinnedFontFamiliesResolve(*assetFontManager);
        reportResolvedDefaultFontFamily(fontDirectory);

        fontCollection->setAssetFontManager(assetFontManager);
        fontCollection->setDefaultFontManager(systemFontManager, kFallbackFontFamily);
    }

    // Set once, before any thread can reach the state, so `registerApplicationFont` reads font files through it
    // without the mutex.
    const sk_sp<SkFontMgr> systemFontManager = SkFontMgr_New_FontConfig(nullptr, SkFontScanner_Make_FreeType());
    std::mutex mutex;
    sk_sp<skia::textlayout::FontCollection> fontCollection;
    sk_sp<SkUnicode> unicode;
    // The application's own fonts (#70), the collection's dynamic manager: consulted ahead of the vendored faces
    // and fontconfig, and null until a bundle loaded from a directory that has an `assets/fonts` beside it, or until
    // `registerApplicationFont` registered one at runtime.
    sk_sp<skia::textlayout::TypefaceFontProvider> applicationFontManager;
    // The measure cache of #342, guarded by the same mutex the shape takes: one lock per lookup, and the
    // shapes it removes from that critical section are the point.
    ParagraphLayoutCache paragraphLayoutCache{512};
};

TextPipelineState& textPipelineState() {
    static TextPipelineState state;

    return state;
}

sk_sp<SkTypeface> matchApplicationTypeface(const SkString& key, const SkFontStyle& style) {
    const sk_sp<skia::textlayout::TypefaceFontProvider>& provider = textPipelineState().applicationFontManager;

    return provider == nullptr ? nullptr : provider->matchFamilyStyle(key.c_str(), style);
}

facebook::react::Rect toRect(const SkRect& rect) {
    return facebook::react::Rect{.origin = facebook::react::Point{.x = rect.fLeft, .y = rect.fTop},
                                 .size = facebook::react::Size{.width = rect.width(), .height = rect.height()}};
}

std::vector<facebook::react::Rect> toRects(const std::vector<skia::textlayout::TextBox>& boxes) {
    std::vector<facebook::react::Rect> rects;

    rects.reserve(boxes.size());

    for (const skia::textlayout::TextBox& box : boxes) {
        rects.push_back(toRect(box.rect));
    }

    return rects;
}

std::vector<skia::textlayout::TextBox> rangeBoxes(skia::textlayout::Paragraph& paragraph, size_t beginUtf16,
                                                  size_t endUtf16) {
    if (endUtf16 <= beginUtf16) {
        return {};
    }

    return paragraph.getRectsForRange(static_cast<unsigned>(beginUtf16), static_cast<unsigned>(endUtf16),
                                      skia::textlayout::RectHeightStyle::kMax,
                                      skia::textlayout::RectWidthStyle::kTight);
}

/**
 * The boxes of the whole grapheme at an offset. SkParagraph has none for a part of one, such as half of a surrogate
 * pair.
 */
std::vector<skia::textlayout::TextBox> graphemeBoxes(skia::textlayout::Paragraph& paragraph, size_t offsetUtf16) {
    skia::textlayout::Paragraph::GlyphInfo glyph;

    if (!paragraph.getGlyphInfoAtUTF16Offset(offsetUtf16, &glyph)) {
        return {};
    }

    return rangeBoxes(paragraph, glyph.fGraphemeClusterTextRange.start, glyph.fGraphemeClusterTextRange.end);
}

/**
 * The caret as a one-point-wide rectangle on the line it sits on.
 *
 * It is measured from the glyph after it, so it inherits that line's height rather than a constant — which is
 * react-native-macos#1395, where a caret kept a fixed height as the font size grew. At the end of the text there
 * is no glyph after it, so the glyph before it supplies the line and the caret goes on its trailing edge; an
 * empty field has neither, and only then is a height invented.
 */
facebook::react::Rect caretRectangle(skia::textlayout::Paragraph& paragraph, size_t caretUtf16, float emptyHeight,
                                     bool isOnEmptyLastLine) {
    // A line break that ends the text has its box on the line before the empty one the caret is on. A
    // right-aligned empty line starts on the box's right edge, where the caret would be clipped.
    if (isOnEmptyLastLine) {
        std::vector<skia::textlayout::LineMetrics> lines;

        paragraph.getLineMetrics(lines);

        const skia::textlayout::LineMetrics& line = lines.back();
        const float left = std::min(static_cast<float>(line.fLeft), paragraph.getMaxWidth() - kCaretWidth);

        return facebook::react::Rect{
            .origin = facebook::react::Point{.x = left, .y = static_cast<float>(line.fBaseline - line.fAscent)},
            .size = facebook::react::Size{.width = kCaretWidth, .height = static_cast<float>(line.fHeight)}};
    }

    const std::vector<skia::textlayout::TextBox> following = graphemeBoxes(paragraph, caretUtf16);

    // A caret sits at the edge its neighbouring character starts or ends at, and which edge that is depends on the
    // character's direction: the start of a right-to-left character is its right edge (#72 item 4).
    if (!following.empty()) {
        const skia::textlayout::TextBox& box = following.front();
        const float startEdge =
            box.direction == skia::textlayout::TextDirection::kRtl ? box.rect.fRight : box.rect.fLeft;

        return facebook::react::Rect{.origin = facebook::react::Point{.x = startEdge, .y = box.rect.fTop},
                                     .size = facebook::react::Size{.width = kCaretWidth, .height = box.rect.height()}};
    }

    const std::vector<skia::textlayout::TextBox> preceding =
        caretUtf16 == 0 ? std::vector<skia::textlayout::TextBox>{} : graphemeBoxes(paragraph, caretUtf16 - 1);

    if (!preceding.empty()) {
        const skia::textlayout::TextBox& box = preceding.back();
        const float endEdge = box.direction == skia::textlayout::TextDirection::kRtl ? box.rect.fLeft : box.rect.fRight;

        return facebook::react::Rect{.origin = facebook::react::Point{.x = endEdge, .y = box.rect.fTop},
                                     .size = facebook::react::Size{.width = kCaretWidth, .height = box.rect.height()}};
    }

    return facebook::react::Rect{.origin = facebook::react::Point{.x = 0, .y = 0},
                                 .size = facebook::react::Size{.width = kCaretWidth, .height = emptyHeight}};
}

bool isOnEmptyLastLine(const facebook::react::AttributedString& attributedString, size_t caretUtf16) {
    const std::string text = attributedString.getString();

    return text.ends_with('\n') && caretUtf16 >= utf16LengthOfUtf8(text, text.size());
}

/**
 * The string a fragment contributes to the shaped text: its own, with `textTransform` already applied, because
 * that is what changes the string's length and so where the lines break. An attachment contributes the
 * object-replacement character it already is.
 */
std::string transformedFragmentText(const facebook::react::AttributedString::Fragment& fragment) {
    if (fragment.isAttachment() || !fragment.textAttributes.textTransform.has_value()) {
        return fragment.string;
    }

    return applyTextTransform(fragment.string, fragment.textAttributes.textTransform.value());
}

std::vector<std::string> transformedFragmentTexts(const facebook::react::AttributedString& attributedString) {
    std::vector<std::string> texts;

    texts.reserve(attributedString.getFragments().size());

    for (const facebook::react::AttributedString::Fragment& fragment : attributedString.getFragments()) {
        texts.push_back(transformedFragmentText(fragment));
    }

    return texts;
}

/** The cache key's text half: the transformed display text every fragment contributes, in order. */
std::string joinedFragmentTexts(const facebook::react::AttributedString& attributedString) {
    std::string joined;

    for (const std::string& fragmentText : transformedFragmentTexts(attributedString)) {
        joined += fragmentText;
    }

    return joined;
}

/** The cache key's attribute half: everything that changes a measurement except the text and the width. */
std::unique_ptr<skia::textlayout::Paragraph>
buildAndLayoutParagraph(const facebook::react::AttributedString& attributedString,
                        const facebook::react::ParagraphAttributes& paragraphAttributes, float maximumWidth) {
    TextPipelineState& state = textPipelineState();
    const std::lock_guard<std::mutex> guard(state.mutex);
    const std::unique_ptr<skia::textlayout::ParagraphBuilder> builder = skia::textlayout::ParagraphBuilder::make(
        toParagraphStyle(attributedString, paragraphAttributes, *state.fontCollection), state.fontCollection,
        state.unicode);

    for (const facebook::react::AttributedString::Fragment& fragment : attributedString.getFragments()) {
        if (fragment.isAttachment()) {
            builder->addPlaceholder(toPlaceholderStyle(fragment));

            continue;
        }

        const std::string transformedText = transformedFragmentText(fragment);

        builder->pushStyle(toTextStyle(fragment.textAttributes, *state.fontCollection));
        builder->addText(transformedText.data(), transformedText.size());
        builder->pop();
    }

    std::unique_ptr<skia::textlayout::Paragraph> paragraph = builder->Build();

    paragraph->layout(toLayoutWidth(maximumWidth));

    return paragraph;
}

bool hasInlineAttachment(const facebook::react::AttributedString& attributedString) {
    for (const facebook::react::AttributedString::Fragment& fragment : attributedString.getFragments()) {
        if (fragment.isAttachment()) {
            return true;
        }
    }

    return false;
}

/**
 * One kept piece as a fragment of its own. Its text is already transformed, so the copy carries `None` rather
 * than transforming a second time.
 */
facebook::react::AttributedString::Fragment slicedFragment(const facebook::react::AttributedString::Fragment& source,
                                                           const std::string& transformedText,
                                                           const EllipsizePiece& piece) {
    facebook::react::AttributedString::Fragment fragment = source;

    fragment.string = transformedText.substr(piece.beginUtf8, piece.endUtf8 - piece.beginUtf8);
    fragment.textAttributes.textTransform = facebook::react::TextTransform::None;

    return fragment;
}

/**
 * The string an `EllipsizePlan` describes: the kept pieces in order with the ellipsis between them, each piece
 * keeping the style of the fragment it was cut from and the ellipsis taking the style of the fragment whose text
 * it stands for (react/react-native#37926).
 */
facebook::react::AttributedString ellipsizedAttributedString(const facebook::react::AttributedString& attributedString,
                                                             const std::vector<std::string>& transformedTexts,
                                                             const EllipsizePlan& plan) {
    const facebook::react::AttributedString::Fragments& fragments = attributedString.getFragments();
    facebook::react::AttributedString truncated;

    truncated.setBaseTextAttributes(attributedString.getBaseTextAttributes());

    for (const EllipsizePiece& piece : plan.leadingPieces) {
        truncated.appendFragment(
            slicedFragment(fragments[piece.fragmentIndex], transformedTexts[piece.fragmentIndex], piece));
    }

    facebook::react::AttributedString::Fragment ellipsis = fragments[plan.ellipsisFragmentIndex];

    ellipsis.string = kEllipsisUtf8;
    ellipsis.textAttributes.textTransform = facebook::react::TextTransform::None;
    truncated.appendFragment(std::move(ellipsis));

    for (const EllipsizePiece& piece : plan.trailingPieces) {
        truncated.appendFragment(
            slicedFragment(fragments[piece.fragmentIndex], transformedTexts[piece.fragmentIndex], piece));
    }

    return truncated;
}

struct LaidOutParagraph {
    std::unique_ptr<skia::textlayout::Paragraph> paragraph;
    /** The string that was laid out instead of the authored one, when the search had to cut it. */
    std::optional<facebook::react::AttributedString> ellipsized;
};

/**
 * `head` and `middle` are a search rather than a setting: SkParagraph only ever truncates at the tail, so the
 * text that survives is found by asking the same shaper, at the same width, how many leading — or leading and
 * trailing — graphemes have to go before what is left plus the ellipsis stops exceeding the line limit. The
 * bisection and the rule for which paragraphs may be rebuilt at all are `EllipsizeSearch.cpp`, under the unit
 * gate; everything that touches Skia is here.
 *
 * `isEditorField` is the caller saying which of the two public entry points below it is: a `<Paragraph>`, whose
 * string nothing else addresses by offset, or a `<TextInput>`, whose every offset addresses this same string.
 */
LaidOutParagraph layoutParagraphForField(const facebook::react::AttributedString& attributedString,
                                         const facebook::react::ParagraphAttributes& paragraphAttributes,
                                         float maximumWidth, bool isEditorField) {
    const std::optional<EllipsizeSide> side =
        searchedEllipsizeSide(EllipsizeCandidate{.ellipsizeMode = paragraphAttributes.ellipsizeMode,
                                                 .maximumNumberOfLines = paragraphAttributes.maximumNumberOfLines,
                                                 .hasInlineAttachment = hasInlineAttachment(attributedString),
                                                 .isEditorField = isEditorField});
    std::unique_ptr<skia::textlayout::Paragraph> paragraph =
        buildAndLayoutParagraph(attributedString, paragraphAttributes, maximumWidth);

    if (!side.has_value() || !paragraph->didExceedMaxLines()) {
        return {.paragraph = std::move(paragraph), .ellipsized = std::nullopt};
    }

    const std::vector<std::string> transformedTexts = transformedFragmentTexts(attributedString);
    std::string wholeText;

    for (const std::string& fragmentText : transformedTexts) {
        wholeText += fragmentText;
    }

    const EllipsizePlan plan = searchEllipsizePlan(
        side.value(), transformedTexts, segmentText(wholeText).graphemeStarts, [&](const EllipsizePlan& candidate) {
            return !buildAndLayoutParagraph(ellipsizedAttributedString(attributedString, transformedTexts, candidate),
                                            paragraphAttributes, maximumWidth)
                        ->didExceedMaxLines();
        });
    facebook::react::AttributedString ellipsized = ellipsizedAttributedString(attributedString, transformedTexts, plan);

    return {.paragraph = buildAndLayoutParagraph(ellipsized, paragraphAttributes, maximumWidth),
            .ellipsized = std::move(ellipsized)};
}

struct TextRect {
    facebook::react::Tag tag;
    facebook::react::Rect rect;
    bool isAttachment;
};

/** Where each `<Text>` and inline view of the paragraph is drawn, one rectangle per line and direction run. */
std::vector<TextRect> textRects(const SceneTextContent& text) {
    const auto [paragraph, ellipsized] = layoutParagraphForField(*text.attributedString, text.paragraphAttributes,
                                                                 static_cast<float>(text.frame.size.width), false);
    const auto& drawnString = ellipsized.has_value() ? *ellipsized : *text.attributedString;
    std::vector<TextRect> rects;
    size_t beginUtf16 = 0;

    for (const auto& fragment : drawnString.getFragments()) {
        const std::string drawn = transformedFragmentText(fragment);
        const size_t endUtf16 = beginUtf16 + utf16LengthOfUtf8(drawn, drawn.size());

        for (const auto& box : rangeBoxes(*paragraph, beginUtf16, endUtf16)) {
            rects.push_back({.tag = fragment.parentShadowView.tag,
                             .rect = toRect(box.rect),
                             .isAttachment = fragment.isAttachment()});
        }

        beginUtf16 = endUtf16;
    }

    return rects;
}

std::atomic<uint64_t> paragraphLayoutCounter{0};
std::atomic<uint64_t> fontGeneration{0};

/** `textRects`, kept for the paragraph this thread asked for last. */
const std::vector<TextRect>& lastTextRects(const SceneTextContent& text) {
    struct LastParagraph {
        std::weak_ptr<const facebook::react::AttributedString> attributedString;
        facebook::react::ParagraphAttributes attributes;
        facebook::react::Float width;
        uint64_t fontGeneration;
        std::vector<TextRect> rects;
    };

    thread_local LastParagraph last;
    const uint64_t generation = applicationFontGeneration();

    if (last.attributedString.lock() != text.attributedString || last.attributes != text.paragraphAttributes ||
        last.width != text.frame.size.width || last.fontGeneration != generation) {
        last = {.attributedString = text.attributedString,
                .attributes = text.paragraphAttributes,
                .width = text.frame.size.width,
                .fontGeneration = generation,
                .rects = textRects(text)};
    }

    return last.rects;
}

/**
 * Every face in `fontDirectory`, under its family name and under its PostScript name. Expo's `expo-font` config
 * plugin embeds an app's fonts at build time, and the app then names each face the way iOS resolves it, by
 * PostScript name: T3 Code asks for `DMSans-Medium`, a face of the family `DM Sans`. The directory manager alone
 * answers only the family.
 */
sk_sp<skia::textlayout::TypefaceFontProvider> makeApplicationFontManager(const std::string& fontDirectory) {
    const sk_sp<SkFontMgr> directory = SkFontMgr_New_Custom_Directory(fontDirectory.c_str());
    const sk_sp<skia::textlayout::TypefaceFontProvider> provider = sk_make_sp<skia::textlayout::TypefaceFontProvider>();

    for (int familyIndex = 0; familyIndex < directory->countFamilies(); ++familyIndex) {
        const sk_sp<SkFontStyleSet> faces = directory->createStyleSet(familyIndex);

        for (int faceIndex = 0; faceIndex < faces->count(); ++faceIndex) {
            const sk_sp<SkTypeface> typeface = faces->createTypeface(faceIndex);
            SkString familyName;
            SkString postScriptName;

            typeface->getFamilyName(&familyName);
            provider->registerTypeface(typeface, applicationFontKey(std::move(familyName)));

            if (typeface->getPostScriptName(&postScriptName)) {
                provider->registerTypeface(typeface, applicationFontKey(std::move(postScriptName)));
            }
        }
    }

    return provider;
}

} // namespace

std::unique_ptr<skia::textlayout::Paragraph>
layoutParagraph(const facebook::react::AttributedString& attributedString,
                const facebook::react::ParagraphAttributes& paragraphAttributes, float maximumWidth) {
    paragraphLayoutCounter.fetch_add(1, std::memory_order_relaxed);

    return layoutParagraphForField(attributedString, paragraphAttributes, maximumWidth, false).paragraph;
}

uint64_t paragraphLayoutCount() { return paragraphLayoutCounter.load(std::memory_order_relaxed); }

uint64_t applicationFontGeneration() { return fontGeneration.load(std::memory_order_acquire); }

void registerApplicationFonts(const std::string& fontDirectory) {
    TextPipelineState& state = textPipelineState();
    const std::lock_guard<std::mutex> guard(state.mutex);

    state.applicationFontManager = fontDirectory.empty() ? nullptr : makeApplicationFontManager(fontDirectory);
    state.fontCollection->setDynamicFontManager(state.applicationFontManager);
    state.fontCollection->clearCaches();
    state.paragraphLayoutCache.clear();
    fontGeneration.fetch_add(1, std::memory_order_release);
}

bool registerApplicationFont(const std::string& fontFamily, const std::vector<std::string>& fontPaths) {
    TextPipelineState& state = textPipelineState();
    std::vector<sk_sp<SkTypeface>> typefaces;

    for (const std::string& fontPath : fontPaths) {
        sk_sp<SkTypeface> typeface = state.systemFontManager->makeFromFile(fontPath.c_str());

        if (typeface == nullptr) {
            return false;
        }

        typefaces.push_back(std::move(typeface));
    }

    const std::lock_guard<std::mutex> guard(state.mutex);

    if (state.applicationFontManager == nullptr) {
        state.applicationFontManager = sk_make_sp<skia::textlayout::TypefaceFontProvider>();
        state.fontCollection->setDynamicFontManager(state.applicationFontManager);
    }

    const SkString familyKey = applicationFontKey(SkString{fontFamily.c_str()});

    for (const sk_sp<SkTypeface>& typeface : typefaces) {
        state.applicationFontManager->registerTypeface(typeface, familyKey);
    }

    state.fontCollection->clearCaches();
    state.paragraphLayoutCache.clear();
    fontGeneration.fetch_add(1, std::memory_order_release);

    return true;
}

std::vector<std::string> applicationFontFamilies() {
    TextPipelineState& state = textPipelineState();
    const std::lock_guard<std::mutex> guard(state.mutex);
    std::vector<std::string> families;

    if (state.applicationFontManager == nullptr) {
        return families;
    }

    for (int index = 0; index < state.applicationFontManager->countFamilies(); ++index) {
        SkString family;

        state.applicationFontManager->getFamilyName(index, &family);

        std::string_view familyName(family.c_str());

        if (familyName.starts_with(kApplicationFontPrefix)) {
            familyName.remove_prefix(kApplicationFontPrefix.size());
        }

        families.emplace_back(familyName);
    }

    return families;
}

std::unique_ptr<skia::textlayout::Paragraph>
layoutEditorParagraph(const facebook::react::AttributedString& attributedString,
                      const facebook::react::ParagraphAttributes& paragraphAttributes, float maximumWidth) {
    // A field lays out every line of its text and never draws an ellipsis: a line limit or a `tail` mode that
    // reached it through `ParagraphAttributes` would truncate the string every offset addresses.
    facebook::react::ParagraphAttributes untruncated = paragraphAttributes;

    untruncated.maximumNumberOfLines = 0;
    untruncated.ellipsizeMode = facebook::react::EllipsizeMode::Clip;

    return layoutParagraphForField(attributedString, untruncated, maximumWidth, true).paragraph;
}

EditorGeometry measureEditorGeometry(const SceneTextContent& text, const SceneEditorContent& editor) {
    const EditorGeometryRequest request{.caretUtf16 = editor.state.caretUtf16,
                                        .selectionBeginUtf16 = editor.state.selectionBeginUtf16,
                                        .selectionEndUtf16 = editor.state.selectionEndUtf16,
                                        .compositionBeginUtf16 = editor.state.compositionBeginUtf16,
                                        .compositionEndUtf16 = editor.state.compositionEndUtf16,
                                        .isMultiline = editor.isMultiline};

    return measureEditorGeometry(*text.attributedString, text.paragraphAttributes,
                                 static_cast<float>(text.frame.size.width), request);
}

ParagraphMetrics measureParagraphMetrics(const facebook::react::AttributedString& attributedString,
                                         const facebook::react::ParagraphAttributes& paragraphAttributes,
                                         float maximumWidth) {
    // The two-frame cache of #342: a scrolled list of unchanged rows re-asks this on every frame, and the
    // answer is a pure function of the display text, the paragraph attributes and the wrap width. Colour is
    // deliberately outside the key, so re-tinting a row reuses its measurement. The entry's maker runs under
    // the same layout mutex the shape always took, so the cache does not widen the critical section — it
    // removes whole shapes from it.
    const ParagraphLayoutCache::Key cacheKey{.text = joinedFragmentTexts(attributedString),
                                             .attributes = toAttributesSignature(attributedString, paragraphAttributes),
                                             .maximumWidth = maximumWidth};

    const ParagraphLayoutCache::Metrics cached = textPipelineState().paragraphLayoutCache.lookup(cacheKey, [&] {
        const std::unique_ptr<skia::textlayout::Paragraph> paragraph =
            layoutParagraph(attributedString, paragraphAttributes, maximumWidth);

        ParagraphLayoutCache::Metrics metrics{.longestLineWidth = paragraph->getLongestLine(),
                                              .height = paragraph->getHeight()};

        std::vector<skia::textlayout::LineMetrics> lines;

        paragraph->getLineMetrics(lines);

        for (const skia::textlayout::LineMetrics& line : lines) {
            metrics.lines.emplace_back(static_cast<float>(line.fWidth), static_cast<float>(line.fHeight));
        }

        return metrics;
    });

    ParagraphMetrics metrics{.longestLineWidth = cached.longestLineWidth, .height = cached.height};

    for (const auto& [width, height] : cached.lines) {
        metrics.lines.push_back(ParagraphLineMetrics{.width = width, .height = height});
    }

    return metrics;
}

EditorGeometry measureEditorGeometry(const facebook::react::AttributedString& attributedString,
                                     const facebook::react::ParagraphAttributes& paragraphAttributes,
                                     float maximumWidth, const EditorGeometryRequest& request) {
    // A single line is measured unwrapped, because a value longer than its box scrolls rather than wrapping. If
    // it turns out to fit, it is laid out again against the box so `textAlign` still applies — a field centred
    // in a 1e6-point line would otherwise be drawn a long way off screen.
    const float unwrappedWidth = request.isMultiline ? maximumWidth : kUnlimitedLayoutWidth;
    const std::unique_ptr<skia::textlayout::Paragraph> paragraph =
        layoutEditorParagraph(attributedString, paragraphAttributes, unwrappedWidth);
    // SkParagraph's longest line is the lowest float when the paragraph has no lines, which an empty field is.
    const float contentWidth = std::max(paragraph->getLongestLine(), 0.0F);
    float layoutWidth = unwrappedWidth;

    if (!request.isMultiline && contentWidth <= maximumWidth) {
        TextPipelineState& state = textPipelineState();
        const std::lock_guard<std::mutex> guard(state.mutex);

        paragraph->layout(toLayoutWidth(maximumWidth));
        layoutWidth = maximumWidth;
    }

    const float emptyHeight = paragraph->getHeight() > 0.0F
                                  ? paragraph->getHeight()
                                  : resolvedFontSize(attributedString.getBaseTextAttributes()) * kEmptyLineHeightRatio;

    return EditorGeometry{
        .caret = caretRectangle(*paragraph, request.caretUtf16, emptyHeight,
                                isOnEmptyLastLine(attributedString, request.caretUtf16)),
        .selection = toRects(rangeBoxes(*paragraph, request.selectionBeginUtf16, request.selectionEndUtf16)),
        .composition = toRects(rangeBoxes(*paragraph, request.compositionBeginUtf16, request.compositionEndUtf16)),
        .contentWidth = contentWidth,
        .contentHeight = paragraph->getHeight(),
        .layoutWidth = layoutWidth};
}

size_t utf16IndexAtPoint(const facebook::react::AttributedString& attributedString,
                         const facebook::react::ParagraphAttributes& paragraphAttributes, float maximumWidth,
                         facebook::react::Point localPoint) {
    const std::unique_ptr<skia::textlayout::Paragraph> paragraph =
        layoutEditorParagraph(attributedString, paragraphAttributes, maximumWidth);
    const skia::textlayout::PositionWithAffinity position = paragraph->getGlyphPositionAtCoordinate(
        static_cast<SkScalar>(localPoint.x), static_cast<SkScalar>(localPoint.y));

    return position.position <= 0 ? 0 : static_cast<size_t>(position.position);
}

LineMove moveByLine(const facebook::react::AttributedString& attributedString,
                    const facebook::react::ParagraphAttributes& paragraphAttributes, float maximumWidth,
                    size_t caretUtf16, std::optional<float> column, bool isDown) {
    const std::unique_ptr<skia::textlayout::Paragraph> paragraph =
        layoutEditorParagraph(attributedString, paragraphAttributes, maximumWidth);
    std::vector<skia::textlayout::LineMetrics> lines;

    paragraph->getLineMetrics(lines);

    // SkParagraph names no row for the end of the text, which is on the last one, and an empty text has no rows.
    const auto lineOf = [&](size_t offset) {
        const int line = paragraph->getLineNumberAtUTF16Offset(offset);

        return line < 0 ? std::max<size_t>(lines.size(), 1) - 1 : static_cast<size_t>(line);
    };
    const float aimed = column.value_or(static_cast<float>(
        caretRectangle(*paragraph, caretUtf16, 0.0F, isOnEmptyLastLine(attributedString, caretUtf16)).origin.x));
    const size_t current = lineOf(caretUtf16);

    if (isDown ? current + 1 >= lines.size() : current == 0) {
        std::string text = attributedString.getString();

        return LineMove{.caretUtf16 = isDown ? utf16LengthOfUtf8(text, text.size()) : 0, .column = aimed};
    }

    const size_t target = isDown ? current + 1 : current - 1;
    const double middle = lines[target].fBaseline + ((lines[target].fDescent - lines[target].fAscent) / 2.0);
    const int hit = paragraph->getGlyphPositionAtCoordinate(aimed, static_cast<SkScalar>(middle)).position;
    size_t offset = hit <= 0 ? 0 : static_cast<size_t>(hit);

    // Past the end of a wrapped line the hit is the first offset of the next one, which the caret is drawn on.
    while (offset > 0 && lineOf(offset) > target) {
        --offset;
    }

    return LineMove{.caretUtf16 = offset, .column = aimed};
}

bool clipsToFrame(const facebook::react::ParagraphAttributes& paragraphAttributes) {
    return paragraphAttributes.maximumNumberOfLines > 0 &&
           paragraphAttributes.ellipsizeMode == facebook::react::EllipsizeMode::Clip;
}

facebook::react::Tag textTagAtPoint(const SceneTextContent& text, facebook::react::Point point) {
    facebook::react::Rect frame = text.frame;

    if (clipsToFrame(text.paragraphAttributes) && !frame.containsPoint(point)) {
        return 0;
    }

    const std::vector<TextRect>& rects = lastTextRects(text);
    const auto hit = std::ranges::find_if(rects, [&](TextRect candidate) {
        return !candidate.isAttachment && candidate.rect.containsPoint(point - text.frame.origin);
    });

    return hit == rects.end() ? 0 : hit->tag;
}

std::vector<facebook::react::Rect> textLineRects(const SceneTextContent& text,
                                                 const std::vector<facebook::react::Tag>& tags) {
    std::vector<facebook::react::Rect> lines;

    for (const TextRect& part : lastTextRects(text)) {
        if (std::ranges::find(tags, part.tag) == tags.end()) {
            continue;
        }

        const facebook::react::Rect rect{.origin = part.rect.origin + text.frame.origin, .size = part.rect.size};

        // Every rectangle on one line has that line's top and height.
        if (!lines.empty() && lines.back().origin.y == rect.origin.y) {
            lines.back().unionInPlace(rect);
        } else {
            lines.push_back(rect);
        }
    }

    return lines;
}

TextSegments segmentText(const std::string& text) {
    TextSegments segments;

    segments.graphemeStarts.push_back(0);
    segments.wordStarts.push_back(0);

    if (text.empty()) {
        return segments;
    }

    TextPipelineState& state = textPipelineState();
    const std::lock_guard<std::mutex> guard(state.mutex);
    std::string segmented = text;
    skia_private::TArray<SkUnicode::CodeUnitFlags, true> codeUnitFlags;

    if (state.unicode->computeCodeUnitFlags(segmented.data(), static_cast<int>(segmented.size()), false,
                                            &codeUnitFlags)) {
        for (int index = 1; index < codeUnitFlags.size() && index < static_cast<int>(text.size()); ++index) {
            if (SkUnicode::hasGraphemeStartFlag(codeUnitFlags[index])) {
                segments.graphemeStarts.push_back(static_cast<size_t>(index));
            }
        }
    }

    std::vector<SkUnicode::Position> words;

    if (state.unicode->getUtf8Words(text.data(), static_cast<int>(text.size()), kSegmentationLocale, &words)) {
        for (const SkUnicode::Position word : words) {
            if (word > 0 && word < text.size()) {
                segments.wordStarts.push_back(word);
            }
        }
    }

    segments.graphemeStarts.push_back(text.size());
    segments.wordStarts.push_back(text.size());

    return segments;
}

} // namespace react_native_linux
