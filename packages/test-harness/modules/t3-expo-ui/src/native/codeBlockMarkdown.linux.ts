import { resolveHighlightLanguage } from "../lib/highlightLanguage.ts";

export { fencedCodeMarkdown } from "./codeBlockMarkdown.ts";

type CodeFenceRenderer =
  | { readonly kind: "mermaid" }
  | { readonly kind: "math" }
  | { readonly kind: "highlight"; readonly language: string }
  | { readonly kind: "native" };

/** enriched-markdown colours no fence on Linux, so T3 Code's highlighter takes every language it knows. */
export function codeFenceRenderer(fence: string, mathRenderingEnabled: boolean): CodeFenceRenderer {
  if (fence === "mermaid") {
    return { kind: "mermaid" };
  }
  if (fence === "math" && mathRenderingEnabled) {
    return { kind: "math" };
  }
  const language = resolveHighlightLanguage({ language: fence.toLowerCase() });
  return language === "text" ? { kind: "native" } : { kind: "highlight", language };
}
