import type { ImagePressEvent, ImageSourceResolver, MarkdownRenderers } from "./slots.ts";
import type { LexedMarkdown, MarkdownLinkOccurrence } from "./lex.ts";
import type { MarkdownStyle, ResolvedStyle } from "./styles.ts";
import { lexAppended, linksOf, nothingLexed } from "./lex.ts";
import { noMarkdownStyle, resolveStyle, restyle, spanStyles } from "./styles.ts";
import { useLayoutEffect, useMemo, useRef, useState } from "react";
import { Block } from "./blocks.tsx";
import type { SharedContext } from "./blocks.tsx";
import { View } from "react-native";

type LinksChangeHandler = (links: readonly MarkdownLinkOccurrence[]) => void;

interface EnrichedMarkdownTextProps {
  readonly containerStyle?: React.ComponentProps<typeof View>["style"];
  readonly markdown: string;
  readonly markdownStyle?: MarkdownStyle;
  readonly md4cFlags?: { readonly hardSoftBreaks?: boolean };
  readonly onImagePress?: (event: ImagePressEvent) => void;
  readonly onLinkPress?: (event: { readonly url: string }) => void;
  readonly onLinksChange?: LinksChangeHandler;
  readonly renderers?: MarkdownRenderers;
  readonly resolveImageSource?: ImageSourceResolver;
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

const useRenderContext = (props: EnrichedMarkdownTextProps): SharedContext => {
  const callbacks = useLatest(props);
  const style = useResolvedStyle(props.markdownStyle ?? noMarkdownStyle);
  const hardSoftBreaks = props.md4cFlags?.hardSoftBreaks === true;
  const selectable = props.selectable === true;
  const hasCodeRenderer = typeof props.renderers?.code === "function";
  const hasImagePress = typeof props.onImagePress === "function";
  const hasImageRenderer = typeof props.renderers?.image === "function";
  const hasImageResolver = typeof props.resolveImageSource === "function";

  return useMemo<SharedContext>(
    () => ({
      breaks: { hardbreak: "\n", softbreak: hardSoftBreaks ? "\n" : " " },
      callbacks,
      hasCodeRenderer,
      hasImagePress,
      hasImageRenderer,
      hasImageResolver,
      selectable,
      spans: spanStyles(style),
      style,
    }),
    [callbacks, hardSoftBreaks, hasCodeRenderer, hasImagePress, hasImageRenderer, hasImageResolver, selectable, style],
  );
};

/**
 * The Linux `EnrichedMarkdownText` (#639): the library's markdown drawn as React Native `Text` and `View`, so it lays
 * out and paints through the platform's own paragraph pipeline rather than a second native text stack.
 */
const EnrichedMarkdownText = (props: EnrichedMarkdownTextProps): React.ReactNode => {
  const context = useRenderContext(props);
  const lexed = useLexed(props.markdown);

  useLinksChange(lexed, props.onLinksChange ?? null);

  return (
    <View style={props.containerStyle}>
      {lexed.blocks.map((block, index) => (
        <Block block={block} blockIndex={index} context={context} key={String(index)} />
      ))}
    </View>
  );
};

export type { MarkdownLinkOccurrence } from "./lex.ts";
export type {
  ImagePressEvent,
  ImageSourceResolver,
  MarkdownBlockPlacement,
  MarkdownCodeBlock,
  MarkdownImageBlock,
  MarkdownImageOccurrence,
  MarkdownImagePlacement,
  MarkdownImageSource,
  MarkdownRenderers,
} from "./slots.ts";
export type { MarkdownStyle } from "./styles.ts";
export type { EnrichedMarkdownTextProps };
export { EnrichedMarkdownText };
