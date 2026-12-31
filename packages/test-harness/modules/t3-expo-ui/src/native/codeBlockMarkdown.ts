/** Stands in for T3 Code's `native/codeBlockMarkdown.ts`, whose fence builder the Linux variant passes through. */
export const fencedCodeMarkdown = (code: string, language: string): string => `\`\`\`${language}\n${code}\n\`\`\``;
