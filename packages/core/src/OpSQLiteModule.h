#pragma once

#include <ReactCommon/TurboModule.h>
#include <filesystem>
#include <memory>

namespace react_native_linux {

/** JavaScript installs and invalidates the binding on its runtime thread. */
class OpSQLiteModule final : public facebook::react::TurboModule {
public:
    OpSQLiteModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker,
                   const std::filesystem::path& applicationDirectory);
    ~OpSQLiteModule() override;

    void invalidate() noexcept;

private:
    struct RuntimeState;

    bool install(facebook::jsi::Runtime& runtime);

    const std::filesystem::path* applicationDirectory_;
    std::shared_ptr<RuntimeState> state_;
};

} // namespace react_native_linux
