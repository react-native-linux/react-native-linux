import type { MenuAction } from "@react-native-menu/menu";

import type { AppBarMenu } from "./AppBar.types";
import { IconButton } from "./IconButton";
import { Menu } from "./Menu";
import { findAppBarMenuItem, menuActionsFromAppBarItems } from "./menuActionItems";

// The Linux menu draws no icons and warns about each one it is handed.
const withoutImages = ({ image: _image, subactions, ...action }: MenuAction): MenuAction =>
  subactions ? { ...action, subactions: subactions.map(withoutImages) } : action;

/** A header menu as T3 Code's Android bar builds one; the Linux header draws no native toolbar menu. */
export function createNativeHeaderMenu(menu: AppBarMenu) {
  return (
    <Menu
      key={menu.title}
      title={menu.status ?? menu.title}
      actions={menuActionsFromAppBarItems(menu.items).map(withoutImages)}
      onPressAction={({ nativeEvent }) => findAppBarMenuItem(menu.items, nativeEvent.event)?.onPress()}
    >
      <IconButton
        accessibilityLabel={menu.title}
        icon={typeof menu.icon === "string" ? menu.icon : menu.icon.ios}
      />
    </Menu>
  );
}
