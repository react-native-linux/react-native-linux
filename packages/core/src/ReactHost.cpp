#include "ReactHost.h"

#include "AutomationProtocol.h"
#include "BeastWebSocketClient.h"
#include "ConsoleBinding.h"
#include "CurlHttpClient.h"
#include "IntlBinding.h"
#include "ReactNativeFeatureFlagsOverridesLinux.h"
#include "ReanimatedModule.h"
#include "WorkletsModule.h"

#ifdef RNL_ENABLE_WEBGPU
#include "WebGPUReadback.h"
#endif

#ifdef RNL_ENABLE_TEXT_GEOMETRY
#include "TextGeometry.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <folly/Uri.h>
#include <folly/dynamic.h>
#include <functional>
#include <jsi/jsi.h>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>

#include <react/debug/react_native_assert.h>
#include <react/featureflags/ReactNativeFeatureFlags.h>
#include <react/renderer/animated/NativeAnimatedNodesManagerProvider.h>
#include <react/renderer/runtimescheduler/RuntimeSchedulerCallInvoker.h>
#include <react/threading/MessageQueueThreadImpl.h>

namespace react_native_linux {

namespace {

// ReactInstance takes unique ownership. Worklets' ScriptBuffer retains the same bytes across runtime loads.
class SharedScript final : public facebook::react::JSBigString {
public:
    explicit SharedScript(std::shared_ptr<const JSBigString> script) : script_(std::move(script)) {}

    bool isAscii() const override { return script_->isAscii(); }

    const char* c_str() const override { return script_->c_str(); }

