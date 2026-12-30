#pragma once

#include "Activation.h"
#include "AppState.h"
#include "Appearance.h"
#include "DimensionsSource.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <jserrorhandler/JsErrorHandler.h>
#include <jsi/jsi.h>
#include <memory>
#include <optional>
#include <string_view>
#include <unordered_map>

#include <react/renderer/core/ReactPrimitives.h>
#include <react/renderer/graphics/Float.h>
#include <react/renderer/graphics/Point.h>
#include <react/renderer/graphics/Size.h>

struct HybridStyleSheet;

namespace facebook::react {

class CallInvoker;
class NativeAnimatedNodesManagerProvider;
class TurboModule;

} // namespace facebook::react

namespace react_native_linux {

class ExpoAssetDownloads;
class ExpoNotifications;
struct FileSystemHost;
class HostTimerRegistry;
class I18nModel;
class KeyValueStore;
class LinuxAppStateModule;
class LinuxAppearanceModule;
class LinuxDeviceInfoModule;
class LinuxLinkingModule;
class LinuxReanimatedModule;
class LinuxWorkletsModule;
class NativePlatform;
class NotificationCenter;
class OpSQLiteModule;
class SQLiteDatabases;
struct FileSharing;
class SecureStore;
class WebGPUModule;

/**
 * The TurboModules this platform registers, and the single `TurboModuleBinding` that exposes them to JavaScript
 * (#50). `DeviceInfo` came first, `NativeAnimatedModule` is the second (#127) and `Appearance` the third (#52),
 * over the `AppearanceModel` precedence engine of #260.
 *
 * Upstream's `ReactCxxPlatform` does this with `ReactCxxTurboModuleProvider`: a chain of provider callbacks over
 * every core module it ships, installed from its own `ReactHost`. This is the same shape reduced to what two
 * modules need — one name-to-factory map, one lookup, `nullptr` for everything else. Its `DeviceInfoModule` is
 * not reusable here — it answers `getConstants` with a hardcoded 1280x720 and has no way to be told a surface size —
 * so that module is ours; `AnimatedModule` is upstream's, built exactly as `ReactCxxTurboModuleProvider` builds
 * it, from the shared `NativeAnimatedNodesManagerProvider` the host owns. The generated
 * `NativeDeviceInfoCxxSpec`, `NativeAnimatedModuleCxxSpec` and `NativeAppearanceCxxSpec` come from
 * `packages/core/generated`.
 *
 * `DeviceInfo` and `Appearance` are constructed eagerly rather than per lookup, because the frame thread needs a
 * handle to each to emit `didUpdateDimensions` and `appearanceChanged` whether or not JavaScript has ever asked
 * for the module. `AnimatedModule` is built per lookup, which is what upstream does, and is what defers
 * `NativeAnimatedNodesManagerProvider::getOrCreate` — and therefore the `UIManagerBinding` lookup inside it — until
 * JavaScript actually reaches for the module.
 *
 * Threading contract: `install` runs on the JavaScript thread, inside the `initializeRuntime` bindings installer,
 * and so does every factory in the map, because `TurboModuleBinding` only calls the provider from a JavaScript
 * property access. `dimensions`, `publishPendingDimensions`, `appearance` and `appState` run on the platform frame
 * thread; all four reach JavaScript only through their models' mutexes and the modules' `CallInvoker`.
 */
/**
 * What an itest run (#210) lets `NativeFantomCxx` drive: the flush of the `StubMessageQueue` its runtime runs on,
 * the timer registry whose mock mode Fantom's timer mock turns on, the Fabric host's additional surfaces, which
 * `Fantom.createRoot` starts and stops, and its event beat, which `Fantom.dispatchNativeEvent` induces. No other host
 * has them, and without them those methods are absent, so an itest that needs one fails naming it.
 */
struct FantomRunControls {
    std::function<void()> flushMessageQueue;
    HostTimerRegistry* timerRegistry{nullptr};
    std::function<void(facebook::react::SurfaceId, facebook::react::Size, facebook::react::Float,
                       facebook::react::Point)>
        startSurface;
    std::function<void(facebook::react::SurfaceId)> stopSurface;
    std::function<void()> flushEventQueue;
};

class TurboModuleRegistry final {
public:
    TurboModuleRegistry(
        std::shared_ptr<facebook::react::CallInvoker> jsInvoker,
        std::shared_ptr<facebook::react::NativeAnimatedNodesManagerProvider> animatedNodesManagerProvider,
        facebook::react::JsErrorHandler::OnJsError onJsError,
        std::optional<FantomRunControls> fantomRunControls = std::nullopt);
    TurboModuleRegistry(const TurboModuleRegistry&) = delete;
    TurboModuleRegistry(TurboModuleRegistry&&) = delete;
    TurboModuleRegistry& operator=(const TurboModuleRegistry&) = delete;
    TurboModuleRegistry& operator=(TurboModuleRegistry&&) = delete;
    ~TurboModuleRegistry() noexcept;

    const std::shared_ptr<DimensionsSource>& dimensions() noexcept;

    /**
     * The colour-scheme state `Appearance` answers from. Whoever owns the portal connection writes it:
     * `WindowSession` through `AppearancePortal`, the headless golden runner from its `--appearance-golden`
     * argument. See *Appearance and PlatformColor* in docs/cpp-toolchain.md.
     */
    AppearanceModel& appearance() noexcept;

