import type { MarkdownBlock, MarkdownNode } from "./lex.ts";
import type { MarkdownBlockPlacement, MarkdownRenderers } from "./slots.ts";
import type { ResolvedStyle, spanStyles } from "./styles.ts";
import { Text, View } from "react-native";
import { boxOf, headingElement, textOf } from "./styles.ts";
import { codeBlockSlot, imageBlockSlot, renderSlot, standaloneImageOf } from "./slots.ts";
import { memo } from "react";

type LinkPressHandler = (event: { readonly url: string }) => void;

interface SharedContext {
  readonly breaks: Readonly<Record<string, string>>;
  readonly hasCodeRenderer: boolean;
  readonly hasImageRenderer: boolean;
  readonly onLinkPress: LinkPressHandler;
  readonly renderers: { readonly current: MarkdownRenderers | undefined };
  readonly selectable: boolean;
  readonly spans: ReturnType<typeof spanStyles>;
  readonly style: ResolvedStyle;
}

interface RenderContext extends SharedContext {
  readonly inList: boolean;
  readonly openFence: MarkdownNode | null;
  readonly path: string;
  readonly placement: MarkdownBlockPlacement | null;
}

type RenderChildren = (nodes: readonly MarkdownNode[], childContext: RenderContext) => React.ReactNode;

const NO_CHILDREN = 0;
const FIRST_ORDINAL = 1;
const HEADING_LEVEL_OFFSET = "h".length;

const renderInline = (nodes: readonly MarkdownNode[], context: RenderContext): React.ReactNode =>
  nodes.map(({ children, token }, index) => {
    const key = String(index);
    const content = children.length === NO_CHILDREN ? token.content : renderInline(children, context);
    const spanStyle = context.spans[token.type];
    const href = token.attrGet("href");

    if (href !== null) {
      return (
        <Text key={key} onPress={(): void => context.onLinkPress({ url: String(href) })} style={spanStyle}>
          {content}
        </Text>
      );
    }

    return (
      context.breaks[token.type] ??
      (spanStyle ? (
        <Text key={key} style={spanStyle}>
          {content}
        </Text>
      ) : (
        content
      ))
    );
  });

const paragraphStyle = (node: MarkdownNode, style: ResolvedStyle): object => {
  if (node.token.type === "heading_open") {
    return style[headingElement(Number(node.token.tag.slice(HEADING_LEVEL_OFFSET)))];
  }

  return node.token.hidden ? textOf(style.list) : style.paragraph;
};

const renderParagraph = (node: MarkdownNode, context: RenderContext): React.ReactNode => {
  const image = context.placement === null ? null : standaloneImageOf(node);

  if (image !== null && context.hasImageRenderer && context.placement !== null) {
    const custom = renderSlot(context.renderers.current?.image, imageBlockSlot(image, context.path, context.placement));

    if (custom !== null) {
      return <View style={{ marginBottom: context.style.paragraph.marginBottom }}>{custom}</View>;
    }
  }

  return (
    <Text selectable={context.selectable} style={paragraphStyle(node, context.style)}>
      {node.children.length === NO_CHILDREN
        ? node.token.content
        : node.children.map(({ children }) => renderInline(children, context))}
    </Text>
  );
};

const renderList = (node: MarkdownNode, context: RenderContext, renderChildren: RenderChildren): React.ReactNode => {
  const { list } = context.style;
  const start = Number(node.token.attrGet("start") ?? FIRST_ORDINAL);
  const paragraph = { ...context.style.paragraph, ...textOf(list) };
  const itemContext: RenderContext = {
    ...context,
    inList: true,
    placement: null,
    style: { ...context.style, list: { ...list, marginBottom: 0 }, paragraph },
  };

  return (
    <View style={{ marginBottom: list.marginBottom }}>
      {node.children.map((item, index) => (
        <View key={String(index)} style={{ flexDirection: "row" }}>
          <Text style={{ ...textOf(list), color: list.markerColor, marginRight: list.gapWidth }}>
            {node.token.type === "ordered_list_open" ? `${String(start + index)}.` : "•"}
          </Text>
          <View style={{ flexShrink: 1 }}>
            {renderChildren(item.children, { ...itemContext, path: `${context.path}.${String(index)}` })}
          </View>
        </View>
      ))}
    </View>
  );
};

