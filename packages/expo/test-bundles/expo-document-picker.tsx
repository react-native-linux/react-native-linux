import "./install-whatwg-url.ts";
import * as DocumentPicker from "expo-document-picker";
import { File, Paths } from "expo-file-system";
import { AppRegistry, Pressable } from "react-native";
import { useEffect } from "react";

const describeAsset = async (asset: DocumentPicker.DocumentPickerAsset): Promise<string> => {
  const copy = asset.uri.startsWith(`${Paths.cache.uri}DocumentPicker/`) ? "cached" : asset.uri;

  return `${asset.name}:${String(asset.size)}:${asset.mimeType ?? "unknown"}:${copy}:${await new File(asset.uri).text()}`;
};

// T3 Code's composer: pick several files into the cache and read the copies, then dismiss the next chooser. The files
// come from `rnl_fake_portal`, with a space, a percent sign and non-ASCII in their names.
const exercise = async (): Promise<string> => {
  const picked = await DocumentPicker.getDocumentAsync({ copyToCacheDirectory: true, multiple: true });

  if (picked.canceled) {
    return "FAILED the first chooser was cancelled";
  }

  const assets = await Promise.all(picked.assets.map(describeAsset));
  const dismissed = await DocumentPicker.getDocumentAsync();

  return `${assets.join(" ")} canceled=${String(dismissed.canceled)}`;
};

const ExpoDocumentPickerApp = (): React.JSX.Element => {
  useEffect(() => {
    const report = async (): Promise<void> => {
      try {
        console.log(`expo-document-picker: ${await exercise()}`);
      } catch (error) {
        console.log(`expo-document-picker: FAILED ${error instanceof Error ? error.message : String(error)}`);
      }
    };

    void report();
  }, []);

  return (
    <Pressable
      onPress={() => {
        console.log("expo-document-picker: pressed");
      }}
      style={{ backgroundColor: "#101418", flex: 1 }}
    />
  );
};

AppRegistry.registerComponent("ExpoDocumentPickerApp", () => ExpoDocumentPickerApp);
AppRegistry.runApplication("ExpoDocumentPickerApp", { initialProps: {}, rootTag: 1 });
