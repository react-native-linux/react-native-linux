import { describe, expect, it } from "vitest";
import { lexAppended, linksOf, nothingLexed, parseTaskItem, taskIndicesOf } from "./lex.ts";
import type { MarkdownNode } from "./lex.ts";

const FIRST = 0;
const SECOND = 1;
const THIRD = 2;
const FOURTH = 3;
const GFM_SAMPLE = "~~struck~~ https://example.com\n\n| a | b |\n| - | - |\n| 1 | 2 |\n\n- [ ] task";

const tokenTypesIn = (nodes: readonly MarkdownNode[]): string[] =>
  nodes.flatMap(({ children, token }) => [token.type, ...tokenTypesIn(children)]);

describe("flavor", () => {
  it("defaults to commonmark, turning tables, strikethrough, autolinks and tasks off", () => {
    const commonmark = lexAppended(nothingLexed, GFM_SAMPLE);
    const types = tokenTypesIn(commonmark.blocks.map(({ node }) => node));

    expect(commonmark.flavor).toBe("commonmark");
    expect(linksOf(commonmark)).toStrictEqual([]);
    expect(types).not.toContain("table_open");
    expect(types).not.toContain("s_open");
    expect(commonmark.blocks.every(({ taskCount }) => taskCount === FIRST)).toBe(true);
  });

  it("enables GFM tables, strikethrough, autolinks and task lists when flavor is github", () => {
    const commonmark = lexAppended(nothingLexed, GFM_SAMPLE);
    const github = lexAppended(commonmark, GFM_SAMPLE, "github");
    const types = tokenTypesIn(github.blocks.map(({ node }) => node));

    expect(github.flavor).toBe("github");
    expect(linksOf(github)).toStrictEqual([{ label: "https://example.com", title: "", url: "https://example.com" }]);
    expect(types).toContain("table_open");
    expect(types).toContain("s_open");
    expect(github.blocks.at(-SECOND)?.taskCount).toBe(SECOND);
  });
});

describe("task item parsing", () => {
  it("parses checked, uppercase-checked, empty and tab-separated task items and ignores plain or escaped items", () => {
    const lexed = lexAppended(
      nothingLexed,
      "- [ ] first\n- [x] **second**\n- [X]\tthird\n- [ ]\n- plain\n- \\[ ] escaped\n- > quoted",
      "github",
    );
    const list = lexed.blocks[FIRST]?.node;
    expect(list?.children.map((item) => parseTaskItem(item))).toStrictEqual([
      { checked: false, prefixLength: 4, text: "first" },
      { checked: true, prefixLength: 4, text: "second" },
      { checked: true, prefixLength: 4, text: "third" },
      { checked: false, prefixLength: 3, text: "" },
      null,
      null,
      null,
    ]);
    expect(list && parseTaskItem(list)).toBeNull();
  });
});

describe("task marker line", () => {
  it("does not read a marker on the line after its bullet as a task, as md4c does not", () => {
    const [list] = lexAppended(nothingLexed, "-\n  [ ] late\n- [ ] next", "github").blocks;

    expect(list?.node.children.map((item) => parseTaskItem(item))).toStrictEqual([
      null,
      { checked: false, prefixLength: 4, text: "next" },
    ]);
  });
});

describe("task list numbering", () => {
  it("numbers flat and nested task items in document order", () => {
    const lexed = lexAppended(
      nothingLexed,
      "- [ ] one\n  - [x] two\n- plain\n- [ ] three\n\nParagraph\n\n- [x] four",
      "github",
    );
    const [firstList, , secondList] = lexed.blocks;
    expect(firstList ? [...taskIndicesOf(firstList.node, firstList.taskStart).values()] : []).toStrictEqual([
      FIRST,
      SECOND,
      THIRD,
    ]);
    expect(secondList ? [...taskIndicesOf(secondList.node, secondList.taskStart).values()] : []).toStrictEqual([
      FOURTH,
    ]);
  });

  it("keeps task indices stable across kept blocks and while non-task text streams above and below", () => {
    const initial = lexAppended(nothingLexed, "- [ ] zero\n\nIntro\n\n- [ ] alpha\n- [x] beta\n\nTail", "github");
    const grownBelow = lexAppended(
      initial,
      "- [ ] zero\n\nIntro\n\n- [ ] alpha\n- [x] beta\n\nTail grows\n\nMore text",
      "github",
    );
    const grownAbove = lexAppended(
      grownBelow,
      "- [ ] zero\n\nIntro\n\nInserted paragraph\n\n- [ ] alpha\n- [x] beta\n\nTail",
      "github",
    );
    expect(initial.blocks[THIRD]?.taskStart).toBe(SECOND);
    expect(grownBelow.blocks[FIRST]).toBe(initial.blocks[FIRST]);
    expect(grownBelow.blocks[THIRD]).toBe(initial.blocks[THIRD]);
    expect(grownBelow.blocks[THIRD]?.taskStart).toBe(SECOND);
    expect(grownAbove.blocks[FOURTH]?.taskStart).toBe(SECOND);
  });
});
