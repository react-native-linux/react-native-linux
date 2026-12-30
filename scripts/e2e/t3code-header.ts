import { strict as assert } from "node:assert";
import { isRecord } from "./fields.ts";

const ORIGIN = 0;
const UNIQUE = 1;

const HEADER_HEIGHT = 64;
const GLYPH_SIZE = 34;
const TITLE_INSET = 16;
const LIST_MARGIN = 4;
const DIVIDER = 1;

interface ElementBounds {
  readonly label: unknown;
  readonly left: number;
  readonly right: number;
  readonly top: number;
  readonly bottom: number;
}

const bounds = (nodes: unknown, parentLeft = ORIGIN, parentTop = ORIGIN): ElementBounds[] =>
  Array.isArray(nodes)
    ? nodes
        .filter((node) => isRecord(node))
        .flatMap(({ frame, children, accessibilityLabel, text, componentName }) => {
          if (!isRecord(frame)) {
            return [];
          }

          const left = parentLeft + Number(frame["x"]);
          const top = parentTop + Number(frame["y"]);
          const right = left + Number(frame["width"]);
          const bottom = top + Number(frame["height"]);

          return [
            { bottom, label: accessibilityLabel ?? text ?? componentName, left, right, top },
            ...bounds(children, left, top),
          ];
        })
    : [];

const unique = (elements: readonly ElementBounds[], name: string): ElementBounds => {
  const matches = elements.filter(({ label }) => label === name);
  const [match] = matches;

  assert.equal(matches.length, UNIQUE, `Expected one ${name}, got ${matches.length}`);
  assert.ok(match);

  return match;
};

const checkHeader = (elements: readonly ElementBounds[], width: number): void => {
  const title = unique(elements, "T3 Code, Threads");
  const filter = unique(elements, "Filter threads");
  const settings = unique(elements, "Open settings");

  assert.equal(title.left, TITLE_INSET);
  assert.ok(title.right <= filter.left && filter.right <= settings.left && settings.right <= width, "Header overlap");
  for (const item of [title, filter, settings]) {
    assert.ok(
      item.top >= ORIGIN && item.bottom <= HEADER_HEIGHT && item.bottom > item.top && item.right > item.left,
      String(item.label),
    );
  }
};

const checkSidebar = (roots: unknown, width: number): void => {
  const elements = bounds(roots);
  checkHeader(elements, width);
  assert.ok(elements.some(({ left, top }) => left === width && top === ORIGIN), "Detail pane still moving");
  const rightEdge = width - DIVIDER - LIST_MARGIN;
  assert.ok(
    elements.some(({ left, right, top }) => left === LIST_MARGIN && right === rightEdge && top === HEADER_HEIGHT),
    "List margins",
  );
  const row = unique(elements, "No threads yet");
  assert.ok(row.top >= HEADER_HEIGHT && row.left >= LIST_MARGIN && row.right <= rightEdge, "Empty state outside list");
  const heading = unique(elements, "Select a thread");
  assert.ok(
    elements.some(
      ({ label, left, right, top, bottom }) =>
        label === "RNSVGSvgView" &&
        left >= heading.left &&
        right <= heading.right &&
        bottom <= heading.top &&
        right - left === GLYPH_SIZE &&
        bottom - top === GLYPH_SIZE,
    ),
    "Missing detail sidebar symbol",
  );
};

export { checkSidebar };
