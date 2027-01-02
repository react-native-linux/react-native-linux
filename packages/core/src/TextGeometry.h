#pragma once

#include "EditorModel.h"
#include "RetainedScene.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <react/renderer/attributedstring/AttributedString.h>
#include <react/renderer/attributedstring/ParagraphAttributes.h>
#include <react/renderer/graphics/Point.h>
#include <react/renderer/graphics/Rect.h>

namespace react_native_linux {

/**
 * The Skia-free declaration of everything a text field needs from SkParagraph that is not a draw call.
 *
 * The definitions live in `src/TextPipeline.cpp`, beside `layoutParagraph`, for the reason that function exists
 * at all: a caret measured against a second layout of the same string would eventually disagree with the
 * paragraph that was drawn, and a caret in the wrong place is the most visible bug a text field has —
 * react-native-macos#1395, #1921 and #2127 are three of them. The declaration is here rather than in
 * `TextPipeline.h` so that translation units without Skia's include path can call it, and it is guarded at each
 * call site by `RNL_ENABLE_TEXT_GEOMETRY`, which the build defines only when Skia is present. Without Skia every
 * paragraph already measures as zero, so a field has no geometry to be wrong about.
 *
 * Every offset crossing this boundary is a **UTF-16 index into the displayed string**, because that is the index
 * space SkParagraph's public API speaks. `utf16LengthOfUtf8` and `utf8OffsetForUtf16Index` in `EditorModel.h` are
 * the two conversions, and they are there because they are arithmetic and arithmetic belongs where the coverage
 * gate can see it. The displayed string is the masked one when `secureTextEntry` is set, so no unmasked
 * character reaches a paragraph even to be measured.
 */
struct EditorGeometryRequest {
    size_t caretUtf16{0};
    size_t selectionBeginUtf16{0};
    size_t selectionEndUtf16{0};
    size_t compositionBeginUtf16{0};
    size_t compositionEndUtf16{0};
    bool isMultiline{false};
};

/**
 * The rectangles a text field draws that its text does not: the caret, the selection highlight behind the text,
 * and the composing run's underline. All of them are relative to the paragraph's own origin, so the painter adds
 * the content-box origin and nothing else.
 *
 * `contentWidth` is the laid-out width of the longest line and `contentHeight` the height of the whole
 * paragraph: the two extents a field is a window onto, scrolled by a single-line field and a multiline one
 * respectively.
 *
 * `layoutWidth` is the width these rectangles were measured against, and the painter has to draw the paragraph
 * against the same one or the two disagree. It is **not** always the content box: a single-line field is laid out
 * unwrapped, because a single line that is longer than its box scrolls rather than wrapping. When the line does
 * fit, the box wins again, so `textAlign` still centres and right-aligns a field whose value fits inside it.
 */
struct EditorGeometry {
    facebook::react::Rect caret;
    std::vector<facebook::react::Rect> selection;
    std::vector<facebook::react::Rect> composition;
    float contentWidth{0.0F};
    float contentHeight{0.0F};
    float layoutWidth{0.0F};
};

EditorGeometry measureEditorGeometry(const facebook::react::AttributedString& attributedString,
                                     const facebook::react::ParagraphAttributes& paragraphAttributes,
                                     float maximumWidth, const EditorGeometryRequest& request);

/**
 * The same measurement for a field the scene is carrying: the request is the editor state it mounted with and
 * the width is its content box. Both the painter and the `--type` proof ask for exactly this, and asking twice in
 * two spellings is how the caret and the picture would eventually disagree.
 */
EditorGeometry measureEditorGeometry(const SceneTextContent& text, const SceneEditorContent& editor);

/**
 * The UTF-16 index the given point in paragraph-local coordinates falls on, which is what a click or a drag
 * turns into a caret position.
 */
size_t utf16IndexAtPoint(const facebook::react::AttributedString& attributedString,
                         const facebook::react::ParagraphAttributes& paragraphAttributes, float maximumWidth,
                         facebook::react::Point localPoint);

/** Where Up or Down takes the caret, and the horizontal position it aimed for. */
struct LineMove {
    size_t caretUtf16{0};
    float column{0.0F};
};

/**
 * One visual line above or below `caretUtf16`, wrapped lines included, as near as possible to `column`, or to the
 * caret's own position without one. Above the first line is the start of the text and below the last its end.
 */
LineMove moveByLine(const facebook::react::AttributedString& attributedString,
                    const facebook::react::ParagraphAttributes& paragraphAttributes, float maximumWidth,
                    size_t caretUtf16, std::optional<float> column, bool isDown);

/** Whether a paragraph is drawn clipped to its content box. `paintParagraph` says why only `clip` is. */
bool clipsToFrame(const facebook::react::ParagraphAttributes& paragraphAttributes);

/**
 * The tag of the `<Text>`, the paragraph itself or one nested in it, whose glyphs are drawn at a point in the
 * coordinates of `text.frame`, or zero on an attachment, beside the glyphs or where they are clipped (#984).
 *
 * Threading contract: callable from any thread. `text` is an immutable copy the scene hit test made under the scene's
 * lock, and the last paragraph's rectangles are cached per calling thread, so no `Paragraph` is kept or shared.
 */
facebook::react::Tag textTagAtPoint(const SceneTextContent& text, facebook::react::Point point);

/**
 * Where the text and the inline views of `tags` are drawn, one rectangle per line, in the coordinates of `text.frame`.
 * The threading contract is `textTagAtPoint`'s.
 */
std::vector<facebook::react::Rect> textLineRects(const SceneTextContent& text,
                                                 const std::vector<facebook::react::Tag>& tags);

/**
 * One laid-out paragraph reduced to the numbers a layout consumer can be wrong about: how many lines it broke
 * into, how tall each of them is, how wide the longest one is, and how tall the whole is.
 *
 * This is the paint side of issue #41 made observable. Measurement and painting call one `layoutParagraph`, so
 * they cannot shape a string differently; what they can differ in is the **width they call it with**, because
 * measurement is given Yoga's constraint and painting is given the frame Yoga assigned from the answer. A
 * paragraph that re-wraps at that second width is react-native-macos#2857 — a box measured for one paragraph and
 * painted with another.
 */
struct ParagraphLineMetrics {
    float width{0.0F};
    float height{0.0F};
};

struct ParagraphMetrics {
    std::vector<ParagraphLineMetrics> lines;
    float longestLineWidth{0.0F};
    float height{0.0F};
};

ParagraphMetrics measureParagraphMetrics(const facebook::react::AttributedString& attributedString,
                                         const facebook::react::ParagraphAttributes& paragraphAttributes,
                                         float maximumWidth);

/**
 * ICU's grapheme and word boundaries for one string, through the same SkUnicode instance the paragraph builder
 * uses. This is what makes a caret step over a combining sequence or an emoji ZWJ sequence in one press instead
 * of splitting it.
 */
TextSegments segmentText(const std::string& text);

#ifdef RNL_ENABLE_TEXT_GEOMETRY
constexpr auto kPlatformTextSegmenter = segmentText;
#else
constexpr auto kPlatformTextSegmenter = segmentUtf8CodePoints;
#endif

/**
 * How many paragraphs `layoutParagraph` has shaped in this process: every text measure and paint that was not
 * answered by a cache. Read by the resize-cost test of #42; relaxed, because it orders nothing.
 */
uint64_t paragraphLayoutCount();

/**
 * Makes every font file in `fontDirectory` resolvable by family name, and each face by its PostScript name, ahead of
 * the vendored faces and fontconfig:
 * the application's own fonts (#70), from the `assets/fonts` directory beside its bundle. `ReactHost::loadScript`
 * calls it for every source: with that directory when it exists, and with an empty string, which clears the
 * previous application's fonts, when it does not. Every cache shaped with the old fonts is cleared too.
 */
void registerApplicationFonts(const std::string& fontDirectory);

/**
 * Makes the font files at `fontPaths` resolvable as `fontFamily`, beside the fonts `registerApplicationFonts`
 * registered: `expo-font`'s `loadAsync` and `loadFontFamilyAsync` (#156). Each face joins that family, matched by its
 * own weight and slant. The next `registerApplicationFonts` call, that is the next bundle load, drops them. Returns
 * false, registering none of them, when any file is missing or is not a font, so a failed family load lists nothing.
 * The pipeline's caches are cleared, but React Native's `TextMeasureCache` is not: text measured in a fallback face
 * before the font loaded keeps that size until its attributes change and it is measured again (#697).
 *
 * Threading contract: any thread. The files are read and parsed before the pipeline's lock is taken, so a slow file
 * never stalls the render thread's paint; the lock covers only the registration and the cache clears.
 */
bool registerApplicationFont(const std::string& fontFamily, const std::vector<std::string>& fontPaths);

/** The names `registerApplicationFonts` and `registerApplicationFont` made resolvable, empty before either ran. */
std::vector<std::string> applicationFontFamilies();

} // namespace react_native_linux