const renderBlockquote = (
  node: MarkdownNode,
  context: RenderContext,
  renderChildren: RenderChildren,
): React.ReactNode => {
  const { blockquote, paragraph } = context.style;
  const quoteContext: RenderContext = {
    ...context,
    placement: context.inList ? null : "blockquote",
    style: { ...context.style, paragraph: { ...paragraph, ...textOf(blockquote), marginBottom: 0 } },
  };

  return (
    <View
      style={{
        backgroundColor: blockquote.backgroundColor,
        borderLeftColor: blockquote.borderColor,
        borderLeftWidth: blockquote.borderWidth,
        marginBottom: blockquote.marginBottom,
        paddingLeft: blockquote.gapWidth,
      }}
    >
      {renderChildren(node.children, quoteContext)}
    </View>
  );
};

const renderTable = (node: MarkdownNode, context: RenderContext): React.ReactNode => {
  const { table } = context.style;
  const cellStyle = { ...textOf(table), ...boxOf({ ...table, marginBottom: 0 }), flex: 1, padding: 8 };

  return (
    <View style={{ marginBottom: table.marginBottom }}>
      {node.children
        .flatMap((section) => section.children)
        .map((row, rowIndex) => (
          <View key={String(rowIndex)} style={{ flexDirection: "row" }}>
            {row.children.map((cell, cellIndex) => (
              <Text
                key={String(cellIndex)}
                selectable={context.selectable}
                style={cell.token.type === "th_open" ? { ...cellStyle, fontWeight: "bold" } : cellStyle}
              >
                {cell.children.map(({ children }) => renderInline(children, context))}
              </Text>
            ))}
          </View>
        ))}
    </View>
  );
};

const renderCode = (node: MarkdownNode, context: RenderContext): React.ReactNode => {
  const { codeBlock } = context.style;

  if (context.placement !== null && context.hasCodeRenderer) {
    const slot = codeBlockSlot(node, {
      isComplete: node !== context.openFence,
      placement: context.placement,
      slotKey: context.path,
    });
    const custom = renderSlot(context.renderers.current?.code, slot);

    if (custom !== null) {
      return <View style={{ marginBottom: codeBlock.marginBottom, marginTop: codeBlock.marginTop }}>{custom}</View>;
    }
  }

  return (
    <View style={boxOf(codeBlock)}>
      <Text selectable={context.selectable} style={textOf(codeBlock)}>
        {node.token.content.replace(/\n$/u, "")}
      </Text>
    </View>
  );
};

const renderBlock = (node: MarkdownNode, context: RenderContext): React.ReactNode => {
  // Recurses into renderBlock, so at module scope one of the two would be used before it is defined.
  // eslint-disable-next-line unicorn/consistent-function-scoping
  const renderChildren: RenderChildren = (nodes, childContext) =>
    nodes.map((child, index) => (
      <View key={String(index)}>
        {renderBlock(child, { ...childContext, path: `${childContext.path}.${String(index)}` })}
      </View>
    ));

  switch (node.token.type) {
    case "bullet_list_open":
    case "ordered_list_open": {
      return renderList(node, context, renderChildren);
    }
    case "blockquote_open": {
      return renderBlockquote(node, context, renderChildren);
    }
    case "table_open": {
      return renderTable(node, context);
    }
    case "fence":
    case "code_block": {
      return renderCode(node, context);
    }
    case "hr": {
      const { color, height, marginBottom, marginTop } = context.style.thematicBreak;

      return <View style={{ backgroundColor: color, height, marginBottom, marginTop }} />;
    }
    case "reference_definition": {
      return null;
    }
    default: {
      return renderParagraph(node, context);
    }
  }
};

const BlockView = ({
  block,
  blockIndex,
  context,
}: {
  readonly block: MarkdownBlock;
  readonly blockIndex: number;
  readonly context: SharedContext;
}): React.ReactNode =>
  renderBlock(block.node, {
    ...context,
    inList: false,
    openFence: block.openFence,
    path: String(blockIndex),
    placement: "root",
  });

/** Memoised top-level block; unchanged blocks keep their object identity while the tail streams in. */
const Block = memo(BlockView);

export type { LinkPressHandler, SharedContext };
export { Block };
