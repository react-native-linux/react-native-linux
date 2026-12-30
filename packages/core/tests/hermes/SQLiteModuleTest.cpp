#include "ExpoSQLite.h"
#include "OnJavaScriptThread.h"
#include "ReactHost.h"
#include "StubMessageQueue.h"

#include <cxxreact/JSBigString.h>
#include <filesystem>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <unistd.h>

namespace react_native_linux {
namespace {

/**
 * The native calls upstream expo-sqlite 58's JavaScript makes for what T3 Code calls, in its order and with its
 * argument shapes: `createTurboModuleToExpoProxy` spreads `getConstants()` onto the module, `openDatabaseAsync`
 * ensures the directory, constructs a `NativeDatabase` and awaits `initAsync`, every query prepares a fresh
 * `NativeStatement`, runs it with `normalizeParams`' `(values, blobValues, shouldPassAsArray)` and finalizes it, and
 * `withExclusiveTransactionAsync` opens a second connection to the same path. The helpers with a rest parameter
 * are `async function`s because this Hermes resumes the caller of an async arrow with one too early (#659).
 */
constexpr char kUpstreamCalls[] = R"JAVASCRIPT(
var module = globalThis.nativeModuleProxy.ExpoSQLite;
var ExpoSQLite = {
  ...module.getConstants(),
  ensureDatabasePathExistsAsync: module.ensureDatabasePathExistsAsync,
  ensureDatabasePathExistsSync: module.ensureDatabasePathExistsSync,
};
var trace = [];

var openDatabaseSync = (path = ':memory:') => {
  ExpoSQLite.ensureDatabasePathExistsSync(path);
  const database = new ExpoSQLite.NativeDatabase(path, {});
  database.initSync();
  return database;
};
var prepareSync = (database, source) => {
  const statement = new ExpoSQLite.NativeStatement();
  database.prepareSync(statement, source);
  return statement;
};
var openDatabaseAsync = async (name) => {
  const databasePath = `${ExpoSQLite.defaultDatabaseDirectory}/${name}`;
  await ExpoSQLite.ensureDatabasePathExistsAsync(databasePath);
  const database = new ExpoSQLite.NativeDatabase(databasePath, {});
  await database.initAsync();
  return database;
};
var prepareAsync = async (database, source) => {
  const statement = new ExpoSQLite.NativeStatement();
  await database.prepareAsync(statement, source);
  return statement;
};
var normalize = (params) => [Object.fromEntries(params.map((value, index) => [index, value])), {}, true];
var composeRow = (names, values) => Object.fromEntries(names.map((name, index) => [name, values[index]]));
async function runAsync(database, source, ...params) {
  const statement = await prepareAsync(database, source);
  try {
    const { lastInsertRowId, changes } = await statement.runAsync(database, ...normalize(params));
    return { lastInsertRowId, changes };
  } finally {
    await statement.finalizeAsync(database);
  }
}
async function getFirstAsync(database, source, ...params) {
  const statement = await prepareAsync(database, source);
  try {
    const { firstRowValues } = await statement.runAsync(database, ...normalize(params));
    const names = await statement.getColumnNamesAsync();
    const values = firstRowValues.length > 0 ? firstRowValues : await statement.stepAsync(database);
    return values == null ? null : composeRow(names, values);
  } finally {
    await statement.finalizeAsync(database);
  }
}
async function getAllAsync(database, source, ...params) {
  const statement = await prepareAsync(database, source);
  try {
    const { firstRowValues } = await statement.runAsync(database, ...normalize(params));
    if (firstRowValues.length === 0) {
      return [];
    }
    const names = await statement.getColumnNamesAsync();
    return [firstRowValues, ...(await statement.getAllAsync(database))].map((values) => composeRow(names, values));
  } finally {
    await statement.finalizeAsync(database);
  }
}
var withExclusiveTransactionAsync = async (database, task) => {
  const transaction = await openDatabaseAsync('module.db');
  try {
    await transaction.execAsync('BEGIN');
    await task(transaction);
    await transaction.execAsync('COMMIT');
  } catch (error) {
    await transaction.execAsync('ROLLBACK');
    throw error;
  } finally {
    await transaction.closeAsync();
  }
};
var recordRejection = (promise) => promise.then(() => trace.push('resolved'), (error) => trace.push(error.message));
var finish = (probe) =>
  probe()
    .catch((error) => trace.push(`FAILED ${error.message}`))
    .finally(() => {
      globalThis.sqliteTrace = trace.join(' | ');
    });
)JAVASCRIPT";

constexpr char kWriteProbe[] = R"JAVASCRIPT(
finish(async () => {
  const database = await openDatabaseAsync('module.db');
  await database.execAsync(
    'PRAGMA journal_mode = WAL; CREATE TABLE entries (id INTEGER PRIMARY KEY, label TEXT NOT NULL, note TEXT)');
  await withExclusiveTransactionAsync(database, async (transaction) => {
    trace.push(`in transaction ${await transaction.isInTransactionAsync()}`);
    const { lastInsertRowId, changes } = await runAsync(transaction, 'INSERT INTO entries (label) VALUES (?)', 'first');
    trace.push(`inserted ${lastInsertRowId} ${changes}`);
    await runAsync(transaction, 'INSERT INTO entries (label, note) VALUES (?, ?)', 'second', null);
  });
  await recordRejection(withExclusiveTransactionAsync(database, async (transaction) => {
    await runAsync(transaction, 'INSERT INTO entries (label) VALUES (?)', 'rolled back');
    await runAsync(transaction, 'INSERT INTO entries (label) VALUES (?)', null);
  }));
  trace.push(JSON.stringify(await getAllAsync(database, 'SELECT * FROM entries ORDER BY id')));
  trace.push(JSON.stringify(await getFirstAsync(database, 'SELECT label FROM entries WHERE id = ?', 2)));
  trace.push(JSON.stringify(await getFirstAsync(database, 'SELECT label FROM entries WHERE id = ?', 9)));
  trace.push(JSON.stringify(await getAllAsync(database, 'SELECT label FROM entries WHERE id = ?', 9)));
  trace.push(`in transaction ${await database.isInTransactionAsync()}`);

  const statement = await prepareAsync(database, 'SELECT ?');
  await recordRejection(Promise.resolve().then(() => statement.runAsync(database, { 0: new Uint8Array(1) }, {}, true)));
  await recordRejection(Promise.resolve().then(() => statement.runAsync(database, {}, { 0: new Uint8Array(1) }, true)));
  await recordRejection(statement.resetAsync(database));
  await statement.finalizeAsync(database);
  await recordRejection(statement.stepAsync(database));
  await recordRejection(Promise.resolve().then(() => database.prepareAsync({}, 'SELECT 1')));
  await recordRejection(Promise.resolve().then(() => new ExpoSQLite.NativeDatabase()));
  await recordRejection(Promise.resolve().then(() => new ExpoSQLite.NativeDatabase(':memory:', {}, new Uint8Array(1))));
  await recordRejection(Promise.resolve().then(
    () => new ExpoSQLite.NativeDatabase(':memory:', { enableChangeListener: true })));
  await recordRejection(Promise.resolve().then(() => new ExpoSQLite.NativeDatabase(
    ':memory:', { useNewConnection: true, finalizeUnusedStatementsBeforeClosing: true, enableChangeListener: false,
                  libSQLOptions: null }, undefined)));
  await database.closeAsync();
  await recordRejection(database.execAsync('SELECT 1'));
});
)JAVASCRIPT";

