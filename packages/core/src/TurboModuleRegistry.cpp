#include "TurboModuleRegistry.h"

#include "AsyncStorage.h"
#include "BeastWebSocketClient.h"
#include "ClipboardModules.h"
#include "CurlHttpClient.h"
#include "ExpoApplicationModule.h"
#include "ExpoAsset.h"
#include "ExpoCryptoModule.h"
#include "ExpoDeviceModule.h"
#include "ExpoDocumentPickerModule.h"
#include "ExpoFetch.h"
#include "ExpoFileSystem.h"
#include "ExpoFontLoaderModule.h"
#include "ExpoLinkingModule.h"
#include "ExpoLocalizationModule.h"
#include "ExpoNetworkModule.h"
#include "ExpoNotificationsModule.h"
#include "ExpoSQLite.h"
#include "ExpoSecureStore.h"
#include "ExpoSharingModule.h"
#include "FantomRenderOutput.h"
#include "FrameWake.h"
#include "GtReactNativeModule.h"
#include "HostTimerRegistry.h"
#include "I18n.h"
#include "PlatformColor.h"
#include "ReanimatedModule.h"
#include "SafeArea.h"
#include "SerialWorker.h"
#include "WorkletsModule.h"
#include "unistyles/UnistylesHost.h"

#ifdef RNL_ENABLE_NITRO
#include "LinuxUIScheduler.h"

#include <NitroModules/CallInvokerDispatcher.hpp>
#include <NitroModules/InstallNitro.hpp>
#endif

#ifdef RNL_ENABLE_AUDIO_API
#include "AudioApiModule.h"
#endif

#ifdef RNL_ENABLE_OP_SQLITE
#include "OpSQLiteModule.h"
#endif

#ifdef RNL_ENABLE_WEBGPU
#include "WebGPUModule.h"
#endif

#include <FBReactNativeSpec/FBReactNativeSpecJSI.h>
#include <ReactCommon/CallInvoker.h>
#include <ReactCommon/CxxTurboModuleUtils.h>
#include <ReactCommon/TurboModule.h>
#include <ReactCommon/TurboModuleBinding.h>
#include <ReactCommon/TurboModuleUtils.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cxxreact/ReactNativeVersion.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <jsi/JSIDynamic.h>
#include <memory>
#include <optional>
#include <poll.h>
#include <random>
#include <spawn.h>
#include <string>
#include <string_view>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

#include <react/bridging/Bridging.h>
#include <react/bridging/Dynamic.h>
#include <react/bridging/Promise.h>
#include <react/coremodules/AppStateModule.h>
#include <react/coremodules/DeviceInfoModule.h>
#include <react/devsupport/SourceCodeModule.h>
#include <react/io/ImageLoaderModule.h>
#include <react/io/NetworkingModule.h>
#include <react/io/WebSocketModule.h>
#include <react/logging/NativeExceptionsManager.h>
#include <react/nativemodule/cputime/NativeCPUTime.h>
#include <react/nativemodule/defaults/DefaultTurboModules.h>
#include <react/nativemodule/intersectionobserver/NativeIntersectionObserver.h>
#include <react/nativemodule/mutationobserver/NativeMutationObserver.h>
#include <react/renderer/animated/AnimatedModule.h>
#include <react/renderer/animated/NativeAnimatedNodesManagerProvider.h>
#include <react/renderer/bridging/bridging.h>
#include <react/renderer/core/EventEmitter.h>
#include <react/renderer/core/RawEvent.h>
#include <react/renderer/mounting/stubs/stubs.h>
#include <react/renderer/uimanager/UIManagerBinding.h>
#include <react/timing/primitives.h>

extern char** environ;

namespace react_native_linux {

#ifdef RNL_HAS_SHARE
/** Read options on the JS thread. FileSharing's worker owns portal calls and AsyncPromise returns to JS. */
class RNShare final : public facebook::react::TurboModule {
    using Runtime = facebook::jsi::Runtime;
    using Value = facebook::jsi::Value;

public:
    RNShare(std::shared_ptr<facebook::react::CallInvoker> jsInvoker, FileSharing& sharing)
        : TurboModule("RNShare", std::move(jsInvoker)), sharing_(sharing) {
        methodMap_["getConstants"] = {0, [](Runtime& runtime, TurboModule&, const Value*, size_t) {
                                          return Value(facebook::jsi::Object(runtime));
                                      }};
        methodMap_["open"] = {1, &open};
        for (const char* name : {"shareSingle", "isPackageInstalled", "isBase64File"}) {
            methodMap_[name] = {1, &unsupported};
        }
    }

private:
    static Value unsupported(Runtime& runtime, TurboModule&, const Value*, size_t) {
        const auto promise = runtime.global().getPropertyAsObject(runtime, "Promise");
        return promise.getPropertyAsFunction(runtime, "reject")
            .callWithThis(runtime, promise, facebook::jsi::JSError(runtime, "Not implemented").value());
    }

    static Value open(Runtime& runtime, TurboModule& module, const Value* arguments, size_t count) {
        auto& self = static_cast<RNShare&>(module);
        const auto options =
            count != 0 && arguments[0].isObject() ? arguments[0].getObject(runtime) : facebook::jsi::Object(runtime);
        const auto url = options.getProperty(runtime, "url");
        const auto uri = url.isString() ? url.getString(runtime).utf8(runtime) : std::string{};
        const bool file = uri.starts_with("file:///");
        if ((!file && !uri.starts_with("https://") && !uri.starts_with("http://")) ||
            options.hasProperty(runtime, "urls") || uri.find('\0') != std::string::npos) {
            return unsupported(runtime, module, arguments, count);
        }
        facebook::react::AsyncPromise<folly::dynamic> promise(runtime, self.jsInvoker_);
        auto result = promise.get(runtime);
        self.sharing_.worker.post([promise = std::move(promise), uri, file, &sharing = self.sharing_]() mutable {
            try {
                if (!sharing.isAvailable()) {
                    promise.reject(facebook::react::Error("not_available"));
                    return;
                }
                if (file) {
                    sharing.share(pathFromFileUri(uri));
                } else {
                    sharing.openUri(uri);
                }
                promise.resolve(folly::dynamic::object("success", true)("message", "OK"));
            } catch (const std::exception&) {
                promise.reject(facebook::react::Error("not_available"));
            }
        });
        return result;
    }

    FileSharing& sharing_;
};
#endif

#ifdef RNL_ENABLE_NITRO
class NitroModules final : public facebook::react::TurboModule {
public:
    explicit NitroModules(std::shared_ptr<facebook::react::CallInvoker> jsInvoker)
        : TurboModule("NitroModules", std::move(jsInvoker)) {
        methodMap_["install"] = {0,
                                 [](facebook::jsi::Runtime& runtime, TurboModule& module, const facebook::jsi::Value*,
                                    size_t) -> facebook::jsi::Value {
                                     try {
                                         auto& invoker = static_cast<NitroModules&>(module).jsInvoker_;
                                         margelo::nitro::install(
                                             runtime, std::make_shared<margelo::nitro::CallInvokerDispatcher>(invoker));
                                         return facebook::jsi::Value::undefined();
                                     } catch (const std::exception& error) {
                                         return facebook::jsi::String::createFromUtf8(runtime, error.what());
                                     }
                                 }};
    }
};
#endif

/**
 * `NativeDeviceInfo` answered from this surface's `DimensionsSource` instead of from a platform-wide lookup, which
 * is the bug this module exists not to have (rn-macos#2296).
 *
 * `windowPhysicalPixels` and `screenPhysicalPixels` stay absent: they are the Android half of the payload, and the
 * generated bridging omits an empty `std::optional` rather than sending a null JavaScript would have to defend
 * against.
 */
class LinuxDeviceInfoModule final : public facebook::react::NativeDeviceInfoCxxSpec<LinuxDeviceInfoModule> {
public:
    LinuxDeviceInfoModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker,
                          std::shared_ptr<DimensionsSource> dimensionsSource)
        : NativeDeviceInfoCxxSpec(std::move(jsInvoker)), dimensionsSource_(std::move(dimensionsSource)) {}

    facebook::react::DeviceInfoConstants getConstants(facebook::jsi::Runtime& /*runtime*/) {
        return facebook::react::DeviceInfoConstants{.Dimensions = toPayload(dimensionsSource_->metrics())};
    }

    void emitDimensionsChange(const DisplayMetrics& metrics) {
        emitDeviceEvent("didUpdateDimensions",
                        [payload = toPayload(metrics), jsInvoker = jsInvoker_](
                            facebook::jsi::Runtime& runtime, std::vector<facebook::jsi::Value>& arguments) {
                            arguments.emplace_back(facebook::react::bridging::toJs(runtime, payload, jsInvoker));
                        });
    }

private:
    static facebook::react::DimensionsPayload toPayload(const DisplayMetrics& metrics) {
        const facebook::react::DisplayMetrics displayMetrics{metrics.width, metrics.height, metrics.scale,
                                                             metrics.fontScale};

        return facebook::react::DimensionsPayload{.window = displayMetrics, .screen = displayMetrics};
    }

    std::shared_ptr<DimensionsSource> dimensionsSource_;
};

class SafeAreaContextModule final : public facebook::react::TurboModule {
public:
    static constexpr std::string_view kModuleName = "RNCSafeAreaContext";

    SafeAreaContextModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker,
                          std::shared_ptr<const DimensionsSource> dimensions)
        : TurboModule(std::string(kModuleName), std::move(jsInvoker)), dimensions_(std::move(dimensions)) {
        methodMap_["getConstants"] = {
            0, [](facebook::jsi::Runtime& runtime, TurboModule& module, const facebook::jsi::Value*, size_t) {
                const auto display = static_cast<SafeAreaContextModule&>(module).dimensions_->metrics();
                const facebook::react::Size size{.width = static_cast<facebook::react::Float>(display.width),
                                                 .height = static_cast<facebook::react::Float>(display.height)};
                const auto metrics = safeAreaMetrics({.origin = {}, .size = size});

                return facebook::jsi::valueFromDynamic(runtime,
                                                       folly::dynamic::object("initialWindowMetrics", metrics));
            }};
    }

