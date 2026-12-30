import "expo-sqlite/localStorage/install";
import { AppRegistry, TurboModuleRegistry, View } from "react-native";
import { defaultDatabaseDirectory, openDatabaseAsync } from "expo-sqlite";
import type { TurboModule } from "react-native";
import { Storage } from "expo-sqlite/kv-store";
import { useEffect } from "react";

interface DevSettingsSpec extends TurboModule {
  readonly reload: () => void;
}

const exercise = async (): Promise<boolean> => {
  const database = await openDatabaseAsync("preferences.db");
  const select = "SELECT value FROM preferences WHERE id = ?";
  const largeValue = "雪".repeat(64 * 1024);

  try {
    console.log(`expo-sqlite: directory=${defaultDatabaseDirectory.slice(defaultDatabaseDirectory.indexOf("/data/"))}`);
    await database.execAsync("PRAGMA journal_mode = WAL; PRAGMA foreign_keys = ON;");
    const schema = await database.getFirstAsync<{ user_version: number }>("PRAGMA user_version");

    if (schema?.user_version === 0) {
      await database.withExclusiveTransactionAsync(async (transaction) => {
        await transaction.execAsync(
          "CREATE TABLE preferences (id INTEGER PRIMARY KEY, value TEXT NOT NULL); PRAGMA user_version = 1;",
        );
      });
      await database.withExclusiveTransactionAsync(async (transaction) => {
        await transaction.runAsync("INSERT INTO preferences VALUES (?, ?)", 1, "dark");
        await transaction.runAsync("INSERT INTO preferences VALUES (?, ?)", 2, "large");
        const inside = transaction.getFirstSync<{ value: string }>(select, 1);
        const outside = database.getFirstSync(select, 1);

        console.log(`expo-sqlite: sync inside exclusive=${inside?.value} outside=${JSON.stringify(outside)}`);
        localStorage.setItem("theme", "dark");
      });

      const rollback = new Error("rollback");

      try {
        await database.withTransactionAsync(async () => {
          const update = await database.runAsync("UPDATE preferences SET value = ?", "discard");

          console.log(`expo-sqlite: rolling back changes=${update.changes}`);
          throw rollback;
        });
      } catch (error) {
        if (error !== rollback) {
          throw error;
        }
      }

      const statement = await database.prepareAsync(select);

      try {
        const result = await statement.executeAsync<{ value: string }>(1);
        const row = await result.getFirstAsync();

        console.log(`expo-sqlite: after rollback=${row?.value}`);
      } finally {
        await statement.finalizeAsync();
      }

      await Storage.multiSet([
        ["empty", ""],
        ["obsolete", "old"],
      ]);
      await Storage.multiRemove(["obsolete"]);
      await Storage.setItem("large", largeValue);
      console.log(`expo-sqlite: stored theme=${await Storage.getItem("theme")} keys=${localStorage.length}`);
    } else {
      const rows = await database.getAllAsync<{ value: string }>("SELECT value FROM preferences ORDER BY id");
      const values = await Storage.multiGet(["theme", "empty", "obsolete"]);

      console.log(`expo-sqlite: schema=${schema?.user_version} rows=${JSON.stringify(rows)}`);
      console.log(`expo-sqlite: kv-store=${JSON.stringify(values)} localStorage=${localStorage.getItem("theme")}`);
      console.log(`expo-sqlite: large=${String(localStorage.getItem("large") === largeValue)}`);
      await Storage.removeItem("large");
      localStorage.removeItem("empty");
      console.log(`expo-sqlite: remaining=${localStorage.key(0)} keys=${JSON.stringify(await Storage.getAllKeys())}`);
      localStorage.clear();
      console.log(`expo-sqlite: cleared=${String(await Storage.getItem("theme"))}`);
    }

    return schema?.user_version === 0;
  } finally {
    await database.closeAsync();
    await Storage.close();
  }
};

const ExpoSQLiteApp = (): React.JSX.Element => {
  useEffect(() => {
    exercise().then(
      (reload) => {
        if (reload) {
          TurboModuleRegistry.getEnforcing<DevSettingsSpec>("DevSettings").reload();
        } else {
          console.log("expo-sqlite: restored");
        }
      },
      (error: unknown) => {
        console.log(`expo-sqlite: FAILED ${String(error)}`);
      },
    );
  }, []);

  return <View />;
};

AppRegistry.registerComponent("ExpoSQLite", () => ExpoSQLiteApp);
AppRegistry.runApplication("ExpoSQLite", { initialProps: {}, rootTag: 1 });
