import { Text } from "react-native";

export default function Saved() {
  return <Text style={{ padding: 16 }} onLayout={() => console.log("router: saved")}>Saved messages</Text>;
}
