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
      {/* Reapply after resize replaces the parent workspace options (#906). */}
      <NativeStackScreenOptions optionsVersion={width} options={{ headerShown: false }} />
      <WorkspaceEmptyDetail
        onAddConnection={props.hasConnections ? undefined : props.onAddConnection}
        onStartNewTask={props.onStartNewTask}
      />
    </>
  );
}
