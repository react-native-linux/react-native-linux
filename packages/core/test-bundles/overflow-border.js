const surfaceId = 1;
const fabric = globalThis.nativeFabricUIManager;

if (fabric === undefined) {
  throw new Error('nativeFabricUIManager was not installed');
}

const instanceHandles = [];

const createView = (props, ...children) => {
  const handle = {};
  const node = fabric.createNode(instanceHandles.length + 2, 'View', surfaceId, props, handle);

  instanceHandles.push(handle);

  for (const child of children) {
    fabric.appendChild(node, child);
  }

  return node;
};

const card = {
  position: 'absolute',
  top: 24,
  width: 244,
  height: 172,
  backgroundColor: 0xff1e2430 | 0,
  borderColor: 0xfff2f4f8 | 0,
  overflow: 'hidden',
};

const equal = createView(
  { ...card, left: 24, borderCurve: 'continuous', borderWidth: 0.5, borderRadius: 22, padding: 18 },
  createView({ position: 'absolute', top: 0, right: 0, bottom: 0, left: 0, backgroundColor: 0xff527b82 | 0 }),
);

const unequal = createView(
  {
    ...card,
    left: 292,
    borderTopWidth: 9,
    borderRightWidth: 17,
    borderBottomWidth: 6,
    borderLeftWidth: 12,
    borderTopLeftRadius: 44,
    borderTopRightRadius: 34,
    borderBottomRightRadius: 54,
    borderBottomLeftRadius: 26,
  },
  createView({ position: 'absolute', top: -20, right: -20, bottom: -20, left: -20, backgroundColor: 0xff527b82 | 0 }),
  createView({ position: 'absolute', top: 76, right: -20, bottom: -20, left: 64, backgroundColor: 0xff475eae | 0 }),
);

const container = createView({ flex: 1 }, equal, unequal);
const rootChildren = fabric.createChildSet();

fabric.appendChildToSet(rootChildren, container);
fabric.completeRoot(surfaceId, rootChildren);

console.log('overflow-border: committed surface ' + surfaceId);
