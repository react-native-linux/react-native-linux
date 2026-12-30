import { installExpoGlobalPolyfill } from "expo-modules-core/src/polyfill/dangerous-internal";

installExpoGlobalPolyfill();
globalThis.expo.getViewConfig = (moduleName, viewName): ReturnType<typeof globalThis.expo.getViewConfig> => {
  const hasComponent: unknown = Reflect.get(globalThis, "__nativeComponentRegistry__hasComponent");
  return moduleName === "ExpoBlur" &&
    viewName === "ExpoBlurView" &&
    typeof hasComponent === "function" &&
    hasComponent("ViewManagerAdapter_ExpoBlur_ExpoBlurView") === true
    ? { directEventTypes: {}, validAttributes: { intensity: true, tint: true } }
    : null;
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
