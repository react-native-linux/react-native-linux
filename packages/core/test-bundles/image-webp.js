// The WebP fixture of issue #1059: the lossy and lossless copies of rnl-test-image.png next to the PNG itself, and a
// 4x2 picture with partial transparency stretched over the panel. docs/cpp-toolchain.md describes the picture.

const surfaceId = 1;
const fabric = globalThis.nativeFabricUIManager;

if (fabric === undefined) {
  throw new Error('nativeFabricUIManager was not installed');
}

// C++ holds instance handles weakly, so React retains them on its fibers. Keep them alive for the same reason.
const instanceHandles = [];
let nextTag = 2;

const create = (viewName, props) => {
  const handle = {};

  instanceHandles.push(handle);

  const node = fabric.createNode(nextTag, viewName, surfaceId, props, handle);

  nextTag += 1;

  return node;
};

// The data URI is packages/core/assets/rnl-test-alpha.webp, so both source kinds reach the WebP decoder.
const uris = [
  'rnl-test-image.png',
  'rnl-test-lossless.webp',
  'rnl-test-lossy.webp',
  'data:image/webp;base64,UklGRkAAAABXRUJQVlA4TDQAAAAvA0AAEAVBts0ghniI20+DTMBi6yqJ0F5kAhbbq38QSVRCkG2zmx1t5gtOqfC/xaVlBgMA',
];

const container = create('View', { flex: 1 });

uris.forEach((uri, index) => {
  fabric.appendChild(
    container,
    create('Image', {
      position: 'absolute',
      left: 30 + index * 190,
      top: 40,
      width: 160,
      height: 120,
      backgroundColor: 0xff1e2430 | 0,
      source: { uri },
      resizeMode: 'stretch',
    }),
  );
});

const rootChildren = fabric.createChildSet();

fabric.appendChildToSet(rootChildren, container);
fabric.completeRoot(surfaceId, rootChildren);

console.log('image-webp: committed surface ' + surfaceId);
