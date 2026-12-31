// Issue #19: a native-driven animation runs on the frame thread, not the JavaScript one. The bundle fades a
// view in for 1.5 seconds and holds the JavaScript thread in a busy loop for two. The frames that step the driver are
// the window loop's (LinuxAnimationChoreographer, #129), so by the time JavaScript runs again
// the ramp has already ended: the value it reads back is the end of the ramp, and the end callback reports a
// finished animation. A driver stepped by JavaScript would read back the start of the ramp instead. The scenario's
// frame budget is the other half of the proof: no frame hangs while JavaScript is held.
//
// hello_react --fabric packages/core/test-bundles/animated-stall.js

const turboModuleProxy = globalThis.__turboModuleProxy;
const animated =
  typeof turboModuleProxy === 'function'
    ? turboModuleProxy('NativeAnimatedModule')
    : globalThis.nativeModuleProxy.NativeAnimatedModule;

if (animated === null || animated === undefined) {
  throw new Error('the NativeAnimatedModule TurboModule was not registered');
}

const surfaceId = 1;
const viewTag = 2;
const fabric = globalThis.nativeFabricUIManager;
const viewHandle = {};
// Translucent from the start, so the first ramp frame meets a pipeline the mounted frame already compiled.
const viewProps = { backgroundColor: 0xff3366cc | 0, height: 200, opacity: 0.5, width: 200 };
const view = fabric.createNode(viewTag, 'View', surfaceId, viewProps, viewHandle);
const rootChildren = fabric.createChildSet();

viewHandle.stateNode = { node: view };
fabric.appendChildToSet(rootChildren, view);
fabric.completeRoot(surfaceId, rootChildren);

const valueTag = 1;
const styleTag = 2;
const propsTag = 3;
const animationId = 1;
const mountMilliseconds = 100;
const stallMilliseconds = 2000;
// One entry per 60 Hz frame, so ninety entries are a second and a half: shorter than the stall, and enough frames
// for the frame budget's sample on a window that presents only the frames with work (#703).
const rampFrameCount = 90;
const frames = Array.from({ length: rampFrameCount }, (_, index) => (index + 1) / rampFrameCount);

// The view mounts when this task ends, and the ramp waits until the window has presented it.
setTimeout(() => {
  animated.startOperationBatch();
  animated.createAnimatedNode(valueTag, { offset: 0, type: 'value', value: 0 });
  animated.createAnimatedNode(styleTag, { type: 'style', style: { opacity: valueTag } });
  animated.createAnimatedNode(propsTag, { type: 'props', props: { style: styleTag } });
  animated.connectAnimatedNodeToView(propsTag, viewTag);
  animated.connectAnimatedNodeToShadowNodeFamily(propsTag, view);
  animated.connectAnimatedNodes(valueTag, styleTag);
  animated.connectAnimatedNodes(styleTag, propsTag);
  animated.startAnimatingNode(animationId, valueTag, { type: 'frames', frames, toValue: 1, iterations: 1 }, (result) => {
    console.log(`animated-stall: finished ${result.finished}`);
  });
  animated.finishOperationBatch();

  console.log('animated-stall: started');

  const stallStart = Date.now();

  while (Date.now() - stallStart < stallMilliseconds) {
    // Hold the JavaScript thread: nothing on it runs until the loop ends.
  }

  animated.startOperationBatch();
  animated.getValue(valueTag, (value) => {
    console.log(`animated-stall: value after the stall ${value}`);
  });
  animated.finishOperationBatch();
}, mountMilliseconds);