private:
    std::shared_ptr<const DimensionsSource> dimensions_;
};

/**
 * `NativeAppearance` answered from this host's `AppearanceModel`, which is where the portal signal and the
 * `setColorScheme` override meet (#260). The module owns no policy of its own: `getColorScheme` is the model's
 * resolved answer, `setColorScheme` hands the model a decoded override — `auto` and `unspecified` from
 * `ColorSchemeOverride` are "no override", which is what clearing means — and `appearanceChanged` is emitted from
 * the model's change listener, so a portal signal and an override change reach JavaScript by one path.
 *
 * `addListener` and `removeListeners` are the `RCTEventEmitter` bookkeeping every event-emitting module's spec
 * carries, and are empty here for the same reason they are in upstream's C++ modules: the emit goes through
 * `emitDeviceEvent`, which needs no subscription count to reach `RCTDeviceEventEmitter`. They cannot be factored
 * into a shared base: a CRTP spec resolves `&T::addListener` to a pointer to member of whichever class actually
 * declares it, so an inherited, non-overridden `addListener` binds to the base's type instead of `T`'s and the
 * spec's own `bridging::callFromJs<void>(rt, &T::addListener, ...)` fails to compile.
 */
// jscpd:ignore-start — the CRTP constraint the docblock above states: every event-following module's addListener
// and removeListeners are necessarily this exact pair, declared directly, or the generated spec does not compile.
class LinuxAppearanceModule final : public facebook::react::NativeAppearanceCxxSpec<LinuxAppearanceModule> {
public:
    LinuxAppearanceModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker,
                          std::shared_ptr<AppearanceModel> appearanceModel)
        : NativeAppearanceCxxSpec(std::move(jsInvoker)), appearanceModel_(std::move(appearanceModel)) {}

    std::string getColorScheme(facebook::jsi::Runtime& /*runtime*/) {
        return std::string(nameOfColorScheme(appearanceModel_->colorScheme()));
    }

    void setColorScheme(facebook::jsi::Runtime& /*runtime*/, const std::string& colorSchemeOverride) {
        appearanceModel_->setColorScheme(colorSchemeFromName(colorSchemeOverride));
    }

    void addListener(facebook::jsi::Runtime& /*runtime*/, const std::string& /*eventName*/) {}

    void removeListeners(facebook::jsi::Runtime& /*runtime*/, double /*count*/) {}

    void emitAppearanceChange(ColorScheme colorScheme) {
        emitDeviceEvent("appearanceChanged",
                        [colorSchemeName = std::string(nameOfColorScheme(colorScheme))](
                            facebook::jsi::Runtime& runtime, std::vector<facebook::jsi::Value>& arguments) {
                            facebook::jsi::Object preferences(runtime);

                            preferences.setProperty(runtime, "colorScheme",
                                                    facebook::jsi::String::createFromUtf8(runtime, colorSchemeName));
                            arguments.emplace_back(std::move(preferences));
                        });
    }

private:
    std::shared_ptr<AppearanceModel> appearanceModel_;
};

// jscpd:ignore-end

/**
 * `NativeAppState` (#765) answered from `AppStateModel`, which the frame thread feeds the window's activation. The
 * `AppState` and `AppStateConstants` bridging types are upstream's, from `ReactCxxPlatform`'s `AppStateModule.h`,
 * whose module itself is a stub that answers an empty state. `getCurrentAppState` never fails, as
 * react-native-windows' never does, because the answer is already on hand.
 *
 * `emitAppStateChange` is the model's change listener: `appStateDidChange` when the status changed and
 * `appStateFocusChange` when the focus did, the two events `AppState.js` turns into `change` and `focus`/`blur`.
 */
// jscpd:ignore-start — see the CRTP note on LinuxAppearanceModule's addListener/removeListeners above: the same
// exact pair, unavoidably, for the same reason.
class LinuxAppStateModule final : public facebook::react::NativeAppStateCxxSpec<LinuxAppStateModule> {
public:
    LinuxAppStateModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker,
                        std::shared_ptr<AppStateModel> appStateModel)
        : NativeAppStateCxxSpec(std::move(jsInvoker)), appStateModel_(std::move(appStateModel)) {}

    facebook::react::AppStateConstants getConstants(facebook::jsi::Runtime& /*runtime*/) {
        return facebook::react::AppStateConstants{.initialAppState = currentStatusName()};
    }

    void getCurrentAppState(facebook::jsi::Runtime& /*runtime*/,
                            const facebook::react::AsyncCallback<facebook::react::AppState>& success,
                            const facebook::jsi::Function& /*error*/) {
        success(facebook::react::AppState{.app_state = currentStatusName()});
    }

    void addListener(facebook::jsi::Runtime& /*runtime*/, const std::string& /*eventName*/) {}

    void removeListeners(facebook::jsi::Runtime& /*runtime*/, double /*count*/) {}

    // jscpd:ignore-end

    void emitAppStateChange(const AppStateSnapshot& previous, const AppStateSnapshot& next) {
        if (next.status != previous.status) {
            emitDeviceEvent(
                "appStateDidChange",
                [appState = facebook::react::AppState{.app_state = std::string(nameOfAppStatus(next.status))},
                 jsInvoker = jsInvoker_](facebook::jsi::Runtime& runtime,
                                         std::vector<facebook::jsi::Value>& arguments) {
                    arguments.emplace_back(facebook::react::bridging::toJs(runtime, appState, jsInvoker));
                });
        }

        if (next.isFocused != previous.isFocused) {
            emitDeviceEvent("appStateFocusChange",
                            [isFocused = next.isFocused](facebook::jsi::Runtime& /*runtime*/,
                                                         std::vector<facebook::jsi::Value>& arguments) {
                                arguments.emplace_back(isFocused);
                            });
        }
    }

private:
    std::string currentStatusName() const { return std::string(nameOfAppStatus(appStateModel_->current().status)); }

    std::shared_ptr<AppStateModel> appStateModel_;
};

/**
 * `NativeLinkingManagerCxxSpec` (#363), backed by `ActivationModel`. `getInitialURL` answers whatever URL last
 * reached this process — this process's own launch `argv` or a later instance's forwarded one — and
 * `emitActivationUrl` is `ActivationModel`'s change listener, so a later activation reaches JavaScript as a `url`
 * device event the same way a portal signal reaches it as `appearanceChanged`.
 *
 * `canOpenURL` and `openURL` have no per-scheme handler registry to consult on this platform, so both go through
 * `xdg-open`: `canOpenURL` is optimistic (`xdg-open` itself decides, and does not expose a dry-run check). `openURL`
 * settles the way iOS's and Windows' do, on whether a handler took the URL (#768): it rejects when `xdg-open` cannot
 * be spawned or exits non-zero, with the reason its exit status stands for, and resolves when it exits 0. Some
 * handlers keep `xdg-open` waiting until the launched application quits, so a `xdg-open` still running after
 * `kOpenerExitWait` counts as launched; a handler that finds nothing to open fails within milliseconds. `openSettings`
 * has no desktop equivalent to open and rejects saying so; a real per-application settings surface is out of this
 * module's scope (#23).
 *
 * Threading contract: `xdg-open` is spawned on the JavaScript thread and waited for on `openerExits_`, which settles
 * each promise back on the JavaScript thread through the call invoker. Each wait ends by its own spawn's deadline, so
 * waits queued behind a blocking handler overlap it rather than add to it. A `xdg-open` still running at its
 * deadline is handed to a detached thread that holds only its descriptor and reaps it, so no exit leaves a zombie.
 * Both waits retry through a signal that interrupts them, since an embedder's handler need not set `SA_RESTART`.
 * The worker runs every queued wait before it joins, which bounds teardown by `kOpenerExitWait`.
 */
// jscpd:ignore-start — see the CRTP note on LinuxAppearanceModule's addListener/removeListeners above: the same
// exact pair, unavoidably, for the same reason.
class LinuxLinkingModule final : public facebook::react::NativeLinkingManagerCxxSpec<LinuxLinkingModule> {
public:
    LinuxLinkingModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker,
                       std::shared_ptr<ActivationModel> activationModel)
        : NativeLinkingManagerCxxSpec(std::move(jsInvoker)), activationModel_(std::move(activationModel)) {}

    facebook::jsi::Value getInitialURL(facebook::jsi::Runtime& runtime) {
        const std::optional<std::string> url = activationModel_->currentUrl();

        if (!url.has_value()) {
            return facebook::jsi::Value::null();
        }

        return facebook::jsi::String::createFromUtf8(runtime, url.value());
    }

    facebook::react::AsyncPromise<bool> canOpenURL(facebook::jsi::Runtime& runtime, std::string /*url*/) {
        facebook::react::AsyncPromise<bool> promise(runtime, jsInvoker_);
        promise.resolve(true);

        return promise;
    }

    facebook::react::AsyncPromise<> openURL(facebook::jsi::Runtime& runtime, std::string url) {
        facebook::react::AsyncPromise<> promise(runtime, jsInvoker_);
        std::array<char*, 3> spawnArguments{const_cast<char*>("xdg-open"), url.data(), nullptr};
        int opener = -1;
        const int spawnError = pidfd_spawnp(&opener, "xdg-open", nullptr, nullptr, spawnArguments.data(), environ);

        if (spawnError != 0) {
            promise.reject(facebook::react::Error(std::strerror(spawnError)));

            return promise;
        }

        openerExits_.post([promise, opener, url = std::move(url),
                           deadline = std::chrono::steady_clock::now() + kOpenerExitWait]() mutable {
            settleWhenOpenerExits(promise, opener, url, deadline);
        });

        return promise;
    }

    facebook::react::AsyncPromise<> openSettings(facebook::jsi::Runtime& runtime) {
        facebook::react::AsyncPromise<> promise(runtime, jsInvoker_);
        promise.reject(facebook::react::Error("openSettings has no desktop equivalent on Linux"));

        return promise;
    }

    void addListener(facebook::jsi::Runtime& /*runtime*/, const std::string& /*eventName*/) {}

    void removeListeners(facebook::jsi::Runtime& /*runtime*/, double /*count*/) {}

    // jscpd:ignore-end

    void emitActivationUrl(const std::string& url) {
        emitDeviceEvent("url", [url](facebook::jsi::Runtime& runtime, std::vector<facebook::jsi::Value>& arguments) {
            facebook::jsi::Object eventPayload(runtime);

            eventPayload.setProperty(runtime, "url", facebook::jsi::String::createFromUtf8(runtime, url));
            arguments.emplace_back(std::move(eventPayload));
        });
    }

