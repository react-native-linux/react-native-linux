import { createNavigatorFactory } from "@react-navigation/native";
import { createNativeStackNavigator } from "@react-navigation/native-stack";
import type { ComponentProps } from "react";

import { HeaderBackVisibleContext } from "./NativeHeaderToolbar";

const { Navigator } = createNativeStackNavigator();

function LinuxStackNavigator({ screenLayout, ...props }: ComponentProps<typeof Navigator>) {
  return (
    <Navigator
      {...props}
      screenLayout={(layout) => (
        <HeaderBackVisibleContext value={layout.options.headerBackVisible !== false}>
          {screenLayout ? screenLayout(layout) : layout.children}
        </HeaderBackVisibleContext>
      )}
    />
  );
}

export const createV5StackNavigator = createNavigatorFactory(LinuxStackNavigator);
