import { Image, Pressable, Text, View } from "react-native";
import type { ImagePressEvent, ImageSourceResolver, MarkdownImageOccurrence, MarkdownImageSource } from "./slots.ts";
import { useLayoutEffect, useState } from "react";
import type { ResolvedStyle } from "./styles.ts";
import { resolveImageRequest } from "./slots.ts";

interface ImageContext {
  readonly callbacks: {
    readonly current: {
      readonly onImagePress?: ((event: ImagePressEvent) => void) | undefined;
      readonly resolveImageSource?: ImageSourceResolver | undefined;
    };
  };
  readonly hasImagePress: boolean;
  readonly hasImageResolver: boolean;
  readonly style: ResolvedStyle;
}

interface MarkdownImageProps {
  readonly context: ImageContext;
  readonly image: MarkdownImageOccurrence;
  readonly inline: boolean;
}

const EMPTY = 0;

/** Renders one markdown image through the platform `Image` after optional `resolveImageSource` resolution. */
const MarkdownImage = ({
  context: { callbacks, hasImagePress, hasImageResolver, style },
  image: { altText, id, placement, title, url },
  inline,
}: MarkdownImageProps): React.ReactNode => {
  const [source, setSource] = useState<MarkdownImageSource | null>(() =>
    hasImageResolver || url.length === EMPTY ? null : { uri: url },
  );
  useLayoutEffect(
    () =>
      resolveImageRequest(
        { altText, id, placement, title, url },
        hasImageResolver ? callbacks.current.resolveImageSource : null,
        setSource,
      ),
    [altText, callbacks, hasImageResolver, id, placement, title, url],
  );
  const imageStyle = inline
    ? { height: style.inlineImage.size, width: style.inlineImage.size }
    : { borderRadius: style.image.borderRadius, height: style.image.height, width: "100%" as const };
  const content =
    source === null ? (
      <View style={imageStyle} />
    ) : (
      <Image accessibilityLabel={altText} source={source} style={imageStyle} />
    );
  const press = (): void => callbacks.current.onImagePress?.({ altText, url });
  if (inline) {
    return hasImagePress && placement !== "link" ? <Text onPress={press}>{content}</Text> : content;
  }
  const outer = { marginBottom: style.image.marginBottom, marginTop: style.image.marginTop };
  return hasImagePress ? (
    <Pressable accessibilityLabel={altText} accessibilityRole="imagebutton" onPress={press} style={outer}>
      {content}
    </Pressable>
  ) : (
    <View style={outer}>{content}</View>
  );
};

export { MarkdownImage };