private:
    static constexpr std::chrono::milliseconds kOpenerExitWait{2000};

    static void settleWhenOpenerExits(facebook::react::AsyncPromise<>& promise, int opener, const std::string& url,
                                      std::chrono::steady_clock::time_point deadline) {
        pollfd openerExit{.fd = opener, .events = POLLIN, .revents = 0};
        int ready = -1;

        do {
            const auto remaining =
                std::chrono::ceil<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
            ready = poll(&openerExit, 1, static_cast<int>(std::max<std::int64_t>(remaining.count(), 0)));
        } while (ready < 0 && errno == EINTR);

        if (ready <= 0) {
            const int pollError = ready < 0 ? errno : 0;

            std::thread([opener] {
                siginfo_t ignored{};
                reapOpener(opener, ignored);
            }).detach();

            if (pollError == 0) {
                promise.resolve();
            } else {
                promise.reject(openFailure(url, std::strerror(pollError)));
            }

            return;
        }

        siginfo_t ending{};
        const int waitError = reapOpener(opener, ending);

        if (waitError != 0) {
            promise.reject(openFailure(url, std::strerror(waitError)));
        } else if (ending.si_code == CLD_EXITED && ending.si_status == 0) {
            promise.resolve();
        } else {
            promise.reject(openFailure(url, openerFailure(ending)));
        }
    }

    /**
     * Waits for `opener` to end, through any interrupting signal, and closes it once there is nothing left to reap:
     * after the wait succeeds, or fails for a reason other than a signal. `waitid`'s errno, or 0.
     */
    static int reapOpener(int opener, siginfo_t& ending) {
        int result = -1;

        do {
            result = waitid(P_PIDFD, static_cast<id_t>(opener), &ending, WEXITED);
        } while (result != 0 && errno == EINTR);

        const int waitError = result == 0 ? 0 : errno;

        close(opener);

        return waitError;
    }

    static facebook::react::Error openFailure(const std::string& url, std::string_view reason) {
        return facebook::react::Error("Unable to open URL: " + url + " (" + std::string(reason) + ")");
    }

    /** The meaning `xdg-open(1)` documents for its exit statuses 1-4, the signal that killed it, or the raw status. */
    static std::string openerFailure(const siginfo_t& ending) {
        static constexpr std::array<std::string_view, 5> kExitReasons{
            "", "error in command line syntax", "the file does not exist", "a required tool could not be found",
            "the action failed"};

        if (ending.si_code != CLD_EXITED) {
            return "xdg-open was killed by signal " + std::to_string(ending.si_status);
        }

        if (static_cast<std::size_t>(ending.si_status) < kExitReasons.size()) {
            return "xdg-open: " + std::string(kExitReasons.at(static_cast<std::size_t>(ending.si_status)));
        }

        return "xdg-open exited with status " + std::to_string(ending.si_status);
    }

    std::shared_ptr<ActivationModel> activationModel_;
    SerialWorker openerExits_;
};

/**
 * `NativeI18nManager` (#72), over `I18nModel`. `getConstants` answers the direction the choices resolve to now, but
 * React Native's `I18nManager.js` reads it once, so `I18nManager.isRTL` keeps its startup value until the bundle
 * reloads, as upstream's does; the surface itself flips on the next frame, through `WindowSession`.
 */
class LinuxI18nManagerModule final : public facebook::react::NativeI18nManagerCxxSpec<LinuxI18nManagerModule> {
public:
    LinuxI18nManagerModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker,
                           std::shared_ptr<I18nModel> i18nModel, std::weak_ptr<UnistylesHost> unistyles)
        : NativeI18nManagerCxxSpec(std::move(jsInvoker)), i18nModel_(std::move(i18nModel)),
          unistyles_(std::move(unistyles)) {}

    facebook::jsi::Object getConstants(facebook::jsi::Runtime& runtime) {
        facebook::jsi::Object constants(runtime);

        constants.setProperty(runtime, "isRTL", i18nModel_->isRightToLeft());
        constants.setProperty(runtime, "doLeftAndRightSwapInRTL", i18nModel_->doesSwapLeftAndRightInRightToLeft());
        constants.setProperty(runtime, "localeIdentifier",
                              facebook::jsi::String::createFromUtf8(runtime, i18nModel_->localeIdentifier()));

        return constants;
    }

    void allowRTL(facebook::jsi::Runtime&, bool isAllowed) { updateDirection(&I18nModel::allowRightToLeft, isAllowed); }

    void forceRTL(facebook::jsi::Runtime&, bool isForced) { updateDirection(&I18nModel::forceRightToLeft, isForced); }

    void swapLeftAndRightInRTL(facebook::jsi::Runtime& /*runtime*/, bool isSwapped) {
        i18nModel_->swapLeftAndRightInRightToLeft(isSwapped);
    }

private:
    void updateDirection(auto setter, bool value) {
#ifdef RNL_ENABLE_UNISTYLES
        const bool previous = i18nModel_->isRightToLeft();
#endif
        std::invoke(setter, *i18nModel_, value);
#ifdef RNL_ENABLE_UNISTYLES
        if (auto host = unistyles_.lock(); host && previous != i18nModel_->isRightToLeft()) {
            host->directionChanged();
        }
#endif
    }

    std::shared_ptr<I18nModel> i18nModel_;
    std::weak_ptr<UnistylesHost> unistyles_;
};

/**
 * `StatusBarManager` (#797). A desktop window has no status bar, so the height is 0 and every setter does nothing, as
 * react-native-windows' `StatusBarManager` answers the same Android spec and react-native-macos' `RCTStatusBarManager`
 * answers on macOS. `StatusBar.js` imports both platform specs, and each one calls `getEnforcing` as it loads, so the
 * module has to exist even though `StatusBar.js` calls it only when `Platform.OS` is `ios` or `android`.
 */
class LinuxStatusBarManagerModule final
    : public facebook::react::NativeStatusBarManagerAndroidCxxSpec<LinuxStatusBarManagerModule> {
public:
    explicit LinuxStatusBarManagerModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker)
        : NativeStatusBarManagerAndroidCxxSpec(std::move(jsInvoker)) {}

    facebook::jsi::Object getConstants(facebook::jsi::Runtime& runtime) {
        facebook::jsi::Object constants(runtime);

        constants.setProperty(runtime, "HEIGHT", 0);

        return constants;
    }

    void setStyle(facebook::jsi::Runtime& /*runtime*/, const std::optional<facebook::jsi::String>& /*statusBarStyle*/) {
    }

    void setHidden(facebook::jsi::Runtime& /*runtime*/, bool /*hidden*/) {}
};

/**
 * `RNAsyncStorage`, the native module `@react-native-async-storage/async-storage` 3.x resolves on any platform that
 * is not web or Windows (#23), over `KeyValueStore`. Written against `TurboModule::methodMap_` rather than a
 * generated spec, because the spec belongs to a package this one does not depend on. `legacy_*` is the v2 surface
 * `getLegacyStorage()` calls, kept in the database named by the empty string; `legacy_multiMerge` is in the spec
 * but no 3.x code path calls it, so it rejects rather than carrying a JSON merge nobody exercises.
 *
 * Every method runs synchronously on the JavaScript thread and settles its promise before returning: the store is
 * one local SQLite file, and a key-value batch costs less than the hop to a worker and back.
 */
class LinuxAsyncStorageModule final : public facebook::react::TurboModule {
public:
    static constexpr std::string_view kModuleName = "RNAsyncStorage";

    LinuxAsyncStorageModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker,
                            std::shared_ptr<KeyValueStore> store)
        : TurboModule(std::string(kModuleName), std::move(jsInvoker)), store_(std::move(store)) {
        methodMap_["getValues"] = {
            2, [](Runtime& runtime, TurboModule& turboModule, const Value* arguments, size_t count) {
                return settle(
                    runtime,
                    [&](KeyValueStore& store) {
                        return toEntryObjects(runtime, store.get(databaseName(runtime, argument(arguments, count, 0)),
                                                                 toStrings(runtime, argument(arguments, count, 1))));
                    },
                    turboModule);
            }};
        methodMap_["setValues"] = {
            2, [](Runtime& runtime, TurboModule& turboModule, const Value* arguments, size_t count) {
                return settle(
                    runtime,
                    [&](KeyValueStore& store) {
                        const std::vector<KeyValueStore::Entry> entries =
                            fromEntries(runtime, argument(arguments, count, 1));

                        store.set(databaseName(runtime, argument(arguments, count, 0)), entries);

                        return toEntryObjects(runtime, entries);
                    },
                    turboModule);
            }};
        methodMap_["removeValues"] = {
            2, [](Runtime& runtime, TurboModule& turboModule, const Value* arguments, size_t count) {
                return settle(
                    runtime,
                    [&](KeyValueStore& store) {
                        store.remove(databaseName(runtime, argument(arguments, count, 0)),
                                     toStrings(runtime, argument(arguments, count, 1)));

                        return Value::undefined();
                    },
                    turboModule);
            }};
        methodMap_["getKeys"] = {
            1, [](Runtime& runtime, TurboModule& turboModule, const Value* arguments, size_t count) {
                return settle(
                    runtime,
                    [&](KeyValueStore& store) {
                        return toStringArray(runtime, store.keys(databaseName(runtime, argument(arguments, count, 0))));
                    },
                    turboModule);
            }};
        methodMap_["clearStorage"] = {
            1, [](Runtime& runtime, TurboModule& turboModule, const Value* arguments, size_t count) {
                return settle(
                    runtime,
                    [&](KeyValueStore& store) {
                        store.clear(databaseName(runtime, argument(arguments, count, 0)));

                        return Value::undefined();
                    },
                    turboModule);
            }};
        methodMap_["legacy_multiGet"] = {
            1, [](Runtime& runtime, TurboModule& turboModule, const Value* arguments, size_t count) {
                return settle(
                    runtime,
                    [&](KeyValueStore& store) {
                        return toEntryPairs(
                            runtime, store.get(kLegacyDatabase, toStrings(runtime, argument(arguments, count, 0))));
                    },
                    turboModule);
            }};
        methodMap_["legacy_multiSet"] = {
            1, [](Runtime& runtime, TurboModule& turboModule, const Value* arguments, size_t count) {
                return settle(
                    runtime,
                    [&](KeyValueStore& store) {
                        store.set(kLegacyDatabase, fromEntries(runtime, argument(arguments, count, 0)));

                        return Value::undefined();
                    },
                    turboModule);
            }};
        methodMap_["legacy_multiRemove"] = {
            1, [](Runtime& runtime, TurboModule& turboModule, const Value* arguments, size_t count) {
                return settle(
                    runtime,
                    [&](KeyValueStore& store) {
                        store.remove(kLegacyDatabase, toStrings(runtime, argument(arguments, count, 0)));

                        return Value::undefined();
                    },
                    turboModule);
            }};
        methodMap_["legacy_multiMerge"] = {1, [](Runtime& runtime, TurboModule& turboModule, const Value*, size_t) {
                                               return settle(
                                                   runtime,
                                                   [](KeyValueStore&) -> Value {
                                                       throw std::runtime_error(
                                                           "AsyncStorage: legacy_multiMerge is not supported on Linux");
                                                   },
                                                   turboModule);
                                           }};
        methodMap_["legacy_getAllKeys"] = {
            0, [](Runtime& runtime, TurboModule& turboModule, const Value*, size_t) {
                return settle(
                    runtime, [&](KeyValueStore& store) { return toStringArray(runtime, store.keys(kLegacyDatabase)); },
                    turboModule);
            }};
        methodMap_["legacy_clear"] = {0, [](Runtime& runtime, TurboModule& turboModule, const Value*, size_t) {
                                          return settle(
                                              runtime,
                                              [](KeyValueStore& store) {
                                                  store.clear(kLegacyDatabase);

                                                  return Value::undefined();
                                              },
                                              turboModule);
                                      }};
    }

private:
    using Runtime = facebook::jsi::Runtime;
    using Value = facebook::jsi::Value;

    static constexpr const char* kLegacyDatabase = "";

    template <typename Operation>
    static Value settle(Runtime& runtime, Operation&& operation, TurboModule& turboModule) {
        KeyValueStore& store = *static_cast<LinuxAsyncStorageModule&>(turboModule).store_;

        return facebook::react::createPromiseAsJSIValue(
            runtime, [&](Runtime& /*promiseRuntime*/, const std::shared_ptr<facebook::react::Promise>& promise) {
                try {
                    promise->resolve(operation(store));
                } catch (const std::exception& error) {
                    promise->reject(error.what());
                }
            });
    }

    static const Value& argument(const Value* arguments, size_t count, size_t index) {
        if (index >= count) {
            throw std::invalid_argument("AsyncStorage: argument " + std::to_string(index) + " is missing");
        }

        return arguments[index];
    }

    static std::string databaseName(Runtime& runtime, const Value& value) {
        return value.asString(runtime).utf8(runtime);
    }

    static std::vector<std::string> toStrings(Runtime& runtime, const Value& value) {
        const facebook::jsi::Array array = value.asObject(runtime).asArray(runtime);
        std::vector<std::string> strings;

        for (size_t index = 0; index < array.size(runtime); ++index) {
            strings.push_back(array.getValueAtIndex(runtime, index).asString(runtime).utf8(runtime));
        }

        return strings;
    }

    static std::optional<std::string> optionalString(Runtime& runtime, const Value& value) {
        if (value.isString()) {
            return value.getString(runtime).utf8(runtime);
        }

        return std::nullopt;
    }

    static Value valueOf(Runtime& runtime, const std::optional<std::string>& value) {
        if (value.has_value()) {
            return facebook::jsi::String::createFromUtf8(runtime, value.value());
        }

        return Value::null();
    }

    static Value toStringArray(Runtime& runtime, const std::vector<std::string>& strings) {
        facebook::jsi::Array array(runtime, strings.size());

        for (size_t index = 0; index < strings.size(); ++index) {
            array.setValueAtIndex(runtime, index, facebook::jsi::String::createFromUtf8(runtime, strings[index]));
        }

        return array;
    }

    /** `{ key, value }` objects from `setValues`, `[key, value]` pairs from `legacy_multiSet`. */
    static std::vector<KeyValueStore::Entry> fromEntries(Runtime& runtime, const Value& value) {
        const facebook::jsi::Array array = value.asObject(runtime).asArray(runtime);
        std::vector<KeyValueStore::Entry> entries;

        for (size_t index = 0; index < array.size(runtime); ++index) {
            const facebook::jsi::Object element = array.getValueAtIndex(runtime, index).asObject(runtime);

            if (element.isArray(runtime)) {
                const facebook::jsi::Array pair = element.getArray(runtime);

                entries.emplace_back(pair.getValueAtIndex(runtime, 0).asString(runtime).utf8(runtime),
                                     optionalString(runtime, pair.getValueAtIndex(runtime, 1)));
            } else {
                entries.emplace_back(element.getProperty(runtime, "key").asString(runtime).utf8(runtime),
                                     optionalString(runtime, element.getProperty(runtime, "value")));
            }
        }

        return entries;
    }

    static Value toEntryObjects(Runtime& runtime, const std::vector<KeyValueStore::Entry>& entries) {
        facebook::jsi::Array array(runtime, entries.size());

        for (size_t index = 0; index < entries.size(); ++index) {
            facebook::jsi::Object entry(runtime);

            entry.setProperty(runtime, "key", facebook::jsi::String::createFromUtf8(runtime, entries[index].first));
            entry.setProperty(runtime, "value", valueOf(runtime, entries[index].second));
            array.setValueAtIndex(runtime, index, std::move(entry));
        }

        return array;
    }

    static Value toEntryPairs(Runtime& runtime, const std::vector<KeyValueStore::Entry>& entries) {
        facebook::jsi::Array array(runtime, entries.size());

        for (size_t index = 0; index < entries.size(); ++index) {
            array.setValueAtIndex(runtime, index,
                                  facebook::jsi::Array::createWithElements(
                                      runtime, facebook::jsi::String::createFromUtf8(runtime, entries[index].first),
                                      valueOf(runtime, entries[index].second)));
        }

        return array;
    }

    std::shared_ptr<KeyValueStore> store_;
};

/**
 * `NativeFantomCxx` (#210, #423): the methods upstream Fantom's in-runtime test harness
 * (`private/react-native-fantom/runtime/setup.js`) and its itests call. `reportTestSuiteResultsJSON` prints the
 * suite's results on one `[fantom]` line for `scripts/fantom.ts` to read, and `validateEmptyMessageQueue` asks
 * nothing of a host whose queues drain on their own. `flushMessageQueue` runs every task queued on the itest
 * runtime's `StubMessageQueue`, re-entrantly from inside the call, which is what `Fantom.runTask` and the work loop
 * stand on, and `setTimerMockEnabled`, `advanceTimers`, `runAllTimers` and `getPendingTimerCount` are Fantom's timer
 * mock over `HostTimerRegistry`'s mock mode, `startSurface` and `stopSurface` are `Fantom.createRoot`'s surfaces on
 * the Fabric host, `enqueueNativeEvent` and `flushEventQueue` are `Fantom.dispatchNativeEvent`, and
 * `getRenderedOutput` is `root.getRenderedOutput()`; all ten exist only where the registry was given an itest run's
 * `FantomRunControls`.
 * `forceHighResTimeStamp` pins `HighResTimeStamp::now()` for the whole process, or unpins it given no number, exactly
 * as upstream's tester does; the hook exists only in a debug build, so an optimised one throws upstream's own message
 * instead. Every other method of the spec drives a surface, an event or a timer mock this runner does not provide yet,
 * so it is absent and a test that calls one fails naming it.
 */
/**
 * `DevSettings` for a `dev=true` bundle, whose startup requires the module (#79). `reload` and `reloadWithReason` —
 * which HMRClient calls when an edit reaches a module that is not a Fast Refresh boundary — only raise a flag the
 * host polls (#81): the instance cannot tear itself down from inside its own JavaScript thread. Every other member is
 * a no-op, because this platform has no dev menu, element inspector or debugger launcher to toggle. Upstream's C++
 * `DevSettingsModule` is not used because it links `DevServerHelper`, which needs OpenSSL and the inspector for its
 * one call, `openDebugger`.
 */