constexpr char kReadProbe[] = R"JAVASCRIPT(
finish(async () => {
  const database = await openDatabaseAsync('module.db');
  trace.push(JSON.stringify(await getAllAsync(database, 'SELECT label FROM entries ORDER BY id')));
  await database.closeAsync();
});
)JAVASCRIPT";

constexpr char kHeadlessProbe[] = R"JAVASCRIPT(
globalThis.sqliteTrace = String(ExpoSQLite.defaultDatabaseDirectory);
)JAVASCRIPT";

void loadProbe(ReactHost& reactHost, const char* probe, const char* name) {
    reactHost.loadScript(std::make_unique<facebook::react::JSBigStdString>(kUpstreamCalls), "SQLiteUpstreamCalls.js");
    reactHost.loadScript(std::make_unique<facebook::react::JSBigStdString>(probe), name);
}

/**
 * #638: `ExpoSQLite` driven exactly as upstream expo-sqlite's JavaScript drives it. Two transactions on their own
 * connection, one committed and one rolled back by a failed insert, rows composed from column names and values, the
 * first row of a match and of no match, and rejections for a value of an unsupported type and a BLOB, a reset that
 * resolves, a finalized statement, an object that is not a statement, a constructor without its path, serialized
 * bytes to deserialize, an enabled open option it does not support, and a closed database. A second host on the same
 * directory, which is what a reload is, reads back what the first committed.
 */
