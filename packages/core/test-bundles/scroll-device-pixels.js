// Issue #1043: a list whose offset is not a whole number paints on whole device pixels. It mounts at 0.5, so three
// notches of the wheel rest at 120.5, and a click asks for 63.5. Half a pixel off, each border of one point is two
// pale rows.
//
// hello_react --scroll-to packages/core/test-bundles/scroll-device-pixels.js /tmp/rnl-device-pixels.png 160 100 3

const surfaceId = 1;
const fabric = globalThis.nativeFabricUIManager;

if (fabric === undefined) {
  throw new Error('nativeFabricUIManager was not installed');
}

const handles = [];

const make = (tag, componentName, props) => {
  const handle = {};

  handles.push(handle);

  return fabric.createNode(tag, componentName, surfaceId, props, handle);
};

const list = make(3, 'ScrollView', {
  position: 'absolute',
  left: 60,
  top: 60,
  width: 200,
  height: 150,
  backgroundColor: 0xffffffff | 0,
  contentInset: { bottom: 30.5 },
  contentOffset: { x: 0, y: 0.5 },
  onScroll: true,
  onMomentumScrollEnd: true,
});

for (let row = 0; row < 12; row++) {
  const paragraph = make(100 + row, 'Paragraph', {
    position: 'absolute',
    left: 10,
    top: 5,
    width: 180,
    height: 24,
    fontSize: 14,
    color: 0xff1e2430 | 0,
  });
  const box = make(10 + row, 'View', {
    position: 'absolute',
    left: 5,
    top: row * 40,
    width: 190,
    height: 35,
    borderWidth: 1,
    borderColor: 0xff1e2430 | 0,
    pointerEvents: 'none',
  });

  fabric.appendChild(paragraph, make(200 + row, 'RawText', { text: 'Row ' + row }));
  fabric.appendChild(box, paragraph);
  fabric.appendChild(list, box);
}

fabric.registerEventHandler((instanceHandle, type, payload) => {
  if (type === 'topTouchEnd') {
    fabric.dispatchCommand(list, 'scrollTo', [0, 63.5, false]);

    return;
  }

  if (payload !== null && payload !== undefined && payload.contentOffset !== undefined) {
    console.log('scroll-device-pixels: ' + type + ' at ' + payload.contentOffset.y);
  }
});

const rootChildren = fabric.createChildSet();

fabric.appendChildToSet(rootChildren, list);
fabric.completeRoot(surfaceId, rootChildren);

console.log('scroll-device-pixels: committed');
