import type { MarkdownBlock, MarkdownNode } from "./lex.ts";
import type { MarkdownCodeBlock, MarkdownHandlers, MarkdownImageOccurrence } from "./slots.ts";
import type { ResolvedStyle, spanStyles } from "./styles.ts";
import { Text, View } from "react-native";
import { boxOf, headingElement, taskItemStyle, textOf } from "./styles.ts";
import { codeBlockSlot, imageBlock, imageOccurrence, renderSlot, standaloneImageOf } from "./slots.ts";
import { parseTaskItem, taskIndicesOf } from "./lex.ts";
import { MarkdownImage } from "./image-view.tsx";
import { TaskItem } from "./task-item.tsx";
import { memo } from "react";

interface SharedContext {
  readonly breaks: Readonly<Record<string, string>>;
  readonly callbacks: { readonly current: MarkdownHandlers };
  readonly capabilities: string;
  readonly isGitHub: boolean;
  readonly selectable: boolean;
  readonly spans: ReturnType<typeof spanStyles>;
  readonly style: ResolvedStyle;
}

interface RenderContext extends SharedContext {
  readonly openFence: MarkdownNode | null;
  readonly path: string;
  readonly placement: MarkdownImageOccurrence["placement"];
  readonly taskIndices: ReadonlyMap<MarkdownNode, number> | null;
  readonly taskPrefix: number;
}

type RenderChildren = (nodes: readonly MarkdownNode[], childContext: RenderContext) => React.ReactNode;
const ZERO = 0;
const FIRST = 1;
const slotPlacement = (placement: MarkdownImageOccurrence["placement"]): MarkdownCodeBlock["placement"] | null =>
  placement === "root" || placement === "blockquote" ? placement : null;
const inlineText = (content: string, index: number, prefix: number): string =>
  index === ZERO && prefix > ZERO ? content.slice(prefix) : content;

const renderInline = (nodes: readonly MarkdownNode[], context: RenderContext): React.ReactNode =>
  nodes.map((node, index) => {
    const { children, token } = node;
    const key = String(index);
    if (token.type === "image") {
      return (
        <MarkdownImage
          context={context}
          image={imageOccurrence(
            node,
            `${context.path}.${key}`,
            slotPlacement(context.placement) === null ? context.placement : "inline",
          )}
          inline
          key={key}
        />
      );
    }
    const href = token.attrGet("href");
    const content =
      children.length === ZERO
        ? inlineText(token.content, index, context.taskPrefix)
        : renderInline(children, {
            ...context,
            placement: href === null ? context.placement : "link",
            taskPrefix: ZERO,
          });
    const spanStyle = context.spans[token.type];
    if (href !== null) {
      return (
        <Text
          key={key}
          onPress={(): void => context.callbacks.current.onLinkPress?.({ url: String(href) })}
          style={spanStyle}
        >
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
    return style[headingElement(Number(node.token.tag.slice(FIRST)))];
  }
  return node.token.hidden ? textOf(style.list) : style.paragraph;
};

const renderParagraph = (node: MarkdownNode, context: RenderContext): React.ReactNode => {
  const image = standaloneImageOf(node);
  if (image !== null) {
    const occurrence = imageOccurrence(image, context.path, context.placement);
    const slot = context.isGitHub ? slotPlacement(context.placement) : null;
    const custom =
      slot === null
        ? null
        : renderSlot(context.callbacks.current.renderers?.image, imageBlock(occurrence, context.path, slot));
    return custom === null ? (
      <MarkdownImage context={context} image={occurrence} inline={false} />
    ) : (
      <View style={{ marginBottom: context.style.image.marginBottom, marginTop: context.style.image.marginTop }}>
        {custom}
      </View>
    );
  }
  return (
    <Text selectable={context.selectable} style={paragraphStyle(node, context.style)}>
      {node.children.length === ZERO
        ? node.token.content
        : node.children.map(({ children }, index) =>
            renderInline(children, index === ZERO ? context : { ...context, taskPrefix: ZERO }),
          )}
    </Text>
  );
};

const renderList = (node: MarkdownNode, context: RenderContext, renderChildren: RenderChildren): React.ReactNode => {
  const { list } = context.style;
  const start = Number(node.token.attrGet("start") ?? FIRST);
  const itemContext: RenderContext = {
    ...context,
    placement: "list",
    style: {
      ...context.style,
      list: { ...list, marginBottom: 0 },
      paragraph: { ...context.style.paragraph, ...textOf(list) },
    },
    taskPrefix: ZERO,
  };
  return (
    <View style={{ marginBottom: list.marginBottom }}>
      {node.children.map((item, index) => {
        const childContext = { ...itemContext, path: `${context.path}.${String(index)}` };
        const task = context.isGitHub ? parseTaskItem(item) : null;
        if (task !== null) {
          return (
            <TaskItem
              context={context}
              index={context.taskIndices?.get(item) ?? ZERO}
              key={String(index)}
              renderContent={(checked): React.ReactNode =>
                renderChildren(item.children, {
                  ...childContext,
                  style: taskItemStyle(context.style, checked),
                  taskPrefix: task.prefixLength,
                })
              }
              task={task}
            />
          );
        }
        return (
          <View key={String(index)} style={{ flexDirection: "row" }}>
            <Text style={{ ...textOf(list), color: list.markerColor, marginRight: list.gapWidth }}>
              {node.token.type === "ordered_list_open" ? `${String(start + index)}.` : "•"}
            </Text>
            <View style={{ flexShrink: 1 }}>{renderChildren(item.children, childContext)}</View>
          </View>
        );
      })}
    </View>
  );
};

const renderBlockquote = (
  node: MarkdownNode,
  context: RenderContext,
  renderChildren: RenderChildren,
): React.ReactNode => {
  const { blockquote, paragraph } = context.style;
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
      {renderChildren(node.children, {
        ...context,
        placement: context.placement === "list" ? "list" : "blockquote",
        style: { ...context.style, paragraph: { ...paragraph, ...textOf(blockquote), marginBottom: 0 } },
      })}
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
                {cell.children.map(({ children }) =>
                  renderInline(children, {
                    ...context,
                    path: `${context.path}.${String(rowIndex)}.${String(cellIndex)}`,
                    placement: "table",
                    taskPrefix: ZERO,
                  }),
                )}
              </Text>
            ))}
          </View>
        ))}
    </View>
  );
};

