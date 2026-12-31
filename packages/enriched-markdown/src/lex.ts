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
const TASK_MARKER = /^\[(?<state>[ xX])\](?:[ \t]|(?=\n|$))/u;
const CONTAINERS = new Set(["blockquote_open", "bullet_list_open", "list_item_open", "ordered_list_open"]);

// Keep reference definitions as blocks, preserve URLs as written, and admit `file:` as the library does (T3 Code).
const createParser = (flavor: MarkdownFlavor): InstanceType<typeof MarkdownIt> => {
  const parser = (
    flavor === "github" ? new MarkdownIt("default", { linkify: true }) : new MarkdownIt("commonmark")
  ).disable("strip_references");
  const defaultValidate = parser.validateLink.bind(parser);
  parser.normalizeLink = (url: string): string => url;
  parser.validateLink = (url: string): boolean => /^file:/iu.test(url.trim()) || defaultValidate(url);
  return parser;
};

const parsers: Readonly<Record<MarkdownFlavor, InstanceType<typeof MarkdownIt>>> = {
  commonmark: createParser("commonmark"),
  github: createParser("github"),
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
const isFenceClosed = (token: MappedToken): boolean => {
  const lines = token.content.length === FIRST ? FIRST : token.content.replace(/\n$/u, "").split(LINE_BREAK).length;
  return token.map[END_LINE] - token.map[FIRST] === lines + FENCE_DELIMITERS;
};

const openFenceOf = (node: MarkdownNode): MarkdownNode | null => {
  let current: MarkdownNode | null = node;
  while (current !== null && CONTAINERS.has(current.token.type)) {
    current = current.children.at(LAST) ?? null;
  }
  return current !== null && current.token.type === "fence" && isMapped(current) && !isFenceClosed(current.token)
    ? current
    : null;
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
  const isOnBulletLine =
    paragraph?.token.type === "paragraph_open" && paragraph.token.map?.[FIRST] === item.token.map?.[FIRST];
  const inline = isOnBulletLine ? paragraph.children[FIRST] : null;
  const match = inline && inline.children[FIRST]?.token.type === "text" ? TASK_MARKER.exec(inline.token.content) : null;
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

// A later reference definition can turn literal text into a link or an image, or change where one points.
const attributesIn = (nodes: readonly MarkdownNode[]): unknown[] =>
  nodes.flatMap(({ children, token }) => [token.attrs, ...attributesIn(children)]);

// A finished block draws the same with or without the blank lines after it; an open fence draws them.
const drawn = ({ openFence, source }: MarkdownBlock): string => (openFence === null ? source.trimEnd() : source);

const reused = (before: MarkdownBlock | null, block: MarkdownBlock): MarkdownBlock => {
  const same =
    before !== null &&
    drawn(before) === drawn(block) &&
    before.taskStart === block.taskStart &&
    (before.openFence === null) === (block.openFence === null) &&
    JSON.stringify(attributesIn([before.node])) === JSON.stringify(attributesIn([block.node]));
  if (!same) {
    return block;
  }
  return before.source === block.source ? before : { ...before, source: block.source };
};

const lexTail = (
  previous: LexedMarkdown,
  source: string,
  flavor: MarkdownFlavor,
): {
  readonly blocks: readonly MarkdownBlock[];
  readonly kept: readonly MarkdownBlock[];
  readonly references: References;
} => {
  const kept = previous.blocks.slice(FIRST, STILL_OPEN);
  const keptSource = kept.map((block) => block.source + LINE_BREAK).join("");
  const labels = new Set(kept.flatMap((block) => block.labels));
  const keptRefs = Object.fromEntries(Object.entries(previous.references).filter(([label]) => labels.has(label)));
  const tail = source.startsWith(keptSource) ? lex(source.slice(keptSource.length), keptRefs, flavor) : null;
  if (tail !== null && JSON.stringify(tail.references) === JSON.stringify(previous.references)) {
    return { blocks: tail.blocks, kept, references: tail.references };
  }
  return { ...lex(source, {}, flavor), kept: [] };
};

const nothingLexed: LexedMarkdown = { blocks: [], flavor: "commonmark", references: {} };

const lexAppended = (
  previous: LexedMarkdown,
  streamed: string,
  flavor: MarkdownFlavor = "commonmark",
): LexedMarkdown => {
  const source = streamed.replaceAll(/\r\n?/gu, LINE_BREAK);
  const prior = previous.flavor === flavor ? previous : nothingLexed;
  const { blocks, kept, references } = lexTail(prior, source, flavor);
  const keptLast = kept.at(LAST);
  let taskStart = keptLast ? keptLast.taskStart + keptLast.taskCount : FIRST;
  const numbered = blocks.map((block, index) => {
    const stamped = { ...block, taskStart };
    taskStart += block.taskCount;
    return reused(prior.blocks[kept.length + index] ?? null, stamped);
  });
  return { blocks: [...kept, ...numbered], flavor, references };
};

export type { MarkdownBlock, MarkdownFlavor, MarkdownLinkOccurrence, MarkdownNode };
export { lexAppended, linksOf, nothingLexed, parseTaskItem, plainText, taskIndicesOf };
