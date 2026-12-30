import { codeBlockSlot, imageBlockSlot, renderSlot, standaloneImageOf } from "./slots.ts";
import { describe, expect, it, vi } from "vitest";
import { lexAppended, nothingLexed } from "./lex.ts";
import type { MarkdownBlock } from "./lex.ts";
import type { MarkdownRenderers } from "./slots.ts";

const FIRST = 0;
const SECOND = 1;
const ONCE = 1;
const REACT_ELEMENT = Symbol.for("react.element");
const REACT_TRANSITIONAL_ELEMENT = Symbol.for("react.transitional.element");
const REACT_FRAGMENT = Symbol.for("react.fragment");

const fakeElement = (type: unknown, children?: unknown): object => ({
  $$typeof: REACT_ELEMENT,
  key: null,
  props: { children },
  type,
});

const fenceCases: readonly { readonly closed: boolean; readonly markdown: string; readonly name: string }[] = [
  { closed: false, markdown: "```ts\nconst x = 1;", name: "unclosed fence at end" },
  { closed: true, markdown: "```ts\nconst x = 1;\n`````", name: "longer closing run" },
  { closed: true, markdown: "~~~python\nprint(1)\n~~~", name: "tilde fence" },
  { closed: true, markdown: "```ts\nconst x = 1;\n   ```", name: "indented closing line" },
  { closed: true, markdown: "- item\n\n  ```ts\n  const x = 1;\n  ```", name: "closed fence in list item" },
  { closed: false, markdown: "- item\n\n  ```ts\n  const x = 1;", name: "unclosed fence in list item" },
  { closed: true, markdown: "```ts\n```", name: "empty closed fence" },
  { closed: false, markdown: "```ts", name: "empty unclosed fence" },
  { closed: true, markdown: "    indented()", name: "indented code block" },
];

describe("openFence", () => {
  it("detects unclosed fences and all markdown-it closing fence forms without a second parser", () => {
    for (const entry of fenceCases) {
      const [block] = lexAppended(nothingLexed, entry.markdown).blocks;

      expect(block?.openFence === null, entry.name).toBe(entry.closed);
    }
  });

  it("marks an unclosed fence inside a blockquote complete once another block follows", () => {
    const open = lexAppended(nothingLexed, "> ```ts\n> const a = 1;");
    const quoteOpen = open.blocks[FIRST];
    const fenceOpen = quoteOpen?.node.children[FIRST];

    expect(quoteOpen?.openFence).toBe(fenceOpen);

    const closed = lexAppended(open, "> ```ts\n> const a = 1;\n\nAfter");

    expect(closed.blocks[FIRST]?.openFence).toBeNull();
    expect(closed.blocks[FIRST]).not.toBe(quoteOpen);
  });
});

describe("codeBlockSlot", () => {
  it("builds stable code block slot metadata across streaming ticks", () => {
    const streaming = lexAppended(nothingLexed, "```ts title=demo\nconst a = 1;\n");
    const closed = lexAppended(streaming, "```ts title=demo\nconst a = 1;\n```\n");
    const plain = lexAppended(nothingLexed, "    const b = 2;\n");

    const openBlock = streaming.blocks[FIRST];
    const doneBlock = closed.blocks[FIRST];
    const indentedBlock = plain.blocks[FIRST];

    expect(
      openBlock && codeBlockSlot(openBlock.node, { isComplete: false, placement: "root", slotKey: "0" }),
    ).toStrictEqual({
      code: "const a = 1;",
      id: "code:0:ts",
      isComplete: false,
      kind: "code",
      language: "ts",
      placement: "root",
    });
    expect(
      doneBlock && codeBlockSlot(doneBlock.node, { isComplete: true, placement: "root", slotKey: "0" }),
    ).toStrictEqual({
      code: "const a = 1;",
      id: "code:0:ts",
      isComplete: true,
      kind: "code",
      language: "ts",
      placement: "root",
    });
    expect(
      indentedBlock && codeBlockSlot(indentedBlock.node, { isComplete: true, placement: "blockquote", slotKey: "1.0" }),
    ).toMatchObject({ code: "const b = 2;", id: "code:1.0:", language: "", placement: "blockquote" });
  });
});

