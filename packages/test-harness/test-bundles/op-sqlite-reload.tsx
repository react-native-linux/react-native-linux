import { SqliteClient } from "@effect/sql-sqlite-react-native";
import * as SqlClient from "effect/sql/SqlClient";
import * as Effect from "effect/Effect";
import { AppRegistry, Text, TurboModuleRegistry } from "react-native";
import type { TurboModule } from "react-native";

interface DevSettingsSpec extends TurboModule {
  readonly reload: () => void;
}

interface SavedInstanceRow {
  readonly instance: number;
}

const database = "op-sqlite-reload.db";
const report = (line: string): void => console.log(`op-sqlite: ${line}`);

const provePersistence = Effect.scoped(
  Effect.gen(function* () {
    const sql = yield* SqlClient.SqlClient;
    yield* sql`CREATE TABLE IF NOT EXISTS instances (instance INTEGER PRIMARY KEY NOT NULL)`;
    const savedRows = yield* sql<SavedInstanceRow>`SELECT instance FROM instances ORDER BY instance`;

    if (savedRows.length === 0) {
      yield* sql`INSERT INTO instances (instance) VALUES (1)`;

      return { instance: 1, previous: [] };
    }

    if (savedRows.length === 1 && savedRows[0]?.instance === 1) {
      return { instance: 2, previous: [1] };
    }

    throw new Error(`unexpected persisted rows ${JSON.stringify(savedRows)}`);
  }).pipe(Effect.provide(SqliteClient.layer({ filename: database }))),
);

const runPersistenceProof = async (): Promise<void> => {
  let reloadStarted = false;

  try {
    const { instance, previous } = await Effect.runPromise(provePersistence);

    if (instance === 1 && previous.length === 0) {
      report(`instance ${String(instance)} read [] count 1`);
      TurboModuleRegistry.getEnforcing<DevSettingsSpec>("DevSettings").reload();
      reloadStarted = true;
      return;
    }

    if (instance !== 2 || previous.length !== 1 || previous[0] !== 1) {
      throw new Error(`unexpected persisted rows ${JSON.stringify(previous)}`);
    }

    report(`instance ${String(instance)} read ${JSON.stringify(previous)} count 1`);
  } catch (error: unknown) {
    report(`FAILED ${error instanceof Error ? error.message : String(error)}`);
  } finally {
    if (!reloadStarted) {
      report("complete");
    }
  }
};

const OpSQLiteReloadApp = (): React.JSX.Element => <Text>op-sqlite persistence reload</Text>;

AppRegistry.registerComponent("OpSQLiteReload", () => OpSQLiteReloadApp);
AppRegistry.runApplication("OpSQLiteReload", { initialProps: {}, rootTag: 1 });
report("ready");
void runPersistenceProof();
