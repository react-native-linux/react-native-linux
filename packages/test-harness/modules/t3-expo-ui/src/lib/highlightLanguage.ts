/** Stands in for T3 Code's `lib/highlightLanguage.ts`, which answers `text` for a language highlights has no lexer for. */
const LANGUAGES: ReadonlySet<string> = new Set(["bash", "json", "swift", "ts"]);

export const resolveHighlightLanguage = ({ language }: { readonly language: string }): string =>
  LANGUAGES.has(language) ? language : "text";