describe("standaloneImageOf and imageBlockSlot", () => {
  it("recognizes standalone image paragraphs and ignores inline or linked images", () => {
    const standalone = lexAppended(nothingLexed, '![ **alt** text ](https://example.com/a.png "Title")').blocks[FIRST];
    const inline = lexAppended(nothingLexed, "before ![alt](https://example.com/a.png)").blocks[FIRST];
    const linked = lexAppended(nothingLexed, "[![alt](https://example.com/a.png)](https://example.com)").blocks[FIRST];
    const heading = lexAppended(nothingLexed, "# Title").blocks[FIRST];

    const image = standalone ? standaloneImageOf(standalone.node) : null;

    expect(image).not.toBeNull();
    expect(image && imageBlockSlot(image, "0", "root")).toStrictEqual({
      altText: "alt text",
      id: "image:0",
      kind: "image",
      occurrenceId: "img:0",
      placement: "root",
      title: "Title",
      url: "https://example.com/a.png",
    });
    expect(inline && standaloneImageOf(inline.node)).toBeNull();
    expect(linked && standaloneImageOf(linked.node)).toBeNull();
    expect(heading && standaloneImageOf(heading.node)).toBeNull();
  });

  it("handles images without title", () => {
    const block = lexAppended(nothingLexed, "![](https://example.com/b.png)").blocks[FIRST];
    const image = block ? standaloneImageOf(block.node) : null;

    expect(image && imageBlockSlot(image, "2", "blockquote")).toStrictEqual({
      altText: "",
      id: "image:2",
      kind: "image",
      occurrenceId: "img:2",
      placement: "blockquote",
      title: "",
      url: "https://example.com/b.png",
    });
  });
});

describe("renderSlot", () => {
  it("accepts React elements, transitional elements and valid fragments", () => {
    const view = fakeElement("View");
    const transitional = { $$typeof: REACT_TRANSITIONAL_ELEMENT, key: null, props: {}, type: "View" };
    const fragment = fakeElement(REACT_FRAGMENT, [view, null, false]);
    const emptyRenderers: MarkdownRenderers = {};
    const sampleCode = {
      code: "",
      id: "code:0:",
      isComplete: true,
      kind: "code",
      language: "",
      placement: "root",
    } as const;

    expect(renderSlot(emptyRenderers.code, sampleCode)).toBeNull();
    expect(renderSlot(() => view, "x")).toBe(view);
    expect(renderSlot(() => transitional, "x")).toBe(transitional);
    expect(renderSlot(() => fragment, "x")).toBe(fragment);
  });

  it("falls back to null on invalid children, falsy sentinels or thrown errors", () => {
    const badFragment = fakeElement(REACT_FRAGMENT, ["raw text"]);

    expect(renderSlot(() => badFragment, "x")).toBeNull();
    expect(renderSlot(() => null, "x")).toBeNull();
    expect(renderSlot(() => false, "x")).toBeNull();
    expect(renderSlot(() => "bare string", "x")).toBeNull();
    expect(
      renderSlot(() => {
        throw new Error("boom");
      }, "x"),
    ).toBeNull();
  });
});

const streamSteps = [
  "```ts\nconst a = 1;\n```\n\nFirst",
  "```ts\nconst a = 1;\n```\n\nFirst paragraph",
  "```ts\nconst a = 1;\n```\n\nFirst paragraph\n\nSecond",
  "```ts\nconst a = 1;\n```\n\nFirst paragraph\n\nSecond paragraph grows",
];

const renderCodeBlockIfChanged = (
  block: MarkdownBlock | undefined,
  memoised: WeakSet<MarkdownBlock>,
  renderCode: () => object,
): void => {
  if (block && !memoised.has(block)) {
    memoised.add(block);
    const slot = codeBlockSlot(block.node, {
      isComplete: block.openFence === null,
      placement: "root",
      slotKey: String(FIRST),
    });

    expect(renderSlot(renderCode, slot)).not.toBeNull();
  }
};

describe("streaming block reuse with custom renderers", () => {
  it("renders a finished custom code block once while the tail continues to grow", () => {
    const renderCode = vi.fn(() => fakeElement("CodeCard"));
    const memoisedBlocks = new WeakSet<MarkdownBlock>();
    let lexed = nothingLexed;

    for (const step of streamSteps) {
      lexed = lexAppended(lexed, step);
      renderCodeBlockIfChanged(lexed.blocks[FIRST], memoisedBlocks, renderCode);
    }

    expect(renderCode).toHaveBeenCalledTimes(ONCE);
    expect(lexed.blocks[SECOND]?.source.trim()).toBe("First paragraph");
  });
});