    size_t size() const override { return script_->size(); }

private:
    std::shared_ptr<const JSBigString> script_;
};

std::chrono::milliseconds remainingBudget(std::chrono::steady_clock::time_point deadline) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
}

// One past the largest `AnimationFrameQueue` handle a `double` can hold exactly enough of to convert: 2^64.
constexpr double kHandleUpperBound = 0x1p64;

// #214's MarkTestPassed, and the whole of #236's protocol: a bundle that has asserted for itself says so, and the
// automation channel reports it. Nothing reads the flag from JavaScript, so there is no getter to install.
void installMarkTestPassedBinding(facebook::jsi::Runtime& runtime,
                                  const std::shared_ptr<std::atomic<bool>>& hasMarkedTestPassed) {
    runtime.global().setProperty(
        runtime, "__rnlMarkTestPassed",
        facebook::jsi::Function::createFromHostFunction(
            runtime, facebook::jsi::PropNameID::forAscii(runtime, "__rnlMarkTestPassed"), 0,
            [hasMarkedTestPassed](facebook::jsi::Runtime& /*hostRuntime*/, const facebook::jsi::Value& /*thisValue*/,
                                  const facebook::jsi::Value* /*arguments*/, size_t /*argumentCount*/) {
                hasMarkedTestPassed->store(true);

                return facebook::jsi::Value::undefined();
            }));
}

/**
 * Replaces the `requestAnimationFrame` and `cancelAnimationFrame` that `TimerManager::attachGlobals` installs.
 *
 * `ReactInstance::initializeRuntime` runs the bindings installer after `attachGlobals`, so assigning the two
 * properties here is what decides which implementation JavaScript sees. Upstream's is `setTimeout(callback, 0)`
 * by its own admission, which on this platform means a `TaskDispatchThread` heap ordered by deadline alone and no
 * relationship to a frame at all; `AnimationFrameQueue` is the frame-coupled one. Everything about *when* a
 * callback runs lives in that queue — this function only moves values across the JSI boundary.
 *
 * The callback is held in a `shared_ptr` because `jsi::Function` is move-only and `std::function` is not, and the
 * runtime is captured by reference because there is exactly one per host and the queue is emptied before it is
 * destroyed.
 */
void installAnimationFrameBinding(facebook::jsi::Runtime& runtime, AnimationFrameQueue& animationFrameQueue) {
#ifdef RNL_ENABLE_WEBGPU
    animationFrameQueue.setFramePending(webGPUFramePending(runtime));
#endif
    runtime.global().setProperty(
        runtime, "requestAnimationFrame",
        facebook::jsi::Function::createFromHostFunction(
            runtime, facebook::jsi::PropNameID::forAscii(runtime, "requestAnimationFrame"), 1,
            [&animationFrameQueue](facebook::jsi::Runtime& callRuntime, const facebook::jsi::Value& /*thisValue*/,
                                   const facebook::jsi::Value* arguments, size_t count) {
                if (count < 1 || !arguments[0].isObject() ||
                    !arguments[0].getObject(callRuntime).isFunction(callRuntime)) {
                    throw facebook::jsi::JSError(callRuntime,
                                                 "The first argument to requestAnimationFrame must be a function.");
                }

                const std::shared_ptr<facebook::jsi::Function> callback = std::make_shared<facebook::jsi::Function>(
                    arguments[0].getObject(callRuntime).getFunction(callRuntime));
                const uint64_t requestHandle =
                    animationFrameQueue.request([&callRuntime, callback](double frameTimestampMilliseconds) {
                        callback->call(callRuntime, frameTimestampMilliseconds);
                    });

                return facebook::jsi::Value(static_cast<double>(requestHandle));
            }));

    runtime.global().setProperty(
        runtime, "cancelAnimationFrame",
        facebook::jsi::Function::createFromHostFunction(
            runtime, facebook::jsi::PropNameID::forAscii(runtime, "cancelAnimationFrame"), 1,
            [&animationFrameQueue](facebook::jsi::Runtime& callRuntime, const facebook::jsi::Value& /*thisValue*/,
                                   const facebook::jsi::Value* arguments, size_t count) {
                if (count < 1 || !arguments[0].isNumber()) {
                    return facebook::jsi::Value::undefined();
                }

                const double requestHandle = arguments[0].getNumber();

                // A negative handle is a no-op per the animation-timing specification, which is also why
                // upstream's `TimerManager::deleteTimer` returns early on one. NaN, either infinity and anything
                // at or above 2^64 are no-ops for a harder reason: converting them to the handle type is
                // undefined behaviour, and JavaScript can pass any of them.
                if (std::isfinite(requestHandle) && requestHandle > 0 && requestHandle < kHandleUpperBound) {
                    animationFrameQueue.cancel(static_cast<uint64_t>(requestHandle));
                }

                return facebook::jsi::Value::undefined();
            }));
}

/**
 * `HMRClient.setup`'s arguments for a `dev=true` bundle served over HTTP, or null for any other location. They are
 * the ones upstream's `DevServerHelper::setupHMRClient` passes; the client reads the full bundle URL from
 * `SourceCode` and opens Metro's `/hot` socket on the host and port named here.
 */
std::optional<folly::dynamic> hotModuleReplacementArguments(const std::string& location) {
    const auto uri = folly::Uri::tryFromString(location);

    if (!uri.hasValue() || (uri->scheme() != "http" && uri->scheme() != "https")) {
        return std::nullopt;
    }

    folly::Uri bundleUri = uri.value();
    const auto& queryParameters = bundleUri.getQueryParams();
    const bool isDevelopmentBundle = std::ranges::any_of(
        queryParameters, [](const auto& parameter) { return parameter.first == "dev" && parameter.second == "true"; });

    if (!isDevelopmentBundle) {
        return std::nullopt;
    }

    return folly::dynamic::array("linux", bundleUri.path().substr(1), bundleUri.host(),
                                 bundleUri.port() == 0 ? folly::dynamic("") : folly::dynamic(bundleUri.port()), true,
                                 bundleUri.scheme());
}

} // namespace

ReactHost::ReactHost(std::shared_ptr<StubMessageQueue> stubJavaScriptQueue, FantomRunControls fantomRunControls)
    : javaScriptThread_(stubJavaScriptQueue != nullptr
                            ? std::shared_ptr<facebook::react::MessageQueueThread>(stubJavaScriptQueue)
                            : std::make_shared<facebook::react::MessageQueueThreadImpl>()) {
    facebook::react::ReactNativeFeatureFlags::override(std::make_unique<ReactNativeFeatureFlagsOverridesLinux>());

    std::unique_ptr<HostTimerRegistry> ownedTimerRegistry = std::make_unique<HostTimerRegistry>();
    timerRegistry_ = ownedTimerRegistry.get();
    timerManager_ = std::make_shared<facebook::react::TimerManager>(std::move(ownedTimerRegistry));
    timerRegistry_->setTimerManager(timerManager_);

    reactInstance_ = std::make_unique<facebook::react::ReactInstance>(
        runtimeFactory_.createJSRuntime(javaScriptThread_), javaScriptThread_, timerManager_,
        errorReporter_.createHandler());
    timerManager_->setRuntimeExecutor(reactInstance_->getBufferedRuntimeExecutor());

    animatedNodesManagerProvider_ = std::make_shared<facebook::react::NativeAnimatedNodesManagerProvider>();
    fantomRunControls.flushMessageQueue = [stubJavaScriptQueue]() { stubJavaScriptQueue->flush(); };
    fantomRunControls.timerRegistry = timerRegistry_;
    turboModuleRegistry_ = std::make_unique<TurboModuleRegistry>(
        std::make_shared<facebook::react::RuntimeSchedulerCallInvoker>(reactInstance_->getRuntimeScheduler()),
        animatedNodesManagerProvider_, errorReporter_.createHandler(),
        stubJavaScriptQueue != nullptr ? std::optional<FantomRunControls>(std::move(fantomRunControls)) : std::nullopt);

    reactInstance_->initializeRuntime(
        {}, [registry = turboModuleRegistry_.get(), hasMarkedTestPassed = hasMarkedTestPassed_,
             &animationFrameQueue = animationFrameQueue_](facebook::jsi::Runtime& runtime) {
            installConsoleBinding(runtime);
            installIntl(runtime);
            installMarkTestPassedBinding(runtime, hasMarkedTestPassed);
            installAnimationFrameBinding(runtime, animationFrameQueue);
            registry->install(runtime);
        });
}

