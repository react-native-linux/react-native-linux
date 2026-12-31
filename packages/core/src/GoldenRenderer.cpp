#include "GoldenRenderer.h"

#include "BundleRunner.h"
#include "ScenePainter.h"
#include "TextGeometry.h"
#include "TextRasterizationPolicySkia.h"
#include "include/core/SkAlphaType.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorType.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkStream.h"
#include "include/core/SkSurface.h"
#include "include/core/SkSurfaceProps.h"
#include "include/encode/SkPngEncoder.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include <react/renderer/graphics/Float.h>
#include <react/renderer/graphics/Size.h>
#include <react/renderer/textlayoutmanager/TextLayoutManager.h>

namespace react_native_linux {

namespace {

struct PixelCoordinate {
    int x{};
    int y{};
};

facebook::react::Size toSurfaceSize(int width, int height) {
    return facebook::react::Size{.width = static_cast<facebook::react::Float>(width),
                                 .height = static_cast<facebook::react::Float>(height)};
}

// kRGBA_8888 rather than kN32 so the byte order in the PNG does not depend on the host's native order, and
// kPremul because that is what Skia rasterises into; the encoder unpremultiplies on the way out. The surface
// props are the platform's text rasterization policy — the same call the swapchain surface makes.
sk_sp<SkSurface> makeRasterSurface(int width, int height) {
    const SkImageInfo imageInfo = SkImageInfo::Make(width, height, kRGBA_8888_SkColorType, kPremul_SkAlphaType);
    const SkSurfaceProps surfaceProps = skSurfacePropsFor(textRasterizationPolicy());
    sk_sp<SkSurface> surface = SkSurfaces::Raster(imageInfo, &surfaceProps);

    if (surface == nullptr) {
        std::cerr << "[golden] could not allocate a " << width << "x" << height << " raster surface" << std::endl;
    }

    return surface;
}

bool writeSurfaceAsPng(SkSurface& surface, const std::string& outputPath) {
    SkPixmap pixels;

    if (!surface.peekPixels(&pixels)) {
        std::cerr << "[golden] the raster surface did not expose its pixels" << std::endl;

        return false;
    }

    SkFILEWStream output(outputPath.c_str());

    if (!output.isValid()) {
        std::cerr << "[golden] could not open " << outputPath << " for writing" << std::endl;

        return false;
    }

    if (!SkPngEncoder::Encode(&output, pixels, SkPngEncoder::Options{})) {
        std::cerr << "[golden] PNG encoding failed for " << outputPath << std::endl;

        return false;
    }

    return true;
}

/**
 * The first pixel two surfaces disagree on, comparing only the bytes a pixel occupies: row padding is never drawn
 * into and would compare uninitialised memory.
 */
std::optional<PixelCoordinate> findFirstPixelDifference(const SkPixmap& first, const SkPixmap& second) {
    const size_t bytesPerPixel = static_cast<size_t>(first.info().bytesPerPixel());

    for (int y = 0; y < first.height(); ++y) {
        for (int x = 0; x < first.width(); ++x) {
            if (std::memcmp(first.addr(x, y), second.addr(x, y), bytesPerPixel) != 0) {
                return PixelCoordinate{.x = x, .y = y};
            }
        }
    }

    return std::nullopt;
}

bool areSurfacesIdentical(SkSurface& first, SkSurface& second) {
    SkPixmap firstPixels;
    SkPixmap secondPixels;

    if (!first.peekPixels(&firstPixels) || !second.peekPixels(&secondPixels)) {
        std::cerr << "[golden] a raster surface did not expose its pixels" << std::endl;

        return false;
    }

    const std::optional<PixelCoordinate> difference = findFirstPixelDifference(firstPixels, secondPixels);

    if (difference.has_value()) {
        std::cerr << "[golden] the partial redraw differs from the full redraw at (" << difference.value().x << ", "
                  << difference.value().y << ")" << std::endl;

        return false;
    }

    return true;
}

// Issue #35. Every node in the fixture paints one colour that no other node paints, so a pixel names the node
// whose pixels are visible at that point, and the hit test's answer at the same point has to be the same node.
//
// The sample step is four device pixels: fine enough that every edge in the fixture is crossed several times,
// coarse enough that a run is a second rather than a minute. The floor is what stops the blend filter below from
// turning a disagreement into a pass by skipping everything — an image where nothing is unambiguous is a broken
// fixture, not a proof.
constexpr int kHitSampleStep = 4;
constexpr double kMinimumComparableFraction = 0.75;

uint32_t toOpaqueRgb(SkColor color) {
    return static_cast<uint32_t>(SkColorSetRGB(SkColorGetR(color), SkColorGetG(color), SkColorGetB(color)));
}

/**
 * Which node painted each colour, or nothing when two nodes share one. A fixture that reuses a colour cannot
 * prove anything, so this is a failure rather than a silently weaker comparison.
 */
std::optional<std::unordered_map<uint32_t, facebook::react::Tag>> colorsToTags(const SceneSnapshot& scene) {
    std::unordered_map<uint32_t, facebook::react::Tag> tagsByColor;

    for (const ScenePrimitive& primitive : scene) {
        if (SkColorGetA(primitive.backgroundColorArgb) != SK_AlphaOPAQUE) {
            std::cerr << "[golden] tag " << primitive.tag << " does not paint an opaque background" << std::endl;

            return std::nullopt;
        }

        const uint32_t color = toOpaqueRgb(primitive.backgroundColorArgb);

        if (!tagsByColor.emplace(color, primitive.tag).second) {
            std::cerr << "[golden] tags " << tagsByColor.at(color) << " and " << primitive.tag
                      << " paint the same colour, so a pixel does not name a node" << std::endl;

            return std::nullopt;
        }
    }

    return tagsByColor;
}

std::string toColorText(uint32_t color) {
    std::ostringstream text;

    text << "#" << std::hex << std::uppercase << std::setfill('0') << std::setw(6) << color;

    return text.str();
}

bool doHitsMatchPixels(const std::vector<FabricHitSample>& hits, const SkPixmap& pixels,
                       const std::unordered_map<uint32_t, facebook::react::Tag>& tagsByColor) {
    size_t comparedCount = 0;
    bool haveAgreed = true;

    for (const FabricHitSample& sample : hits) {
        const uint32_t painted =
            toOpaqueRgb(pixels.getColor(static_cast<int>(sample.point.x), static_cast<int>(sample.point.y)));
        const auto paintedTag = tagsByColor.find(painted);

        // An anti-aliased edge is a blend of two nodes' colours, and "the node visible here" has no answer there.
        if (paintedTag == tagsByColor.end()) {
            continue;
        }

        comparedCount++;

        if (paintedTag->second != sample.tag) {
            std::cerr << "[golden] at (" << sample.point.x << ", " << sample.point.y << ") the picture is "
                      << toColorText(painted) << ", which is tag " << paintedTag->second
                      << ", and the press lands on tag " << sample.tag << std::endl;

            haveAgreed = false;
        }
    }

    const double comparableFraction =
        hits.empty() ? 0.0 : static_cast<double>(comparedCount) / static_cast<double>(hits.size());

    if (comparableFraction < kMinimumComparableFraction) {
        std::cerr << "[golden] only " << comparedCount << " of " << hits.size()
                  << " samples landed on a colour a node painted, which is too few to prove anything" << std::endl;

        return false;
    }

    return haveAgreed;
}

// Issue #41. Yoga rounds a measured size up to whole points and then assigns a frame, so the width a paragraph is
// painted at is never *more* than the width it was measured at, but it can be a fraction less — and a line that
// only just fitted then does not fit now. One point of slack absorbs the rounding; anything past that is a
// paragraph that re-wrapped, which is the whole of react-native-macos#2857.
constexpr float kTextFitTolerance = 1.0F;
// Wider than any fixture's text, so a measurement against it is the width the glyphs occupy or nothing at all.
constexpr float kShrinkToFitWidth = 10000.0F;

facebook::react::LayoutConstraints toConstraints(facebook::react::Float maximumWidth) {
    return facebook::react::LayoutConstraints{
        .maximumSize = facebook::react::Size{.width = maximumWidth,
                                             .height = std::numeric_limits<facebook::react::Float>::infinity()}};
}

bool doesParagraphFitItsBox(const ScenePrimitive& primitive, const facebook::react::TextLayoutManager& layoutManager) {
    const SceneTextContent& content = primitive.text.value();
    const float boxWidth = static_cast<float>(content.frame.size.width);
    const float boxHeight = static_cast<float>(content.frame.size.height);
    const ParagraphMetrics painted =
        measureParagraphMetrics(*content.attributedString, content.paragraphAttributes, boxWidth);
    bool doesFit = true;

    if (painted.height > boxHeight + kTextFitTolerance || painted.longestLineWidth > boxWidth + kTextFitTolerance) {
        std::cerr << "[golden] tag " << primitive.tag << " was given a " << boxWidth << "x" << boxHeight
                  << " box and paints " << painted.lines.size() << " lines of " << painted.longestLineWidth << "x"
                  << painted.height << std::endl;

        doesFit = false;
    }

    // The measure path, twice: the second call is a cache hit, and a cache that could answer differently from the
    // paragraph behind it is the other half of the same bug.
    const facebook::react::LayoutConstraints constraints{
        .maximumSize = facebook::react::Size{.width = content.frame.size.width,
                                             .height = std::numeric_limits<facebook::react::Float>::infinity()}};
    const facebook::react::AttributedStringBox box{*content.attributedString};
    const facebook::react::TextMeasurement first =
        layoutManager.measure(box, content.paragraphAttributes, {}, constraints);
    const facebook::react::TextMeasurement second =
        layoutManager.measure(box, content.paragraphAttributes, {}, constraints);

    if (first.size.height != second.size.height || first.size.width != second.size.width) {
        std::cerr << "[golden] tag " << primitive.tag << " measured " << first.size.width << "x" << first.size.height
                  << " and then " << second.size.width << "x" << second.size.height << std::endl;

        doesFit = false;
    }

    if (first.size.height < painted.height) {
        std::cerr << "[golden] tag " << primitive.tag << " measured " << first.size.height << " points tall and paints "
                  << painted.height << std::endl;

        doesFit = false;
    }

    return doesFit;
}

/**
 * Issue #111. Three properties of the measure path that a paragraph's own box cannot show, asserted for every
 * text node in every fixture rather than for a table of strings, because a fixture is where a real
 * `AttributedString` with real fonts and real fragments comes from.
 *
 * 1. **A paragraph shrinks to its longest line.** Measured against a constraint far wider than the text, the
 *    answer has to be the width the glyphs occupy and not the constraint —
 *    [core#54571](https://github.com/facebook/react-native/issues/54571) is multi-line `<Text>` that stopped
 *    being able to.
 * 2. **An empty paragraph has no width.** [core#55468](https://github.com/facebook/react-native/issues/55468) is
 *    an empty `<Text>` measuring non-zero, and the check is the same string with its fragments removed.
 * 3. **The cache key is the whole input.** Measuring the same string at a different width, and then with a
 *    different `maximumNumberOfLines`, has to produce a different answer from the first measurement — a cache
 *    keyed on less than it depends on returns the first answer forever, which is a stale size reaching layout.
 */
bool doesMeasurementDependOnItsInputs(const ScenePrimitive& primitive,
                                      const facebook::react::TextLayoutManager& layoutManager) {
    const SceneTextContent& content = primitive.text.value();
    const facebook::react::AttributedStringBox box{*content.attributedString};
    const facebook::react::Size measured =
        layoutManager.measure(box, content.paragraphAttributes, {}, toConstraints(content.frame.size.width)).size;
    const facebook::react::Size unbounded =
        layoutManager.measure(box, content.paragraphAttributes, {}, toConstraints(kShrinkToFitWidth)).size;
    bool isDependent = true;

    if (unbounded.width >= kShrinkToFitWidth) {
        std::cerr << "[golden] tag " << primitive.tag << " measured " << unbounded.width << " wide against a "
                  << kShrinkToFitWidth << " point constraint instead of shrinking to its text" << std::endl;

        isDependent = false;
    }

    facebook::react::AttributedString emptied = *content.attributedString;

    emptied.getFragments().clear();

    const facebook::react::Size empty =
        layoutManager
            .measure(facebook::react::AttributedStringBox{emptied}, content.paragraphAttributes, {},
                     toConstraints(content.frame.size.width))
            .size;

    if (empty.width != 0) {
        std::cerr << "[golden] tag " << primitive.tag << " measures an empty paragraph " << empty.width << " wide"
                  << std::endl;

        isDependent = false;
    }

    // The cache key has to include the paragraph attributes, and a line limit is the attribute with an
    // unambiguous consequence: a paragraph that wraps onto more than one line must measure strictly shorter when
    // it is limited to one. A cache that ignored the attributes would answer with the height it already had.
    // A paragraph that is already one line has nothing to truncate and is skipped rather than asserted about.
    const ParagraphMetrics painted = measureParagraphMetrics(*content.attributedString, content.paragraphAttributes,
                                                             static_cast<float>(content.frame.size.width));

    if (painted.lines.size() > 1) {
        facebook::react::ParagraphAttributes oneLine = content.paragraphAttributes;

        oneLine.maximumNumberOfLines = 1;

        const facebook::react::Size limited =
            layoutManager.measure(box, oneLine, {}, toConstraints(content.frame.size.width)).size;

        if (limited.height >= measured.height) {
            std::cerr << "[golden] tag " << primitive.tag << " measured " << measured.height << " points tall over "
                      << painted.lines.size() << " lines and " << limited.height << " limited to one" << std::endl;

            isDependent = false;
        }
    }

    return isDependent;
}

// Issue #53, and rn-macos#1395: a caret whose height is a constant looks right at one font size and wrong at
// every other. The caret has to be as tall as the line it is on, whatever that line's font size and `lineHeight`
// work out as, so this asks the paragraph which line the caret's own midpoint lands in and compares the two.
// One point of tolerance, because the caret is the line's exact height and the line metric is a rounded one —
// at forty points those differ by half a point. A caret that ignored the line would be wrong by tens.
constexpr float kCaretHeightTolerance = 1.0F;

bool doesCaretMatchItsLine(const ScenePrimitive& primitive) {
    const SceneTextContent& content = primitive.text.value();
    const EditorGeometry geometry = measureEditorGeometry(content, primitive.editor.value());
    const ParagraphMetrics metrics =
        measureParagraphMetrics(*content.attributedString, content.paragraphAttributes, geometry.layoutWidth);
    const float caretMiddle = static_cast<float>(geometry.caret.origin.y + (geometry.caret.size.height / 2));
    float lineTop = 0.0F;

    for (const ParagraphLineMetrics& line : metrics.lines) {
        const float lineBottom = lineTop + line.height;

        if (caretMiddle < lineBottom) {
            if (std::abs(static_cast<float>(geometry.caret.size.height) - line.height) > kCaretHeightTolerance) {
                std::cerr << "[golden] tag " << primitive.tag << " draws a " << geometry.caret.size.height
                          << " point caret on a " << line.height << " point line" << std::endl;

                return false;
            }

            return true;
        }

        lineTop = lineBottom;
    }

    // An empty field has no line to be as tall as, and the caret is the font's own line height there.
    if (metrics.lines.empty()) {
        return true;
    }

    std::cerr << "[golden] tag " << primitive.tag << " puts its caret " << caretMiddle
              << " points down, below every line the field laid out" << std::endl;

    return false;
}

// Issue #114, item 6: a `<TextInput>` and a `<Text>` holding the same string in the same style have the same
// height. This does not hold against a field given an explicit height of its own — several fixtures style a
// field taller or shorter than its text on purpose, to prove the caret and the scrolling rules — so the proof is
// scoped to a `<TextInput>`/`<Text>` pair whose *text* matches, rather than to every field in every fixture: a
// fixture that wants this proof holds one of each, styled identically and with a string distinctive enough that
// a coincidental match is not a concern, and gives neither an explicit height. Matching on the string rather
// than the whole attributed string (style included) is deliberate — a `<TextInput>` and a `<Text>` build their
// fragments through different code paths with different incidental attributes (a `parentShadowView`, a text
// alignment default) that do not bear on height, and asking for those to agree too would make the proof about
// the fixture rather than about the layout. Every other fixture's fields simply have no `<Text>` with the same
// words, so this is a silent no-op for them.
bool doesEveryTextInputAgreeWithACompanionText(const SceneSnapshot& scene) {
    bool doAllAgree = true;

    for (const ScenePrimitive& field : scene) {
        if (!field.text.has_value() || !field.editor.has_value()) {
            continue;
        }

        for (const ScenePrimitive& text : scene) {
            if (!text.text.has_value() || text.editor.has_value()) {
                continue;
            }

            if (field.text->attributedString->getString() != text.text->attributedString->getString()) {
                continue;
            }

            if (std::abs(static_cast<float>(field.text->frame.size.height) -
                         static_cast<float>(text.text->frame.size.height)) > kTextFitTolerance) {
                std::cerr << "[golden] tag " << field.tag << " is a TextInput " << field.text->frame.size.height
                          << " points tall, but tag " << text.tag << " holds the same string in a <Text> "
                          << text.text->frame.size.height << " points tall" << std::endl;

                doAllAgree = false;
            }
        }
    }

    return doAllAgree;
}

bool doParagraphsFitTheirBoxes(const SceneSnapshot& scene) {
    const facebook::react::TextLayoutManager layoutManager{nullptr};
    size_t paragraphCount = 0;
    bool doAllFit = true;

    for (const ScenePrimitive& primitive : scene) {
        if (!primitive.text.has_value()) {
            continue;
        }

        paragraphCount++;

        // A `<TextInput>` is a window onto content that is allowed to be longer than it is — that is what
        // scrolling a field means — so the box-holds-the-paragraph rule is a `<Text>` rule and the caret rule is
        // the field's. See *The measured-paragraph proof* in docs/cpp-toolchain.md.
        if (primitive.editor.has_value()) {
            doAllFit = doesCaretMatchItsLine(primitive) && doAllFit;

            continue;
        }

        doAllFit = doesParagraphFitItsBox(primitive, layoutManager) && doAllFit;
        doAllFit = doesMeasurementDependOnItsInputs(primitive, layoutManager) && doAllFit;
    }

    if (paragraphCount == 0) {
        std::cerr << "[golden] the scene has no text, so there is nothing to prove about it" << std::endl;

        return false;
    }

    return doAllFit && doesEveryTextInputAgreeWithACompanionText(scene);
}

// The vertical position `measureEditorGeometry`'s own request would put the caret at for a field nobody has
// typed into or scrolled yet: the caret at the end of the text, and the scroll a *fresh* mount would settle to
// (`followedScrollOffset` from a resting offset of zero, exactly `TextInputField::scrollOffsetY`'s own default).
// Reading `SceneEditorState` instead would answer the question with whatever it happened to hold on this
// snapshot, which is nothing at all on the very first one — see `haveSameEditorGeometry` below. Recomputing from
// the field's own committed text and content box sidesteps that: the answer is what the geometry says it must
// be, not what a side channel had gotten around to publishing.
float restingFirstLineTop(const SceneTextContent& text, bool isMultiline) {
    const EditorGeometryRequest endOfTextRequest{
        .caretUtf16 = utf16LengthOfUtf8(text.attributedString->getString(), text.attributedString->getString().size()),
        .isMultiline = isMultiline};
    const EditorGeometry geometry = measureEditorGeometry(*text.attributedString, text.paragraphAttributes,
                                                          static_cast<float>(text.frame.size.width), endOfTextRequest);

    if (!isMultiline) {
        return 0.0F;
    }

    const float caretTop = static_cast<float>(geometry.caret.origin.y);
    const float restingScrollOffset =
        followedScrollOffset(0.0F, caretTop, caretTop + static_cast<float>(geometry.caret.size.height),
                             static_cast<float>(text.frame.size.height), geometry.contentHeight);

    return -restingScrollOffset;
}

// Issue #114, item 5: a `<TextInput>`'s own frame can hold still while the paragraph inside it settles somewhere
// different, which the node's frame, matrix and clips cannot see at all. The caret rectangle *as published* is
// not the comparator here: a field nobody has focused or typed into yet publishes its caret through
// `TextInputController::publish`'s own side channel (`SceneEditorState`), which has not run at all by the time
// the *first* snapshot is taken, so reading it would compare a real, settled position against an unpublished
// default of zero for every unfocused field's first frame — a difference with nothing to do with layout.
// `restingFirstLineTop` is the fix for that: the position the geometry itself says a fresh mount rests at,
// computed the same way on both snapshots from data the commit already carries, independent of whether the
// side channel has run. Content dimensions and line count can stay equal while this still moves — a paragraph
// vertically centred differently, or scrolled to a different resting position for the same content — which is
// exactly the gap between "the same size" and "the same place" this line closes.
bool haveSameEditorGeometry(const ScenePrimitive& first, const ScenePrimitive& settled) {
    if (!first.editor.has_value() || !settled.editor.has_value() || !first.text.has_value() ||
        !settled.text.has_value()) {
        return true;
    }

    const EditorGeometry firstGeometry = measureEditorGeometry(first.text.value(), first.editor.value());
    const EditorGeometry settledGeometry = measureEditorGeometry(settled.text.value(), settled.editor.value());

    if (std::abs(firstGeometry.contentWidth - settledGeometry.contentWidth) > kTextFitTolerance ||
        std::abs(firstGeometry.contentHeight - settledGeometry.contentHeight) > kTextFitTolerance) {
        std::cerr << "[golden] tag " << first.tag << " measured " << firstGeometry.contentWidth << "x"
                  << firstGeometry.contentHeight << " of content on the first frame and "
                  << settledGeometry.contentWidth << "x" << settledGeometry.contentHeight << " once settled"
                  << std::endl;

        return false;
    }

    const ParagraphMetrics firstMetrics = measureParagraphMetrics(
        *first.text->attributedString, first.text->paragraphAttributes, firstGeometry.layoutWidth);
    const ParagraphMetrics settledMetrics = measureParagraphMetrics(
        *settled.text->attributedString, settled.text->paragraphAttributes, settledGeometry.layoutWidth);

    if (firstMetrics.lines.empty() != settledMetrics.lines.empty()) {
        return false;
    }

    if (!firstMetrics.lines.empty() &&
        std::abs(firstMetrics.lines.front().height - settledMetrics.lines.front().height) > kTextFitTolerance) {
        std::cerr << "[golden] tag " << first.tag << " painted a first line " << firstMetrics.lines.front().height
                  << " points tall on the first frame and " << settledMetrics.lines.front().height << " once settled"
                  << std::endl;

        return false;
    }

    const float firstLineTop = restingFirstLineTop(first.text.value(), first.editor->isMultiline);
    const float settledLineTop = restingFirstLineTop(settled.text.value(), settled.editor->isMultiline);

    if (std::abs(firstLineTop - settledLineTop) > kTextFitTolerance) {
        std::cerr << "[golden] tag " << first.tag << " rested its first line at " << firstLineTop
                  << " points from the content box's top on the first frame and " << settledLineTop << " once settled"
                  << std::endl;

        return false;
    }

    return true;
}

// Issue #46. Geometry only: the frame, the composed matrix, the clip frames the primitive was painted under, and
// — for a `<TextInput>` — the text geometry the frame alone cannot show. Colours and pixels are left out on
// purpose — an image that decoded between the two snapshots is supposed to appear, and a caret that blinked is
// supposed to blink; the layout under them is what must not move.
bool haveSameGeometry(const ScenePrimitive& first, const ScenePrimitive& settled) {
    if (first.tag != settled.tag || first.frame != settled.frame || first.clips.size() != settled.clips.size()) {
        return false;
    }

    if (std::memcmp(&first.matrix, &settled.matrix, sizeof(SceneMatrix)) != 0) {
        return false;
    }

    for (size_t clip = 0; clip < first.clips.size(); clip++) {
        if (first.clips[clip].frame != settled.clips[clip].frame) {
            return false;
        }
    }

    return haveSameEditorGeometry(first, settled);
}

bool doFirstAndSettledFramesAgree(const SceneSnapshot& first, const SceneSnapshot& settled) {
    if (first.empty()) {
        std::cerr << "[golden] the bundle committed no scene, so there is no first frame to hold to" << std::endl;

        return false;
    }

    if (first.size() != settled.size()) {
        std::cerr << "[golden] the first frame painted " << first.size() << " primitives and the settled one "
                  << settled.size() << std::endl;

        return false;
    }

    for (size_t index = 0; index < first.size(); index++) {
        if (!haveSameGeometry(first[index], settled[index])) {
            std::cerr << "[golden] tag " << first[index].tag << " was at (" << first[index].frame.origin.x << ", "
                      << first[index].frame.origin.y << ") " << first[index].frame.size.width << "x"
                      << first[index].frame.size.height << " on the first frame and at ("
                      << settled[index].frame.origin.x << ", " << settled[index].frame.origin.y << ") "
                      << settled[index].frame.size.width << "x" << settled[index].frame.size.height << " once settled"
                      << std::endl;

            return false;
        }
    }

    return true;
}

/**
 * Issue #240. Every node that was on screen before a prepend is on screen in the same place after it, which is
 * what `maintainVisibleContentPosition` promises and what a one-frame jump breaks.
 *
 * `findDisplacedPrimitive` is the comparison — matched by tag because a prepend renumbers every index, a node that
 * is gone counted as displaced, and the resized content container skipped — and this is the vacuity check around
 * it: a second commit that prepended nothing proves nothing.
 */
bool doPrependedFramesAgree(const SceneSnapshot& before, const SceneSnapshot& after) {
    if (before.empty()) {
        std::cerr << "[golden] the bundle committed no scene before the prepend" << std::endl;

        return false;
    }

    if (after.size() <= before.size()) {
        std::cerr << "[golden] the second commit painted " << after.size() << " primitives and the first "
                  << before.size() << ", so nothing was prepended and there is nothing to prove" << std::endl;

        return false;
    }

    const std::optional<ScenePrimitiveDisplacement> displaced = findDisplacedPrimitive(before, after);

    if (!displaced.has_value()) {
        return true;
    }

    if (displaced->isMissing) {
        std::cerr << "[golden] tag " << displaced->tag << " was on screen at (" << displaced->before.origin.x << ", "
                  << displaced->before.origin.y << ") before the prepend and is painted nowhere after it" << std::endl;

        return false;
    }

    std::cerr << "[golden] tag " << displaced->tag << " was at (" << displaced->before.origin.x << ", "
              << displaced->before.origin.y << ") before the prepend and at (" << displaced->after.origin.x << ", "
              << displaced->after.origin.y << ") after it" << std::endl;

    return false;
}

/**
 * Rasterises a settled scene and writes it, which is the half every single-frame golden shares regardless of what
 * the run did before it settled.
 *
 * `run.hasSettled` is checked before any of that: a scene `finishFabricRun` gave up settling is not the scene the
 * bundle would have painted, and a golden written from it would be proving something about a picture nobody asked
 * to see (issue #301). Failing loudly here is what makes that a build failure instead of a checked-in PNG nobody
 * can explain.
 */
int paintSettledScene(const FabricRunResult& run, const std::string& outputPath, int width, int height) {
    if (!run.hasSettled) {
        std::cerr << "[golden] gave up waiting for JavaScript to settle; refusing to write " << outputPath << std::endl;

        return 1;
    }

    const sk_sp<SkSurface> surface = makeRasterSurface(width, height);
    const sk_sp<SkSurface> visibleSurface = makeRasterSurface(width, height);

    if (surface == nullptr || visibleSurface == nullptr) {
        return 1;
    }

    paintScene(*surface->getCanvas(), run.scene, {});
    paintScene(*visibleSurface->getCanvas(), run.visibleScene, {});

    if (!areSurfacesIdentical(*visibleSurface, *surface)) {
        return 1;
    }

    if (!writeSurfaceAsPng(*surface, outputPath)) {
        return 1;
    }

    return run.hasReportedFatalError ? 1 : 0;
}

} // namespace

int renderGolden(const std::string& bundlePath, const std::string& outputPath, int width, int height,
                 const std::string& moduleName) {
    return paintSettledScene(runFabricBundle(bundlePath, toSurfaceSize(width, height), moduleName), outputPath, width,
                             height);
}

int renderAppearanceGolden(const std::string& bundlePath, const std::string& outputPath, ColorScheme portalColorScheme,
                           std::optional<ColorScheme> colorSchemeOverride, int width, int height) {
    return paintSettledScene(
        runAppearanceFabricBundle(bundlePath, toSurfaceSize(width, height), portalColorScheme, colorSchemeOverride),
        outputPath, width, height);
}

int renderScrollGolden(const std::string& bundlePath, const std::string& outputPath,
                       facebook::react::Point surfacePoint, int wheelNotches, int width, int height) {
    return paintSettledScene(
        runScrolledFabricBundle(bundlePath, toSurfaceSize(width, height), surfacePoint, wheelNotches), outputPath,
        width, height);
}

int renderFocusGolden(const std::string& bundlePath, const std::string& outputPath, int tabPresses, int width,
                      int height) {
    return paintSettledScene(runFocusTabbedFabricBundle(bundlePath, toSurfaceSize(width, height), tabPresses),
                             outputPath, width, height);
}

int renderClickedFrameGolden(const std::string& bundlePath, const std::string& outputPath,
                             facebook::react::Point surfacePoint, int frameCount, int width, int height) {
    return paintSettledScene(
        runClickedFrameFabricBundle(bundlePath, toSurfaceSize(width, height), surfacePoint, frameCount), outputPath,
        width, height);
}

int renderFocusClickGolden(const std::string& bundlePath, const std::string& outputPath,
                           facebook::react::Point surfacePoint, int width, int height) {
    return paintSettledScene(runFocusClickedFabricBundle(bundlePath, toSurfaceSize(width, height), surfacePoint),
                             outputPath, width, height);
}

int renderFocusCommandGolden(const std::string& bundlePath, const std::string& outputPath,
                             facebook::react::Tag focusedTag, int width, int height) {
    return paintSettledScene(runFocusCommandedFabricBundle(bundlePath, toSurfaceSize(width, height), focusedTag),
                             outputPath, width, height);
}

int renderAnimatedImageGolden(const std::string& bundlePath, const std::string& outputPath, int frameCount, int width,
                              int height) {
    return paintSettledScene(runAnimatedImageFabricBundle(bundlePath, toSurfaceSize(width, height), frameCount),
                             outputPath, width, height);
}

int renderTypedGolden(const std::string& bundlePath, const std::string& outputPath, const std::string& keySequence,
                      int width, int height) {
    const FabricRunResult run = runTypedFabricBundle(bundlePath, toSurfaceSize(width, height), keySequence);

    // A typed golden is a field with a caret in it, so it is also where the caret geometry of #53 is proved.
    if (!doParagraphsFitTheirBoxes(run.scene)) {
        return 1;
    }

    return paintSettledScene(run, outputPath, width, height);
}

int renderDamageGolden(const std::string& bundlePath, const std::string& outputPath, int width, int height) {
    const sk_sp<SkSurface> fullSurface = makeRasterSurface(width, height);
    const sk_sp<SkSurface> damagedSurface = makeRasterSurface(width, height);

    if (fullSurface == nullptr || damagedSurface == nullptr) {
        return 1;
    }

    const FabricDamageRunResult run = runFabricBundleAcrossCommits(bundlePath, toSurfaceSize(width, height));

    if (!run.failure.empty()) {
        std::cerr << "[golden] " << run.failure << std::endl;

        return 1;
    }

    if (!run.hasSettled) {
        std::cerr << "[golden] gave up waiting for JavaScript to settle; refusing to write " << outputPath << std::endl;

        return 1;
    }

    // Both surfaces start as the same first frame, painted in full. The second frame is then drawn twice: once as
    // a full repaint, and once as the partial repaint a window would do, on top of the first frame's pixels. The
    // two have to be byte-identical, which is issue #12's acceptance criterion and the only thing that proves the
    // damage math without a GPU, a swapchain or a compositor.
    paintScene(*fullSurface->getCanvas(), run.firstScene, {});
    paintScene(*damagedSurface->getCanvas(), run.firstScene, {});

    paintScene(*fullSurface->getCanvas(), run.secondScene, {});
    paintScene(*damagedSurface->getCanvas(), run.secondScene, run.damage);

    if (!areSurfacesIdentical(*fullSurface, *damagedSurface)) {
        return 1;
    }

    if (!writeSurfaceAsPng(*damagedSurface, outputPath)) {
        return 1;
    }

    return run.hasReportedFatalError ? 1 : 0;
}

int renderHitPaintGolden(const std::string& bundlePath, const std::string& outputPath, int width, int height) {
    const sk_sp<SkSurface> surface = makeRasterSurface(width, height);

    if (surface == nullptr) {
        return 1;
    }

    const FabricHitPaintRunResult run =
        runHitSampledFabricBundle(bundlePath, toSurfaceSize(width, height), kHitSampleStep);

    if (!run.hasSettled) {
        std::cerr << "[golden] gave up waiting for JavaScript to settle; refusing to write " << outputPath << std::endl;

        return 1;
    }

    const std::optional<std::unordered_map<uint32_t, facebook::react::Tag>> tagsByColor = colorsToTags(run.scene);

    if (!tagsByColor.has_value()) {
        return 1;
    }

    paintScene(*surface->getCanvas(), run.scene, {});

    SkPixmap pixels;

    if (!surface->peekPixels(&pixels)) {
        std::cerr << "[golden] the raster surface did not expose its pixels" << std::endl;

        return 1;
    }

    if (!doHitsMatchPixels(run.hits, pixels, tagsByColor.value())) {
        return 1;
    }

    if (!writeSurfaceAsPng(*surface, outputPath)) {
        return 1;
    }

    return run.hasReportedFatalError ? 1 : 0;
}

int renderTextFitGolden(const std::string& bundlePath, const std::string& outputPath, int width, int height) {
    const FabricRunResult run = runFabricBundle(bundlePath, toSurfaceSize(width, height));

    if (!doParagraphsFitTheirBoxes(run.scene)) {
        return 1;
    }

    return paintSettledScene(run, outputPath, width, height);
}

int renderMaintainPositionGolden(const std::string& bundlePath, const std::string& outputPath,
                                 facebook::react::Point surfacePoint, int wheelNotches, int width, int height) {
    const FabricPrependRunResult run =
        runFabricBundleAcrossPrepend(bundlePath, toSurfaceSize(width, height), surfacePoint, wheelNotches);

    if (!run.failure.empty()) {
        std::cerr << "[golden] " << run.failure << std::endl;

        return 1;
    }

    if (!doPrependedFramesAgree(run.beforeScene, run.afterScene)) {
        return 1;
    }

    return paintSettledScene(FabricRunResult{.scene = run.afterScene,
                                             .visibleScene = run.visibleScene,
                                             .sceneDump = {},
                                             .hasReportedFatalError = run.hasReportedFatalError,
                                             .hasSettled = run.hasSettled},
                             outputPath, width, height);
}

int renderFirstFrameGolden(const std::string& bundlePath, const std::string& outputPath, int width, int height) {
    const FabricFrameRunResult run = runFabricBundleAcrossFrames(bundlePath, toSurfaceSize(width, height));

    if (!doFirstAndSettledFramesAgree(run.firstScene, run.settledScene)) {
        return 1;
    }

    return paintSettledScene(FabricRunResult{.scene = run.settledScene,
                                             .visibleScene = run.visibleScene,
                                             .sceneDump = {},
                                             .hasReportedFatalError = run.hasReportedFatalError,
                                             .hasSettled = run.hasSettled},
                             outputPath, width, height);
}

} // namespace react_native_linux
