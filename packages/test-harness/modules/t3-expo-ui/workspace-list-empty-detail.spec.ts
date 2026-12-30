import { describe, expect, it, vi } from "vitest";

vi.mock("react-native", () => ({ useWindowDimensions: (): { width: number } => ({ width: 800 }) }));
vi.mock("../../../native/StackHeader", () => ({ NativeStackScreenOptions: "header" }));
vi.mock("../WorkspaceEmptyDetail", () => ({ WorkspaceEmptyDetail: "detail" }));

const { WorkspaceListEmptyDetail: renderDetail } = await vi.importActual<{
  WorkspaceListEmptyDetail: (props: {
    hasConnections: boolean;
    onAddConnection: () => void;
    onStartNewTask: () => void;
  }) => unknown;
}>("./src/features/layout/workspace/WorkspaceListEmptyDetail.linux.tsx");

describe("the Linux workspace detail", () => {
  it.each([false, true])("offers an environment only when unpaired (hasConnections=%s)", (hasConnections) => {
    const onAddConnection = vi.fn();
    const onStartNewTask = vi.fn();
    const detail = renderDetail({ hasConnections, onAddConnection, onStartNewTask });

    expect(detail).toHaveProperty("props.children[1].props.onStartNewTask", onStartNewTask);
    const addConnection = "props.children[1].props.onAddConnection";
    if (hasConnections) {
      expect(detail).not.toHaveProperty(addConnection, onAddConnection);
    } else {
      expect(detail).toHaveProperty(addConnection, onAddConnection);
    }
  });
});