TEST(SQLiteModuleTest, UpstreamsCallsWriteInTransactionsAndTheNextInstanceReadsThemBack) {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / ("rnl-sqlite-module-test-" + std::to_string(::getpid()));

    std::filesystem::remove_all(directory);

    {
        ReactHost reactHost;

        reactHost.sqliteDatabases().setDirectory(directory.string());
        loadProbe(reactHost, kWriteProbe, "SQLiteWrite.js");

        EXPECT_EQ(awaitGlobalString(reactHost, "sqliteTrace"),
                  "in transaction true | inserted 1 1 | ExpoSQLite: NOT NULL constraint failed: entries.label | "
                  R"([{"id":1,"label":"first","note":null},{"id":2,"label":"second","note":null}] | )"
                  R"({"label":"second"} | null | [] | in transaction false | )"
                  "Exception in HostFunction: ExpoSQLite: parameter 0 is not a string, a number or null | "
                  "Exception in HostFunction: ExpoSQLite: BLOB parameters are not supported on Linux | resolved | "
                  "ExpoSQLite: the statement is finalized | "
                  "Exception in HostFunction: ExpoSQLite: not a NativeDatabase or a NativeStatement | "
                  "Exception in HostFunction: ExpoSQLite: argument 0 is missing | "
                  "Exception in HostFunction: ExpoSQLite: NativeDatabase: deserializing a database is not supported on "
                  "Linux | Exception in HostFunction: ExpoSQLite: NativeDatabase: the open option enableChangeListener "
                  "is not supported on Linux | resolved | ExpoSQLite: the database is closed");
        EXPECT_FALSE(reactHost.hasReportedFatalError());
    }

    ReactHost reloaded;

    reloaded.sqliteDatabases().setDirectory(directory.string());
    loadProbe(reloaded, kReadProbe, "SQLiteRead.js");

    EXPECT_EQ(awaitGlobalString(reloaded, "sqliteTrace"), R"([{"label":"first"},{"label":"second"}])");
    EXPECT_FALSE(reloaded.hasReportedFatalError());
    std::filesystem::remove_all(directory);
}

void expectProbe(const char* probe, const char* expected) {
    ReactHost reactHost;

    loadProbe(reactHost, probe, "SQLiteSync.js");
    EXPECT_EQ(awaitGlobalString(reactHost, "sqliteTrace"), expected);
    EXPECT_FALSE(reactHost.hasReportedFatalError());
}

TEST(SQLiteModuleTest, SyncStatementsReturnTheFirstRowThenTheRestAndAnAbsentKey) {
    expectProbe(R"JAVASCRIPT(
finish(async () => {
  const database = openDatabaseSync();
  database.execSync('BEGIN; CREATE TABLE entries (id INTEGER PRIMARY KEY, label TEXT)');
  trace.push(database.isInTransactionSync());
  const insert = prepareSync(database, 'INSERT INTO entries (label) VALUES (?), (?)');
  const written = insert.runSync(database, ...normalize(['one', 'two']));
  trace.push(written.lastInsertRowId, written.changes, JSON.stringify(written.firstRowValues));
  insert.finalizeSync(database);
  database.execSync('COMMIT');
  trace.push(database.isInTransactionSync());
  const statement = prepareSync(database, 'SELECT label FROM entries WHERE id >= $id ORDER BY id');
  const names = statement.getColumnNamesSync();
  const { firstRowValues } = statement.runSync(database, { $id: 1 }, {}, false);
  trace.push(JSON.stringify(composeRow(names, firstRowValues)), JSON.stringify(statement.getAllSync(database)));
  statement.resetSync(database);
  trace.push(JSON.stringify(statement.stepSync(database)));
  const missing = statement.runSync(database, { $id: 3 }, {}, false);
  trace.push(JSON.stringify(missing.firstRowValues), statement.stepSync(database) == null);
  statement.finalizeSync(database);
  database.closeSync();
});
)JAVASCRIPT",
                R"(true | 2 | 2 | [] | false | {"label":"one"} | [["two"]] | ["one"] | [] | true)");
}

