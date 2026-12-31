import { POINTER_BOUND_TRACE_LINE } from "./drive.ts";
import { strict as assert } from "node:assert";
import { isKeyboardFocused } from "./keyboard-focus.ts";
import { isRecord } from "./fields.ts";

const ORIGIN = 0;
const UNIQUE = 1;

const HEADER_HEIGHT = 64;
const COMPACT_WIDTH = 500;
const TITLE_INSET = 16;
const LIST_MARGIN = 4;
const DIVIDER = 1;

interface ElementBounds {
  readonly component: unknown;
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
        .flatMap(({ frame, children, componentName: component, accessibilityLabel, text }) => {
          if (!isRecord(frame)) {
            return [];
          }

          const left = parentLeft + Number(frame["x"]);
          const top = parentTop + Number(frame["y"]);
          const right = left + Number(frame["width"]);
          const bottom = top + Number(frame["height"]);

          const element = { bottom, component, label: accessibilityLabel ?? text, left, right, top };

          return [element, ...bounds(children, left, top)];
        })
    : [];

const unique = (elements: readonly ElementBounds[], name: string): ElementBounds => {
  const matches = elements.filter(({ label }) => label === name);
  const [match] = matches;

  assert.equal(matches.length, UNIQUE, `Expected one ${name}, got ${matches.length}`);
  assert.ok(match);

  return match;
};

const checkHeaderBounds = (item: ElementBounds, width: number): void => {
  assert.ok(item.left >= ORIGIN && item.right <= width && item.right > item.left, String(item.label));
  assert.ok(item.top >= ORIGIN && item.bottom <= HEADER_HEIGHT && item.bottom > item.top, String(item.label));
};

const checkCompact = (roots: unknown): void => {
  const elements = bounds(roots);
  const [window] = elements;
  assert.ok(window);
  assert.equal(window.right - window.left, COMPACT_WIDTH);
  checkHeaderBounds(unique(elements, "T3 Code, Threads"), COMPACT_WIDTH);
};

const checkHeader = (elements: readonly ElementBounds[], width: number): void => {
  const title = unique(elements, "T3 Code, Threads");
  const filter = unique(elements, "Filter threads");
  const settings = unique(elements, "Open settings");

  assert.equal(title.left, TITLE_INSET);
  assert.ok(title.right <= filter.left && filter.right <= settings.left, "Header overlap");
  for (const item of [title, filter, settings]) {
    checkHeaderBounds(item, width);
  }
};

const checkSidebar = (roots: unknown, width: number): void => {
  const elements = bounds(roots);
  checkHeader(elements, width);
  assert.ok(
    elements.some(({ left, top }) => left === width && top === ORIGIN),
    "Detail pane still moving",
  );
  const rightEdge = width - DIVIDER - LIST_MARGIN;
  assert.ok(
    elements.some(({ left, right, top }) => left === LIST_MARGIN && right === rightEdge && top === HEADER_HEIGHT),
    "List margins",
  );
  const row = unique(elements, "No threads yet");
  assert.ok(row.top >= HEADER_HEIGHT && row.left >= LIST_MARGIN && row.right <= rightEdge, "Empty state outside list");
};

const isInputReady = (trace: string): boolean => trace.includes(POINTER_BOUND_TRACE_LINE) && isKeyboardFocused(trace);

export { COMPACT_WIDTH, HEADER_HEIGHT, bounds, checkCompact, checkHeaderBounds, checkSidebar, isInputReady, unique };
export type { ElementBounds };
