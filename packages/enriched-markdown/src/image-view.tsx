import { Image, Pressable, Text, View } from "react-native";
import type { MarkdownHandlers, MarkdownImageOccurrence, MarkdownImageSource } from "./slots.ts";
import { useLayoutEffect, useState } from "react";
import type { ResolvedStyle } from "./styles.ts";
import { resolveImageRequest } from "./slots.ts";

interface MarkdownImageProps {
  readonly context: {
    readonly callbacks: { readonly current: MarkdownHandlers };
    readonly isGitHub: boolean;
    readonly style: ResolvedStyle;
  };
  readonly image: MarkdownImageOccurrence;
  readonly inline: boolean;
}

const MarkdownImage = ({
  context: { callbacks, isGitHub, style },
  image: { altText, id, placement, title, url },
  inline,
}: MarkdownImageProps): React.ReactNode => {
  const hasResolver = isGitHub && typeof callbacks.current.resolveImageSource === "function";
  const [source, setSource] = useState<MarkdownImageSource | null>(null);
  useLayoutEffect(
    () =>
      resolveImageRequest(
        { altText, id, placement, title, url },
        hasResolver ? callbacks.current.resolveImageSource : null,
        setSource,
      ),
    [altText, callbacks, hasResolver, id, placement, title, url],
  );
  const box = inline
    ? { height: style.inlineImage.size, width: style.inlineImage.size }
    : { borderRadius: style.image.borderRadius, height: style.image.height, width: "100%" as const };
  const content =
    source === null ? <View style={box} /> : <Image accessibilityLabel={altText} source={source} style={box} />;
  const press = (): void => callbacks.current.onImagePress?.({ altText, url });
  if (inline) {
    return typeof callbacks.current.onImagePress === "function" && placement !== "link" ? (
      <Text onPress={press}>{content}</Text>
    ) : (
      content
    );
  }
  const outer = { marginBottom: style.image.marginBottom, marginTop: style.image.marginTop };
  return typeof callbacks.current.onImagePress === "function" ? (
    <Pressable accessibilityLabel={altText} accessibilityRole="imagebutton" onPress={press} style={outer}>
      {content}
    </Pressable>
  ) : (
    <View style={outer}>{content}</View>
  );
};

export { MarkdownImage };
