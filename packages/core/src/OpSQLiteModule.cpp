#include "OpSQLiteModule.h"

#include "OPDatabase.hpp"
#include "OPSqlite.hpp"

#include <atomic>
#include <filesystem>
#include <utility>
#include <vector>

namespace react_native_linux {
namespace {

using facebook::jsi::Runtime;
using facebook::jsi::Value;
using facebook::react::TurboModule;

} // namespace

struct OpSQLiteModule::RuntimeState {
    std::shared_ptr<std::atomic<bool>> generation;
    std::vector<std::weak_ptr<opsqlite::OPDatabase>> databases;
};

OpSQLiteModule::OpSQLiteModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker,
                               const std::filesystem::path& applicationDirectory)
    : TurboModule("OPSQLite", std::move(jsInvoker)), applicationDirectory_(applicationDirectory) {
    methodMap_["install"] = {0, [](Runtime& runtime, TurboModule& module, const Value*, size_t) {
                                 return Value(static_cast<OpSQLiteModule&>(module).install(runtime));
                             }};
}

bool OpSQLiteModule::install(Runtime& runtime) {
    if (state_) {
        return true;
    }

    if (!applicationDirectory_.is_absolute()) {
        throw facebook::jsi::JSError(runtime, "OPSQLite: the host has no application data directory");
    }
    const auto directory = (applicationDirectory_ / "op-sqlite").string();
    auto state = std::make_shared<RuntimeState>();
    state->generation = opsqlite::install(runtime, jsInvoker_, directory.c_str(), "");
    auto proxy = runtime.global().getPropertyAsObject(runtime, "__OPSQLiteProxy");
    auto open = proxy.getPropertyAsFunction(runtime, "open").getHostFunction(runtime);
    proxy.setProperty(runtime, "open",
                      facebook::jsi::Function::createFromHostFunction(
                          runtime, facebook::jsi::PropNameID::forAscii(runtime, "open"), 1,
                          [open = std::move(open), state](Runtime& runtime, const Value& thisValue,
                                                          const Value* arguments, size_t count) {
                              if (count == 0 || !arguments[0].isObject()) {
                                  throw facebook::jsi::JSError(runtime, "OPSQLite: open requires an options object");
                              }
                              if (arguments[0].asObject(runtime).hasProperty(runtime, "encryptionKey")) {
                                  throw facebook::jsi::JSError(
                                      runtime, "OPSQLite: encryptionKey requires the SQLCipher backend");
                              }
                              auto database = open(runtime, thisValue, arguments, count).asObject(runtime);
                              std::erase_if(state->databases, [](const auto& entry) { return entry.expired(); });
                              state->databases.emplace_back(database.getNativeState<opsqlite::OPDatabase>(runtime));
                              return Value(std::move(database));
                          }));
    state_ = std::move(state);
    return true;
}

void OpSQLiteModule::invalidate() noexcept {
    if (auto state = std::exchange(state_, {})) {
        opsqlite::invalidate(state->generation);
        for (const auto& entry : state->databases) {
            if (const auto database = entry.lock()) {
                database->invalidate();
            }
        }
    }
}

} // namespace react_native_linux
