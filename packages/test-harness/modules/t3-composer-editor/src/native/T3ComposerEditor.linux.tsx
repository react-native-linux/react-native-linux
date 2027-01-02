import { useImperativeHandle, useRef } from "react";
import { TextInput, View, type KeyDownEvent, type TextInputInstance } from "react-native";

import { FONT_FAMILIES } from "../lib/fontFamilies";
import { useScaledTextRole } from "../features/settings/appearance/useScaledTextRole";
import type { ComposerEditorProps } from "./T3ComposerEditor.types";

// react-native-linux: the platform's TextInput, so chips stay source text (react-native-linux#694)
// and expo-paste-input, which has no Linux view, is left out. Return follows the Android view's
// returnSubmission rules: the field itself inserts the line break of a modified Return.
export function ComposerEditor({
  ref,
  skills: _skills,
  selection,
  onPasteImages: _onPasteImages,
  onPasteText: _onPasteText,
  style,
  textStyle,
  contentInsetVertical = 0,
  singleLineCentered: _singleLineCentered,
  enterBehavior = "send",
  readResetGeneration: _readResetGeneration,
  readOnly = false,
  onContentSizeChange,
  onSelectionChange,
  onSubmit,
  ...props
}: ComposerEditorProps) {
  const inputRef = useRef<TextInputInstance>(null);
  const bodyText = useScaledTextRole("body");
  const fontFamily = FONT_FAMILIES.regular;
  const editable = (props.editable ?? true) && !readOnly;
  const returnSends = enterBehavior === "send";

  useImperativeHandle(
    ref,
    () => ({
      focus: () => inputRef.current?.focus(),
      blur: () => inputRef.current?.blur(),
      setSelection: (nextSelection) =>
        inputRef.current?.setSelection(nextSelection.start, nextSelection.end),
      flushPendingInput: async () => {},
    }),
    [],
  );

  const handleKeyDown = ({ nativeEvent: key }: KeyDownEvent) => {
    if (onSubmit === undefined || !editable || key.key !== "Enter") return;
    if (key.isComposing === true || key.repeat || key.altKey || key.metaKey) return;
    if (!returnSends) {
      if (key.ctrlKey) onSubmit(key.shiftKey);
      return;
    }
    if (!key.shiftKey) onSubmit(key.ctrlKey);
  };

  return (
    <View style={[{ minHeight: 0 }, style]}>
      <TextInput
        ref={inputRef}
        {...props}
        readOnly={readOnly}
        selection={selection}
        submitBehavior={returnSends && onSubmit !== undefined ? "submit" : "newline"}
        onKeyDown={handleKeyDown}
        onSelectionChange={(event) => onSelectionChange?.(event.nativeEvent.selection)}
        onContentSizeChange={(event) => onContentSizeChange?.(event.nativeEvent.contentSize)}
        multiline={props.multiline ?? true}
        placeholderTextColorClassName={"accent-placeholder"}
        className="text-foreground"
        style={[
          {
            flex: 1,
            minHeight: 0,
            fontFamily,
            ...bodyText,
            paddingVertical: contentInsetVertical,
          },
          textStyle,
        ]}
      />
    </View>
  );
}

export type {
  ComposerEditorHandle,
  ComposerEditorProps,
  ComposerEditorSelection,
  ComposerTextPaste,
} from "./T3ComposerEditor.types";