    /**
     * The state behind `Linking.getInitialURL()` and the `url` device event (#363). Whoever decides an activation
     * URL writes it: `WindowSession` seeds it from this process's own launch `argv`, and later
     * `SingleInstanceCoordinator` feeds it a later instance's forwarded `argv`.
     */
    ActivationModel& activation() noexcept;

    /** The window activation behind `AppState` (#765), which `WindowSession` feeds every frame. */
    AppStateModel& appState() noexcept;

    /**
     * The URL `SourceCode.getConstants().scriptURL` answers (#79), which a `dev=true` bundle reads to find its dev
     * server. `ReactHost::loadBundle` sets it before the bundle runs, so before anything can construct the module.
     */
    void setBundleUrl(const std::string& bundleUrl);

    /**
     * The application's assets directory (#696), whose `app.config` `ExponentConstants` serves as `manifest`; empty
     * when the source has none. `ReactHost::loadScript` sets it before the script runs, as it sets the bundle URL.
     */
    void setAssetsDirectory(const std::string& assetsDirectory);

    /**
     * Whether JavaScript has asked `DevSettings` for a reload (#81). Raised on the JavaScript thread and read on the
     * host's, so it is atomic; it is never lowered, because the host answers it by destroying this registry.
     */
    bool isReloadRequested() const noexcept;

    /** The store behind `RNAsyncStorage` (#23); `WindowSession` points it at the application's file. */
    KeyValueStore& keyValueStore() noexcept;

    /** The connections behind `ExpoSQLite` (#638); `WindowSession` gives them the application's directory. */
    SQLiteDatabases& sqliteDatabases() noexcept;

    /** What `ExpoSecureStore` runs over (#270); `WindowSession` gives it the application's directory and keyring. */
    SecureStore& secureStore() noexcept;

    /** What `ExpoSharing` hands a file to (#744); `WindowSession` points it at the OpenURI portal. */
    FileSharing& fileSharing() noexcept;

    /** `ExpoAsset`'s downloads (#156); `WindowSession` gives them the application's cache directory. */
    ExpoAssetDownloads& expoAssetDownloads() noexcept;

    /** What `FileSystem` runs over (#663); `WindowSession` gives it the application's directory. */
    FileSystemHost& fileSystem() noexcept;

    /** What expo-notifications' modules run over (#274); `WindowSession` connects it to the session's daemon. */
    NotificationCenter& notifications() noexcept;

    /** `I18nManager`'s choices (#72), which `WindowSession` restores before the bundle and applies every frame. */
    I18nModel& i18n() noexcept;

    /**
     * react-native-worklets' host (#136), constructed here on the frame thread because that thread is worklets' UI
     * thread (ADR-0003). `ReactHost` ticks it every frame and invalidates it before the JavaScript thread quits.
     */
    LinuxWorkletsModule& worklets() noexcept;

    /** react-native-reanimated's host (#140), which `ReactHost` invalidates before worklets. */
    LinuxReanimatedModule& reanimated() noexcept;

    void install(facebook::jsi::Runtime& runtime);

    /**
     * Emits at most one `didUpdateDimensions` for everything that has configured the dimensions since the last
     * call. Called once per frame, which is what keeps a burst of `xdg_toplevel.configure` events from becoming a
     * burst of `useWindowDimensions` re-renders.
     */
    void publishPendingDimensions();

private:
    using ModuleFactory = std::function<std::shared_ptr<facebook::react::TurboModule>()>;

    // The host keeps the stylesheet listeners alive until JS stops. Frame and JS changes enqueue JS work.
    void installUnistyles();
    void releaseUnistyles();
    void notifyUnistylesDimensions();
    void notifyUnistylesAppearance();

    std::shared_ptr<facebook::react::CallInvoker> jsInvoker_;
    std::shared_ptr<DimensionsSource> dimensionsSource_;
    std::shared_ptr<LinuxDeviceInfoModule> deviceInfoModule_;
    std::shared_ptr<AppearanceModel> appearanceModel_;
    std::shared_ptr<LinuxAppearanceModule> appearanceModule_;
    std::shared_ptr<ActivationModel> activationModel_;
    std::shared_ptr<LinuxLinkingModule> linkingModule_;
    std::shared_ptr<AppStateModel> appStateModel_;
    std::shared_ptr<LinuxAppStateModule> appStateModule_;
    std::shared_ptr<KeyValueStore> keyValueStore_;
    std::unique_ptr<SQLiteDatabases> sqliteDatabases_;
    std::unique_ptr<ExpoAssetDownloads> expoAssetDownloads_;
    std::unique_ptr<FileSystemHost> fileSystemHost_;
    std::shared_ptr<OpSQLiteModule> opSQLiteModule_;
    std::shared_ptr<WebGPUModule> webGPUModule_;
    std::unique_ptr<SecureStore> secureStore_;
    std::unique_ptr<ExpoNotifications> expoNotifications_;
    std::unique_ptr<FileSharing> fileSharing_;
    std::shared_ptr<I18nModel> i18nModel_;
    std::uint64_t unistylesGeneration_{};
    std::shared_ptr<NativePlatform> unistylesPlatform_;
    std::shared_ptr<HybridStyleSheet> unistylesStyleSheet_;
    std::shared_ptr<std::string> bundleUrl_;
    std::shared_ptr<std::string> assetsDirectory_;
    std::shared_ptr<LinuxWorkletsModule> workletsModule_;
    std::shared_ptr<LinuxReanimatedModule> reanimatedModule_;
    std::shared_ptr<std::atomic<bool>> reloadRequested_;
    std::unordered_map<std::string_view, ModuleFactory> moduleFactories_;
};

} // namespace react_native_linux
