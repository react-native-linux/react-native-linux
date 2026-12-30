import { AppRegistry, View } from "react-native";
import Share from "react-native-share";
import { useEffect } from "react";

const App = (): React.JSX.Element => {
  useEffect(() => {
    console.log(`share social ${Share.Social.EMAIL}`);
    void Share.open({ title: "Game", message: "Puzzle", url: "https://example.org/shared/123", failOnCancel: false }).then(
      () => console.error("unexpected share"),
      (error: unknown) => console.log(`share rejected ${error instanceof Error ? error.message : String(error)}`),
    );
  }, []);

  return <View />;
};

AppRegistry.registerComponent("ShareTest", () => App);
AppRegistry.runApplication("ShareTest", { initialProps: {}, rootTag: 1 });