TEST(SQLiteModuleTest, MixedSyncAndAsyncCallsOnOneConnectionRunInSubmissionOrder) {
    expectProbe(R"JAVASCRIPT(
finish(async () => {
  const database = openDatabaseSync();
  const pending = database.execAsync("CREATE TABLE entries (label TEXT); INSERT INTO entries VALUES ('first')");
  database.execSync("INSERT INTO entries VALUES ('second')");
  await pending;
  const statement = prepareSync(database, 'SELECT label FROM entries ORDER BY rowid');
  const first = statement.runAsync(database, ...normalize([]));
  const rest = statement.getAllSync(database);
  trace.push(JSON.stringify((await first).firstRowValues), JSON.stringify(rest));
  statement.finalizeSync(database);
  await database.closeAsync();
});
)JAVASCRIPT",
                R"(["first"] | [["second"]])");
}

TEST(SQLiteModuleTest, ExecSyncReportsBusyUnderAnExclusiveLockAndSucceedsAfterRollback) {
    const auto directory = std::filesystem::temp_directory_path() / ("rnl-sqlite-busy-" + std::to_string(::getpid()));
    ReactHost reactHost;

    std::filesystem::remove_all(directory);
    reactHost.sqliteDatabases().setDirectory(directory.string());
    loadProbe(reactHost, R"JAVASCRIPT(
finish(async () => {
  const path = `${ExpoSQLite.defaultDatabaseDirectory}/busy.db`;
  const database = openDatabaseSync(path);
  database.execSync('PRAGMA journal_mode = DELETE; CREATE TABLE entries (id INTEGER PRIMARY KEY)');
  const other = openDatabaseSync(path);
  other.execSync('BEGIN EXCLUSIVE');
  const insert = 'INSERT INTO entries VALUES (1)';
  const start = nativePerformanceNow();
  try {
    database.execSync(insert);
  } catch (error) {
    globalThis.busyMilliseconds = String(nativePerformanceNow() - start);
    trace.push(error.message);
  }
  other.execSync('ROLLBACK');
  database.execSync(insert);
  trace.push(JSON.stringify(await getFirstAsync(database, 'SELECT id FROM entries')));
  other.closeSync();
  database.closeSync();
});
)JAVASCRIPT",
              "SQLiteBusy.js");

    EXPECT_EQ(awaitGlobalString(reactHost, "sqliteTrace"),
              R"(Exception in HostFunction: ExpoSQLite: database is locked | {"id":1})");
    RecordProperty("busyMilliseconds", awaitGlobalString(reactHost, "busyMilliseconds"));
    EXPECT_FALSE(reactHost.hasReportedFatalError());
    std::filesystem::remove_all(directory);
}

TEST(SQLiteModuleTest, SyncCallInsideAJavaScriptAsyncCallbackUsesTheSameTransaction) {
    expectProbe(R"JAVASCRIPT(
finish(async () => {
  const database = openDatabaseSync();
  await database.execAsync('BEGIN').then(() => {
    trace.push(database.isInTransactionSync());
    database.execSync('ROLLBACK');
  });
  trace.push(await database.isInTransactionAsync());
  database.closeSync();
});
)JAVASCRIPT",
                "true | false");
}

