import { installExpoGlobalPolyfill } from "expo-modules-core/src/polyfill/dangerous-internal";

installExpoGlobalPolyfill();
const viewAttributes = new Map<string, Record<string, boolean>>([
  ["ExpoBlur/ExpoBlurView", { intensity: true, tint: true }],
  ["ScreenChrome", { plateau: true, position: true, radius: true }],
]);
globalThis.expo.getViewConfig = (moduleName, viewName): ReturnType<typeof globalThis.expo.getViewConfig> => {
  const validAttributes = viewAttributes.get(typeof viewName === "string" ? `${moduleName}/${viewName}` : moduleName);

  return validAttributes ? { directEventTypes: {}, validAttributes } : null;
};

const ignoreFeedback = (): Promise<void> => Promise.resolve();
const permission = { canAskAgain: false, expires: "never", granted: false, status: "denied" };
const denied = (): Promise<typeof permission> => Promise.resolve({ ...permission });

const unavailable = (method: string): Error =>
  Object.assign(new Error(`${method} is not available on Linux`), { code: "ERR_UNAVAILABLE" });
const rejectPicker = (method: string): Promise<never> => Promise.reject(unavailable(`ImagePicker.${method}`));

const desktopServices = {
  ExpoHaptics: { impactAsync: ignoreFeedback, notificationAsync: ignoreFeedback, selectionAsync: ignoreFeedback },
  ExpoImageManipulator: {
    manipulate: (): never => {
      throw unavailable("ImageManipulator.manipulate");
    },
  },
  ExpoScreenCapture: Object.assign(new globalThis.expo.NativeModule(), {
    getPermissionsAsync: denied,
    requestPermissionsAsync: denied,
  }),
  ExpoStoreReview: {},
  ExponentImagePicker: {
    getCameraPermissionsAsync: denied,
    getMediaLibraryPermissionsAsync: denied,
    launchCameraAsync: (): Promise<never> => rejectPicker("launchCameraAsync"),
    launchImageLibraryAsync: (): Promise<never> => rejectPicker("launchImageLibraryAsync"),
    requestCameraPermissionsAsync: denied,
    requestMediaLibraryPermissionsAsync: denied,
  },
};

Object.assign(globalThis.expo.modules, desktopServices);

export { desktopServices };
