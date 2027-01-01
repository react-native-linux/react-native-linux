// Issue #1005: what a click and the requestAnimationFrame step after it commit is painted in the refresh they arrive
// in, although a loop that changes nothing has only commits without a buffer outstanding.
//
// rnl_window --fabric packages/core/test-bundles/early-paint.js --frames 240
//
// The click works for a few milliseconds and moves the small box left, with a native animated offset that moves it
// back. The two are one frame: a frame that shows one without the other is an extra one, over `maxJournalledFrames`.
// The rAF step after the click commits a color, and that frame has to keep its frame time.

const surfaceId = 1;
const fabric = globalThis.nativeFabricUIManager;

if (fabric === undefined) {
  throw new Error('nativeFabricUIManager was not installed');
}

const animated = globalThis.nativeModuleProxy.NativeAnimatedModule;
const HANDLER_WORK_MS = 3;
const BLUE = 0xff3366cc | 0;
const GREEN = 0xff98c379 | 0;
const YELLOW = 0xffe5c07b | 0;

const box = (left, top, width, height, backgroundColor) => ({ position: 'absolute', left, top, width, height, backgroundColor });
// An event reaches its handler only through the instance handle's `stateNode`, as React's own handles have one.
const targetHandle = { stateNode: { node: null } };
const movingHandle = {};
let target = fabric.createNode(
  2,
  'View',
  surfaceId,
  { ...box(100, 80, 200, 120, BLUE), onPointerDown: true, onPointerUp: true, onClick: true },
  targetHandle,
);
targetHandle.stateNode.node = target;

let moving = fabric.createNode(4, 'View', surfaceId, box(300, 240, 60, 60, YELLOW), movingHandle);
const commit = () => {
  const children = fabric.createChildSet();

  fabric.appendChildToSet(children, target);
  fabric.appendChildToSet(children, moving);
  fabric.completeRoot(surfaceId, children);
};
const batched = (operations) => {
  animated.startOperationBatch();
  operations();
  animated.finishOperationBatch();
};

commit();
batched(() => {
  animated.createAnimatedNode(1000, { type: 'value', value: 0, offset: 0 });
  animated.createAnimatedNode(1001, {
    type: 'transform',
    transforms: [{ type: 'animated', property: 'translateX', nodeTag: 1000 }],
  });
  animated.createAnimatedNode(1002, { type: 'style', style: { transform: 1001 } });
  animated.createAnimatedNode(1003, { type: 'props', props: { style: 1002 } });
  animated.connectAnimatedNodes(1000, 1001);
  animated.connectAnimatedNodes(1001, 1002);
  animated.connectAnimatedNodes(1002, 1003);
  animated.connectAnimatedNodeToView(1003, 4);
  animated.connectAnimatedNodeToShadowNodeFamily(1003, moving);
});

let clicks = 0;
let isStepOwed = false;

fabric.registerEventHandler((instanceHandle, type) => {
  if (instanceHandle !== targetHandle || type !== 'topClick') {
    return;
  }

  const end = Date.now() + HANDLER_WORK_MS;

  while (Date.now() < end) {}

  clicks += 1;

  const offset = 100 * (clicks % 2);

  batched(() => animated.setAnimatedNodeValue(1000, offset));
  target = fabric.cloneNodeWithNewProps(target, { backgroundColor: clicks % 2 === 0 ? BLUE : GREEN });
  targetHandle.stateNode.node = target;
  moving = fabric.cloneNodeWithNewProps(moving, { left: 300 - offset });
  commit();
  isStepOwed = true;
  console.log('early-paint: clicked ' + clicks);
});

const step = () => {
  if (isStepOwed) {
    isStepOwed = false;
    moving = fabric.cloneNodeWithNewProps(moving, { backgroundColor: clicks % 2 === 0 ? YELLOW : GREEN });
    commit();
  }

  requestAnimationFrame(step);
};

requestAnimationFrame(step);

console.log('early-paint: committed surface ' + surfaceId);
