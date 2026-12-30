import * as Haptics from "expo-haptics";
import * as ScreenCapture from "expo-screen-capture";
import * as StoreReview from "expo-store-review";
import { useEffect, useState } from "react";
import { View } from "react-native";
import { registerRootComponent } from "expo";

const unexpectedScreenshot = (): void => {
  console.error("unexpected screenshot");
};

const Recorder = (): null => {
  ScreenCapture.useScreenshotListener(unexpectedScreenshot);
  return null;
};

const exercise = async (): Promise<void> => {
  console.log("review", await StoreReview.isAvailableAsync(), await StoreReview.hasAction(), StoreReview.storeUrl());

  const subscription = ScreenCapture.addScreenshotListener(unexpectedScreenshot);
  ScreenCapture.removeScreenshotListener(subscription);
  const permissions = await ScreenCapture.getPermissionsAsync();
  const requested = await ScreenCapture.requestPermissionsAsync();
  console.log("capture", await ScreenCapture.isAvailableAsync(), permissions.status, requested.status, requested.canAskAgain);

  for (const protect of [
    ScreenCapture.preventScreenCaptureAsync,
    ScreenCapture.allowScreenCaptureAsync,
    ScreenCapture.enableAppSwitcherProtectionAsync,
    ScreenCapture.disableAppSwitcherProtectionAsync,
  ]) {
    try {
      await protect();
      console.error("unexpected protection");
    } catch (error) {
      console.log("protection", error instanceof Error && "code" in error ? error.code : String(error));
    }
  }

  await Haptics.impactAsync(Haptics.ImpactFeedbackStyle.Heavy);
  await Haptics.notificationAsync(Haptics.NotificationFeedbackType.Error);
  await Haptics.selectionAsync();
  await Haptics.performAndroidHapticsAsync(Haptics.AndroidHaptics.Confirm);
};

const App = (): React.JSX.Element => {
  const [recording, setRecording] = useState(true);

  useEffect(() => {
    if (recording) {
      void exercise().then(() => {
        setRecording(false);
      });
    } else {
      console.log("feedback resolved and recorder unmounted");
    }
  }, [recording]);

  return <View>{recording ? <Recorder /> : null}</View>;
};

registerRootComponent(App);