class LinuxDevSettingsModule final : public facebook::react::NativeDevSettingsCxxSpec<LinuxDevSettingsModule> {
public:
    LinuxDevSettingsModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker,
                           std::shared_ptr<std::atomic<bool>> reloadRequested)
        : NativeDevSettingsCxxSpec(std::move(jsInvoker)), reloadRequested_(std::move(reloadRequested)) {}

    void reload(facebook::jsi::Runtime& /*runtime*/) {
        reloadRequested_->store(true);
        FrameWake::shared().signal();
    }

    void reloadWithReason(facebook::jsi::Runtime& runtime, const std::string& reason) {
        std::cerr << "[rnl-reload] requested: " << reason << std::endl;
        reload(runtime);
    }

    void onFastRefresh(facebook::jsi::Runtime& /*runtime*/) {}

    void setHotLoadingEnabled(facebook::jsi::Runtime& /*runtime*/, bool /*isHotLoadingEnabled*/) {}

    void setIsDebuggingRemotely(facebook::jsi::Runtime& /*runtime*/, bool /*isDebuggingRemotelyEnabled*/) {}

    void setProfilingEnabled(facebook::jsi::Runtime& /*runtime*/, bool /*isProfilingEnabled*/) {}

    void toggleElementInspector(facebook::jsi::Runtime& /*runtime*/) {}

    void addMenuItem(facebook::jsi::Runtime& /*runtime*/, const std::string& /*title*/) {}

    void setIsShakeToShowDevMenuEnabled(facebook::jsi::Runtime& /*runtime*/, bool /*enabled*/) {}

    void openDebugger(facebook::jsi::Runtime& /*runtime*/) {}

    void addListener(facebook::jsi::Runtime& /*runtime*/, const std::string& /*eventName*/) {}

    void removeListeners(facebook::jsi::Runtime& /*runtime*/, double /*count*/) {}

private:
    std::shared_ptr<std::atomic<bool>> reloadRequested_;
};

class LinuxFantomModule final : public facebook::react::TurboModule {
public:
    static constexpr std::string_view kModuleName = "NativeFantomCxx";

    LinuxFantomModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker,
                      std::optional<FantomRunControls> fantomRunControls)
        : TurboModule(std::string(kModuleName), std::move(jsInvoker)),
          fantomRunControls_(std::move(fantomRunControls)) {
        methodMap_["reportTestSuiteResultsJSON"] = {1, [](facebook::jsi::Runtime& runtime, TurboModule& /*turboModule*/,
                                                          const facebook::jsi::Value* arguments, size_t count) {
                                                        if (count > 0 && arguments[0].isString()) {
                                                            std::cout << "[fantom] "
                                                                      << arguments[0].getString(runtime).utf8(runtime)
                                                                      << std::endl;
                                                        }

                                                        return facebook::jsi::Value::undefined();
                                                    }};
        methodMap_["validateEmptyMessageQueue"] = {0,
                                                   [](facebook::jsi::Runtime& /*runtime*/, TurboModule& /*turboModule*/,
                                                      const facebook::jsi::Value* /*arguments*/,
                                                      size_t /*count*/) { return facebook::jsi::Value::undefined(); }};
        methodMap_["forceHighResTimeStamp"] = {1, &forceHighResTimeStamp};

        if (fantomRunControls_.has_value()) {
            methodMap_["flushMessageQueue"] = {0, &flushMessageQueue};
            methodMap_["setTimerMockEnabled"] = {1, &setTimerMockEnabled};
            methodMap_["advanceTimers"] = {1, &advanceTimers};
            methodMap_["runAllTimers"] = {0, &runAllTimers};
            methodMap_["getPendingTimerCount"] = {0, &getPendingTimerCount};
            methodMap_["startSurface"] = {5, &startSurface};
            methodMap_["stopSurface"] = {1, &stopSurface};
            methodMap_["enqueueNativeEvent"] = {5, &enqueueNativeEvent};
            methodMap_["flushEventQueue"] = {0, &flushEventQueue};
            methodMap_["getRenderedOutput"] = {2, &getRenderedOutput};
        }
    }

private:
    static FantomRunControls& controlsOf(TurboModule& turboModule) {
        return *static_cast<LinuxFantomModule&>(turboModule).fantomRunControls_;
    }

    static facebook::jsi::Value flushMessageQueue(facebook::jsi::Runtime& /*runtime*/, TurboModule& turboModule,
                                                  const facebook::jsi::Value* /*arguments*/, size_t /*count*/) {
        controlsOf(turboModule).flushMessageQueue();

        return facebook::jsi::Value::undefined();
    }

    static facebook::jsi::Value setTimerMockEnabled(facebook::jsi::Runtime& /*runtime*/, TurboModule& turboModule,
                                                    const facebook::jsi::Value* arguments, size_t count) {
        controlsOf(turboModule)
            .timerRegistry->setMockEnabled(count > 0 && arguments[0].isBool() && arguments[0].getBool());

        return facebook::jsi::Value::undefined();
    }

    static facebook::jsi::Value advanceTimers(facebook::jsi::Runtime& /*runtime*/, TurboModule& turboModule,
                                              const facebook::jsi::Value* arguments, size_t count) {
        controlsOf(turboModule)
            .timerRegistry->advanceTimersByTime(count > 0 && arguments[0].isNumber() ? arguments[0].getNumber() : 0.0);

        return facebook::jsi::Value::undefined();
    }

    static facebook::jsi::Value runAllTimers(facebook::jsi::Runtime& /*runtime*/, TurboModule& turboModule,
                                             const facebook::jsi::Value* /*arguments*/, size_t /*count*/) {
        controlsOf(turboModule).timerRegistry->runAllTimers();

        return facebook::jsi::Value::undefined();
    }

    /**
     * `startSurface(viewportWidth, viewportHeight, devicePixelRatio, viewportOffsetX, viewportOffsetY)`, answering
     * the new surface's id. Ids start at 11 and step by 10, as upstream's tester's do, which keeps them clear of the
     * Fabric host's own surface 1. The viewport offset goes into the surface's layout context, as upstream's tester
     * applies it.
     */
    static facebook::jsi::Value startSurface(facebook::jsi::Runtime& /*runtime*/, TurboModule& turboModule,
                                             const facebook::jsi::Value* arguments, size_t count) {
        LinuxFantomModule& module = static_cast<LinuxFantomModule&>(turboModule);
        const facebook::react::SurfaceId surfaceId = module.nextSurfaceId_;
        const facebook::react::Size viewport{
            .width = static_cast<facebook::react::Float>(numberAt(arguments, count, 0)),
            .height = static_cast<facebook::react::Float>(numberAt(arguments, count, 1))};

        module.nextSurfaceId_ += kSurfaceIdStep;
        module.fantomRunControls_->startSurface(
            surfaceId, viewport, static_cast<facebook::react::Float>(numberAt(arguments, count, 2)),
            {.x = static_cast<facebook::react::Float>(numberAt(arguments, count, 3)),
             .y = static_cast<facebook::react::Float>(numberAt(arguments, count, 4))});

        return {surfaceId};
    }

    static facebook::jsi::Value stopSurface(facebook::jsi::Runtime& /*runtime*/, TurboModule& turboModule,
                                            const facebook::jsi::Value* arguments, size_t count) {
        controlsOf(turboModule).stopSurface(static_cast<facebook::react::SurfaceId>(numberAt(arguments, count, 0)));

        return facebook::jsi::Value::undefined();
    }

    /**
     * `enqueueNativeEvent(shadowNode, type, payload, category, isUnique)`, as upstream's tester answers it: the event
     * goes to the node's own event emitter, and waits there for the beat `flushEventQueue` induces, as an event from
     * the compositor waits for the frame's.
     */
    static facebook::jsi::Value enqueueNativeEvent(facebook::jsi::Runtime& runtime, TurboModule& /*turboModule*/,
                                                   const facebook::jsi::Value* arguments, size_t count) {
        if (count < 2) {
            throw facebook::jsi::JSError(runtime, "enqueueNativeEvent expects a node and an event type");
        }

        const std::shared_ptr<const facebook::react::EventEmitter> eventEmitter =
            facebook::react::Bridging<std::shared_ptr<const facebook::react::ShadowNode>>::fromJs(runtime, arguments[0])
                ->getEventEmitter();
        std::string type = arguments[1].getString(runtime).utf8(runtime);
        folly::dynamic payload = count > 2 && arguments[2].isObject()
                                     ? facebook::jsi::dynamicFromValue(runtime, arguments[2])
                                     : folly::dynamic::object();

        if (count > 4 && arguments[4].isBool() && arguments[4].getBool()) {
            eventEmitter->dispatchUniqueEvent(std::move(type), std::move(payload));
        } else {
            eventEmitter->dispatchEvent(
                std::move(type), std::move(payload),
                count > 3 && arguments[3].isNumber()
                    ? static_cast<facebook::react::RawEvent::Category>(static_cast<int>(arguments[3].getNumber()))
                    : facebook::react::RawEvent::Category::Unspecified);
        }

        return facebook::jsi::Value::undefined();
    }

    static facebook::jsi::Value flushEventQueue(facebook::jsi::Runtime& /*runtime*/, TurboModule& turboModule,
                                                const facebook::jsi::Value* /*arguments*/, size_t /*count*/) {
        controlsOf(turboModule).flushEventQueue();

        return facebook::jsi::Value::undefined();
    }

    /**
     * `getRenderedOutput(surfaceId, {includeRoot, includeLayoutMetrics})`: the surface's current tree, flattened into
     * the view tree it mounts as, rendered the way upstream's tester renders it.
     */
    static facebook::jsi::Value getRenderedOutput(facebook::jsi::Runtime& runtime, TurboModule& /*turboModule*/,
                                                  const facebook::jsi::Value* arguments, size_t count) {
        const auto surfaceId = static_cast<facebook::react::SurfaceId>(numberAt(arguments, count, 0));
        std::shared_ptr<const facebook::react::RootShadowNode> rootShadowNode;

        facebook::react::UIManagerBinding::getBinding(runtime)->getUIManager().getShadowTreeRegistry().visit(
            surfaceId, [&rootShadowNode](const facebook::react::ShadowTree& shadowTree) {
                rootShadowNode = shadowTree.getCurrentRevision().rootShadowNode;
            });

        if (rootShadowNode == nullptr) {
            throw facebook::jsi::JSError(runtime,
                                         "getRenderedOutput: surface " + std::to_string(surfaceId) + " is not running");
        }

        return facebook::jsi::String::createFromUtf8(
            runtime, renderFantomOutput(facebook::react::buildStubViewTreeWithoutUsingDifferentiator(*rootShadowNode),
                                        optionAt(runtime, arguments, count, "includeRoot"),
                                        optionAt(runtime, arguments, count, "includeLayoutMetrics")));
    }

    static bool optionAt(facebook::jsi::Runtime& runtime, const facebook::jsi::Value* arguments, size_t count,
                         const char* name) {
        if (count < 2 || !arguments[1].isObject()) {
            return false;
        }

        const facebook::jsi::Value option = arguments[1].getObject(runtime).getProperty(runtime, name);

        return option.isBool() && option.getBool();
    }

    static double numberAt(const facebook::jsi::Value* arguments, size_t count, size_t index) {
        return index < count && arguments[index].isNumber() ? arguments[index].getNumber() : 0.0;
    }

    static facebook::jsi::Value getPendingTimerCount(facebook::jsi::Runtime& /*runtime*/, TurboModule& turboModule,
                                                     const facebook::jsi::Value* /*arguments*/, size_t /*count*/) {
        return {static_cast<double>(controlsOf(turboModule).timerRegistry->pendingMockTimerCount())};
    }

    static facebook::jsi::Value forceHighResTimeStamp(facebook::jsi::Runtime& runtime, TurboModule& /*turboModule*/,
                                                      const facebook::jsi::Value* arguments, size_t count) {
#ifdef REACT_NATIVE_DEBUG
        static_cast<void>(runtime);

        if (count > 0 && arguments[0].isNumber()) {
            const facebook::react::HighResTimeStamp now =
                facebook::react::HighResTimeStamp::fromDOMHighResTimeStamp(arguments[0].getNumber());

            facebook::react::HighResTimeStamp::setTimeStampProviderForTesting(
                [now]() { return now.toChronoSteadyClockTimePoint(); });
        } else {
            facebook::react::HighResTimeStamp::setTimeStampProviderForTesting(nullptr);
        }

        return facebook::jsi::Value::undefined();
#else
        static_cast<void>(arguments);
        static_cast<void>(count);

        throw facebook::jsi::JSError(runtime, "Mocking timers is not supported in optimized builds");
#endif
    }

    static constexpr facebook::react::SurfaceId kSurfaceIdStep = 10;

    std::optional<FantomRunControls> fantomRunControls_;
    facebook::react::SurfaceId nextSurfaceId_{11};
};

