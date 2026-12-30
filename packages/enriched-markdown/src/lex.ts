import MarkdownIt from "markdown-it";

type MarkdownFlavor = "commonmark" | "github";
type Token = ReturnType<InstanceType<typeof MarkdownIt>["parse"]>[number];
type MappedToken = Token & { readonly map: readonly [number, number] };
interface MarkdownNode {
  readonly children: readonly MarkdownNode[];
  readonly token: Token;
}
interface TaskItemInfo {
  readonly checked: boolean;
  readonly prefixLength: number;
  readonly text: string;
}
interface MarkdownBlock {
  readonly labels: readonly string[];
  readonly node: MarkdownNode;
  readonly openFence: MarkdownNode | null;
  readonly source: string;
  readonly taskCount: number;
  readonly taskStart: number;
}
type References = Readonly<Record<string, { readonly href: string; readonly title: string }>>;
interface LexedMarkdown {
  readonly blocks: readonly MarkdownBlock[];
  readonly flavor: MarkdownFlavor;
  readonly references: References;
}
interface MarkdownLinkOccurrence {
  readonly label: string;
  readonly title: string;
  readonly url: string;
}

const OPENING = 1;
const CLOSING = -1;
const FIRST = 0;
const END_LINE = 1;
const FENCE_DELIMITERS = 2;
const LAST = -1;
const STILL_OPEN = -2;
const NEXT = 1;
const LINE_BREAK = "\n";
const TASK_MARKER = /^\[(?<state>[ xX])\] /u;
const CONTAINERS = new Set(["blockquote_open", "bullet_list_open", "list_item_open", "ordered_list_open"]);
// Kept, so a reference definition is a block of its own with the lines it was defined on.
const parsers: Readonly<Record<MarkdownFlavor, InstanceType<typeof MarkdownIt>>> = {
  commonmark: new MarkdownIt("commonmark").disable("strip_references"),
  github: new MarkdownIt("default", { linkify: true }).disable("strip_references"),
};

const nestFrom = (tokens: Iterator<Token>): MarkdownNode[] => {
  const nodes: MarkdownNode[] = [];
  for (let next = tokens.next(); next.done !== true && next.value.nesting !== CLOSING; next = tokens.next()) {
    const token = next.value;
    const children = token.nesting === OPENING ? nestFrom(tokens) : nestFrom((token.children ?? [])[Symbol.iterator]());
    nodes.push({ children, token });
  }
  return nodes;
};

const isMapped = (node: MarkdownNode): node is MarkdownNode & { readonly token: MappedToken } =>
  node.token.map !== null;

const labelsOf = (nodes: readonly MarkdownNode[]): string[] =>
  nodes.flatMap(({ children, token }) => {
    if (token.type === "reference_definition") {
      return [String(token.meta?.["label"])];
    }
    return token.type === "inline" ? [] : labelsOf(children);
  });

// Markdown-it's `fence` rule maps `[startLine, nextLine + (haveEndMarker ? 1 : 0)]` and fills `content` from
// `startLine + 1` to `nextLine`, so a closed fence always spans `contentLines + 2` lines.
const isFenceClosed = (token: Token): boolean => {
  const lines =
    token.content.length === FIRST
      ? FIRST
      : token.content.split(LINE_BREAK).length - (token.content.endsWith(LINE_BREAK) ? NEXT : FIRST);
  return (
    token.type !== "fence" || token.map === null || token.map[END_LINE] - token.map[FIRST] === lines + FENCE_DELIMITERS
  );
};

const openFenceOf = (node: MarkdownNode): MarkdownNode | null => {
  let current: MarkdownNode | null = node;
  while (current !== null && CONTAINERS.has(current.token.type)) {
    current = current.children.at(LAST) ?? null;
  }
  return current !== null && current.token.type === "fence" && !isFenceClosed(current.token) ? current : null;
};

const labelBreaks: Readonly<Record<string, string>> = { hardbreak: " ", softbreak: " " };

const plainText = (nodes: readonly MarkdownNode[]): string =>
  nodes
    .map(
      ({ children, token }) =>
        labelBreaks[token.type] ?? (children.length === FIRST ? token.content : plainText(children)),
    )
    .join("");

const parseTaskItem = (item: MarkdownNode): TaskItemInfo | null => {
  const paragraph = item.token.type === "list_item_open" ? item.children[FIRST] : null;
  const inline = paragraph?.token.type === "paragraph_open" ? paragraph.children[FIRST] : null;
  const lead = inline?.children[FIRST];
  const match = lead?.token.type === "text" ? TASK_MARKER.exec(lead.token.content) : null;
  if (match === null || !inline) {
    return null;
  }
  const prefixLength = match[FIRST].length;
  return {
    checked: match.groups?.["state"] !== " ",
    prefixLength,
    text: plainText(inline.children).slice(prefixLength).trim(),
  };
};

