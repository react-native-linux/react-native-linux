import { describe, expect, it } from "vitest";
import { lexAppended, linksOf, nothingLexed, parseTaskItem, taskIndicesOf } from "./lex.ts";

const FIRST = 0;
const SECOND = 1;
const THIRD = 2;
const FOURTH = 3;
const GFM_SAMPLE = "~~struck~~ https://example.com\n\n| a | b |\n| - | - |\n| 1 | 2 |\n\n- [ ] task";

describe("flavor", () => {
  it("defaults to commonmark, turning tables, strikethrough, autolinks and tasks off", () => {
    const commonmark = lexAppended(nothingLexed, GFM_SAMPLE);

    expect(commonmark.flavor).toBe("commonmark");
    expect(linksOf(commonmark)).toStrictEqual([]);
    expect(commonmark.blocks.map(({ node }) => node.token.type)).not.toContain("table_open");
    expect(commonmark.blocks.every(({ taskCount }) => taskCount === FIRST)).toBe(true);
  });

  it("enables GFM tables, autolinks and task lists when flavor is github", () => {
    const commonmark = lexAppended(nothingLexed, GFM_SAMPLE);
    const github = lexAppended(commonmark, GFM_SAMPLE, "github");

    expect(github.flavor).toBe("github");
    expect(linksOf(github)).toStrictEqual([{ label: "https://example.com", title: "", url: "https://example.com" }]);
    expect(github.blocks.map(({ node }) => node.token.type)).toContain("table_open");
    expect(github.blocks.at(-SECOND)?.taskCount).toBe(SECOND);
  });
});

describe("task lists", () => {
  it("parses checked, uppercase-checked and unchecked task items and ignores plain items", () => {
    const lexed = lexAppended(
      nothingLexed,
      "- [ ] first\n- [x] **second**\n- [X] third\n- plain\n- [ ]\n- > quoted",
      "github",
    );
    const list = lexed.blocks[FIRST]?.node;
    const parsed = list?.children.map((item) => parseTaskItem(item));

    expect(parsed).toStrictEqual([
      { checked: false, prefixLength: 4, text: "first" },
      { checked: true, prefixLength: 4, text: "second" },
      { checked: true, prefixLength: 4, text: "third" },
      null,
      null,
      null,
    ]);
    expect(list && parseTaskItem(list)).toBeNull();
  });

  it("numbers flat and nested task items in document order", () => {
    const markdown = "- [ ] one\n  - [x] two\n- plain\n- [ ] three\n\nParagraph\n\n- [x] four";
    const lexed = lexAppended(nothingLexed, markdown, "github");
    const firstList = lexed.blocks[FIRST];
    const secondList = lexed.blocks[THIRD];
    const firstIndices = firstList ? [...taskIndicesOf(firstList.node, firstList.taskStart).values()] : [];
    const secondIndices = secondList ? [...taskIndicesOf(secondList.node, secondList.taskStart).values()] : [];

    expect(firstIndices).toStrictEqual([FIRST, SECOND, THIRD]);
    expect(secondIndices).toStrictEqual([FOURTH]);
  });

  it("keeps task indices stable while non-task text streams in above and below", () => {
    const initial = lexAppended(nothingLexed, "Intro\n\n- [ ] alpha\n- [x] beta\n\nTail", "github");
    const grownBelow = lexAppended(initial, "Intro\n\n- [ ] alpha\n- [x] beta\n\nTail grows\n\nMore text", "github");
    const grownAbove = lexAppended(
      grownBelow,
      "Intro\n\nInserted paragraph\n\n- [ ] alpha\n- [x] beta\n\nTail",
      "github",
    );

    expect(initial.blocks[SECOND]?.taskStart).toBe(FIRST);
    expect(grownBelow.blocks[SECOND]).toBe(initial.blocks[SECOND]);
    expect(grownBelow.blocks[SECOND]?.taskStart).toBe(FIRST);
    expect(grownAbove.blocks[THIRD]?.taskStart).toBe(FIRST);
  });
});
