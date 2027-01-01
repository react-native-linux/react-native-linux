// The ring of a programmatic focus (#1066): clicking alpha calls `focus` on beta with no arguments, as a `<View>`
// ref's `focus()` does. A click draws no ring there, and a Tab after it draws one on gamma.

const surfaceId = 1;
const fabric = globalThis.nativeFabricUIManager;

if (fabric === undefined) {
  throw new Error('nativeFabricUIManager was not installed');
}

// C++ holds each instance handle weakly, so every one is retained here, as React retains them on its fibers.
const handles = [];

const createNode = (tag, name, props) => {
  const handle = { name: name, stateNode: { node: null } };
  const node = fabric.createNode(tag, 'View', surfaceId, props, handle);

  handle.stateNode.node = node;
  handles.push(handle);

  return node;
};

const box = (tag, name, left, backgroundColor) =>
  createNode(tag, name, {
    position: 'absolute',
    left: left,
    top: 80,
    width: 120,
    height: 80,
    borderRadius: 8,
    backgroundColor: backgroundColor,
    accessible: true,
    onClick: true,
    onPointerDown: true,
    onPointerUp: true,
  });

const container = createNode(2, 'container', { flex: 1 });
const alpha = box(10, 'alpha', 40, 0xff3366cc | 0);
const beta = box(11, 'beta', 200, 0xff33cc66 | 0);
const gamma = box(12, 'gamma', 360, 0xff9955cc | 0);

fabric.registerEventHandler((instanceHandle, type) => {
  const name = instanceHandle === null || instanceHandle === undefined ? 'unknown' : instanceHandle.name;

  console.log('focus-programmatic: ' + type + ' on ' + name);

  if (type === 'topClick' && name === 'alpha') {
    fabric.dispatchCommand(beta, 'focus', []);
  }
});

fabric.appendChild(container, alpha);
fabric.appendChild(container, beta);
fabric.appendChild(container, gamma);

const rootChildren = fabric.createChildSet();

fabric.appendChildToSet(rootChildren, container);
fabric.completeRoot(surfaceId, rootChildren);

console.log('focus-programmatic: committed');
