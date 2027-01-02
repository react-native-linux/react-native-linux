// What an app does in `Modal.onDismiss` (#1109) must survive the focus going back to what opened the modal: the
// first modal's handler focuses a field, and the second one's opens another modal, whose own closing returns the
// focus to the control that opened the second.
import { useRef, useState } from "react";
import { AppRegistry, Modal, Pressable, TextInput, View } from "react-native";

const log = (line: string): void => {
  console.log(`modal-dismiss-focus: ${line}`);
};

type ControlProps = { readonly name: string; readonly onPress?: () => void };

const Control = ({ name, onPress }: ControlProps): React.JSX.Element => (
  <Pressable onFocus={() => log(`focus ${name}`)} onPress={onPress} style={{ height: 48 }} />
);

const App = (): React.JSX.Element => {
  const field = useRef<TextInput>(null);
  const [open, setOpen] = useState<"none" | "fill" | "chain" | "next">("none");
  const close = (): void => setOpen("none");

  return (
    <View style={{ backgroundColor: "#1e2430", flex: 1 }}>
      <Control name="fill" onPress={() => setOpen("fill")} />
      <TextInput
        onBlur={() => log("blur field")}
        onChangeText={(text) => log(`typed ${text}`)}
        onFocus={() => log("focus field")}
        ref={field}
        style={{ backgroundColor: "#ffffff", height: 40, margin: 8, width: 300 }}
      />
      <Control name="chain" onPress={() => setOpen("chain")} />
      <Modal onDismiss={() => field.current?.focus()} onRequestClose={close} visible={open === "fill"}>
        <Control name="in fill" />
      </Modal>
      <Modal onDismiss={() => setOpen("next")} onRequestClose={close} visible={open === "chain"}>
        <Control name="in chain" />
      </Modal>
      <Modal onRequestClose={close} visible={open === "next"}>
        <Control name="in next" />
      </Modal>
    </View>
  );
};

AppRegistry.registerComponent("ModalDismissFocus", () => App);
AppRegistry.runApplication("ModalDismissFocus", { initialProps: {}, rootTag: 1 });
log("committed");
