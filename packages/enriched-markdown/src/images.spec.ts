import type { MarkdownImageOccurrence, MarkdownImageSource } from "./slots.ts";
import { describe, expect, it } from "vitest";
import { imageOccurrence, imagePlacement, resolveImageRequest, standaloneImageOf } from "./slots.ts";
import { lexAppended, nothingLexed } from "./lex.ts";

const FIRST = 0;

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

describe("imageOccurrence and imagePlacement", () => {
  it("builds image occurrence metadata and resolves inline placements", () => {
    const block = lexAppended(nothingLexed, '![alt](https://example.com/pic.png "Cap")').blocks[FIRST];
    const image = block ? standaloneImageOf(block.node) : null;

    expect(image && imageOccurrence(image, "0", "inline")).toStrictEqual({
      altText: "alt",
      id: "img:0",
      placement: "inline",
      title: "Cap",
      url: "https://example.com/pic.png",
    });
    expect(imagePlacement(true, true, true)).toBe("link");
    expect(imagePlacement(false, true, true)).toBe("table");
    expect(imagePlacement(false, false, true)).toBe("list");
    expect(imagePlacement(false, false, false)).toBe("inline");
  });
});

describe("resolveImageRequest (sync)", () => {
  it("handles missing resolver, synchronous results, empty uris and thrown errors", () => {
    const results: (MarkdownImageSource | null)[] = [];
    const record = (source: MarkdownImageSource | null): void => {
      results.push(source);
    };
    const pic = sampleOccurrence();

    resolveImageRequest(pic, null, record)();
    resolveImageRequest(sampleOccurrence(""), null, record)();
    resolveImageRequest(
      pic,
      () => ({ headers: { authorization: "Bearer x" }, uri: "https://cdn.example/a.png" }),
      record,
    );
    resolveImageRequest(pic, () => ({ uri: "" }), record);
    resolveImageRequest(
      pic,
      () => {
        throw new Error("network");
      },
      record,
    );

    expect(results).toStrictEqual([
      { uri: "https://example.com/pic.png" },
      null,
      { headers: { authorization: "Bearer x" }, uri: "https://cdn.example/a.png" },
      null,
      null,
    ]);
  });
});

describe("resolveImageRequest (async)", () => {
  it("resolves async sources and turns rejections into null", async () => {
    const results: (MarkdownImageSource | null)[] = [];
    const record = (source: MarkdownImageSource | null): void => {
      results.push(source);
    };

    resolveImageRequest(
      sampleOccurrence("https://example.com/1.png"),
      asyncSource("https://cdn.example/fresh.png"),
      record,
    );
    resolveImageRequest(sampleOccurrence("https://example.com/2.png"), asyncFailure("404"), record);
    await flushMicrotasks();
    await flushMicrotasks();

    expect(results).toStrictEqual([null, null, { uri: "https://cdn.example/fresh.png" }, null]);
  });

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
