import type { MarkdownBlock, MarkdownNode } from "./lex.ts";
import type { MarkdownImageOccurrence, MarkdownImageResolver, MarkdownRenderers } from "./slots.ts";
import type { ResolvedStyle, spanStyles } from "./styles.ts";
import { Text, View } from "react-native";
import { boxOf, headingElement, textOf } from "./styles.ts";
import { codeBlockSlot, imageOccurrence, renderSlot, standaloneImageOf } from "./slots.ts";
import { parseTaskItem, taskIndicesOf } from "./lex.ts";
import type { EnrichedMarkdownTextProps } from "./index.tsx";
import { MarkdownImage } from "./image-view.tsx";
import { TaskItem } from "./task-item.tsx";
import { memo } from "react";

interface SharedContext {
  readonly breaks: Readonly<Record<string, string>>;
  readonly enableTaskListItemToggle: boolean;
  readonly hasImagePress: boolean;
  readonly pressHandlers: { readonly current: EnrichedMarkdownTextProps };
  readonly renderCode: MarkdownRenderers["code"] | null;
  readonly renderImage: MarkdownRenderers["image"] | null;
  readonly resolveImageSource: MarkdownImageResolver | null;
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
const slotPlacement = (placement: MarkdownImageOccurrence["placement"]): "blockquote" | "root" | null =>
  placement === "root" || placement === "blockquote" ? placement : null;

const wrapSpan = (node: MarkdownNode, context: RenderContext, content: React.ReactNode): React.ReactNode => {
  const href = node.token.attrGet("href");
  const style = context.spans[node.token.type];
  if (href === null && !style) {
    return context.breaks[node.token.type] ?? content;
  }
  const { onPress }: React.ComponentProps<typeof Text> =
    href === null ? {} : { onPress: (): void => context.pressHandlers.current.onLinkPress?.({ url: String(href) }) };
  return (
    <Text key={context.path} onPress={onPress} style={style}>
      {content}
    </Text>
  );
};

const renderInline = (nodes: readonly MarkdownNode[], context: RenderContext): React.ReactNode =>
  nodes.map((node, index) => {
    const path = `${context.path}.${String(index)}`;
    if (node.token.type === "image") {
      const placement = slotPlacement(context.placement) === null ? context.placement : "inline";
      return <MarkdownImage context={context} image={imageOccurrence(node, path, placement)} inline key={path} />;
    }
    const href = node.token.attrGet("href");
    const next = {
      ...context,
      path,
      placement: href === null ? context.placement : ("link" as const),
      taskPrefix: ZERO,
    };
    const content =
      node.children.length === ZERO
        ? node.token.content.slice(index === ZERO ? context.taskPrefix : ZERO)
        : renderInline(node.children, next);
    return wrapSpan(node, next, content);
  });

const paragraphStyle = (node: MarkdownNode, style: ResolvedStyle): object => {
  if (node.token.type === "heading_open") {
    return style[headingElement(Number(node.token.tag.slice(FIRST)))];
  }
  return node.token.hidden ? textOf(style.list) : style.paragraph;
};

const renderParagraph = (node: MarkdownNode, context: RenderContext, extra?: object): React.ReactNode => {
  const image = standaloneImageOf(node);
  if (image !== null) {
    const occurrence = imageOccurrence(image, context.path, context.placement);
    const slot = slotPlacement(context.placement);
    const block = { ...occurrence, id: `image:${context.path}`, kind: "image" as const, occurrenceId: occurrence.id };
    const custom = slot === null ? null : renderSlot(context.renderImage, { ...block, placement: slot });
    const { marginBottom, marginTop } = context.style.image;
    return custom === null ? (
      <MarkdownImage context={context} image={occurrence} inline={false} />
    ) : (
      <View style={{ marginBottom, marginTop }}>{custom}</View>
    );
  }
  const base = paragraphStyle(node, context.style);
  return (
    <Text selectable={context.selectable} style={extra ? { ...base, ...extra } : base}>
      {node.children.length === ZERO
        ? node.token.content
        : node.children.map(({ children }, index) =>
            renderInline(children, index === ZERO ? context : { ...context, taskPrefix: ZERO }),
          )}
    </Text>
  );
};

const renderTask = (item: MarkdownNode, context: RenderContext, renderChildren: RenderChildren): React.ReactNode => {
  const task = context.taskIndices === null ? null : parseTaskItem(item);
  if (task === null) {
    return null;
  }
  const [own, ...rest] = item.children;
  const { list, taskList } = context.style;
  const renderContent = (checked: boolean): React.ReactNode => {
    const color = checked ? taskList.checkedTextColor : list.color;
    const decoration =
      checked && taskList.checkedStrikethrough === true ? ("line-through" as const) : ("none" as const);
    return (
      <>
        {own &&
          renderParagraph(
            own,
            { ...context, path: `${context.path}.0`, taskPrefix: task.prefixLength },
            { color, textDecorationLine: decoration },
          )}
        {rest.length > ZERO && renderChildren(rest, { ...context, path: `${context.path}.sub` })}
      </>
    );
  };
  return (
    <TaskItem
      context={context}
      index={context.taskIndices?.get(item) ?? ZERO}
      key={context.path}
      renderContent={renderContent}
      task={task}
    />
  );
};

const renderList = (node: MarkdownNode, context: RenderContext, renderChildren: RenderChildren): React.ReactNode => {
  const { list } = context.style;
  const start = Number(node.token.attrGet("start") ?? FIRST);
  const paragraph = { ...context.style.paragraph, ...textOf(list) };
  const base: RenderContext = {
    ...context,
    placement: "list",
    style: { ...context.style, list: { ...list, marginBottom: 0 }, paragraph },
    taskPrefix: ZERO,
  };
  return (
    <View style={{ marginBottom: list.marginBottom }}>
      {node.children.map((item, index) => {
        const child = { ...base, path: `${context.path}.${String(index)}` };
        return (
          renderTask(item, child, renderChildren) ?? (
            <View key={String(index)} style={{ flexDirection: "row" }}>
              <Text style={{ ...textOf(list), color: list.markerColor, marginRight: list.gapWidth }}>
                {node.token.type === "ordered_list_open" ? `${String(start + index)}.` : "•"}
              </Text>
              <View style={{ flexShrink: 1 }}>{renderChildren(item.children, child)}</View>
            </View>
          )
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
  const quote = context.style.blockquote;
  const paragraph = { ...context.style.paragraph, ...textOf(quote), marginBottom: 0 };
  const box = {
    backgroundColor: quote.backgroundColor,
    borderLeftColor: quote.borderColor,
    borderLeftWidth: quote.borderWidth,
    marginBottom: quote.marginBottom,
    paddingLeft: quote.gapWidth,
  };
  const placement = context.placement === "list" ? "list" : "blockquote";
  return (
    <View style={box}>
      {renderChildren(node.children, { ...context, placement, style: { ...context.style, paragraph } })}
    </View>
  );
};

const renderTable = (node: MarkdownNode, context: RenderContext): React.ReactNode => {
  const { table } = context.style;
  const cellStyle = { ...textOf(table), ...boxOf({ ...table, marginBottom: 0 }), flex: 1, padding: 8 };
  const rows = node.children.flatMap((section) => section.children);
  return (
    <View style={{ marginBottom: table.marginBottom }}>
      {rows.map((row, rowIndex) => (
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
  const slot = slotPlacement(context.placement);
  const isComplete = node !== context.openFence;
  const custom =
    slot === null
      ? null
      : renderSlot(context.renderCode, codeBlockSlot(node, { isComplete, placement: slot, slotKey: context.path }));
  if (custom !== null) {
    return <View style={{ marginBottom: codeBlock.marginBottom, marginTop: codeBlock.marginTop }}>{custom}</View>;
  }
  return (
    <View style={boxOf(codeBlock)}>
      <Text selectable={context.selectable} style={textOf(codeBlock)}>
        {node.token.content.replace(/\n$/u, "")}
      </Text>
    </View>
  );
};

const leafRenderers: Readonly<Record<string, (node: MarkdownNode, context: RenderContext) => React.ReactNode>> = {
  code_block: renderCode,
  fence: renderCode,
  hr: (_node, { style: { thematicBreak: rule } }) => (
    <View style={{ ...boxOf(rule), backgroundColor: rule.color, height: rule.height }} />
  ),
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
const Block = memo(
  BlockView,
  (previous, next) => previous.block.node === next.block.node && previous.context === next.context,
);

export type { SharedContext };
export { Block };
