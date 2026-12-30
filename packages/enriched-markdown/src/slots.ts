import type { ReactElement, ReactNode } from "react";
import type { MarkdownNode } from "./lex.ts";
import { plainText } from "./lex.ts";

type MarkdownBlockPlacement = "admonition" | "blockquote" | "root";

interface MarkdownCodeBlock {
  readonly code: string;
  readonly id: string;
  readonly isComplete: boolean;
  readonly kind: "code";
  readonly language: string;
  readonly placement: MarkdownBlockPlacement;
}

interface MarkdownImageBlock {
  readonly altText: string;
  readonly id: string;
  readonly kind: "image";
  readonly occurrenceId: string;
  readonly placement: MarkdownBlockPlacement;
  readonly title: string;
  readonly url: string;
}

interface MarkdownRenderers {
  readonly code?: ((block: MarkdownCodeBlock) => ReactElement | undefined) | undefined;
  readonly image?: ((block: MarkdownImageBlock) => ReactElement | undefined) | undefined;
}

interface CodeSlotOptions {
  readonly isComplete: boolean;
  readonly placement: MarkdownBlockPlacement;
  readonly slotKey: string;
}

interface ElementLike {
  readonly $$typeof?: unknown;
  readonly props?: { readonly children?: unknown };
  readonly type?: unknown;
}

const FIRST_ITEM = 0;
const NOT_FOUND = -1;
const SINGLE_CHILD = 1;
const REACT_ELEMENT = Symbol.for("react.element");
const REACT_TRANSITIONAL_ELEMENT = Symbol.for("react.transitional.element");
const REACT_FRAGMENT = Symbol.for("react.fragment");

const standaloneImageOf = (node: MarkdownNode): MarkdownNode | null => {
  if (node.token.type !== "paragraph_open" || node.children.length !== SINGLE_CHILD) {
    return null;
  }

  const inline = node.children[FIRST_ITEM];

  if (inline?.token.type !== "inline" || inline.children.length !== SINGLE_CHILD) {
    return null;
  }

  const image = inline.children[FIRST_ITEM];

  return image?.token.type === "image" ? image : null;
};

const codeBlockSlot = (node: MarkdownNode, { isComplete, placement, slotKey }: CodeSlotOptions): MarkdownCodeBlock => {
  const info = node.token.info.trim();
  const space = info.search(/\s/u);
  const language = space === NOT_FOUND ? info : info.slice(FIRST_ITEM, space);

  return {
    code: node.token.content.replace(/\n+$/u, ""),
    id: `code:${slotKey}:${language}`,
    isComplete,
    kind: "code",
    language,
    placement,
  };
};

const imageMeta = (
  image: MarkdownNode,
): { readonly altText: string; readonly title: string; readonly url: string } => ({
  altText: plainText(image.children).replaceAll(/^[ \t\r\n]+|[ \t\r\n]+$/gu, ""),
  title: String(image.token.attrGet("title") ?? ""),
  url: String(image.token.attrGet("src")),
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

const isElement = (value: unknown): value is ElementLike =>
  typeof value === "object" &&
  value !== null &&
  "$$typeof" in value &&
  (value.$$typeof === REACT_ELEMENT || value.$$typeof === REACT_TRANSITIONAL_ELEMENT);

const isRenderableChild = (value: unknown): value is ReactNode => {
  if ((value ?? null) === null || typeof value === "boolean") {
    return true;
  }
  if (Array.isArray(value)) {
    return value.every((item) => isRenderableChild(item));
  }
  if (!isElement(value)) {
    return false;
  }
  return value.type !== REACT_FRAGMENT || isRenderableChild(value.props?.children);
};

/**
 * Runs a custom block slot renderer and validates its output, matching upstream `blockRenderers.ts`: elements replace
 * the default block while `undefined`, `null`, booleans, bare text/numbers or thrown errors fall back cleanly.
 */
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

export type { MarkdownBlockPlacement, MarkdownCodeBlock, MarkdownImageBlock, MarkdownRenderers };
export { codeBlockSlot, imageBlockSlot, renderSlot, standaloneImageOf };
