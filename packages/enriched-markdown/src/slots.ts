import type { MarkdownNode } from "./lex.ts";
import type { ReactElement } from "react";
import { isValidElement } from "react";
import { plainText } from "./lex.ts";

type BlockPlacement = "admonition" | "blockquote" | "root";
type ImagePlacement = BlockPlacement | "inline" | "link" | "list" | "table";
interface MarkdownImageOccurrence {
  readonly altText: string;
  readonly id: string;
  readonly placement: ImagePlacement;
  readonly title: string;
  readonly url: string;
}
interface MarkdownImageSource {
  readonly headers?: Readonly<Record<string, string>>;
  readonly uri: string;
}
interface MarkdownCodeBlock {
  readonly code: string;
  readonly id: string;
  readonly isComplete: boolean;
  readonly kind: "code";
  readonly language: string;
  readonly placement: BlockPlacement;
}
interface MarkdownImageBlock extends MarkdownImageOccurrence {
  readonly kind: "image";
  readonly occurrenceId: string;
  readonly placement: BlockPlacement;
}
interface MarkdownRenderers {
  readonly code?: ((block: MarkdownCodeBlock) => ReactElement | undefined) | undefined;
  readonly image?: ((block: MarkdownImageBlock) => ReactElement | undefined) | undefined;
}
interface TaskListItemPressEvent {
  readonly checked: boolean;
  readonly index: number;
  readonly text: string;
}
type MarkdownImageResolver = (
  image: MarkdownImageOccurrence,
) => MarkdownImageSource | Promise<MarkdownImageSource | undefined> | undefined;

const FIRST = 0;
const SINGLE = 1;
const logDevError = (message: string, error: unknown): void => {
  if (typeof __DEV__ !== "undefined" && __DEV__) {
    // oxlint-disable-next-line eslint/no-console -- matches upstream blockRenderers.ts and imageSources.ts dev diagnostics.
    console.error(message, error);
  }
};
const standaloneImageOf = (node: MarkdownNode): MarkdownNode | null => {
  const inline = node.token.type === "paragraph_open" && node.children.length === SINGLE ? node.children[FIRST] : null;
  const image = inline?.token.type === "inline" && inline.children.length === SINGLE ? inline.children[FIRST] : null;
  return image?.token.type === "image" ? image : null;
};
const codeBlockSlot = (
  node: MarkdownNode,
  slot: { readonly isComplete: boolean; readonly placement: BlockPlacement; readonly slotKey: string },
): MarkdownCodeBlock => {
  const [language = ""] = node.token.info.trim().split(/\s/u);
  return {
    code: node.token.content.replace(/\n+$/u, ""),
    id: `code:${slot.slotKey}:${language}`,
    isComplete: slot.isComplete,
    kind: "code",
    language,
    placement: slot.placement,
  };
};
const imageOccurrence = (image: MarkdownNode, slotKey: string, placement: ImagePlacement): MarkdownImageOccurrence => ({
  altText: plainText(image.children).replaceAll(/^[ \t\r\n]+|[ \t\r\n]+$/gu, ""),
  id: `img:${slotKey}`,
  placement,
  title: String(image.token.attrGet("title") ?? ""),
  url: String(image.token.attrGet("src")),
});
const pickSource = (url: string, value: MarkdownImageSource | null = null): MarkdownImageSource | null => {
  if (value !== null) {
    return value.uri.length > FIRST ? value : null;
  }
  return url.length > FIRST ? { uri: url } : null;
};
// Awaits in the caller's tick, so a promise that is already rejected is handled at once.
const settlePromise = async (
  promise: Promise<MarkdownImageSource | undefined>,
  url: string,
  emit: (source: MarkdownImageSource | null) => void,
): Promise<void> => {
  emit(null);
  try {
    emit(pickSource(url, await promise));
  } catch (error) {
    logDevError("[EnrichedMarkdownText] resolveImageSource rejected:", error);
  }
};
const resolveImageRequest = (
  image: MarkdownImageOccurrence,
  resolver: MarkdownImageResolver,
  onResolved: (source: MarkdownImageSource | null) => void,
): (() => void) => {
  let cancelled = false;
  const emit = (source: MarkdownImageSource | null): void => {
    if (!cancelled) {
      onResolved(source);
    }
  };
  try {
    const answer = resolver(image) ?? null;
    if (answer !== null && "then" in answer) {
      // oxlint-disable-next-line typescript/no-floating-promises -- settlePromise catches every rejection.
      settlePromise(answer, image.url, emit);
    } else {
      emit(pickSource(image.url, answer));
    }
  } catch (error) {
    logDevError("[EnrichedMarkdownText] resolveImageSource threw:", error);
    emit(null);
  }
  return () => {
    cancelled = true;
  };
};
const renderSlot = <Block extends { readonly id: string; readonly kind: string }>(
  render: ((block: Block) => unknown) | null | undefined,
  block: Block,
): ReactElement | null => {
  if (!render) {
    return null;
  }
  try {
    const element = render(block);
    return isValidElement(element) ? element : null;
  } catch (error) {
    logDevError(`[EnrichedMarkdownText] renderers.${block.kind} threw for ${block.id}:`, error);
    return null;
  }
};

export type {
  MarkdownImageOccurrence,
  MarkdownImageResolver,
  MarkdownImageSource,
  MarkdownRenderers,
  TaskListItemPressEvent,
};
export { codeBlockSlot, imageOccurrence, pickSource, renderSlot, resolveImageRequest, standaloneImageOf };
