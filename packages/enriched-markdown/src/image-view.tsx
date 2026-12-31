import { Image, Pressable, View } from "react-native";
import type { MarkdownImageOccurrence, MarkdownImageSource } from "./slots.ts";
import { pickSource, resolveImageRequest } from "./slots.ts";
import { useLayoutEffect, useState } from "react";
import type { SharedContext } from "./blocks.tsx";

interface MarkdownImageProps {
  readonly context: SharedContext;
  readonly image: MarkdownImageOccurrence;
  readonly inline: boolean;
}

const MarkdownImage = ({
  context: { hasImagePress, pressHandlers, resolveImageSource, style },
  image: { altText, id, placement, title, url },
  inline,
}: MarkdownImageProps): React.ReactNode => {
  const [resolved, setResolved] = useState<MarkdownImageSource | null>(null);
  useLayoutEffect(() => {
    if (resolveImageSource === null) {
      return;
    }
    return resolveImageRequest({ altText, id, placement, title, url }, resolveImageSource, setResolved);
  }, [altText, id, placement, resolveImageSource, title, url]);
  const source = resolveImageSource === null ? pickSource(url) : resolved;
  const box = inline
    ? { height: style.inlineImage.size, width: style.inlineImage.size }
    : { borderRadius: style.image.borderRadius, height: style.image.height, width: "100%" as const };
  const content =
    source === null ? <View style={box} /> : <Image accessibilityLabel={altText} source={source} style={box} />;
  const outer = inline ? null : { marginBottom: style.image.marginBottom, marginTop: style.image.marginTop };
  if (hasImagePress && placement !== "link") {
    const onPress = (): void => pressHandlers.current.onImagePress?.({ altText, url });
    return (
      <Pressable accessibilityLabel={altText} accessibilityRole="imagebutton" onPress={onPress} style={outer}>
        {content}
      </Pressable>
    );
  }
  return inline ? content : <View style={outer}>{content}</View>;
};

export { MarkdownImage };
