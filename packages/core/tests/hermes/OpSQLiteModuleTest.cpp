#include "ExpoFileSystem.h"
#include "OnJavaScriptThread.h"
#include "OPTypes.hpp"
#include "OpSQLiteModule.h"
#include "ReactHost.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cxxreact/JSBigString.h>
#include <filesystem>
#include <gtest/gtest.h>
#include <hermes/hermes.h>
#include <jsi/instrumentation.h>
#include <jsi/jsi.h>
#include <memory>
#include <string>
#include <thread>

namespace react_native_linux {
namespace {

class OpSQLiteModuleTest : public ::testing::Test {
protected:
    void SetUp() override {
        std::string pattern = (std::filesystem::temp_directory_path() / "rnl-op-sqlite-XXXXXX").string();
        ASSERT_NE(::mkdtemp(pattern.data()), nullptr);
        directory_ = pattern;
    }

    void TearDown() override {
        if (!directory_.empty()) {
            std::filesystem::remove_all(directory_);
        }
    }

    static std::string probe(ReactHost& host, const std::string& source) {
        const std::string script = R"JAVASCRIPT(
const module = globalThis.nativeModuleProxy.OPSQLite;
function attempt(call) {
  try { return call(); } catch (error) { return error.message; }
}
)JAVASCRIPT" + source;

        host.loadScript(std::make_unique<facebook::react::JSBigStdString>(script), "OpSQLiteModuleTest.js");
        const auto result = awaitGlobalString(host, "trace");

        EXPECT_FALSE(host.hasReportedFatalError());
        return result;
    }