ReactHost::~ReactHost() noexcept {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    // #136: worklets' proxy and UI runtime go first, on the JavaScript thread while it still runs and while this
    // frame thread runs no frame, so a worklet in flight finds the React Native runtime marked dead, not destroyed.
    // Reanimated's proxy (#140) holds values of that UI runtime, so it goes before it.
    javaScriptThread_->runOnQueueSync([&registry = *turboModuleRegistry_]() {
        registry.reanimated().invalidate();
        registry.worklets().invalidate();
    });
    javaScriptThread_->quitSynchronous();
    // #739: after JavaScript can open no more sockets, and before the modules and the runtime go.
    BeastWebSocketClient::closeAll("the host was destroyed");
    animationFrameQueue_.clear();
    turboModuleRegistry_.reset();
    animatedNodesManagerProvider_.reset();

    // `timerManager_` is a second owner of the same upstream `TimerManager` `reactInstance_` was constructed
    // with, and `TimerManager` never clears `timers_` — its map of pending `setTimeout`/`setInterval` callbacks,
    // each a real `jsi::Function` — on `quit()`. `ReactInstance`'s own member order destroys its copy of
    // `timerManager_` before its runtime, which is correct, but that only destroys `TimerManager` itself if
    // it was the last owner. Resetting this copy first makes it so: whichever `.reset()` runs second is the one
    // that actually destroys `TimerManager`, and dropping ours here guarantees that happens no later than
    // `reactInstance_`'s, while the runtime `reactInstance_` owns is still alive. Getting this backwards is
    // what "This PointerValue was left dangling after the Runtime was destroyed" reports.
    timerManager_.reset();
    reactInstance_.reset();

    // Symmetry with the `override` the constructor called. Upstream throws "Feature flags cannot be overridden
    // more than once" on a second `override` in a process, so a host that installed the overrides and did not
    // hand them back made itself the only host this process could ever have — #76's failure shape exactly, and
    // one that appears on the second instance rather than the first. `dangerouslyReset` also destroys the
    // provider this host installed, so nothing of ours outlives the host either.
    facebook::react::ReactNativeFeatureFlags::dangerouslyReset();

    // The other process-global this host writes into. `automationErrorLog` is one log per process and the faults
    // in it belong to one instance, so a host that did not forget its own on the way out would leave the next
    // instance answering `ListErrors` with the dead one's errors — the reload-on-error case, which reloads
    // precisely because a fault was recorded.
    automationErrorLog().clear();
}

facebook::react::ReactInstance& ReactHost::reactInstance() noexcept {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return *reactInstance_;
}

const std::shared_ptr<DimensionsSource>& ReactHost::dimensions() noexcept {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return turboModuleRegistry_->dimensions();
}

AppearanceModel& ReactHost::appearance() noexcept {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return turboModuleRegistry_->appearance();
}

ActivationModel& ReactHost::activation() noexcept {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return turboModuleRegistry_->activation();
}

AppStateModel& ReactHost::appState() noexcept {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return turboModuleRegistry_->appState();
}

KeyValueStore& ReactHost::keyValueStore() noexcept {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return turboModuleRegistry_->keyValueStore();
}

SQLiteDatabases& ReactHost::sqliteDatabases() noexcept {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return turboModuleRegistry_->sqliteDatabases();
}

ExpoAssetDownloads& ReactHost::expoAssetDownloads() noexcept {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return turboModuleRegistry_->expoAssetDownloads();
}

FileSystemHost& ReactHost::fileSystem() noexcept {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return turboModuleRegistry_->fileSystem();
}

SecureStore& ReactHost::secureStore() noexcept {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return turboModuleRegistry_->secureStore();
}

