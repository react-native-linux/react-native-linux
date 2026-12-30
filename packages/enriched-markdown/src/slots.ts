import type { MarkdownNode } from "./lex.ts";
import type { ReactElement } from "react";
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
interface MarkdownHandlers {
  readonly enableTaskListItemToggle?: boolean | undefined;
  readonly onImagePress?: ((event: { readonly altText: string; readonly url: string }) => void) | undefined;
  readonly onLinkPress?: ((event: { readonly url: string }) => void) | undefined;
  readonly onTaskListItemPress?: ((event: TaskListItemPressEvent) => void) | undefined;
  readonly renderers?: MarkdownRenderers | undefined;
  readonly resolveImageSource?:
    | ((image: MarkdownImageOccurrence) => MarkdownImageSource | Promise<MarkdownImageSource | undefined> | undefined)
    | undefined;
}

const FIRST = 0;
const NOT_FOUND = -1;
const SINGLE = 1;

const standaloneImageOf = (node: MarkdownNode): MarkdownNode | null => {
  const inline = node.token.type === "paragraph_open" && node.children.length === SINGLE ? node.children[FIRST] : null;
  const image = inline?.token.type === "inline" && inline.children.length === SINGLE ? inline.children[FIRST] : null;
  return image?.token.type === "image" ? image : null;
};

const codeBlockSlot = (
  node: MarkdownNode,
  slot: { readonly isComplete: boolean; readonly placement: BlockPlacement; readonly slotKey: string },
): MarkdownCodeBlock => {
  const info = node.token.info.trim();
  const space = info.search(/\s/u);
  const language = space === NOT_FOUND ? info : info.slice(FIRST, space);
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

const imageBlock = (
  image: MarkdownImageOccurrence,
  slotKey: string,
  placement: BlockPlacement,
): MarkdownImageBlock => ({
  ...image,
  id: `image:${slotKey}`,
  kind: "image",
  occurrenceId: image.id,
  placement,
});

const pickSource = (url: string, value: MarkdownImageSource | null | undefined): MarkdownImageSource | null => {
  if (value) {
    return value.uri.length > FIRST ? value : null;
  }
  return url.length > FIRST ? { uri: url } : null;
};

const resolveImageRequest = (
  image: MarkdownImageOccurrence,
  resolver: MarkdownHandlers["resolveImageSource"] | null,
  onResolved: (source: MarkdownImageSource | null) => void,
): (() => void) => {
  let cancelled = false;
  const emit = (source: MarkdownImageSource | null): void => {
    if (!cancelled) {
      onResolved(source);
    }
  };
  try {
    const answer = typeof resolver === "function" ? resolver(image) : null;
    if (typeof answer === "object" && answer !== null && "then" in answer) {
      emit(null);
      queueMicrotask(async () => {
        try {
          emit(pickSource(image.url, await answer));
        } catch {
          emit(null);
        }
      });
    } else {
      emit(pickSource(image.url, answer));
    }
  } catch {
    emit(null);
  }
  return () => {
    cancelled = true;
  };
};

const isReactElement = (value: unknown): value is ReactElement =>
  typeof value === "object" && value !== null && "$$typeof" in value;

const renderSlot = <Block>(render: ((block: Block) => unknown) | undefined, block: Block): ReactElement | null => {
  if (typeof render !== "function") {
    return null;
  }
  try {
    const element = render(block);
    return isReactElement(element) ? element : null;
  } catch {
    return null;
  }
};

export type {
  MarkdownCodeBlock,
  MarkdownHandlers,
  MarkdownImageBlock,
  MarkdownImageOccurrence,
  MarkdownImageSource,
  MarkdownRenderers,
  TaskListItemPressEvent,
};
export { codeBlockSlot, imageBlock, imageOccurrence, renderSlot, resolveImageRequest, standaloneImageOf };
