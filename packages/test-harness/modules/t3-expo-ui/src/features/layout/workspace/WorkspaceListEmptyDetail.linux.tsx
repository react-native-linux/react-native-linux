import { useWindowDimensions } from "react-native";

import { NativeStackScreenOptions } from "../../../native/StackHeader";
import { WorkspaceEmptyDetail } from "../WorkspaceEmptyDetail";

export function WorkspaceListEmptyDetail(props: {
  readonly hasConnections: boolean;
  readonly onAddConnection: () => void;
  readonly onStartNewTask: () => void;
}) {
  const { width } = useWindowDimensions();
  return (
    <>
      <NativeStackScreenOptions optionsVersion={width} options={{ title: "", headerTitle: "", headerShown: false }} />
      <WorkspaceEmptyDetail onStartNewTask={props.onStartNewTask} />
    </>
  );
}