/**
 * `PlatformConstants` (#23), which `Platform.linux.ts` reads for `Platform.constants` and `Platform.Version`: the
 * React Native version this host was compiled from, which a development bundle compares with its own and reports a
 * mismatch against, and the kernel release as the OS version, which is what `uname -r` names on every distribution.
 */
class LinuxPlatformConstantsModule final : public facebook::react::TurboModule {
public:
    static constexpr std::string_view kModuleName = "PlatformConstants";

    explicit LinuxPlatformConstantsModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker)
        : TurboModule(std::string(kModuleName), std::move(jsInvoker)) {
        methodMap_["getConstants"] = {
            0,
            [](facebook::jsi::Runtime& runtime, TurboModule& /*turboModule*/, const facebook::jsi::Value* /*arguments*/,
               size_t /*count*/) -> facebook::jsi::Value {
                constexpr facebook::react::ReactNativeVersionType kVersion = facebook::react::ReactNativeVersion;
                facebook::jsi::Object version(runtime);
                facebook::jsi::Object constants(runtime);
                utsname system{};

                version.setProperty(runtime, "major", kVersion.Major);
                version.setProperty(runtime, "minor", kVersion.Minor);
                version.setProperty(runtime, "patch", kVersion.Patch);
                if constexpr (kVersion.Prerelease.empty()) {
                    version.setProperty(runtime, "prerelease", facebook::jsi::Value::null());
                } else {
                    version.setProperty(
                        runtime, "prerelease",
                        facebook::jsi::String::createFromUtf8(runtime, std::string(kVersion.Prerelease)));
                }
                // A failed uname leaves the zeroed release, an empty string.
                static_cast<void>(uname(&system));
                constants.setProperty(runtime, "isTesting", false);
                constants.setProperty(runtime, "reactNativeVersion", version);
                constants.setProperty(runtime, "osVersion",
                                      facebook::jsi::String::createFromUtf8(runtime, system.release));

                return constants;
            }};
    }
};

/**
 * `ExponentConstants` (ADR-0004), the native module upstream's unmodified `expo-constants` finds through
 * `requireOptionalNativeModule`'s TurboModule fallback, answered as a bare desktop app: no status bar, the host name
 * as the device name, and no web view, so the user agent resolves `null`. `manifest` is the `app.config` the linux
 * build writes into the application's assets directory (#696), the JSON string Android's module serves from its APK's
 * `assets/app.config`; a source without that file has `null`. `debugMode` is the native build
 * configuration, as iOS reports it. Every field `NativeConstants` requires in SDK 58 is present except `name`, which
 * upstream's `Constants.ts` strips on every platform.
 */
class LinuxExponentConstantsModule final : public facebook::react::TurboModule {
public:
    static constexpr std::string_view kModuleName = "ExponentConstants";

    LinuxExponentConstantsModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker,
                                 std::shared_ptr<const std::string> assetsDirectory)
        : TurboModule(std::string(kModuleName), std::move(jsInvoker)), sessionId_(randomUuid()),
          assetsDirectory_(std::move(assetsDirectory)) {
        methodMap_["getConstants"] = {0, [](facebook::jsi::Runtime& runtime, TurboModule& turboModule,
                                            const facebook::jsi::Value* /*arguments*/, size_t /*count*/) {
                                          return constants(runtime,
                                                           static_cast<LinuxExponentConstantsModule&>(turboModule));
                                      }};
        methodMap_["getWebViewUserAgentAsync"] = {0, [](facebook::jsi::Runtime& runtime, TurboModule& /*turboModule*/,
                                                        const facebook::jsi::Value* /*arguments*/, size_t /*count*/) {
                                                      return facebook::react::createPromiseAsJSIValue(
                                                          runtime,
                                                          [](facebook::jsi::Runtime& /*promiseRuntime*/,
                                                             const std::shared_ptr<facebook::react::Promise>& promise) {
                                                              promise->resolve(facebook::jsi::Value::null());
                                                          });
                                                  }};
    }

private:
#ifdef NDEBUG
    static constexpr bool kDebugMode = false;
#else
    static constexpr bool kDebugMode = true;
#endif

    static std::string randomUuid() {
        constexpr std::string_view kHexDigits = "0123456789abcdef";
        constexpr int kLastHexDigit = 15;
        constexpr int kVariantDigitCount = 4;
        constexpr int kFirstVariantDigit = 8;
        std::random_device randomDevice;
        std::uniform_int_distribution<int> hexDigit(0, kLastHexDigit);
        std::string uuid = "xxxxxxxx-xxxx-4xxx-yxxx-xxxxxxxxxxxx";

        for (char& character : uuid) {
            if (character == 'x') {
                character = kHexDigits[hexDigit(randomDevice)];
            } else if (character == 'y') {
                character = kHexDigits[kFirstVariantDigit + (hexDigit(randomDevice) % kVariantDigitCount)];
            }
        }

        return uuid;
    }

    static facebook::jsi::Value embeddedAppConfig(facebook::jsi::Runtime& runtime, const std::string& assetsDirectory) {
        if (assetsDirectory.empty()) {
            return facebook::jsi::Value::null();
        }

        std::ifstream appConfig(std::filesystem::path(assetsDirectory) / "app.config");

        if (!appConfig) {
            return facebook::jsi::Value::null();
        }

        return facebook::jsi::String::createFromUtf8(
            runtime, std::string(std::istreambuf_iterator<char>(appConfig), std::istreambuf_iterator<char>()));
    }

    static facebook::jsi::Value constants(facebook::jsi::Runtime& runtime, LinuxExponentConstantsModule& module) {
        std::array<char, HOST_NAME_MAX + 1> hostName{};
        facebook::jsi::Object constants(runtime);

        // A failed gethostname leaves the zeroed name, an empty string; the size leaves room for the terminator.
        static_cast<void>(gethostname(hostName.data(), hostName.size() - 1));
        constants.setProperty(runtime, "appOwnership", facebook::jsi::Value::null());
        constants.setProperty(runtime, "debugMode", kDebugMode);
        constants.setProperty(runtime, "deviceName", facebook::jsi::String::createFromUtf8(runtime, hostName.data()));
        constants.setProperty(runtime, "deviceYearClass", facebook::jsi::Value::null());
        constants.setProperty(runtime, "executionEnvironment", facebook::jsi::String::createFromAscii(runtime, "bare"));
        constants.setProperty(runtime, "experienceUrl", facebook::jsi::String::createFromAscii(runtime, ""));
        constants.setProperty(runtime, "expoRuntimeVersion", facebook::jsi::Value::null());
        constants.setProperty(runtime, "expoVersion", facebook::jsi::Value::null());
        constants.setProperty(runtime, "isHeadless", false);
        constants.setProperty(runtime, "linkingUri", facebook::jsi::String::createFromAscii(runtime, ""));
        constants.setProperty(runtime, "manifest", embeddedAppConfig(runtime, *module.assetsDirectory_));
        constants.setProperty(runtime, "sessionId", facebook::jsi::String::createFromAscii(runtime, module.sessionId_));
        constants.setProperty(runtime, "statusBarHeight", 0);
        constants.setProperty(runtime, "systemFonts", facebook::jsi::Array(runtime, 0));

        return constants;
    }

    std::string sessionId_;
    std::shared_ptr<const std::string> assetsDirectory_;
};

/**
 * `PlatformColor('name')`, as the one host function a JavaScript `PlatformColorValueTypes.linux.js` needs.
 *
 * It is a global rather than a module method because `PlatformColor` has no TurboModule spec on any platform:
 * iOS and macOS resolve a semantic name inside their colour parser, and a colour has to be resolvable
 * synchronously from `processColor`, which is not a call site an asynchronous module method can serve. An
 * unrecognised name answers `undefined` rather than a colour, so the JavaScript side throws a named error instead
 * of putting an undefined colour into a prop, which is rn-macos#413.
 *
 * The scheme is read on every call, so there is no resolved value anywhere that could go stale: the re-render an
 * `appearanceChanged` triggers resolves the same names again and gets the new scheme's colours.
 */
