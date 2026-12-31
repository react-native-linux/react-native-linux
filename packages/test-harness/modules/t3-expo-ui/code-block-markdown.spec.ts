import { codeFenceRenderer, fencedCodeMarkdown } from "./src/native/codeBlockMarkdown.linux.ts";
import { describe, expect, it } from "vitest";

describe("T3 Code's code fence renderer on Linux", () => {
  it.each(["ts", "TS", "json", "bash", "swift"])("highlights a %s fence", (fence) => {
    expect(codeFenceRenderer(fence, true)).toStrictEqual({ kind: "highlight", language: fence.toLowerCase() });
  });

  it.each(["", "nonsense"])("leaves a %j fence to the plain block", (fence) => {
    expect(codeFenceRenderer(fence, true)).toStrictEqual({ kind: "native" });
  });

  it("keeps diagram and math fences out of the highlighter", () => {
    expect(codeFenceRenderer("mermaid", true)).toStrictEqual({ kind: "mermaid" });
    expect(codeFenceRenderer("math", true)).toStrictEqual({ kind: "math" });
    expect(codeFenceRenderer("math", false)).toStrictEqual({ kind: "native" });
  });

  it("passes T3 Code's fence builder through", () => {
    expect(fencedCodeMarkdown("a", "ts")).toBe("```ts\na\n```");
  });
});
