// `Modal.onDismiss` (#1109), driven by the modal itself: its first `onShow` closes it and reopens it on the next
// frame, which is no dismissal, and its second closes it for good, which is one.
import { useRef, useState } from "react";
import { AppRegistry, Modal, View } from "react-native";

let shows = 0;
let dismissals = 0;

const log = (line: string): void => {
  console.log(`modal-dismiss: ${line}`);
};

const App = (): React.JSX.Element => {
  const [isOpen, setIsOpen] = useState(true);
  const modal = useRef<View>(null);

  return (
    <View style={{ backgroundColor: "#1e2430", flex: 1 }}>
      <Modal
        onDismiss={() => {
          dismissals += 1;
          log(`dismiss ${String(dismissals)}`);
        }}
        onShow={() => {
          shows += 1;
          log(`show ${String(shows)}${modal.current === null ? " without a ref" : ""}`);
          setIsOpen(false);
          if (shows === 1) {
            requestAnimationFrame(() => setIsOpen(true));
          }
        }}
        ref={modal}
        visible={isOpen}
      >
        <View style={{ backgroundColor: "#3b82f6", flex: 1 }} />
      </Modal>
    </View>
  );
};

AppRegistry.registerComponent("ModalDismiss", () => App);
AppRegistry.runApplication("ModalDismiss", { initialProps: {}, rootTag: 1 });
log("committed");