TEST(SQLiteModuleTest, SyncExceptionsPreserveSQLiteErrorsAndLeaveTheWorkerUsable) {
    expectProbe(R"JAVASCRIPT(
finish(async () => {
  const database = openDatabaseSync();
  const statement = prepareSync(database, "SELECT x'00'");
  const failure = (call) => {
    try { call(); } catch (error) { return error.message; }
    return 'did not throw';
  };
  trace.push(failure(() => statement.runSync(database, {}, { 0: new Uint8Array(1) }, true)));
  trace.push(failure(() => statement.runSync(database, ...normalize([]))));
  statement.finalizeSync(database);
  trace.push(failure(() => statement.stepSync(database)));
  trace.push(failure(() => database.execSync('NOT SQL')));
  trace.push(JSON.stringify(await getFirstAsync(database, 'SELECT 42 AS answer')));
  database.closeSync();
  trace.push(failure(() => database.isInTransactionSync()));
});
)JAVASCRIPT",
                "Exception in HostFunction: ExpoSQLite: BLOB parameters are not supported on Linux | "
                "Exception in HostFunction: ExpoSQLite: BLOB columns are not supported on Linux | "
                "Exception in HostFunction: ExpoSQLite: the statement is finalized | "
                "Exception in HostFunction: ExpoSQLite: near \"NOT\": syntax error | "
                R"({"answer":42} | )"
                "Exception in HostFunction: ExpoSQLite: the database is closed");
}

TEST(SQLiteModuleTest, UnsupportedCallsNameTheNativeFunction) {
    expectProbe(R"JAVASCRIPT(
finish(async () => {
  const database = openDatabaseSync();
  const unsupported = (name, call) => {
    try { call(); } catch (error) {
      if (error.message.includes(`ExpoSQLite: ${name} is not supported on Linux`)) return;
      throw error;
    }
    throw new Error(`${name} unexpectedly returned`);
  };
  for (const name of ['deleteDatabaseSync', 'deleteDatabaseAsync', 'backupDatabaseSync', 'backupDatabaseAsync',
                      'importAssetDatabaseAsync']) {
    unsupported(name, () => ExpoSQLite[name]());
  }
  for (const name of ['serializeSync', 'serializeAsync', 'createSessionSync', 'createSessionAsync',
                      'loadExtensionSync', 'loadExtensionAsync', 'interruptSync']) {
    unsupported(name, () => database[name]());
  }
  unsupported('NativeSession', () => new ExpoSQLite.NativeSession());
  database.closeSync();
  trace.push(JSON.stringify(ExpoSQLite.bundledExtensions));
});
)JAVASCRIPT",
                "{}");
}

TEST(SQLiteModuleTest, TeardownDrainsAPendingSyncCall) {
    double answer = 0;
    {
        ReactHost reactHost{std::make_shared<StubMessageQueue>()};

        loadProbe(reactHost, R"JAVASCRIPT(
const database = openDatabaseSync();
database.execSync('CREATE TABLE entries (answer INTEGER)');
const statement = prepareSync(database, 'SELECT answer FROM entries');
globalThis.read = () => {
  database.execAsync('INSERT INTO entries VALUES (42)');
  return statement.runSync(database, ...normalize([])).firstRowValues[0];
};
)JAVASCRIPT",
                  "SQLiteTeardown.js");
        reactHost.drainJavaScriptThread();
        ASSERT_FALSE(reactHost.hasReportedFatalError());
        reactHost.reactInstance().getBufferedRuntimeExecutor()([&answer](facebook::jsi::Runtime& runtime) {
            answer = runtime.global().getPropertyAsFunction(runtime, "read").call(runtime).getNumber();
        });
        EXPECT_EQ(answer, 0);
    }

    EXPECT_EQ(answer, 42);
}

/** A host with no application directory answers none, so upstream's `createDatabasePath` names the problem. */
TEST(SQLiteModuleTest, AHeadlessHostHasNoDefaultDirectory) {
    ReactHost reactHost;

    loadProbe(reactHost, kHeadlessProbe, "SQLiteHeadless.js");

    EXPECT_EQ(awaitGlobalString(reactHost, "sqliteTrace"), "null");
}

} // namespace
} // namespace react_native_linux
