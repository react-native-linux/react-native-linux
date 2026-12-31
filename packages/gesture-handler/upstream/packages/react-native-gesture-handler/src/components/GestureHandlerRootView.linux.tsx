import * as React from 'react';
import { PropsWithChildren } from 'react';
import { View, ViewProps, StyleSheet } from 'react-native';
import GestureHandlerRootViewContext from '../GestureHandlerRootViewContext';
import {
  isLinuxContactClaimed,
  isLinuxResponderClaimed,
  releaseLinuxContacts,
  RootPointerEvent,
  routeLinuxPointerEvent,
} from '../web/tools/LinuxPointerRouter';

interface SwitchChangeEvent {
  nativeEvent: { value?: unknown };
  stopPropagation(): void;
}

export interface GestureHandlerRootViewProps
  extends PropsWithChildren<ViewProps> {}

// View declares no onChange, which a Switch below the root bubbles.
const changeCapture: object = {
  onChangeCapture: (event: SwitchChangeEvent) => {
    if (
      isLinuxContactClaimed() &&
      typeof event.nativeEvent.value === 'boolean'
    ) {
      event.stopPropagation();
    }
  },
};

// The capture phase sees every pointer event under the root before any child handles it, which is where the web
// engine's views would have received theirs.
export default function GestureHandlerRootView({
  style,
  ...rest
}: GestureHandlerRootViewProps) {
  return (
    <GestureHandlerRootViewContext.Provider value>
      <View
        style={style ?? styles.container}
        onPointerDownCapture={(event: RootPointerEvent) =>
          routeLinuxPointerEvent('pointerdown', event)
        }
        onPointerMoveCapture={(event: RootPointerEvent) =>
          routeLinuxPointerEvent('pointermove', event)
        }
        onPointerUpCapture={(event: RootPointerEvent) =>
          routeLinuxPointerEvent('pointerup', event)
        }
        onPointerCancelCapture={(event: RootPointerEvent) =>
          routeLinuxPointerEvent('pointercancel', event)
        }
        onMoveShouldSetResponderCapture={isLinuxResponderClaimed}
        onClickCapture={(event) => {
          // A click from the keyboard carries no pointerType and belongs to no contact.
          if (isLinuxContactClaimed() && 'pointerType' in event.nativeEvent) {
            event.stopPropagation();
          }
        }}
        {...changeCapture}
        onTouchEndCapture={(event) =>
          releaseLinuxContacts(event.nativeEvent.touches.length)
        }
        onTouchCancelCapture={(event) =>
          releaseLinuxContacts(event.nativeEvent.touches.length)
        }
        onResponderTerminationRequest={() => false}
        {...rest}
      />
    </GestureHandlerRootViewContext.Provider>
  );
}

const styles = StyleSheet.create({
  container: { flex: 1 },
});
