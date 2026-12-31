// Issue #1029: a scroll keeps moving on screen while the JavaScript thread is busy. The first onScrollBeginDrag holds
// that thread for longer than the run lasts, and the screenshot has to show the content at its end all the same.

const surfaceId = 1;
const fabric = globalThis.nativeFabricUIManager;
// C++ holds an instance handle weakly, so they are retained here as React retains them on its fibers.
const handles = [];

const createBox = (tag, componentName, [left, top, width, height], backgroundColor, events = {}) => {
  const handle = { stateNode: {} };
  const style = { position: 'absolute', left, top, width, height, backgroundColor: backgroundColor | 0 };

  handles.push(handle);
  handle.stateNode.node = fabric.createNode(tag, componentName, surfaceId, { ...style, ...events }, handle);

  return handle.stateNode.node;
};

const rowColors = [0xffe06c75, 0xff98c379, 0xff61afef, 0xffe5c07b, 0xffc678dd, 0xff56b6c2];
const scrollView = createBox(3, 'ScrollView', [60, 60, 200, 150], 0xff1e2430, { onScrollBeginDrag: true });

for (const [index, color] of rowColors.entries()) {
  fabric.appendChild(scrollView, createBox(10 + index, 'View', [0, index * 80, 200, 70], color));
}

fabric.registerEventHandler((_instanceHandle, type) => {
  if (type === 'topScrollBeginDrag') {
    console.log('scroll-stall: holding JavaScript');

    for (const start = Date.now(); Date.now() - start < 8000; ) {
      // Hold the JavaScript thread.
    }
  }
});

const rootChildren = fabric.createChildSet();

fabric.appendChildToSet(rootChildren, scrollView);
// Content that leaked out of the viewport would land on this marker below it.
fabric.appendChildToSet(rootChildren, createBox(4, 'View', [60, 240, 200, 40], 0xff3366cc));
fabric.completeRoot(surfaceId, rootChildren);
console.log('scroll-stall: committed surface ' + surfaceId);
