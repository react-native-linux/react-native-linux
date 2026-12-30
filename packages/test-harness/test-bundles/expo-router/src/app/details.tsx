import { Text } from "react-native";

export default function Details() {
  return <Text style={{ padding: 16 }} onLayout={() => console.log("router: details")}>Message details</Text>;
}