const renderCode = (node: MarkdownNode, context: RenderContext): React.ReactNode => {
  const { codeBlock } = context.style;
  const slot = context.isGitHub ? slotPlacement(context.placement) : null;
  const custom =
    slot === null
      ? null
      : renderSlot(
          context.callbacks.current.renderers?.code,
          codeBlockSlot(node, { isComplete: node !== context.openFence, placement: slot, slotKey: context.path }),
        );
  return custom === null ? (
    <View style={boxOf(codeBlock)}>
      <Text selectable={context.selectable} style={textOf(codeBlock)}>
        {node.token.content.replace(/\n$/u, "")}
      </Text>
    </View>
  ) : (
    <View style={{ marginBottom: codeBlock.marginBottom, marginTop: codeBlock.marginTop }}>{custom}</View>
  );
};

const leafRenderers: Readonly<Record<string, (node: MarkdownNode, context: RenderContext) => React.ReactNode>> = {
  code_block: renderCode,
  fence: renderCode,
  hr: (_node, context) => {
    const { color, height, marginBottom, marginTop } = context.style.thematicBreak;
    return <View style={{ backgroundColor: color, height, marginBottom, marginTop }} />;
  },
  reference_definition: () => null,
  table_open: renderTable,
};

const renderBlock = (node: MarkdownNode, context: RenderContext): React.ReactNode => {
  // Recurses into renderBlock, so at module scope one of the two would be used before it is defined.
  // eslint-disable-next-line unicorn/consistent-function-scoping
  const renderChildren: RenderChildren = (nodes, childContext) =>
    nodes.map((child, index) => (
      <View key={String(index)}>
        {renderBlock(child, {
          ...childContext,
          path: `${childContext.path}.${String(index)}`,
          taskPrefix: index === ZERO ? childContext.taskPrefix : ZERO,
        })}
      </View>
    ));
  const { type } = node.token;
  if (type === "bullet_list_open" || type === "ordered_list_open") {
    return renderList(node, context, renderChildren);
  }
  return type === "blockquote_open"
    ? renderBlockquote(node, context, renderChildren)
    : (leafRenderers[type] ?? renderParagraph)(node, context);
};

interface BlockProps {
  readonly block: MarkdownBlock;
  readonly blockIndex: number;
  readonly context: SharedContext;
}
const BlockView = ({ block, blockIndex, context }: BlockProps): React.ReactNode =>
  renderBlock(block.node, {
    ...context,
    openFence: block.openFence,
    path: String(blockIndex),
    placement: "root",
    taskIndices: block.taskCount > ZERO ? taskIndicesOf(block.node, block.taskStart) : null,
    taskPrefix: ZERO,
  });
const Block = memo(BlockView);

export type { SharedContext };
export { Block };