void installPlatformColorBinding(facebook::jsi::Runtime& runtime, std::shared_ptr<AppearanceModel> appearanceModel) {
    constexpr unsigned int kPlatformColorArgumentCount = 1;

    runtime.global().setProperty(
        runtime, "__rnlPlatformColor",
        facebook::jsi::Function::createFromHostFunction(
            runtime, facebook::jsi::PropNameID::forAscii(runtime, "__rnlPlatformColor"), kPlatformColorArgumentCount,
            [appearanceModel = std::move(appearanceModel)](
                facebook::jsi::Runtime& hostRuntime, const facebook::jsi::Value& /*thisValue*/,
                const facebook::jsi::Value* arguments, size_t count) -> facebook::jsi::Value {
                if (count < kPlatformColorArgumentCount || !arguments[0].isString()) {
                    return facebook::jsi::Value::undefined();
                }

                const std::optional<int32_t> resolved = platformColor(
                    arguments[0].getString(hostRuntime).utf8(hostRuntime), appearanceModel->colorScheme());

                if (!resolved.has_value()) {
                    return facebook::jsi::Value::undefined();
                }

                return facebook::jsi::Value(resolved.value());
            }));
}

TurboModuleRegistry::TurboModuleRegistry(
    std::shared_ptr<facebook::react::CallInvoker> jsInvoker,
    std::shared_ptr<facebook::react::NativeAnimatedNodesManagerProvider> animatedNodesManagerProvider,
    facebook::react::JsErrorHandler::OnJsError onJsError, std::optional<FantomRunControls> fantomRunControls)
    : jsInvoker_(jsInvoker), dimensionsSource_(std::make_shared<DimensionsSource>()),
      deviceInfoModule_(std::make_shared<LinuxDeviceInfoModule>(jsInvoker, dimensionsSource_)),
      appearanceModel_(std::make_shared<AppearanceModel>(kFallbackColorScheme)),
      appearanceModule_(std::make_shared<LinuxAppearanceModule>(jsInvoker, appearanceModel_)),
      activationModel_(std::make_shared<ActivationModel>()),
      linkingModule_(std::make_shared<LinuxLinkingModule>(jsInvoker, activationModel_)),
      appStateModel_(std::make_shared<AppStateModel>()),
      appStateModule_(std::make_shared<LinuxAppStateModule>(jsInvoker, appStateModel_)),
      keyValueStore_(std::make_shared<KeyValueStore>()), sqliteDatabases_(std::make_unique<SQLiteDatabases>()),
      expoAssetDownloads_(std::make_unique<ExpoAssetDownloads>()), fileSystemHost_(std::make_unique<FileSystemHost>()),
      secureStore_(std::make_unique<SecureStore>()), expoNotifications_(std::make_unique<ExpoNotifications>()),
      fileSharing_(std::make_unique<FileSharing>()), documentPicking_(std::make_unique<DocumentPicking>()),
      i18nModel_(std::make_shared<I18nModel>(localeFromEnvironment(), keyValueStore_)),
      bundleUrl_(std::make_shared<std::string>()), assetsDirectory_(std::make_shared<std::string>()),
      workletsModule_(std::make_shared<LinuxWorkletsModule>(jsInvoker)),
      reanimatedModule_(std::make_shared<LinuxReanimatedModule>(jsInvoker, workletsModule_)),
      reloadRequested_(std::make_shared<std::atomic<bool>>(false)) {
#ifdef RNL_ENABLE_UNISTYLES
    unistyles_ = std::make_shared<UnistylesHost>(jsInvoker, dimensionsSource_, appearanceModel_, i18nModel_);
#endif
    appearanceModel_->setChangeListener([this](ColorScheme colorScheme) {
        appearanceModule_->emitAppearanceChange(colorScheme);
#ifdef RNL_ENABLE_UNISTYLES
        unistyles_->appearanceChanged();
#endif
    });
    activationModel_->setChangeListener(
        [linkingModule = linkingModule_.get()](const std::string& url) { linkingModule->emitActivationUrl(url); });
    appStateModel_->setChangeListener(
        [appStateModule = appStateModule_.get()](const AppStateSnapshot& previous, const AppStateSnapshot& next) {
            appStateModule->emitAppStateChange(previous, next);
        });
    moduleFactories_.emplace(LinuxDeviceInfoModule::kModuleName,
                             [deviceInfoModule = deviceInfoModule_]() { return deviceInfoModule; });
    moduleFactories_.emplace(SafeAreaContextModule::kModuleName, [jsInvoker, dimensions = dimensionsSource_]() {
        return std::make_shared<SafeAreaContextModule>(jsInvoker, dimensions);
    });
    moduleFactories_.emplace(LinuxAppearanceModule::kModuleName,
                             [appearanceModule = appearanceModule_]() { return appearanceModule; });
    moduleFactories_.emplace(LinuxLinkingModule::kModuleName,
                             [linkingModule = linkingModule_]() { return linkingModule; });
    moduleFactories_.emplace(LinuxAppStateModule::kModuleName,
                             [appStateModule = appStateModule_]() { return appStateModule; });
    moduleFactories_.emplace(LinuxWorkletsModule::kModuleName,
                             [workletsModule = workletsModule_]() { return workletsModule; });
    moduleFactories_.emplace(LinuxReanimatedModule::kModuleName,
                             [reanimatedModule = reanimatedModule_]() { return reanimatedModule; });
    moduleFactories_.emplace(LinuxAsyncStorageModule::kModuleName, [jsInvoker, keyValueStore = keyValueStore_]() {
        return std::make_shared<LinuxAsyncStorageModule>(jsInvoker, keyValueStore);
    });
    moduleFactories_.emplace("GtReactNative", [jsInvoker, keyValueStore = keyValueStore_]() {
        return makeGtReactNativeModule(jsInvoker, keyValueStore);
    });
    moduleFactories_.emplace("ExpoSQLite", [jsInvoker, &databases = *sqliteDatabases_]() {
        return makeExpoSQLiteModule(jsInvoker, databases);
    });
    const std::weak_ptr unistyles = unistyles_;
    moduleFactories_.emplace(LinuxI18nManagerModule::kModuleName, [jsInvoker, i18nModel = i18nModel_, unistyles]() {
        return std::make_shared<LinuxI18nManagerModule>(jsInvoker, i18nModel, unistyles);
    });
    moduleFactories_.emplace(LinuxStatusBarManagerModule::kModuleName,
                             [jsInvoker]() { return std::make_shared<LinuxStatusBarManagerModule>(jsInvoker); });
    moduleFactories_.emplace(LinuxFantomModule::kModuleName,
                             [jsInvoker, fantomRunControls = std::move(fantomRunControls)]() {
                                 return std::make_shared<LinuxFantomModule>(jsInvoker, fantomRunControls);
                             });
    // Upstream's own CPU-time module, which Fantom's test runtime and the web-performance itests read.
    moduleFactories_.emplace(facebook::react::NativeCPUTime::kModuleName,
                             [jsInvoker]() { return std::make_shared<facebook::react::NativeCPUTime>(jsInvoker); });
    // #79: the modules a `dev=true` bundle requires at startup. `SourceCode` answers the bundle URL, which is
    // how the bundle finds its dev server.
    moduleFactories_.emplace(facebook::react::SourceCodeModule::kModuleName, [jsInvoker, bundleUrl = bundleUrl_]() {
        return std::make_shared<facebook::react::SourceCodeModule>(jsInvoker, *bundleUrl);
    });
    moduleFactories_.emplace(LinuxDevSettingsModule::kModuleName, [jsInvoker, reloadRequested = reloadRequested_]() {
        return std::make_shared<LinuxDevSettingsModule>(jsInvoker, reloadRequested);
    });
    // `Image.android.js`, which LogBox loads in a `dev=true` bundle, requires `ImageLoader` as it is imported. With no
    // `IImageLoader` behind it, upstream's module rejects `getSize` and `prefetch`, which is the honest answer here.
    moduleFactories_.emplace(facebook::react::ImageLoaderModule::kModuleName,
                             [jsInvoker]() { return std::make_shared<facebook::react::ImageLoaderModule>(jsInvoker); });
    // The two observer modules, registered whatever the flags say, as upstream's own C++ host registers them
    // (ReactCxxPlatform's `ReactCxxTurboModuleProvider`). `DefaultTurboModules` serves them only behind
    // `enableIntersectionObserverByDefault` and `enableMutationObserverByDefault`. JavaScript still installs the
    // `IntersectionObserver` and `MutationObserver` globals only behind those flags.
    moduleFactories_.emplace(facebook::react::NativeIntersectionObserver::kModuleName, [jsInvoker]() {
        return std::make_shared<facebook::react::NativeIntersectionObserver>(jsInvoker);
    });
    moduleFactories_.emplace(facebook::react::NativeMutationObserver::kModuleName, [jsInvoker]() {
        return std::make_shared<facebook::react::NativeMutationObserver>(jsInvoker);
    });
    moduleFactories_.emplace("RNCClipboard", [jsInvoker]() { return makeClipboardModule(jsInvoker); });
    moduleFactories_.emplace(LinuxPlatformConstantsModule::kModuleName,
                             [jsInvoker]() { return std::make_shared<LinuxPlatformConstantsModule>(jsInvoker); });
    moduleFactories_.emplace(LinuxExponentConstantsModule::kModuleName,
                             [jsInvoker, assetsDirectory = assetsDirectory_]() {
                                 return std::make_shared<LinuxExponentConstantsModule>(jsInvoker, assetsDirectory);
                             });
    moduleFactories_.emplace("ExpoAsset", [jsInvoker, &downloads = *expoAssetDownloads_]() {
        return makeExpoAssetModule(jsInvoker, downloads);
    });
    moduleFactories_.emplace(
        "FileSystem", [jsInvoker, &host = *fileSystemHost_]() { return makeExpoFileSystemModule(jsInvoker, host); });
    moduleFactories_.emplace("ExpoSecureStore", [jsInvoker, &store = *secureStore_]() {
        return makeExpoSecureStoreModule(jsInvoker, store);
    });
    moduleFactories_.emplace("ExpoDocumentPicker", [jsInvoker, &picking = *documentPicking_]() {
        return makeExpoDocumentPickerModule(jsInvoker, picking);
    });
    moduleFactories_.emplace(
        "ExpoSharing", [jsInvoker, &sharing = *fileSharing_]() { return makeExpoSharingModule(jsInvoker, sharing); });
#ifdef RNL_HAS_SHARE
    moduleFactories_.emplace(
        "RNShare", [jsInvoker, &sharing = *fileSharing_]() { return std::make_shared<RNShare>(jsInvoker, sharing); });
#endif
    moduleFactories_.emplace("ExpoApplication", [jsInvoker]() { return makeExpoApplicationModule(jsInvoker); });
    moduleFactories_.emplace("ExpoClipboard", [jsInvoker]() { return makeExpoClipboardModule(jsInvoker); });
    moduleFactories_.emplace("ExpoCrypto", [jsInvoker]() { return makeExpoCryptoModule(jsInvoker); });
    moduleFactories_.emplace("ExpoCryptoAES", [jsInvoker]() { return makeExpoCryptoAESModule(jsInvoker); });
    moduleFactories_.emplace("ExpoDevice", [jsInvoker]() { return makeExpoDeviceModule(jsInvoker); });
    moduleFactories_.emplace("ExpoFetchModule", [jsInvoker]() { return makeExpoFetchModule(jsInvoker); });
    moduleFactories_.emplace("ExpoLinking", [jsInvoker, activationModel = activationModel_]() {
        return makeExpoLinkingModule(jsInvoker, activationModel);
    });
    moduleFactories_.emplace("ExpoLocalization", [jsInvoker]() { return makeExpoLocalizationModule(jsInvoker); });
    moduleFactories_.emplace("ExpoNetwork", [jsInvoker]() { return makeExpoNetworkModule(jsInvoker); });
    // #273: `expo-image` requires `ExpoImage` as it is imported. Its view and its static methods are later slices of
    // #273, so the module answers no method yet and the view mounts as ADR-0004's unregistered fallback.
    moduleFactories_.emplace(
        "ExpoImage", [jsInvoker]() { return std::make_shared<facebook::react::TurboModule>("ExpoImage", jsInvoker); });
    for (const std::string_view name : kExpoNotificationsModuleNames) {
        moduleFactories_.emplace(name, [name, jsInvoker, &notifications = *expoNotifications_]() {
            return makeExpoNotificationsModule(name, jsInvoker, notifications);
        });
    }
#ifdef RNL_ENABLE_TEXT_GEOMETRY
    moduleFactories_.emplace("ExpoFontLoader", [jsInvoker]() { return makeExpoFontLoaderModule(jsInvoker); });
#endif
    // #79: `fetch` and `XMLHttpRequest` reach upstream's C++ Networking module, which this platform only supplies
    // the HTTP client for.
    moduleFactories_.emplace(facebook::react::NetworkingModule::kModuleName, [jsInvoker]() {
        return std::make_shared<facebook::react::NetworkingModule>(jsInvoker,
                                                                   []() { return std::make_unique<CurlHttpClient>(); });
    });
    // #79: `WebSocket` reaches upstream's C++ WebSocket module, which this platform supplies the client for.
    moduleFactories_.emplace(facebook::react::WebSocketModule::kModuleName, [jsInvoker]() {
        return std::make_shared<facebook::react::WebSocketModule>(
            jsInvoker, []() { return std::make_unique<BeastWebSocketClient>(); });
    });
    // #22: React Native's ExceptionsManager, upstream's C++ one, reporting through the host's own error handler —
    // the same one a fatal error reaches through JsErrorHandler, so both paths print and record alike.
    moduleFactories_.emplace(
        facebook::react::NativeExceptionsManager::kModuleName, [jsInvoker, onJsError = std::move(onJsError)]() {
            return std::make_shared<facebook::react::NativeExceptionsManager>(onJsError, jsInvoker);
        });

    moduleFactories_.emplace(facebook::react::AnimatedModule::kModuleName,
                             [jsInvoker, animatedNodesManagerProvider = std::move(animatedNodesManagerProvider)]() {
                                 return std::make_shared<facebook::react::AnimatedModule>(jsInvoker,
                                                                                          animatedNodesManagerProvider);
                             });

#ifdef RNL_ENABLE_NITRO
    bindNitroUIScheduler(workletsModule_->uiScheduler());
    moduleFactories_.emplace("NitroModules", [jsInvoker]() { return std::make_shared<NitroModules>(jsInvoker); });
#endif

#ifdef RNL_ENABLE_OP_SQLITE
    opSQLiteModule_ = std::make_shared<OpSQLiteModule>(jsInvoker, fileSystemHost_->applicationDirectory);
    moduleFactories_.emplace("OPSQLite", [module = opSQLiteModule_]() { return module; });
#endif

#ifdef RNL_ENABLE_AUDIO_API
    audioApiModule_ = std::make_shared<AudioApiModule>(jsInvoker);
    moduleFactories_.emplace("AudioAPIModule", [module = audioApiModule_]() { return module; });
#endif

#ifdef RNL_ENABLE_WEBGPU
    webGPUModule_ = std::make_shared<WebGPUModule>(jsInvoker);
    moduleFactories_.emplace("WebGPUModule", [module = webGPUModule_]() { return module; });
#endif

    // An autolinked library's C++ TurboModules, registered by the generated rnl_autolinking.cpp (#147), last so that
    // a name this platform already serves keeps ours. The map's keys live for the whole process, so viewing is safe.
    for (const auto& [name, moduleProvider] : facebook::react::globalExportedCxxTurboModuleMap()) {
        moduleFactories_.emplace(name, [moduleProvider, jsInvoker]() { return moduleProvider(jsInvoker); });
    }
}

