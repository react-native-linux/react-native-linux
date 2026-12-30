import { Pressable, View } from "react-native";
import type { SharedContext } from "./blocks.tsx";
import type { parseTaskItem } from "./lex.ts";
import { useState } from "react";

interface TaskItemProps {
  readonly context: SharedContext;
  readonly index: number;
  readonly renderContent: (checked: boolean) => React.ReactNode;
  readonly task: NonNullable<ReturnType<typeof parseTaskItem>>;
}
const CHECK = { border: 2, boxBorder: 1.5, half: 2, height: 0.55, min: 0, width: 0.3 } as const;

const TaskItem = ({ context, index, renderContent, task: { checked, text } }: TaskItemProps): React.ReactNode => {
  const { list, taskList } = context.style;
  const size = taskList.checkboxSize;
  const [state, setState] = useState({ checked, isChecked: checked, text });
  const current = state.checked === checked && state.text === text ? state : { checked, isChecked: checked, text };
  if (current !== state) {
    setState(current);
  }
  const onPress = (): void => {
    setState({ checked, isChecked: !current.isChecked, text });
    context.pressHandlers.current.onTaskListItemPress?.({ checked: !current.isChecked, index, text });
  };
  return (
    <View style={{ flexDirection: "row" }}>
      <Pressable
        accessibilityLabel={text}
        accessibilityRole="checkbox"
        accessibilityState={{ checked: current.isChecked, disabled: !context.enableTaskListItemToggle }}
        disabled={!context.enableTaskListItemToggle}
        onPress={onPress}
        style={{
          alignItems: "center",
          backgroundColor: current.isChecked ? taskList.checkedColor : "transparent",
          borderColor: current.isChecked ? taskList.checkedColor : taskList.borderColor,
          borderRadius: taskList.checkboxBorderRadius,
          borderWidth: CHECK.boxBorder,
          height: size,
          justifyContent: "center",
          marginRight: list.gapWidth,
          marginTop: Math.max(CHECK.min, Math.round(((list.lineHeight ?? size) - size) / CHECK.half)),
          width: size,
        }}
      >
        {current.isChecked ? (
          <View
            style={{
              borderBottomWidth: CHECK.border,
              borderColor: taskList.checkmarkColor,
              borderRightWidth: CHECK.border,
              height: Math.round(size * CHECK.height),
              transform: [{ translateY: -1 }, { rotate: "45deg" }],
              width: Math.round(size * CHECK.width),
            }}
          />
        ) : null}
      </Pressable>
      <View style={{ flexShrink: 1 }}>{renderContent(current.isChecked)}</View>
    </View>
  );
};

export { TaskItem };
