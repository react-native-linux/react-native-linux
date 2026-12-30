import { boxOf, headingElement, resolveStyle, restyle, spanStyles, taskItemStyle, textOf } from "./styles.ts";
import { describe, expect, it } from "vitest";

const FIRST_DEPTH = 1;
const THIRD_DEPTH = 3;
const BEYOND_LAST_DEPTH = 7;
const SCALED_CHECKBOX_SIZE = 18;
const EXPLICIT_CHECKBOX_SIZE = 16;

describe("resolveStyle", () => {
  it("answers the library's defaults when no style is given", () => {
    expect(resolveStyle({}).h1).toStrictEqual({
      color: "#111827",
      fontSize: 30,
      fontWeight: "bold",
      lineHeight: 38,
      marginBottom: 8,
    });
  });

  it("lays a given field over the default and keeps the rest", () => {
    const style = resolveStyle({ paragraph: { color: "#000000" } });

    expect(style.paragraph).toStrictEqual({ color: "#000000", fontSize: 16, lineHeight: 26, marginBottom: 16 });
    expect(style.link).toStrictEqual({ color: "#2563EB", underline: true });
    expect(style.image).toStrictEqual({ borderRadius: 8, height: 200, marginBottom: 16, marginTop: 0 });
    expect(style.inlineImage).toStrictEqual({ size: 20 });
    expect(style.taskList).toStrictEqual({
      borderColor: "#9E9E9E",
      checkboxBorderRadius: 3,
      checkboxSize: 14,
      checkedColor: "#007AFF",
      checkedStrikethrough: false,
      checkedTextColor: "#000000",
      checkmarkColor: "#FFFFFF",
    });
  });

  it("scales task checkbox size from list font size unless explicitly set", () => {
    expect(resolveStyle({ list: { fontSize: 20 } }).taskList.checkboxSize).toBe(SCALED_CHECKBOX_SIZE);
    expect(
      resolveStyle({ list: { fontSize: 20 }, taskList: { checkboxSize: EXPLICIT_CHECKBOX_SIZE } }).taskList
        .checkboxSize,
    ).toBe(EXPLICIT_CHECKBOX_SIZE);
  });

  it("derives checked and unchecked task text styles", () => {
    const style = resolveStyle({ taskList: { checkedStrikethrough: true, checkedTextColor: "#6B7280" } });

    expect(taskItemStyle(style, true).paragraph).toMatchObject({
      color: "#6B7280",
      textDecorationLine: "line-through",
    });
    expect(taskItemStyle(style, false).paragraph).toMatchObject({ color: "#1F2937", textDecorationLine: "none" });
  });
});

describe("headingElement", () => {
  it("maps each ATX depth to its element and anything deeper to the last", () => {
    expect(headingElement(FIRST_DEPTH)).toBe("h1");
    expect(headingElement(THIRD_DEPTH)).toBe("h3");
    expect(headingElement(BEYOND_LAST_DEPTH)).toBe("h6");
  });
});

describe("textOf and boxOf", () => {
  const { codeBlock } = resolveStyle({});

  it("splits a block's text fields from its box fields", () => {
    expect(textOf(codeBlock)).toEqual({
      color: "#F3F4F6",
      fontFamily: "monospace",
      fontSize: 14,
      lineHeight: 22,
    });
    expect(boxOf(codeBlock)).toEqual({
      backgroundColor: "#1F2937",
      borderColor: "#374151",
      borderRadius: 8,
      borderWidth: 1,
      marginBottom: 16,
      padding: 16,
    });
  });
});

describe("spanStyles", () => {
  it("styles each inline span from its element, a link underlined unless its style says not", () => {
    const spans = spanStyles(resolveStyle({}));

    expect(spans["link_open"]).toMatchObject({ color: "#2563EB", textDecorationLine: "underline" });
    expect(spans["s_open"]).toStrictEqual({ color: "#9CA3AF", textDecorationLine: "line-through" });
    expect(spanStyles(resolveStyle({ link: { underline: false } }))["link_open"]).toMatchObject({
      textDecorationLine: "none",
    });
  });
});

describe("restyle", () => {
  it("keeps the resolved style while a new style object resolves to the same fields", () => {
    const previous = resolveStyle({ link: { color: "#2563EB" } });

    expect(restyle(previous, { link: { color: "#2563EB" } })).toBe(previous);
    expect(restyle(previous, { link: { color: "#DC2626" } }).link).toMatchObject({ color: "#DC2626" });
  });
});
