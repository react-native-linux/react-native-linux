import type { MarkdownImageOccurrence, MarkdownImageSource } from "./slots.ts";
import { afterEach, describe, expect, it, vi } from "vitest";
import { imageOccurrence, pickSource, resolveImageRequest, standaloneImageOf } from "./slots.ts";
import { lexAppended, linksOf, nothingLexed } from "./lex.ts";

const FIRST = 0;
const ONCE = 1;
const TWO = 2;
const omitted: { readonly source?: MarkdownImageSource } = {};

const flushMicrotasks = async (): Promise<void> => {
  await Promise.resolve();
  await Promise.resolve();
};

const sampleOccurrence = (url = "https://example.com/pic.png"): MarkdownImageOccurrence => ({
  altText: "pic",
  id: "img:0",
  placement: "root",
  title: "",
  url,
});

const asyncSource = (uri: string) => async (): Promise<MarkdownImageSource> => {
  await Promise.resolve();
  return { uri };
};

const asyncFailure = (message: string) => async (): Promise<MarkdownImageSource> => {
  await Promise.resolve();
  throw new Error(message);
};

const silenceConsoleError = (): ReturnType<typeof vi.spyOn> =>
  vi.spyOn(console, "error").mockImplementation(() => {
    // Silences expected dev diagnostics in test output.
  });

afterEach(() => {
  vi.unstubAllGlobals();
  vi.restoreAllMocks();
});

describe("image URLs and imageOccurrence", () => {
  it("preserves image URLs as written and admits file: images and links, as the library does", () => {
    const fileImage = lexAppended(nothingLexed, '![screenshot_1-final.png](file:///tmp/pic.png "Cap")', "github");
    const spaceImage = lexAppended(nothingLexed, "![pic](</tmp/my pic.png>)", "github").blocks[FIRST];
    const links = lexAppended(nothingLexed, "[notes](file:///tmp/notes.txt) [bad](javascript:void)", "github");
    const [fileBlock] = fileImage.blocks;
    const fileNode = fileBlock ? standaloneImageOf(fileBlock.node) : null;
    const spaceNode = spaceImage ? standaloneImageOf(spaceImage.node) : null;

    expect(fileNode && imageOccurrence(fileNode, "0", "inline")).toStrictEqual({
      altText: "screenshot_1-final.png",
      id: "img:0",
      placement: "inline",
      title: "Cap",
      url: "file:///tmp/pic.png",
    });
    expect(spaceNode && imageOccurrence(spaceNode, "0", "root").url).toBe("/tmp/my pic.png");
    expect(linksOf(links)).toStrictEqual([{ label: "notes", title: "", url: "file:///tmp/notes.txt" }]);
  });
});

describe("pickSource and resolveImageRequest (sync)", () => {
  it("handles fallback urls, synchronous results and empty uris", () => {
    const results: (MarkdownImageSource | null)[] = [];
    const record = (source: MarkdownImageSource | null): void => {
      results.push(source);
    };
    const pic = sampleOccurrence();

    expect(pickSource("https://example.com/pic.png")).toStrictEqual({ uri: "https://example.com/pic.png" });
    expect(pickSource("")).toBeNull();
    resolveImageRequest(pic, () => omitted.source, record);
    resolveImageRequest(
      pic,
      () => ({ headers: { authorization: "Bearer x" }, uri: "https://cdn.example/a.png" }),
      record,
    );
    resolveImageRequest(pic, () => ({ uri: "" }), record);

    expect(results).toStrictEqual([
      { uri: "https://example.com/pic.png" },
      { headers: { authorization: "Bearer x" }, uri: "https://cdn.example/a.png" },
      null,
    ]);
  });

  it("falls back to null on thrown resolver errors and logs under __DEV__", () => {
    const consoleError = silenceConsoleError();
    const results: (MarkdownImageSource | null)[] = [];
    vi.stubGlobal("__DEV__", true);
    resolveImageRequest(
      sampleOccurrence(),
      () => {
        throw new Error("network");
      },
      (source) => results.push(source),
    );

    expect(results).toStrictEqual([null]);
    expect(consoleError).toHaveBeenCalledTimes(ONCE);
  });
});

describe("resolveImageRequest (async resolve & reject)", () => {
  it("resolves async sources and handles already-rejected promises without unhandledRejection", async () => {
    vi.stubGlobal("__DEV__", true);
    const consoleError = silenceConsoleError();
    const results: (MarkdownImageSource | null)[] = [];
    const record = (source: MarkdownImageSource | null): void => {
      results.push(source);
    };
    const requests = [
      [sampleOccurrence("https://example.com/1.png"), asyncSource("https://cdn.example/fresh.png")],
      [
        sampleOccurrence("https://example.com/1b.png"),
        (): Promise<MarkdownImageSource | undefined> => Promise.resolve(omitted.source),
      ],
      [
        sampleOccurrence("https://example.com/2.png"),
        (): Promise<MarkdownImageSource> => Promise.reject(new Error("already")),
      ],
      [sampleOccurrence("https://example.com/3.png"), asyncFailure("404")],
    ] as const;
    for (const [image, resolver] of requests) {
      resolveImageRequest(image, resolver, record);
    }
    await flushMicrotasks();
    await flushMicrotasks();
    expect([results, consoleError.mock.calls.length]).toStrictEqual([
      [null, null, null, null, { uri: "https://example.com/1b.png" }, { uri: "https://cdn.example/fresh.png" }],
      TWO,
    ]);
  });
});

describe("resolveImageRequest (async cancellation)", () => {
  it("drops late answers after source change or unmount", async () => {
    const results: (MarkdownImageSource | null)[] = [];
    const record = (source: MarkdownImageSource | null): void => {
      results.push(source);
    };
    const cancelStale = resolveImageRequest(
      sampleOccurrence("https://example.com/old.png"),
      asyncSource("https://cdn.example/stale.png"),
      record,
    );
    const cancelRejected = resolveImageRequest(
      sampleOccurrence("https://example.com/err.png"),
      asyncFailure("late"),
      record,
    );

    cancelStale();
    cancelRejected();
    await flushMicrotasks();
    await flushMicrotasks();

    expect(results).toStrictEqual([null, null]);
  });
});
