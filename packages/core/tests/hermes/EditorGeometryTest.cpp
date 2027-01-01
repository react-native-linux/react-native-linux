#include "TextGeometry.h"

#include <gtest/gtest.h>

#include <react/renderer/attributedstring/AttributedString.h>
#include <react/renderer/attributedstring/ParagraphAttributes.h>

namespace react_native_linux {
namespace {

constexpr float kBoxWidth = 320.0F;

// #632: SkParagraph::getLongestLine is the lowest float for a paragraph with no lines, and an empty field's
// onContentSizeChange reported it as its width.
TEST(EditorGeometryTest, AnEmptyFieldHasNoContentWidth) {
    facebook::react::AttributedString attributedString;
    facebook::react::AttributedString::Fragment fragment;

    fragment.textAttributes = facebook::react::TextAttributes::defaultTextAttributes();
    fragment.textAttributes.fontSize = 18;
    attributedString.appendFragment(std::move(fragment));

    for (const bool isMultiline : {false, true}) {
        const EditorGeometry geometry =
            measureEditorGeometry(attributedString, facebook::react::ParagraphAttributes{}, kBoxWidth,
                                  EditorGeometryRequest{.isMultiline = isMultiline});

        EXPECT_EQ(geometry.contentWidth, 0.0F) << "multiline=" << isMultiline;
    }
}

facebook::react::AttributedString paragraphOf(const std::string& text) {
    facebook::react::AttributedString attributedString;
    facebook::react::AttributedString::Fragment fragment;

    fragment.string = text;
    fragment.textAttributes = facebook::react::TextAttributes::defaultTextAttributes();
    fragment.textAttributes.fontSize = 18;
    attributedString.appendFragment(std::move(fragment));

    return attributedString;
}

facebook::react::Rect caretOf(const std::string& text, size_t offset) {
    return measureEditorGeometry(paragraphOf(text), facebook::react::ParagraphAttributes{}, kBoxWidth,
                                 EditorGeometryRequest{.caretUtf16 = offset, .isMultiline = true})
        .caret;
}

LineMove move(const std::string& text, size_t offset, bool isDown, std::optional<float> column = std::nullopt) {
    return moveByLine(paragraphOf(text), facebook::react::ParagraphAttributes{}, kBoxWidth, offset, column, isDown);
}

TEST(EditorGeometryTest, UpAndDownCrossWrappedRowsAtTheSameColumn) {
    const std::string text(120, 'n');
    const LineMove down = move(text, 5, true);

    EXPECT_GT(caretOf(text, down.caretUtf16).origin.y, caretOf(text, 5).origin.y);
    EXPECT_NEAR(caretOf(text, down.caretUtf16).origin.x, caretOf(text, 5).origin.x, 1.0F);
    EXPECT_EQ(move(text, down.caretUtf16, false, down.column).caretUtf16, 5U);
}

TEST(EditorGeometryTest, ADownPastTheEndOfAWrappedRowStaysOnThatRow) {
    const std::string text = "nnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnn nnn nnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnn";
    const LineMove down = move(text, 0, true, kBoxWidth);

    EXPECT_GT(caretOf(text, down.caretUtf16).origin.y, caretOf(text, 0).origin.y);
    EXPECT_LT(caretOf(text, down.caretUtf16).origin.y, caretOf(text, text.size()).origin.y);
}

TEST(EditorGeometryTest, AShorterLineKeepsTheColumnForTheLineAfterIt) {
    const std::string text = "first line\nab\nfirst line";
    const LineMove first = move(text, 8, true);

    EXPECT_EQ(first.caretUtf16, 13U);
    EXPECT_EQ(move(text, first.caretUtf16, true, first.column).caretUtf16, 22U);
}

TEST(EditorGeometryTest, TheFirstAndLastRowsGoToTheEndsOfTheText) {
    const std::string text = "first\nsecond";

    EXPECT_EQ(move(text, 3, false).caretUtf16, 0U);
    EXPECT_EQ(move(text, 8, true).caretUtf16, text.size());
    EXPECT_EQ(move("", 0, true).caretUtf16, 0U);
    EXPECT_EQ(move("", 0, false).caretUtf16, 0U);
}

TEST(EditorGeometryTest, AnEmptyLastLineIsReachedAndLeft) {
    const std::string text = "first\n";

    EXPECT_GT(caretOf(text, 6).origin.y, caretOf(text, 0).origin.y);
    EXPECT_EQ(caretOf(text, 6).origin.x, 0.0F);
    EXPECT_EQ(move(text, 0, true).caretUtf16, 6U);
    EXPECT_EQ(move(text, 6, false).caretUtf16, 0U);
}

TEST(EditorGeometryTest, ACaretBeforeAnEmojiStaysOnItsRow) {
    const std::string text = "a\U0001F600b\ncd";

    EXPECT_EQ(caretOf(text, 1).origin.y, caretOf(text, 0).origin.y);
    EXPECT_GT(caretOf(text, 1).origin.x, caretOf(text, 0).origin.x);
}

TEST(EditorGeometryTest, UpAndDownPassEmojiAtTheStartAndTheEndOfARow) {
    const std::string startsRow = "ab\n\U0001F600\ncd";

    EXPECT_EQ(move(startsRow, 0, true).caretUtf16, 3U);
    EXPECT_EQ(move(startsRow, 3, true, 0.0F).caretUtf16, 6U);

    const std::string endsText = "ab\ncd\U0001F600";

    EXPECT_LT(move(endsText, 7, false).caretUtf16, 3U);
    EXPECT_GT(move(endsText, 7, false).caretUtf16, 0U);
}

TEST(EditorGeometryTest, ARightAlignedCaretOnAnEmptyLineStaysInTheBox) {
    for (const auto& [text, caretUtf16] : {std::pair{"first\n", size_t{6}}, std::pair{"a\n\nb", size_t{2}}}) {
        facebook::react::AttributedString attributedString = paragraphOf(text);
        facebook::react::TextAttributes attributes = attributedString.getBaseTextAttributes();

        attributes.alignment = facebook::react::TextAlignment::Right;
        attributedString.setBaseTextAttributes(attributes);

        const facebook::react::Rect caret =
            measureEditorGeometry(attributedString, facebook::react::ParagraphAttributes{}, kBoxWidth,
                                  EditorGeometryRequest{.caretUtf16 = caretUtf16, .isMultiline = true})
                .caret;

        EXPECT_FLOAT_EQ(caret.origin.x + caret.size.width, kBoxWidth) << text;
    }
}

TEST(EditorGeometryTest, UpFromAWrappedEmojiRowLandsBeforeAWholeEmoji) {
    std::string text;

    for (int count = 0; count < 60; ++count) {
        text += "\U0001F600";
    }

    const size_t secondRow = move(text, 0, true).caretUtf16;

    EXPECT_EQ(move(text, secondRow, false, kBoxWidth * 2).caretUtf16, secondRow - 2);
}

TEST(EditorGeometryTest, AnEmptyLineInTheMiddleIsReachedAndLeft) {
    EXPECT_EQ(move("ab\n\ncd", 2, true).caretUtf16, 3U);
    EXPECT_EQ(move("ab\n\ncd", 3, true, 0.0F).caretUtf16, 4U);
    EXPECT_EQ(move("ab\n\ncd", 3, false, 0.0F).caretUtf16, 0U);
}

TEST(EditorGeometryTest, ARightToLeftLineKeepsTheHorizontalPosition) {
    const std::string text = "nnnnnnnnnn\nשלום עולם שלום";
    const LineMove down = move(text, 4, true);

    EXPECT_NEAR(caretOf(text, down.caretUtf16).origin.x, caretOf(text, 4).origin.x, 10.0F);
    EXPECT_GT(caretOf(text, down.caretUtf16).origin.y, caretOf(text, 4).origin.y);
}

} // namespace
} // namespace react_native_linux