TurboModuleRegistry::~TurboModuleRegistry() noexcept {
    unistyles_.reset();
#ifdef RNL_ENABLE_NITRO
    bindNitroUIScheduler({});
    workletsModule_->uiScheduler()->discardPendingJobs();
#endif
#ifdef RNL_ENABLE_OP_SQLITE
    opSQLiteModule_->invalidate();
#endif
#ifdef RNL_ENABLE_AUDIO_API
    audioApiModule_->invalidate();
#endif
#ifdef RNL_ENABLE_WEBGPU
    webGPUModule_->invalidate();
#endif
}

const std::shared_ptr<DimensionsSource>& TurboModuleRegistry::dimensions() noexcept { return dimensionsSource_; }

AppearanceModel& TurboModuleRegistry::appearance() noexcept { return *appearanceModel_; }

ActivationModel& TurboModuleRegistry::activation() noexcept { return *activationModel_; }

AppStateModel& TurboModuleRegistry::appState() noexcept { return *appStateModel_; }

void TurboModuleRegistry::setBundleUrl(const std::string& bundleUrl) { *bundleUrl_ = bundleUrl; }

void TurboModuleRegistry::setAssetsDirectory(const std::string& assetsDirectory) {
    *assetsDirectory_ = assetsDirectory;
}

bool TurboModuleRegistry::isReloadRequested() const noexcept { return reloadRequested_->load(); }

KeyValueStore& TurboModuleRegistry::keyValueStore() noexcept { return *keyValueStore_; }

SQLiteDatabases& TurboModuleRegistry::sqliteDatabases() noexcept { return *sqliteDatabases_; }

ExpoAssetDownloads& TurboModuleRegistry::expoAssetDownloads() noexcept { return *expoAssetDownloads_; }

FileSystemHost& TurboModuleRegistry::fileSystem() noexcept { return *fileSystemHost_; }

SecureStore& TurboModuleRegistry::secureStore() noexcept { return *secureStore_; }

NotificationCenter& TurboModuleRegistry::notifications() noexcept { return expoNotifications_->center(); }

FileSharing& TurboModuleRegistry::fileSharing() noexcept { return *fileSharing_; }

DocumentPicking& TurboModuleRegistry::documentPicking() noexcept { return *documentPicking_; }

I18nModel& TurboModuleRegistry::i18n() noexcept { return *i18nModel_; }

LinuxWorkletsModule& TurboModuleRegistry::worklets() noexcept { return *workletsModule_; }

LinuxReanimatedModule& TurboModuleRegistry::reanimated() noexcept { return *reanimatedModule_; }

void TurboModuleRegistry::install(facebook::jsi::Runtime& runtime) {
    installPlatformColorBinding(runtime, appearanceModel_);
    facebook::react::TurboModuleBinding::install(
        runtime,
        [moduleFactories = moduleFactories_,
         jsInvoker = jsInvoker_](facebook::jsi::Runtime& /*runtime*/,
                                 const std::string& name) -> std::shared_ptr<facebook::react::TurboModule> {
            const auto moduleFactory = moduleFactories.find(name);

            if (moduleFactory == moduleFactories.end()) {
                // #22: everything React Native's own JavaScript asks for that this platform does not serve itself —
                // feature flags, microtasks, DOM, the observers — is upstream's default C++ module, unchanged.
                return facebook::react::DefaultTurboModules::getTurboModule(name, jsInvoker);
            }

            return moduleFactory->second();
        });
}

void TurboModuleRegistry::publishPendingDimensions() {
    const std::optional<DisplayMetrics> change = dimensionsSource_->takeChangeIfAny();

    if (change.has_value()) {
        deviceInfoModule_->emitDimensionsChange(change.value());
#ifdef RNL_ENABLE_UNISTYLES
        unistyles_->dimensionsChanged();
#endif
    }
}

} // namespace react_native_linux
