import type { MarkdownFlavor, MarkdownLinkOccurrence } from "./lex.ts";
import type { MarkdownStyle, ResolvedStyle } from "./styles.ts";
import { lexAppended, linksOf, nothingLexed } from "./lex.ts";
import { noMarkdownStyle, resolveStyle, restyle, spanStyles } from "./styles.ts";
import { useLayoutEffect, useMemo, useRef, useState } from "react";
import { Block } from "./blocks.tsx";
import type { MarkdownHandlers } from "./slots.ts";
import type { SharedContext } from "./blocks.tsx";
import { View } from "react-native";

interface EnrichedMarkdownTextProps extends MarkdownHandlers {
  readonly containerStyle?: React.ComponentProps<typeof View>["style"];
  readonly flavor?: MarkdownFlavor;
  readonly markdown: string;
  readonly markdownStyle?: MarkdownStyle;
  readonly md4cFlags?: { readonly hardSoftBreaks?: boolean };
  readonly onLinksChange?: (links: readonly MarkdownLinkOccurrence[]) => void;
  readonly selectable?: boolean;
}

const useLatest = <Value,>(value: Value): { readonly current: Value } => {
  const latest = useRef(value);
  useLayoutEffect(() => {
    latest.current = value;
  });
  return latest;
};

const useRenderContext = (
  props: EnrichedMarkdownTextProps,
  callbacks: { readonly current: EnrichedMarkdownTextProps },
  isGitHub: boolean,
): SharedContext => {
  const [style, setStyle] = useState<ResolvedStyle>(() => resolveStyle(props.markdownStyle ?? noMarkdownStyle));
  const resolved = restyle(style, props.markdownStyle ?? noMarkdownStyle);
  if (resolved !== style) {
    setStyle(resolved);
  }
  const hardSoftBreaks = props.md4cFlags?.hardSoftBreaks === true;
  const selectable = props.selectable === true;
  const capabilities = [
    props.enableTaskListItemToggle !== false,
    typeof props.onImagePress === "function",
    isGitHub && typeof props.renderers?.code === "function",
    isGitHub && typeof props.renderers?.image === "function",
    isGitHub && typeof props.resolveImageSource === "function",
  ].join(",");
  return useMemo<SharedContext>(
    () => ({
      breaks: { hardbreak: "\n", softbreak: hardSoftBreaks ? "\n" : " " },
      callbacks,
      capabilities,
      isGitHub,
      selectable,
      spans: spanStyles(resolved),
      style: resolved,
    }),
    [callbacks, capabilities, hardSoftBreaks, isGitHub, resolved, selectable],
  );
};

/** The Linux `EnrichedMarkdownText` (#639): markdown drawn as React Native `Text` and `View`. */
const EnrichedMarkdownText = (props: EnrichedMarkdownTextProps): React.ReactNode => {
  const callbacks = useLatest(props);
  const flavor = props.flavor ?? "commonmark";
  const context = useRenderContext(props, callbacks, flavor === "github");
  const [lexed, setLexed] = useState({ flavor, markdown: "", tokens: nothingLexed });
  const current =
    lexed.markdown === props.markdown && lexed.flavor === flavor
      ? lexed
      : { flavor, markdown: props.markdown, tokens: lexAppended(lexed.tokens, props.markdown, flavor) };
  if (current !== lexed) {
    setLexed(current);
  }
  const reportedLinks = useRef("");
  useLayoutEffect(() => {
    const links = typeof callbacks.current.onLinksChange === "function" ? linksOf(current.tokens) : null;
    const key = JSON.stringify(links);
    if (links !== null && key !== reportedLinks.current) {
      callbacks.current.onLinksChange?.(links);
    }
    reportedLinks.current = key;
  }, [callbacks, current.tokens]);
  return (
    <View style={props.containerStyle}>
      {current.tokens.blocks.map((block, index) => (
        <Block block={block} blockIndex={index} context={context} key={String(index)} />
      ))}
    </View>
  );
};

export type { MarkdownFlavor, MarkdownLinkOccurrence } from "./lex.ts";
export type {
  MarkdownCodeBlock,
  MarkdownImageBlock,
  MarkdownImageOccurrence,
  MarkdownImageSource,
  MarkdownRenderers,
  TaskListItemPressEvent,
} from "./slots.ts";
export type { MarkdownStyle } from "./styles.ts";
export type { EnrichedMarkdownTextProps };
export { EnrichedMarkdownText };
