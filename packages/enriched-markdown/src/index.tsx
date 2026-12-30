import type { LexedMarkdown, MarkdownLinkOccurrence } from "./lex.ts";
import type { LinkPressHandler, SharedContext } from "./blocks.tsx";
import type { MarkdownStyle, ResolvedStyle } from "./styles.ts";
import { lexAppended, linksOf, nothingLexed } from "./lex.ts";
import { noMarkdownStyle, resolveStyle, restyle, spanStyles } from "./styles.ts";
import { useLayoutEffect, useMemo, useRef, useState } from "react";
import { Block } from "./blocks.tsx";
import type { MarkdownRenderers } from "./slots.ts";
import { View } from "react-native";

type LinksChangeHandler = (links: readonly MarkdownLinkOccurrence[]) => void;

interface EnrichedMarkdownTextProps {
  readonly containerStyle?: React.ComponentProps<typeof View>["style"];
  readonly markdown: string;
  readonly markdownStyle?: MarkdownStyle;
  readonly md4cFlags?: { readonly hardSoftBreaks?: boolean };
  readonly onLinkPress?: LinkPressHandler;
  readonly onLinksChange?: LinksChangeHandler;
  readonly renderers?: MarkdownRenderers;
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
  const [style, setStyle] = useState(() => resolveStyle(markdownStyle));
  const next = restyle(style, markdownStyle);

  if (next !== style) {
    setStyle(next);
  }
  return next;
};

const useLexed = (markdown: string): LexedMarkdown => {
  const [lexed, setLexed] = useState({ markdown: "", tokens: nothingLexed });
  const current = lexed.markdown === markdown ? lexed : { markdown, tokens: lexAppended(lexed.tokens, markdown) };

  if (current !== lexed) {
    setLexed(current);
  }
  return current.tokens;
};

const useLinksChange = (lexed: LexedMarkdown, onLinksChange: LinksChangeHandler | null): void => {
  const handler = useLatest(onLinksChange);
  const reported = useRef("");
  const reports = onLinksChange !== null;

  useLayoutEffect(() => {
    const links = reports ? linksOf(lexed) : null;
    const key = JSON.stringify(links);

    if (links !== null && key !== reported.current) {
      handler.current?.(links);
    }
    reported.current = key;
  }, [handler, lexed, reports]);
};

/**
 * The Linux `EnrichedMarkdownText` (#639): the library's markdown drawn as React Native `Text` and `View`, so it lays
 * out and paints through the platform's own paragraph pipeline rather than a second native text stack.
 */
const EnrichedMarkdownText = ({
  containerStyle,
  markdown,
  markdownStyle = noMarkdownStyle,
  md4cFlags,
  onLinkPress,
  onLinksChange,
  renderers,
  selectable = false,
}: EnrichedMarkdownTextProps): React.ReactNode => {
  const linkPress = useLatest(onLinkPress);
  const renderersRef = useLatest(renderers);
  const style = useResolvedStyle(markdownStyle);
  const hardSoftBreaks = md4cFlags?.hardSoftBreaks === true;
  const hasCodeRenderer = typeof renderers?.code === "function";
  const hasImageRenderer = typeof renderers?.image === "function";
  const context = useMemo<SharedContext>(
    () => ({
      breaks: { hardbreak: "\n", softbreak: hardSoftBreaks ? "\n" : " " },
      hasCodeRenderer,
      hasImageRenderer,
      onLinkPress: (event: { readonly url: string }): void => linkPress.current?.(event),
      renderers: renderersRef,
      selectable,
      spans: spanStyles(style),
      style,
    }),
    [hardSoftBreaks, hasCodeRenderer, hasImageRenderer, linkPress, renderersRef, selectable, style],
  );
  const lexed = useLexed(markdown);

  useLinksChange(lexed, onLinksChange ?? null);

  return (
    <View style={containerStyle}>
      {lexed.blocks.map((block, index) => (
        <Block block={block} blockIndex={index} context={context} key={String(index)} />
      ))}
    </View>
  );
};

export type { MarkdownLinkOccurrence } from "./lex.ts";
export type { MarkdownBlockPlacement, MarkdownCodeBlock, MarkdownImageBlock, MarkdownRenderers } from "./slots.ts";
export type { MarkdownStyle } from "./styles.ts";
export type { EnrichedMarkdownTextProps };
export { EnrichedMarkdownText };
