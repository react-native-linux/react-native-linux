import { createElement, useEffect, useRef } from "react";
import type { ComponentProps } from "react";
import type { Modal as ModalComponent } from "react-native";

// oxlint-disable-next-line import/no-commonjs, typescript/no-require-imports, typescript/no-var-requires, unicorn/prefer-module -- Upstream's component, which the overlay does not redirect from this file.
const UpstreamModal: typeof ModalComponent = require("react-native/Libraries/Modal/Modal").default;

const NO_FRAME = 0;

/**
 * Upstream calls `onDismiss` on iOS only. Here it is called once `visible` turns false, from the second animation
 * frame after the commit that takes the modal out. An unmount calls nothing, as on iOS (ADR-0005).
 */
const Modal = (props: ComponentProps<typeof ModalComponent>): React.JSX.Element => {
  const isVisible = props.visible ?? true;
  const wasVisible = useRef(false);
  const onDismiss = useRef(props.onDismiss);

  useEffect(() => {
    onDismiss.current = props.onDismiss;
  });
  useEffect(() => {
    let frame = NO_FRAME;

    if (wasVisible.current && !isVisible) {
      frame = requestAnimationFrame((): void => {
        frame = requestAnimationFrame((): void => onDismiss.current?.());
      });
    }
    wasVisible.current = isVisible;

    return (): void => cancelAnimationFrame(frame);
  }, [isVisible]);

  return createElement(UpstreamModal, props);
};

export default Modal;
