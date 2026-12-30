import { describe, expect, it, vi } from "vitest";

vi.mock("react-native", () => ({ useWindowDimensions: (): { width: number } => ({ width: 800 }) }));
vi.mock("../../../native/StackHeader", () => ({ NativeStackScreenOptions: "header" }));
vi.mock("../WorkspaceEmptyDetail", () => ({ WorkspaceEmptyDetail: "detail" }));

const { WorkspaceListEmptyDetail: renderDetail } = await vi.importActual<{
  WorkspaceListEmptyDetail: (props: {
    hasConnections: boolean;
    onAddConnection: () => void;
    onStartNewTask: () => void;
  }) => { props: { children: readonly { props: Record<string, unknown> }[] } };
}>("./src/features/layout/workspace/WorkspaceListEmptyDetail.linux.tsx");

describe("the Linux workspace detail", () => {
  it.each([false, true])("offers an environment only when unpaired (hasConnections=%s)", (hasConnections) => {
    const onAddConnection = vi.fn();
    const onStartNewTask = vi.fn();
    const [header, detail] = renderDetail({ hasConnections, onAddConnection, onStartNewTask }).props.children;

    expect(header?.props).toMatchObject({ options: { headerShown: false }, optionsVersion: 800 });
    expect(detail?.props["onStartNewTask"]).toBe(onStartNewTask);
    const addConnection = detail?.props["onAddConnection"];
    if (hasConnections) {
      expect(addConnection).toBeUndefined();
    } else {
      expect(addConnection).toBe(onAddConnection);
    }
  });
});
