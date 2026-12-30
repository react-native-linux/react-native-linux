import { AppRegistry, View } from "react-native";
import DocumentScanner, { ResponseType, ScanDocumentResponseStatus } from "react-native-document-scanner-plugin";
import { useEffect } from "react";

const App = (): React.JSX.Element => {
  useEffect(() => {
    console.log(`scanner enums ${ResponseType.Base64} ${ResponseType.ImageFilePath} ${ScanDocumentResponseStatus.Cancel} ${ScanDocumentResponseStatus.Success}`);
    void DocumentScanner.scanDocument({ maxNumDocuments: 1 }).then(
      () => console.error("unexpected scan"),
      (error) => console.log(`scan rejected ${error.code} ${error.message}`),
    );
  }, []);

  return <View />;
};

AppRegistry.registerComponent("DocumentScannerTest", () => App);
AppRegistry.runApplication("DocumentScannerTest", { initialProps: {}, rootTag: 1 });
