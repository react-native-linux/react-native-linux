import { Pressable, View } from "react-native";
import type { MarkdownHandlers } from "./slots.ts";
import type { ResolvedStyle } from "./styles.ts";
import type { parseTaskItem } from "./lex.ts";
import { useState } from "react";

interface TaskItemProps {
  readonly context: { readonly callbacks: { readonly current: MarkdownHandlers }; readonly style: ResolvedStyle };
  readonly index: number;
  readonly renderContent: (checked: boolean) => React.ReactNode;
  readonly task: NonNullable<ReturnType<typeof parseTaskItem>>;
}

const BOX = { border: 1.5, checkBorder: 2, checkH: 0.55, checkW: 0.3, fallback: 14, half: 2, min: 0 } as const;

const TaskItem = ({ context, index, renderContent, task: { checked, text } }: TaskItemProps): React.ReactNode => {
  const { list, taskList } = context.style;
  const [override, setOverride] = useState<{ readonly base: boolean; readonly value: boolean } | null>(null);
  const isChecked = override?.base === checked ? override.value : checked;
  const size = taskList.checkboxSize ?? BOX.fallback;
  const disabled = context.callbacks.current.enableTaskListItemToggle === false;
  const box = {
    alignItems: "center" as const,
    backgroundColor: isChecked ? taskList.checkedColor : "transparent",
    borderColor: isChecked ? taskList.checkedColor : taskList.borderColor,
    borderRadius: taskList.checkboxBorderRadius,
    borderWidth: BOX.border,
    height: size,
    justifyContent: "center" as const,
    marginRight: list.gapWidth,
    marginTop: Math.max(BOX.min, Math.round(((list.lineHeight ?? size) - size) / BOX.half)),
    width: size,
  };
  const check = {
    borderBottomWidth: BOX.checkBorder,
    borderColor: taskList.checkmarkColor,
    borderRightWidth: BOX.checkBorder,
    height: Math.round(size * BOX.checkH),
    transform: [{ translateY: -1 }, { rotate: "45deg" }],
    width: Math.round(size * BOX.checkW),
  };
  return (
    <View style={{ flexDirection: "row" }}>
      <Pressable
        accessibilityLabel={text}
        accessibilityRole="checkbox"
        accessibilityState={{ checked: isChecked, disabled }}
        disabled={disabled}
        onPress={(): void => {
          setOverride({ base: checked, value: !isChecked });
          context.callbacks.current.onTaskListItemPress?.({ checked: !isChecked, index, text });
        }}
        style={box}
      >
        {isChecked ? <View style={check} /> : null}
      </Pressable>
      <View style={{ flexShrink: 1 }}>{renderContent(isChecked)}</View>
    </View>
  );
};

export { TaskItem };
