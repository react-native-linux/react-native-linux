import { installExpoGlobalPolyfill } from "expo-modules-core/src/polyfill/dangerous-internal";

installExpoGlobalPolyfill();
globalThis.expo.getViewConfig = (): null => null;

const ignoreFeedback = (): Promise<void> => Promise.resolve();
const permission = { canAskAgain: false, expires: "never", granted: false, status: "denied" };
const denied = (): Promise<typeof permission> => Promise.resolve({ ...permission });

const desktopServices = {
  ExpoHaptics: { impactAsync: ignoreFeedback, notificationAsync: ignoreFeedback, selectionAsync: ignoreFeedback },
  ExpoScreenCapture: Object.assign(new globalThis.expo.NativeModule(), {
    getPermissionsAsync: denied,
    requestPermissionsAsync: denied,
  }),
  ExpoStoreReview: {},
};

Object.assign(globalThis.expo.modules, desktopServices);

export { desktopServices };