NotificationCenter& ReactHost::notifications() noexcept {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return turboModuleRegistry_->notifications();
}

FileSharing& ReactHost::fileSharing() noexcept {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return turboModuleRegistry_->fileSharing();
}

DocumentPicking& ReactHost::documentPicking() noexcept {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return turboModuleRegistry_->documentPicking();
}

LinuxWorkletsModule& ReactHost::worklets() noexcept {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return turboModuleRegistry_->worklets();
}

I18nModel& ReactHost::i18n() noexcept {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return turboModuleRegistry_->i18n();
}

void ReactHost::publishPendingDimensions() {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    turboModuleRegistry_->publishPendingDimensions();
}

void ReactHost::loadBundle(const std::string& location) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    turboModuleRegistry_->setBundleUrl(location);

    if (location.starts_with("http://") || location.starts_with("https://")) {
        loadScript(std::make_unique<facebook::react::JSBigStdString>(fetchBundle(location)), location);
    } else {
        loadScript(facebook::react::JSBigFileString::fromPath(location), location);
    }
}

void ReactHost::startHotModuleReplacement(const std::string& location) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    if (std::optional<folly::dynamic> arguments = hotModuleReplacementArguments(location); arguments.has_value()) {
        reactInstance_->callFunctionOnModule("HMRClient", "setup", std::move(arguments.value()));
    }
}

void ReactHost::setAssetsDirectory(std::string assetsDirectory) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    assetsDirectory_ = std::move(assetsDirectory);
}

void ReactHost::loadScript(std::unique_ptr<const facebook::react::JSBigString> script, const std::string& sourceUrl) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    std::filesystem::path assetsDirectory(assetsDirectory_);

    if (assetsDirectory.empty() && sourceUrl.find("://") == std::string::npos) {
        assetsDirectory = std::filesystem::path(sourceUrl).parent_path() / "assets";
    }

    turboModuleRegistry_->setAssetsDirectory(assetsDirectory.string());

#ifdef RNL_ENABLE_TEXT_GEOMETRY
    // A source without the directory has no fonts, and registering none clears whatever the previous one registered.
    const std::filesystem::path applicationFonts = assetsDirectory / "fonts";

    registerApplicationFonts(!assetsDirectory.empty() && std::filesystem::is_directory(applicationFonts)
                                 ? applicationFonts.string()
                                 : std::string());
#endif

    std::shared_ptr<const facebook::react::JSBigString> sharedScript(std::move(script));
    reactInstance_->loadScript(std::make_unique<SharedScript>(sharedScript), sourceUrl,
                               [&module = worklets(), sharedScript, sourceUrl](facebook::jsi::Runtime&) {
                                   module.setBundle(sharedScript, sourceUrl);
                               });
}

void ReactHost::drainJavaScriptThread() {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    javaScriptThread_->runOnQueueSync([]() {});
}

void ReactHost::blockJavaScriptThread(std::chrono::milliseconds duration) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    javaScriptThread_->runOnQueueSync([duration]() { std::this_thread::sleep_for(duration); });
}

bool ReactHost::hasMarkedTestPassed() const {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return hasMarkedTestPassed_->load();
}

bool ReactHost::runUntilQuiescent(std::chrono::milliseconds budget) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + budget;

    while (true) {
        drainJavaScriptThread();

        if (!timerRegistry_->hasPendingTimers()) {
            return true;
        }

        if (!timerRegistry_->waitUntilIdle(remainingBudget(deadline))) {
            return false;
        }
    }
}

bool ReactHost::hasReportedFatalError() const {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return errorReporter_.hasReportedFatalError();
}

bool ReactHost::isReloadRequested() const {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return turboModuleRegistry_->isReloadRequested();
}

void ReactHost::dispatchAnimationFrames(std::chrono::steady_clock::time_point now, bool isEarlyTurn) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    turboModuleRegistry_->worklets().tick(now);

    if (isEarlyTurn || !animationFrameQueue_.hasPendingRequests()) {
        return;
    }

    const double frameTimestampMilliseconds = std::chrono::duration<double, std::milli>(now.time_since_epoch()).count();

    reactInstance_->getBufferedRuntimeExecutor()(
        [&animationFrameQueue = animationFrameQueue_, frameTimestampMilliseconds](facebook::jsi::Runtime& /*runtime*/) {
            animationFrameQueue.dispatchFrame(frameTimestampMilliseconds);
        });
}

bool ReactHost::hasPendingFrameRequests() const {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return animationFrameQueue_.hasPendingRequests() || turboModuleRegistry_->worklets().hasPendingWork();
}

} // namespace react_native_linux
