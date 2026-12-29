/*
 * Play geometry copied from lucide-react-native 1.21.0.
 * Copyright (c) 2026 Lucide Icons and Contributors
 *
 * Permission to use, copy, modify, and/or distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

const fabric = globalThis.nativeFabricUIManager;
const surfaceId = 1;
let nextTag = 2;

const inheritedPaintProps = [
  'fill', 'fillOpacity', 'fillRule', 'stroke', 'strokeOpacity', 'strokeWidth',
  'strokeLinecap', 'strokeLinejoin', 'strokeDasharray', 'strokeDashoffset',
];

const node = (component, props, children = []) => {
  const propList = inheritedPaintProps.filter((key) => key in props);
  const nativeProps = propList.length === 0 ? props : { ...props, propList };
  const parent = fabric.createNode(nextTag++, component, surfaceId, nativeProps, {});
  for (const child of children) {
    fabric.appendChild(parent, child);
  }
  return parent;
};

const brush = (payload) => ({ type: 0, payload: payload | 0 });
const coral = brush(0xfff28482);
const gold = brush(0xffffcc69);
const teal = brush(0xff63d7bd);
const white = brush(0xffedf4fa);
const ring = 'M0 0h44v34H0zM10 8h24v18H10z';
const play = 'M5 5a2 2 0 0 1 3.008-1.728l11.997 6.998a2 2 0 0 1 .003 3.458l-12 7A2 2 0 0 1 5 19z';

const svg = (left, top, width, height, viewBox, children) =>
  node('RNSVGSvgView', { position: 'absolute', left, top, width, height, ...viewBox }, children);

const icons = [24, 48, 96].map((size, index) =>
  svg(22 + index * 76, 195 - size / 2, size, size, {
    vbWidth: 24,
    vbHeight: 24,
    align: 'xMidYMid',
    meetOrSlice: 0,
    transform: index === 2 ? [{ scale: 1.2 }] : [],
  }, [
    node('RNSVGGroup', {
      fill: null,
      stroke: white,
      strokeWidth: 2,
      strokeLinecap: 1,
      strokeLinejoin: 1,
    }, [node('RNSVGPath', { d: play })]),
  ]),
);

const shapes = svg(20, 20, 260, 100, { vbWidth: 260, vbHeight: 100 }, [
  node('RNSVGCircle', { cx: 23, cy: 21, r: 16, fill: coral, fillOpacity: 0.8 }),
  node('RNSVGEllipse', { cx: 77, cy: 21, rx: 24, ry: 13, fill: teal }),
  node('RNSVGRect', { x: 122, y: 5, width: 42, height: 32, rx: 10, ry: 5, fill: gold }),
  node('RNSVGLine', {
    x1: 178, y1: 10, x2: 251, y2: 31,
    fill: null, stroke: white, strokeWidth: 6, strokeLinecap: 1, strokeOpacity: 0.7,
    strokeDasharray: [11, 6], strokeDashoffset: 3,
  }),
  node('RNSVGPath', { d: 'M8 92L23 60L38 92', fill: null, stroke: teal, strokeWidth: 7, strokeLinejoin: 2 }),
  node('RNSVGPath', { d: 'M52 92L76 60L100 92z', fill: coral, stroke: white, strokeWidth: 2, strokeLinejoin: 1 }),
  node('RNSVGPath', { d: ring, fill: gold, fillRule: 0, matrix: [1, 0, 0, 1, 119, 60] }),
  node('RNSVGPath', { d: ring, fill: gold, fillRule: 1, matrix: [1, 0, 0, 1, 179, 60] }),
]);

const viewportTiles = [
  { align: 'xMaxYMin', meetOrSlice: 0 },
  { align: 'xMidYMid', meetOrSlice: 1 },
  { align: 'none', meetOrSlice: 0 },
].map((mode, index) => {
  const viewport = { ...mode, minX: 10, minY: 20, vbWidth: 40, vbHeight: 40 };
  return svg(20 + index * 88, 265, 72, 54, viewport, [
    node('RNSVGRect', { x: 10, y: 20, width: 40, height: 40, fill: teal, opacity: 0.4 }),
    node('RNSVGGroup', { matrix: [1, 0, 0, 1, 30, 40], opacity: 0.75 }, [
      node('RNSVGGroup', { matrix: [0, 1, -1, 0, 0, 0] }, [
        node('RNSVGRect', { x: -18, y: -3, width: 30, height: 6, fill: coral }),
        node('RNSVGCircle', { cx: 12, cy: 0, r: 6, fill: white }),
      ]),
    ]),
  ]);
});

const container = node('View', { flex: 1, backgroundColor: 0xff172236 | 0 }, [
  shapes, ...icons, ...viewportTiles,
]);
const children = fabric.createChildSet();
fabric.appendChildToSet(children, container);
fabric.completeRoot(surfaceId, children);