const taskIndicesOf = (node: MarkdownNode, startIndex: number): ReadonlyMap<MarkdownNode, number> => {
  const indices = new Map<MarkdownNode, number>();
  let next = startIndex;
  const visit = (current: MarkdownNode): void => {
    if (parseTaskItem(current) !== null) {
      indices.set(current, next);
      next += NEXT;
    }
    for (const child of current.children) {
      visit(child);
    }
  };
  visit(node);
  return indices;
};

const lex = (source: string, references: References, flavor: MarkdownFlavor): LexedMarkdown => {
  const lines = source.split(LINE_BREAK);
  const env = { references: { ...references } };
  const nodes = nestFrom(parsers[flavor].parse(source, env)[Symbol.iterator]()).filter((node) => isMapped(node));
  const starts = nodes.map(({ token }) => token.map[FIRST]);
  starts[FIRST] = FIRST;
  return {
    blocks: nodes.map((node, index) => ({
      labels: labelsOf([node]),
      node,
      openFence: index === nodes.length - NEXT ? openFenceOf(node) : null,
      source: lines.slice(starts[index], starts[index + NEXT]).join(LINE_BREAK),
      taskCount: flavor === "github" ? taskIndicesOf(node, FIRST).size : FIRST,
      taskStart: FIRST,
    })),
    flavor,
    references: env.references,
  };
};

const linksIn = (nodes: readonly MarkdownNode[]): MarkdownLinkOccurrence[] =>
  nodes.flatMap(({ children, token }) =>
    token.type === "link_open"
      ? [
          {
            label: plainText(children),
            title: String(token.attrGet("title") ?? ""),
            url: String(token.attrGet("href")),
          },
        ]
      : linksIn(children),
  );

const linksByBlock = new WeakMap<MarkdownNode, readonly MarkdownLinkOccurrence[]>();

const linksOfBlock = ({ node }: MarkdownBlock): readonly MarkdownLinkOccurrence[] => {
  const links = linksByBlock.get(node) ?? linksIn([node]);
  linksByBlock.set(node, links);
  return links;
};

const linksOf = ({ blocks }: LexedMarkdown): MarkdownLinkOccurrence[] => blocks.flatMap((block) => linksOfBlock(block));

const reused = (before: MarkdownBlock | null, block: MarkdownBlock): MarkdownBlock =>
  before !== null &&
  before.source === block.source &&
  before.taskStart === block.taskStart &&
  (before.openFence === null) === (block.openFence === null) &&
  JSON.stringify(linksOfBlock(before)) === JSON.stringify(linksOfBlock(block))
    ? before
    : block;

const lexTail = (
  previous: LexedMarkdown,
  source: string,
  flavor: MarkdownFlavor,
): {
  readonly blocks: readonly MarkdownBlock[];
  readonly kept: readonly MarkdownBlock[];
  readonly references: References;
} => {
  const kept = previous.flavor === flavor ? previous.blocks.slice(FIRST, STILL_OPEN) : [];
  const keptSource = kept.map((block) => block.source + LINE_BREAK).join("");
  const labels = new Set(kept.flatMap((block) => block.labels));
  const keptRefs = Object.fromEntries(Object.entries(previous.references).filter(([label]) => labels.has(label)));
  const tail =
    previous.flavor === flavor && source.startsWith(keptSource)
      ? lex(source.slice(keptSource.length), keptRefs, flavor)
      : null;
  if (tail !== null && JSON.stringify(tail.references) === JSON.stringify(previous.references)) {
    return { blocks: tail.blocks, kept, references: tail.references };
  }
  return { ...lex(source, {}, flavor), kept: [] };
};

const lexAppended = (
  previous: LexedMarkdown,
  streamed: string,
  flavor: MarkdownFlavor = "commonmark",
): LexedMarkdown => {
  const source = streamed.replaceAll(/\r\n?/gu, LINE_BREAK);
  const { blocks, kept, references } = lexTail(previous, source, flavor);
  const prior = previous.flavor === flavor ? previous.blocks : [];
  const keptLast = kept.at(LAST);
  let taskStart = keptLast ? keptLast.taskStart + keptLast.taskCount : FIRST;
  const numbered = blocks.map((block, index) => {
    const stamped = { ...block, taskStart };
    taskStart += block.taskCount;
    return reused(prior[kept.length + index] ?? null, stamped);
  });
  return { blocks: [...kept, ...numbered], flavor, references };
};

const nothingLexed: LexedMarkdown = { blocks: [], flavor: "commonmark", references: {} };

export type { MarkdownBlock, MarkdownFlavor, MarkdownLinkOccurrence, MarkdownNode };
export { lexAppended, linksOf, nothingLexed, parseTaskItem, plainText, taskIndicesOf };
