import type { ReactElement, ReactNode } from "react";
import type { MarkdownNode } from "./lex.ts";
import { plainText } from "./lex.ts";

type MarkdownBlockPlacement = "admonition" | "blockquote" | "root";
type MarkdownImagePlacement = MarkdownBlockPlacement | "inline" | "link" | "list" | "table";

interface ImagePressEvent {
  readonly altText: string;
  readonly url: string;
}

interface ImageMeta extends ImagePressEvent {
  readonly title: string;
}

interface MarkdownImageOccurrence extends ImageMeta {
  readonly id: string;
  readonly placement: MarkdownImagePlacement;
}

interface MarkdownImageSource {
  readonly headers?: Readonly<Record<string, string>>;
  readonly uri: string;
}

type ImageSourceResolver = (
  image: MarkdownImageOccurrence,
) => MarkdownImageSource | Promise<MarkdownImageSource | undefined> | undefined;

interface MarkdownCodeBlock {
  readonly code: string;
  readonly id: string;
  readonly isComplete: boolean;
  readonly kind: "code";
  readonly language: string;
  readonly placement: MarkdownBlockPlacement;
}

interface MarkdownImageBlock extends ImageMeta {
  readonly id: string;
  readonly kind: "image";
  readonly occurrenceId: string;
  readonly placement: MarkdownBlockPlacement;
}

interface MarkdownRenderers {
  readonly code?: ((block: MarkdownCodeBlock) => ReactElement | undefined) | undefined;
  readonly image?: ((block: MarkdownImageBlock) => ReactElement | undefined) | undefined;
}

const FIRST = 0;
const NOT_FOUND = -1;
const SINGLE = 1;
const REACT_ELEMENT = Symbol.for("react.element");
const REACT_TRANSITIONAL = Symbol.for("react.transitional.element");
const REACT_FRAGMENT = Symbol.for("react.fragment");

const standaloneImageOf = (node: MarkdownNode): MarkdownNode | null => {
  const inline = node.token.type === "paragraph_open" && node.children.length === SINGLE ? node.children[FIRST] : null;
  const image = inline?.token.type === "inline" && inline.children.length === SINGLE ? inline.children[FIRST] : null;
  return image?.token.type === "image" ? image : null;
};

const codeBlockSlot = (
  node: MarkdownNode,
  {
    isComplete,
    placement,
    slotKey,
  }: { readonly isComplete: boolean; readonly placement: MarkdownBlockPlacement; readonly slotKey: string },
): MarkdownCodeBlock => {
  const info = node.token.info.trim();
  const space = info.search(/\s/u);
  const language = space === NOT_FOUND ? info : info.slice(FIRST, space);
  return {
    code: node.token.content.replace(/\n+$/u, ""),
    id: `code:${slotKey}:${language}`,
    isComplete,
    kind: "code",
    language,
    placement,
  };
};

const imageMeta = (image: MarkdownNode): ImageMeta => ({
  altText: plainText(image.children).replaceAll(/^[ \t\r\n]+|[ \t\r\n]+$/gu, ""),
  title: String(image.token.attrGet("title") ?? ""),
  url: String(image.token.attrGet("src")),
});

const imagePlacement = (inLink: boolean, inTable: boolean, inList: boolean): MarkdownImagePlacement => {
  if (inLink) {
    return "link";
  }
  if (inTable) {
    return "table";
  }
  return inList ? "list" : "inline";
};

const imageOccurrence = (
  image: MarkdownNode,
  slotKey: string,
  placement: MarkdownImagePlacement,
): MarkdownImageOccurrence => ({
  ...imageMeta(image),
  id: `img:${slotKey}`,
  placement,
});

const imageBlockSlot = (
  image: MarkdownNode,
  slotKey: string,
  placement: MarkdownBlockPlacement,
): MarkdownImageBlock => ({
  ...imageMeta(image),
  id: `image:${slotKey}`,
  kind: "image",
  occurrenceId: `img:${slotKey}`,
  placement,
});

const isPromise = (value: unknown): value is Promise<MarkdownImageSource | undefined> =>
  typeof value === "object" && value !== null && "then" in value && typeof value.then === "function";

const normalizedSource = (url: string, value: MarkdownImageSource | null | undefined): MarkdownImageSource | null => {
  if (value) {
    return value.uri.length > FIRST ? value : null;
  }
  return url.length > FIRST ? { uri: url } : null;
};

const runResolver = (
  image: MarkdownImageOccurrence,
  resolver: ImageSourceResolver,
  emit: (source: MarkdownImageSource | null) => void,
): void => {
  try {
    const answer = resolver(image);
    if (!isPromise(answer)) {
      emit(normalizedSource(image.url, answer));
      return;
    }
    emit(null);
    queueMicrotask(async () => {
      try {
        emit(normalizedSource(image.url, await answer));
      } catch {
        emit(null);
      }
    });
  } catch {
    emit(null);
  }
};

/** Resolves one image occurrence through `resolveImageSource`, returning an effect cleanup that drops late answers. */
const resolveImageRequest = (
  image: MarkdownImageOccurrence,
  resolver: ImageSourceResolver | null | undefined,
  onResolved: (source: MarkdownImageSource | null) => void,
): (() => void) => {
  let cancelled = false;
  const emit = (source: MarkdownImageSource | null): void => {
    if (!cancelled) {
      onResolved(source);
    }
  };
  if (typeof resolver === "function") {
    runResolver(image, resolver, emit);
  } else {
    emit(normalizedSource(image.url, null));
  }
  return () => {
    cancelled = true;
  };
};

interface ElementLike {
  readonly $$typeof?: unknown;
  readonly props?: { readonly children?: unknown };
  readonly type?: unknown;
}

const isElement = (value: unknown): value is ElementLike =>
  typeof value === "object" &&
  value !== null &&
  "$$typeof" in value &&
  (value.$$typeof === REACT_ELEMENT || value.$$typeof === REACT_TRANSITIONAL);

const isRenderableChild = (value: unknown): value is ReactNode => {
  if ((value ?? null) === null || typeof value === "boolean") {
    return true;
  }
  if (Array.isArray(value)) {
    return value.every((item) => isRenderableChild(item));
  }
  return isElement(value) && (value.type !== REACT_FRAGMENT || isRenderableChild(value.props?.children));
};

/** Runs a custom slot renderer and falls back to `null` on falsy sentinels, invalid children or thrown errors. */
const renderSlot = <Block>(render: ((block: Block) => unknown) | undefined, block: Block): ReactNode => {
  if (typeof render !== "function") {
    return null;
  }
  try {
    const element = render(block);
    if ((element ?? null) === null || typeof element === "boolean") {
      return null;
    }
    return isRenderableChild(element) ? element : null;
  } catch {
    return null;
  }
};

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
};
export {
  codeBlockSlot,
  imageBlockSlot,
  imageOccurrence,
  imagePlacement,
  renderSlot,
  resolveImageRequest,
  standaloneImageOf,
};
