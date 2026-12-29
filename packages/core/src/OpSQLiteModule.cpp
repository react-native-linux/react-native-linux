#include "OpSQLiteModule.h"

#include "OPDatabase.hpp"
#include "OPSqlite.hpp"

#include <atomic>
#include <filesystem>
#include <initializer_list>
#include <utility>
#include <vector>

namespace react_native_linux {
namespace {

using facebook::jsi::Runtime;
using facebook::jsi::Value;
using facebook::react::TurboModule;

// Upstream op-sqlite 18.2.5 stores its base path and CallInvoker in process globals.
std::atomic<bool> hasActiveRuntime{false};

} // namespace

struct OpSQLiteModule::RuntimeState {
    std::shared_ptr<std::atomic<bool>> generation;
    std::vector<std::weak_ptr<opsqlite::OPDatabase>> databases;
};

OpSQLiteModule::OpSQLiteModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker,
                               const std::filesystem::path& applicationDirectory)
    : TurboModule("OPSQLite", std::move(jsInvoker)), applicationDirectory_(&applicationDirectory) {
    methodMap_["install"] = {
        0, [](Runtime& runtime, TurboModule& module, const Value*, size_t) {
            return Value(static_cast<OpSQLiteModule&>(module).install(runtime));
        }};
    methodMap_["getConstants"] = {
        0, [](Runtime& runtime, TurboModule&, const Value*, size_t) -> Value {
            return facebook::jsi::Object(runtime);
        }};
    methodMap_["moveAssetsDatabase"] = {
        1, [](Runtime& runtime, TurboModule&, const Value*, size_t) -> Value {
            throw facebook::jsi::JSError(runtime, "OPSQLite: moving asset databases is unsupported on Linux");
        }};
    methodMap_["getDylibPath"] = {
        2, [](Runtime& runtime, TurboModule&, const Value*, size_t) -> Value {
            throw facebook::jsi::JSError(runtime, "OPSQLite: Apple framework paths are unavailable on Linux");
        }};
}

OpSQLiteModule::~OpSQLiteModule() { invalidate(); }

bool OpSQLiteModule::install(Runtime& runtime) {
    if (applicationDirectory_ == nullptr) {
        throw facebook::jsi::JSError(runtime, "OPSQLite: the runtime has been invalidated");
    }
    if (state_) {
        return true;
    }

    if (!applicationDirectory_->is_absolute()) {
        throw facebook::jsi::JSError(runtime, "OPSQLite: the host has no application data directory");
    }
    const auto directory = (*applicationDirectory_ / "op-sqlite").string();
    auto state = std::make_shared<RuntimeState>();
    if (hasActiveRuntime.exchange(true)) {
        throw facebook::jsi::JSError(runtime, "OPSQLite: another runtime already owns the native SQLite binding");
    }
    try {
        state->generation = opsqlite::install(runtime, jsInvoker_, directory.c_str(), "");
        auto proxy = runtime.global().getPropertyAsObject(runtime, "__OPSQLiteProxy");
        auto open = proxy.getPropertyAsFunction(runtime, "open").getHostFunction(runtime);
        proxy.setProperty(
            runtime, "open",
            facebook::jsi::Function::createFromHostFunction(
                runtime, facebook::jsi::PropNameID::forAscii(runtime, "open"), 1,
                [open = std::move(open), state](Runtime& runtime, const Value& thisValue, const Value* arguments,
                                                size_t count) {
                    if (!state->generation->load() || count == 0 || !arguments[0].isObject()) {
                        throw facebook::jsi::JSError(runtime,
                                                    "OPSQLite: open requires a live runtime and an options object");
                    }
                    auto options = arguments[0].asObject(runtime);
                    if (!options.getProperty(runtime, "encryptionKey").isUndefined()) {
                        throw facebook::jsi::JSError(runtime, "OPSQLite: encryptionKey requires the SQLCipher backend");
                    }
                    facebook::jsi::Object nativeOptions(runtime);
                    for (const char* name : {"name", "location", "readOnly", "failOnCreate"}) {
                        auto value = options.getProperty(runtime, name);
                        if (!value.isUndefined()) {
                            nativeOptions.setProperty(runtime, name, std::move(value));
                        }
                    }
                    const Value argument(std::move(nativeOptions));
                    auto database = open(runtime, thisValue, &argument, 1).asObject(runtime);
                    std::erase_if(state->databases, [](const auto& entry) { return entry.expired(); });
                    state->databases.emplace_back(database.getNativeState<opsqlite::OPDatabase>(runtime));
                    return Value(std::move(database));
                }));
    } catch (...) {
        opsqlite::invalidate(state->generation);
        hasActiveRuntime.store(false);
        throw;
    }
    state_ = std::move(state);
    return true;
}

void OpSQLiteModule::invalidate() noexcept {
    applicationDirectory_ = nullptr;
    if (auto state = std::exchange(state_, {})) {
        opsqlite::invalidate(state->generation);
        for (const auto& entry : state->databases) {
            if (const auto database = entry.lock()) {
                database->invalidate();
            }
        }
        state->databases.clear();
        hasActiveRuntime.store(false);
    }
}

} // namespace react_native_linux
