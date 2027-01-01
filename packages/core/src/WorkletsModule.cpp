#include "WorkletsModule.h"

#include <functional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <worklets/NativeModules/WorkletsModuleProxy.h>
#include <worklets/Tools/JSScheduler.h>
#include <worklets/WorkletRuntime/BundleModeConfig.h>
#include <worklets/WorkletRuntime/RuntimeBindings.h>

namespace react_native_linux {

LinuxWorkletsModule::LinuxWorkletsModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker)
    : TurboModule(std::string(kModuleName), std::move(jsInvoker)) {
    methodMap_["installTurboModule"] =
        MethodMetadata{.argCount = 1,
                       .invoker = [](facebook::jsi::Runtime& runtime, TurboModule& module,
                                     const facebook::jsi::Value* arguments, size_t /*count*/) -> facebook::jsi::Value {
                           static_cast<LinuxWorkletsModule&>(module).installProxy(runtime, arguments[0].getBool());
                           return true;
                       }};
    methodMap_["start"] = MethodMetadata{.argCount = 0,
                                         .invoker = [](facebook::jsi::Runtime& /*runtime*/, TurboModule& module,
                                                       const facebook::jsi::Value* /*arguments*/,
                                                       size_t /*count*/) -> facebook::jsi::Value {
                                             static_cast<LinuxWorkletsModule&>(module).start();
                                             return true;
                                         }};
    methodMap_["toggleSlowAnimationsOnUIRuntime"] = MethodMetadata{
        .argCount = 0,
        .invoker = [](facebook::jsi::Runtime& /*runtime*/, TurboModule& /*module*/,
                      const facebook::jsi::Value* /*arguments*/, size_t /*count*/) -> facebook::jsi::Value {
            throw std::runtime_error("[Worklets] toggleSlowAnimationsOnUIRuntime is not supported on Linux.");
        }};
}

void LinuxWorkletsModule::setBundle(std::shared_ptr<const facebook::react::JSBigString> script, std::string sourceUrl) {
    script_ = std::move(script);
    sourceUrl_ = std::move(sourceUrl);
}

void LinuxWorkletsModule::installProxy(facebook::jsi::Runtime& runtime, bool bundleModeEnabled) {
    worklets::BundleModeConfig bundle{.enabled = bundleModeEnabled};
    worklets::RuntimeBindings::NativeLoggingHook logger;
    if (bundleModeEnabled) {
        if (!script_) {
            throw std::runtime_error("[Worklets] No application bundle available.");
        }
        bundle.script = std::make_shared<worklets::ScriptBuffer>(std::move(script_));
        bundle.sourceURL = std::move(sourceUrl_);
        logger = runtime.global().getPropertyAsFunction(runtime, "nativeLoggingHook").getHostFunction(runtime);
    } else {
        script_.reset();
    }
    auto runtimeBindings = std::make_shared<worklets::RuntimeBindings>(worklets::RuntimeBindings{
        .requestAnimationFrame =
            [this](std::function<void(const double)>&& callback) { animationFrames_.request(std::move(callback)); },
        .nativeLoggingHook = std::move(logger),
        .networkingBackend = nullptr});
    auto javaScriptScheduler =
        std::make_shared<worklets::JSScheduler>(runtime, jsInvoker_, [javaScriptThread = std::this_thread::get_id()]() {
            return std::this_thread::get_id() == javaScriptThread;
        });
    proxy_ = std::make_shared<worklets::WorkletsModuleProxy>(std::move(javaScriptScheduler), uiScheduler_,
                                                             std::move(runtimeBindings), rnRuntimeStatus_);
    proxy_->attachToRNRuntime(runtime, bundle);
}

void LinuxWorkletsModule::start() {
    try {
        proxy_->start();
    } catch (const facebook::jsi::JSError& error) {
        // The exception's JSI value belongs to the UI runtime and cannot be thrown into the RN runtime.
        throw std::runtime_error(error.getMessage());
    }
}

void LinuxWorkletsModule::runUIJobs() { uiScheduler_->triggerUI(); }

void LinuxWorkletsModule::tick(std::chrono::steady_clock::time_point now) {
    runUIJobs();
    animationFrames_.dispatchFrame(std::chrono::duration<double, std::milli>(now.time_since_epoch()).count());
}

bool LinuxWorkletsModule::hasPendingWork() const {
    return uiScheduler_->hasPendingJobs() || animationFrames_.hasPendingRequests();
}

std::shared_ptr<worklets::WorkletRuntime> LinuxWorkletsModule::uiWorkletRuntime() const {
    return proxy_ == nullptr ? nullptr : proxy_->getUIWorkletRuntime();
}

std::shared_ptr<LinuxUIScheduler> LinuxWorkletsModule::uiScheduler() const { return uiScheduler_; }

AnimationFrameQueue& LinuxWorkletsModule::animationFrames() noexcept { return animationFrames_; }

void LinuxWorkletsModule::invalidate() {
    rnRuntimeStatus_->setDead();
    proxy_.reset();
    animationFrames_.clear();
}

} // namespace react_native_linux
