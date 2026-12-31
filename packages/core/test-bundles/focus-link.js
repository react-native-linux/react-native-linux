// The golden for issue #266: Tab reaches a pressable <Text> inside another one, and the ring follows its lines.
//
// hello_react --focus-tab packages/core/test-bundles/focus-link.js /tmp/rnl-focus-link.png 2
//
// The second link wraps, holds a bold <Text> and an inline view, and gets one ring per line.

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

const rawText = (text) => createNode('RawText', { text });
const linkProps = { accessibilityRole: 'link', color: 0xff61afef | 0, isPressable: true };

const paragraph = createNode(
  'Paragraph',
  { color: 0xffffffff | 0, fontSize: 32, left: 60, lineHeight: 48, position: 'absolute', top: 60, width: 420 },
  [
    rawText('Read '),
    createNode('RCTVirtualText', linkProps, [rawText('the guide')]),
    rawText(' or the '),
    createNode('RCTVirtualText', linkProps, [
      rawText('list of '),
      createNode('RCTVirtualText', { fontWeight: 'bold' }, [rawText('supported')]),
      rawText(' '),
      createNode('View', { backgroundColor: 0xff98c379 | 0, height: 24, width: 24 }),
    ]),
    rawText(' first.'),
  ],
);

const rootChildren = fabric.createChildSet();

fabric.appendChildToSet(rootChildren, createNode('View', { flex: 1 }, [paragraph]));
fabric.completeRoot(surfaceId, rootChildren);
