import { CalendarIdentifier, Weekday, getCalendars, getLocales, useCalendars, useLocales } from "expo-localization";
import { useEffect, useState } from "react";
import { View } from "react-native";
import { registerRootComponent } from "expo";

const Settings = (): null => {
  const [locale] = useLocales();
  const [calendar] = useCalendars();

  useEffect(() => {
    const [current] = getLocales();
    const [today] = getCalendars();
    console.log(`locale ${locale.languageTag} ${current.languageCode} ${current.regionCode} ${locale.textDirection}`);
    console.log(`calendar ${String(calendar.calendar === CalendarIdentifier.GREGORY)} ${today.calendar} ${today.firstWeekday} ${String(calendar.firstWeekday === Weekday.MONDAY)} ${today.uses24hourClock}`);
  }, [calendar, locale]);

  return null;
};

const App = (): React.JSX.Element => {
  const [mounted, setMounted] = useState(true);

  useEffect(() => {
    if (mounted) {
      setMounted(false);
    } else {
      console.log("locale subscriptions removed");
    }
  }, [mounted]);

  return <View>{mounted ? <Settings /> : null}</View>;
};

registerRootComponent(App);
