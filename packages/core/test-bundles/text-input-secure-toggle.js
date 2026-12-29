const surfaceId = 1;
const fabric = globalThis.nativeFabricUIManager;

if (fabric === undefined) {
  throw new Error('nativeFabricUIManager was not installed');
}

const fieldHandle = { stateNode: { node: null } };
const toggleHandle = { stateNode: { node: null } };

let secure = true;
let field = fabric.createNode(
  2,
  'TextInput',
  surfaceId,
  {
    position: 'absolute',
    left: 40,
    top: 40,
    width: 280,
    height: 48,
    padding: 8,
    backgroundColor: 0xff1e2430 | 0,
    color: 0xfff2f4f8 | 0,
    fontSize: 20,
    accessible: true,
    caretHidden: true,
    secureTextEntry: secure,
  },
  fieldHandle,
);
const toggle = fabric.createNode(
  3,
  'View',
  surfaceId,
  {
    position: 'absolute',
    left: 340,
    top: 40,
    width: 48,
    height: 48,
    backgroundColor: 0xff3366cc | 0,
    onClick: true,
  },
  toggleHandle,
);

toggleHandle.stateNode.node = toggle;

const commit = () => {
  fieldHandle.stateNode.node = field;
  const children = fabric.createChildSet();

  fabric.appendChildToSet(children, field);
  fabric.appendChildToSet(children, toggle);
  fabric.completeRoot(surfaceId, children);
};

fabric.registerEventHandler((handle, type, payload) => {
  if (handle === fieldHandle && type === 'topFocus') {
    console.log('text-input-secure-toggle: focused');
  }
  if (handle === fieldHandle && type === 'topChange') {
    console.log('text-input-secure-toggle: typed ' + payload.text);
  }
  if (handle === toggleHandle && type === 'topClick') {
    secure = !secure;
    field = fabric.cloneNodeWithNewProps(field, { secureTextEntry: secure });
    commit();
    console.log('text-input-secure-toggle: secure=' + secure);
  }
});

commit();
console.log('text-input-secure-toggle: committed');
