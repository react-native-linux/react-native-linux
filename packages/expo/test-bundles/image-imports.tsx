import * as ImagePicker from "expo-image-picker";
import { FlipType, ImageManipulator, SaveFormat, manipulateAsync } from "expo-image-manipulator";
import { View } from "react-native";
import { registerRootComponent } from "expo";
import { useEffect } from "react";

const check = async (): Promise<void> => {
  const camera = await ImagePicker.getCameraPermissionsAsync();
  const library = await ImagePicker.getMediaLibraryPermissionsAsync();
  const pending = await ImagePicker.getPendingResultAsync();
  console.log(`permissions ${camera.granted} ${camera.canAskAgain} ${library.granted} ${library.canAskAgain} ${pending}`);
  const requestedCamera = await ImagePicker.requestCameraPermissionsAsync();
  const requestedLibrary = await ImagePicker.requestMediaLibraryPermissionsAsync();
  console.log(`requests ${requestedCamera.status} ${requestedCamera.canAskAgain} ${requestedLibrary.status} ${requestedLibrary.canAskAgain}`);
  const enums = [ImagePicker.PermissionStatus, ImagePicker.MediaTypeOptions, ImagePicker.CameraType, ImagePicker.VideoExportPreset, ImagePicker.UIImagePickerControllerQualityType, ImagePicker.UIImagePickerPresentationStyle, ImagePicker.UIImagePickerPreferredAssetRepresentationMode, SaveFormat, FlipType];
  console.log(`image enums ${enums.every((item) => Object.keys(item).length > 0)}`);
  for (const action of [
    ImagePicker.launchCameraAsync,
    ImagePicker.launchImageLibraryAsync,
    () => ImageManipulator.manipulate("file:///sample.png"),
    () => manipulateAsync("file:///sample.png"),
  ]) {
    try {
      await action();
      console.error("unexpected image operation");
    } catch (error) {
      if (error instanceof Error && "code" in error) {
        console.log(`rejected ${error.code} ${error.message}`);
      } else {
        console.error("unexpected error", String(error));
      }
    }
  }
  console.log("imports checked");
};

const App = (): React.JSX.Element => {
  const [camera] = ImagePicker.useCameraPermissions();
  const [library] = ImagePicker.useMediaLibraryPermissions();

  useEffect(() => {
    if (camera && library) {
      console.log(`hooks ${camera.status} ${library.status}`);
      void check();
    }
  }, [camera, library]);

  return <View />;
};

registerRootComponent(App);
