// The golden for issue #840: a wheel over a row that only scrolls sideways scrolls the page, and the row moves with it.
//
// hello_react --scroll-to packages/core/test-bundles/scroll-axis-row.js /tmp/rnl-scroll-axis-row.png 160 160 2
//
// Two notches are 80 points of travel, so the row starts at y=40 instead of 120, still at its first cell.

const surfaceId = 1;
const fabric = globalThis.nativeFabricUIManager;
const instanceHandles = [];

const createNode = (componentName, props, children = []) => {
  const instanceHandle = {};
  const tag = instanceHandles.push(instanceHandle) + 1;
  const node = fabric.createNode(tag, componentName, surfaceId, props, instanceHandle);

  children.forEach((child) => fabric.appendChild(node, child));

  return node;
};

const colors = [0xffe06c75 | 0, 0xff98c379 | 0, 0xff61afef | 0, 0xffe5c07b | 0];
const cell = (props, index) =>
  createNode('View', { backgroundColor: colors[index % colors.length], position: 'absolute', ...props });

const row = createNode(
  'ScrollView',
  { height: 100, left: 40, position: 'absolute', top: 120, width: 400 },
  Array.from({ length: 8 }, (_, index) => cell({ height: 100, left: index * 120, top: 0, width: 110 }, index)),
);

const page = createNode('ScrollView', { backgroundColor: 0xff1e2430 | 0, flex: 1 }, [
  row,
  ...Array.from({ length: 10 }, (_, index) =>
    cell({ height: 80, left: 40, top: 240 + index * 100, width: 400 }, index + 1),
  ),
]);

const rootChildren = fabric.createChildSet();

fabric.appendChildToSet(rootChildren, page);
fabric.completeRoot(surfaceId, rootChildren);