    std::filesystem::path directory_;
};

TEST_F(OpSQLiteModuleTest, ReportsUnsupportedPlatformCallsAndMissingApplicationDirectory) {
    ReactHost host;
    const auto result = probe(host, R"JAVASCRIPT(
globalThis.trace = [
  JSON.stringify(module.getConstants()),
  attempt(() => module.moveAssetsDatabase({ filename: 'seed.db' })),
  attempt(() => module.getDylibPath('bundle', 'extension')),
  attempt(() => module.install()),
  typeof globalThis.__OPSQLiteProxy,
].join(' | ');
)JAVASCRIPT");

    EXPECT_EQ(result, "{} | OPSQLite: moving asset databases is unsupported on Linux | "
                      "OPSQLite: Apple framework paths are unavailable on Linux | "
                      "OPSQLite: the host has no application data directory | undefined");
}

TEST_F(OpSQLiteModuleTest, RecoversFromFailedInstallAndRejectsInvalidOrEncryptedOpens) {
    ReactHost host;

    host.fileSystem().applicationDirectory = directory_;
    const auto result = probe(host, R"JAVASCRIPT(
Object.defineProperty(globalThis, '__OPSQLiteProxy', {
  configurable: true, set() { throw new Error('blocked'); },
});
const failure = attempt(() => module.install());
Object.defineProperty(globalThis, '__OPSQLiteProxy', {
  configurable: true, set() {}, get() { throw new Error('unreadable'); },
});
const readFailure = attempt(() => module.install());
delete globalThis.__OPSQLiteProxy;
const installed = module.install();
const proxy = globalThis.__OPSQLiteProxy;
const options = Object.freeze({ name: 'allowed.db', location: ':memory:', encryptionKey: undefined,
  readOnly: undefined, failOnCreate: false });
const database = proxy.open(options);
const path = database.getDbPath();
database.close();
globalThis.trace = [
  failure, readFailure, installed, module.install(), proxy === globalThis.__OPSQLiteProxy, proxy.isSQLCipher(),
  path, Object.prototype.hasOwnProperty.call(options, 'encryptionKey'),
  attempt(() => proxy.open()),
  attempt(() => proxy.open(null)),
  ['', null, false, 'test'].every(encryptionKey =>
    attempt(() => proxy.open({ name: 'encrypted.db', encryptionKey })) ===
      'OPSQLite: encryptionKey requires the SQLCipher backend'),
].join(' | ');
)JAVASCRIPT");

    EXPECT_EQ(result, "blocked | unreadable | true | true | true | false | :memory: | true | "
                      "OPSQLite: open requires a live runtime and an options object | "
                      "OPSQLite: open requires a live runtime and an options object | "
                      "true");
    EXPECT_FALSE(std::filesystem::exists(directory_ / "op-sqlite" / "encrypted.db"));
}

TEST_F(OpSQLiteModuleTest, OnlyTheLiveOwnerCanInstallAndOpen) {
    namespace jsi = facebook::jsi;
    auto runtime = facebook::hermes::makeHermesRuntime();
    auto otherRuntime = facebook::hermes::makeHermesRuntime();
    auto owner = std::make_shared<OpSQLiteModule>(nullptr, directory_);
    auto other = std::make_shared<OpSQLiteModule>(nullptr, directory_);
    const auto install = [](jsi::Runtime& runtime, OpSQLiteModule& module) {
        return module.get(runtime, jsi::PropNameID::forAscii(runtime, "install"))
            .asObject(runtime)
            .asFunction(runtime)
            .call(runtime);
    };

    ASSERT_TRUE(install(*runtime, *owner).getBool());
    EXPECT_THROW(install(*otherRuntime, *other), jsi::JSError);
    auto proxy = runtime->global().getPropertyAsObject(*runtime, "__OPSQLiteProxy");
    auto open = proxy.getPropertyAsFunction(*runtime, "open");
    jsi::Object options(*runtime);
    options.setProperty(*runtime, "name", "unused.db");
    options.setProperty(*runtime, "location", ":memory:");
    const auto collectDatabase = [&]() {
        const std::weak_ptr<jsi::NativeState> database =
            open.call(*runtime, options).asObject(*runtime).getNativeState(*runtime);
        runtime->instrumentation().collectGarbage("OPSQLite database handle");

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!database.expired() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        EXPECT_TRUE(database.expired());
    };

    collectDatabase();
    collectDatabase();

    owner->invalidate();
    EXPECT_THROW(install(*runtime, *owner), jsi::JSError);
    EXPECT_THROW(open.call(*runtime, options), jsi::JSError);
    ASSERT_TRUE(install(*otherRuntime, *other).getBool());
    owner->invalidate();
    owner.reset();
    OpSQLiteModule next(nullptr, directory_);
    EXPECT_THROW(install(*runtime, next), jsi::JSError);
}

TEST_F(OpSQLiteModuleTest, CommitsAndRollsBackOnDiskAndReturnsBoundRowsAsynchronously) {
    ReactHost host;

    host.fileSystem().applicationDirectory = directory_;
    const auto result = probe(host, R"JAVASCRIPT(
module.install();
const database = globalThis.__OPSQLiteProxy.open({ name: 'entries.db' });
database.executeSync('CREATE TABLE entries (label TEXT); BEGIN');
const insert = database.executeSync('INSERT INTO entries VALUES (?)', ['saved']);
database.executeSync("COMMIT; BEGIN; INSERT INTO entries VALUES ('discarded'); ROLLBACK");
const rows = database.executeSync('SELECT label FROM entries').rows;
const query = 'SELECT label FROM entries WHERE rowid = ?';
const values = [insert.insertId];
const path = database.getDbPath();
database.execute(query, values).then(result =>
  database.executeRaw(query, values).then(raw => [result.rows, raw])
).then(([asyncRows, raw]) => {
  database.close();
  globalThis.trace = [path, insert.rowsAffected, JSON.stringify(rows), JSON.stringify(asyncRows),
    JSON.stringify(raw.columnNames), JSON.stringify(raw.rawRows)].join(' | ');
  globalThis.__rnlMarkTestPassed();
}, error => { globalThis.trace = error.message; });
)JAVASCRIPT");
    const auto path = directory_ / "op-sqlite" / "entries.db";

    EXPECT_EQ(result, path.string() + R"( | 1 | [{"label":"saved"}] | [{"label":"saved"}] | ["label"] | [["saved"]])");
    EXPECT_TRUE(std::filesystem::is_regular_file(path));
    EXPECT_TRUE(host.hasMarkedTestPassed());
}

TEST_F(OpSQLiteModuleTest, TeardownInterruptsAnActiveWriteBeforeAnotherRuntimeReopensTheFile) {
    std::shared_ptr<std::atomic<bool>> generation;

    {
        ReactHost host;

        host.fileSystem().applicationDirectory = directory_;
        // The update hook runs inside sqlite3_step before the AFTER trigger, which keeps the step active.
        const auto result = probe(host, R"JAVASCRIPT(
module.install();
globalThis.database = globalThis.__OPSQLiteProxy.open({ name: 'reload.db' });
database.executeSync("CREATE TABLE entries (label TEXT); INSERT INTO entries VALUES ('saved'); BEGIN IMMEDIATE");
database.executeSync(`
  CREATE TEMP TRIGGER holdWrite AFTER INSERT ON entries BEGIN
    SELECT max(value) FROM (WITH RECURSIVE counter(value) AS (
      VALUES (1) UNION ALL SELECT value + 1 FROM counter WHERE value < 50000000
    ) SELECT value FROM counter);
  END`);
database.updateHook(event => { globalThis.trace = [event.table, event.operation, event.rowId].join(' | '); });
database.execute("INSERT INTO entries VALUES ('pending')").then(
  globalThis.__rnlMarkTestPassed, globalThis.__rnlMarkTestPassed);
)JAVASCRIPT");

        ASSERT_EQ(result, "entries | INSERT | 2");
        generation = opsqlite::generation_alive;
        ASSERT_NE(generation, nullptr);
        EXPECT_TRUE(generation->load());
        EXPECT_FALSE(host.hasMarkedTestPassed());
    }

    EXPECT_FALSE(generation->load());
    ReactHost reloaded;

    reloaded.fileSystem().applicationDirectory = directory_;
    const auto result = probe(reloaded, R"JAVASCRIPT(
module.install();
const database = globalThis.__OPSQLiteProxy.open({ name: 'reload.db', failOnCreate: true });
database.executeSync('BEGIN EXCLUSIVE');
database.executeRaw('SELECT label FROM entries').then(result => {
  database.executeSync('COMMIT');
  database.close();
  globalThis.trace = JSON.stringify([result.columnNames, result.rawRows]);
  globalThis.__rnlMarkTestPassed();
}, error => { globalThis.trace = error.message; });
)JAVASCRIPT");

    EXPECT_EQ(result, R"([["label"],[["saved"]]])");
    EXPECT_TRUE(reloaded.hasMarkedTestPassed());
    EXPECT_FALSE(generation->load());
}

} // namespace
} // namespace react_native_linux
