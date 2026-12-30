import type { MarkdownFlavor, MarkdownLinkOccurrence } from "./lex.ts";
import type { MarkdownImageResolver, MarkdownRenderers, TaskListItemPressEvent } from "./slots.ts";
import type { MarkdownStyle, ResolvedStyle } from "./styles.ts";
import { lexAppended, linksOf, nothingLexed } from "./lex.ts";
import { noMarkdownStyle, resolveStyle, restyle, spanStyles } from "./styles.ts";
import { useLayoutEffect, useMemo, useRef, useState } from "react";
import { Block } from "./blocks.tsx";
import type { SharedContext } from "./blocks.tsx";
import { View } from "react-native";

interface EnrichedMarkdownTextProps {
  readonly containerStyle?: React.ComponentProps<typeof View>["style"];
  readonly enableTaskListItemToggle?: boolean;
  readonly flavor?: MarkdownFlavor;
  readonly markdown: string;
  readonly markdownStyle?: MarkdownStyle;
  readonly md4cFlags?: { readonly hardSoftBreaks?: boolean };
  readonly onImagePress?: ((event: { readonly altText: string; readonly url: string }) => void) | undefined;
  readonly onLinkPress?: ((event: { readonly url: string }) => void) | undefined;
  readonly onLinksChange?: (links: readonly MarkdownLinkOccurrence[]) => void;
  readonly onTaskListItemPress?: ((event: TaskListItemPressEvent) => void) | undefined;
  readonly renderers?: MarkdownRenderers;
  readonly resolveImageSource?: MarkdownImageResolver;
  readonly selectable?: boolean;
}

const useLatest = <Value,>(value: Value): { readonly current: Value } => {
  const latest = useRef(value);
  useLayoutEffect(() => {
    latest.current = value;
  });
  return latest;
};

const useResolvedStyle = (markdownStyle: MarkdownStyle): ResolvedStyle => {
  const [style, setStyle] = useState<ResolvedStyle>(() => resolveStyle(markdownStyle));
  const resolved = restyle(style, markdownStyle);
  if (resolved !== style) {
    setStyle(resolved);
  }
  return resolved;
};

const useRenderContext = (
  props: EnrichedMarkdownTextProps,
  pressHandlers: { readonly current: EnrichedMarkdownTextProps },
  isGitHub: boolean,
): SharedContext => {
  const style = useResolvedStyle(props.markdownStyle ?? noMarkdownStyle);
  const hardSoftBreaks = props.md4cFlags?.hardSoftBreaks === true;
  const enableTaskListItemToggle = props.enableTaskListItemToggle !== false;
  const hasImagePress = Boolean(props.onImagePress);
  const renderCode = isGitHub ? (props.renderers?.code ?? null) : null;
  const renderImage = isGitHub ? (props.renderers?.image ?? null) : null;
  const resolveImageSource = isGitHub ? (props.resolveImageSource ?? null) : null;
  const selectable = props.selectable === true;
  return useMemo<SharedContext>(
    () => ({
      breaks: { hardbreak: "\n", softbreak: hardSoftBreaks ? "\n" : " " },
      enableTaskListItemToggle,
      hasImagePress,
      pressHandlers,
      renderCode,
      renderImage,
      resolveImageSource,
      selectable,
      spans: spanStyles(style),
      style,
    }),
    [
      enableTaskListItemToggle,
      hardSoftBreaks,
      hasImagePress,
      pressHandlers,
      renderCode,
      renderImage,
      resolveImageSource,
      selectable,
      style,
    ],
  );
};

const useReportLinks = (
  tokens: ReturnType<typeof lexAppended>,
  latest: { readonly current: EnrichedMarkdownTextProps },
  enabled: boolean,
): void => {
  const reported = useRef<string | null>(null);
  useLayoutEffect(() => {
    if (!enabled) {
      reported.current = null;
      return;
    }
    const links = linksOf(tokens);
    const key = JSON.stringify(links);
    if (key !== reported.current) {
      reported.current = key;
      latest.current.onLinksChange?.(links);
    }
  }, [enabled, latest, tokens]);
};

/** The Linux `EnrichedMarkdownText` (#639): markdown drawn as React Native `Text` and `View`. */
const EnrichedMarkdownText = (props: EnrichedMarkdownTextProps): React.ReactNode => {
  const latest = useLatest(props);
  const flavor = props.flavor ?? "commonmark";
  const isGitHub = flavor === "github";
  const context = useRenderContext(props, latest, isGitHub);
  const [lexed, setLexed] = useState({ markdown: "", tokens: nothingLexed });
  const current =
    lexed.markdown === props.markdown && lexed.tokens.flavor === flavor
      ? lexed
      : { markdown: props.markdown, tokens: lexAppended(lexed.tokens, props.markdown, flavor) };
  if (current !== lexed) {
    setLexed(current);
  }
  useReportLinks(current.tokens, latest, isGitHub && Boolean(props.onLinksChange));
  return (
    <View style={props.containerStyle}>
      {current.tokens.blocks.map((block, index) => (
        <Block block={block} blockIndex={index} context={context} key={String(index)} />
      ))}
    </View>
  );
};

export type { EnrichedMarkdownTextProps };
export { EnrichedMarkdownText };
