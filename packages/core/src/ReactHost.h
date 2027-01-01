#pragma once

#include "AnimationFrameQueue.h"
#include "DimensionsSource.h"
#include "HermesJSRuntimeFactory.h"
#include "HostTimerRegistry.h"
#include "JsErrorReporter.h"
#include "StubMessageQueue.h"
#include "TurboModuleRegistry.h"

#include <atomic>
#include <chrono>
#include <cxxreact/JSBigString.h>
#include <memory>
#include <string>
#include <thread>

#include <react/runtime/ReactInstance.h>
#include <react/runtime/TimerManager.h>

namespace facebook::react {

class NativeAnimatedNodesManagerProvider;

} // namespace facebook::react

namespace react_native_linux {

/**
 * One bridgeless `ReactInstance` and the threads it needs: a `MessageQueueThreadImpl` as the JavaScript thread, a
 * `TimerManager` over a dispatch-thread-backed `PlatformTimerRegistry`, and the error handler that prints
 * structured JavaScript errors. Everything a host needs before Fabric exists, and nothing a host has to decide
 * about how long to keep running.
 *
 * It is also where the platform's TurboModules are installed, because the binding goes into the runtime through
 * the same `initializeRuntime` call as the console binding and there is exactly one runtime per host. The
 * `NativeAnimatedNodesManagerProvider` the C++ `AnimatedModule` is built from is owned here for the same reason
 * upstream's `ReactCxxPlatform` host owns it: it is the one object that makes the module and the scheduler share
 * a `NativeAnimatedNodesManager`, and there is exactly one of each per host.
 *
 * Both hosts build on this: `BundleRunner` runs to quiescence and exits, and `WindowSession` keeps the instance
 * alive for as long as the window is open.
 *
 * Threading contract: every member here is called from the thread that constructed the host — the process run
 * loop for the headless host, the platform frame thread for the window host. A debug build holds every member to
 * it, the destructor included: a call from any other thread fails `react_native_assert` before it touches the
 * instance, which `ThreadAffinityTest` proves by calling each one from a foreign thread. The JavaScript that the
 * instance runs never touches this object; it runs on the JavaScript thread this class owns. A TurboModule
 * reaches the runtime from any other thread only through the `RuntimeSchedulerCallInvoker` it is constructed
 * with: an `AsyncPromise` settled, and then released, on a worker thread while the frame thread runs is what
 * `CrossThreadPromiseStressTest` holds TSan-clean (#77).
 *
 * Shutdown contract: destruction quits the JavaScript thread synchronously, closes the WebSockets so that no I/O
 * thread is left holding a module (#739), then releases the TurboModules, the
 * animated manager provider and this host's own `TimerManager` reference, and only then destroys the instance.
 * The thread goes first because the instance's teardown assumes no further task can be scheduled onto it; the
 * rest go before the instance because each owns a `jsi` value — a `TurboModule`'s cached `jsi::WeakObject`, a
 * pending `setTimeout`/`setInterval` callback's `jsi::Function` inside `TimerManager::timers_` — and a JSI
 * pointer that outlives its runtime aborts a debug Hermes with "This PointerValue was left dangling after the
 * Runtime was destroyed". `TimerManager` is shared with `reactInstance_` (constructed with the same
 * `shared_ptr`), so this host's copy has to be released explicitly and before the instance's: `TimerManager`
 * itself is destroyed only once its last owner drops it, and `ReactInstance`'s own member order already drops
 * its copy before its runtime — releasing ours first is what guarantees the *other* copy going away is the one
 * that is safe, rather than a race on which `.reset()` a caller happened to write last. Member destruction order
 * alone does not give any of this, because the instance is reset explicitly here and members are destroyed only
 * afterwards. Anything layered on top — a Fabric surface, for example — must already have been stopped and
 * drained by its owner.
 *
 * Last, destruction hands back the feature-flag overrides the constructor installed. Upstream permits exactly one
 * `override` per process and throws on the second, so a host that kept them would make itself the only host the
 * process could ever have — the reload, Fast Refresh and multi-window failure #76 gates against.
 */
class ReactHost final {
public:
    /**
     * `stubJavaScriptQueue` replaces the JavaScript thread for an itest run (#210): the runtime then runs on the
     * thread that flushes the queue, which is this host's own thread, and `NativeFantomCxx.flushMessageQueue` is
     * that flush. `fantomRunControls` carries what only the run's owner knows, the surfaces `Fantom.createRoot`
     * starts; this host adds the flush and its timer registry. Without a queue the host owns a real JavaScript
     * thread and `NativeFantomCxx` has none of these, as in every other host.
     */
    explicit ReactHost(std::shared_ptr<StubMessageQueue> stubJavaScriptQueue = nullptr,
                       FantomRunControls fantomRunControls = {});
    ReactHost(const ReactHost&) = delete;
    ReactHost(ReactHost&&) = delete;
    ReactHost& operator=(const ReactHost&) = delete;
    ReactHost& operator=(ReactHost&&) = delete;
    ~ReactHost() noexcept;

    facebook::react::ReactInstance& reactInstance() noexcept;

    /**
     * The surface metrics `DeviceInfo` answers `Dimensions.get` from. Whoever owns the surface size configures it:
     * `WindowSession` on every `xdg_toplevel.configure`, `BundleRunner` from the headless surface size. See
     * *Dimensions and TurboModules* in docs/cpp-toolchain.md.
     */
    const std::shared_ptr<DimensionsSource>& dimensions() noexcept;

    /**
     * The colour-scheme state `Appearance.getColorScheme()` answers from. Whoever owns the portal connection
     * writes it: `WindowSession` through `AppearancePortal`, the headless `--appearance-golden` runner from its
     * argument. See *Appearance and PlatformColor* in docs/cpp-toolchain.md.
     */
    AppearanceModel& appearance() noexcept;

    /** `Linking`'s activation state (#363); see `TurboModuleRegistry::activation`. */
    ActivationModel& activation() noexcept;

    /** `AppState`'s window activation (#765); see `TurboModuleRegistry::appState`. */
    AppStateModel& appState() noexcept;

    /** `RNAsyncStorage`'s store (#23), which `WindowSession` points at the application's file. */
    KeyValueStore& keyValueStore() noexcept;

    /** `ExpoSQLite`'s connections (#638); see `TurboModuleRegistry::sqliteDatabases`. */
    SQLiteDatabases& sqliteDatabases() noexcept;

    /** `ExpoAsset`'s downloads (#156); see `TurboModuleRegistry::expoAssetDownloads`. */
    ExpoAssetDownloads& expoAssetDownloads() noexcept;

    /** What `FileSystem` runs over (#663); see `TurboModuleRegistry::fileSystem`. */
    FileSystemHost& fileSystem() noexcept;

    /** What `ExpoSecureStore` runs over (#270); see `TurboModuleRegistry::secureStore`. */
    SecureStore& secureStore() noexcept;
    /** What expo-notifications runs over (#274); see `TurboModuleRegistry::notifications`. */
    NotificationCenter& notifications() noexcept;

    /** What `ExpoSharing` hands a file to (#744); see `TurboModuleRegistry::fileSharing`. */
    FileSharing& fileSharing() noexcept;

    /** What `ExpoDocumentPicker` picks files with (#650); see `TurboModuleRegistry::documentPicking`. */
    DocumentPicking& documentPicking() noexcept;

    /** `I18nManager`'s state (#72); see `TurboModuleRegistry::i18n`. */
    I18nModel& i18n() noexcept;

    /** react-native-worklets' host (#136); see `TurboModuleRegistry::worklets`. */
    LinuxWorkletsModule& worklets() noexcept;

    /**
     * Emits at most one `didUpdateDimensions` for everything configured since the last call, on the JavaScript
     * thread. Called once per frame by the window host, and once after the resize by the headless one.
     */
    void publishPendingDimensions();

    /**
     * The application's assets directory (#696): `app.config`, which `ExponentConstants` serves as `manifest`, and
     * `fonts/`, the application's fonts (#70). The linux build writes it; `--assets` names it for a bundle a dev
     * server serves. Empty, the default, means `assets` beside a bundle file, and nothing for a URL.
     */
    void setAssetsDirectory(std::string assetsDirectory);
    void loadScript(std::unique_ptr<const facebook::react::JSBigString> script, const std::string& sourceUrl);

    /**
     * Loads the bundle at `location`: an `http://` or `https://` URL is fetched (a Metro dev server, #79), anything
     * else is a file path. `location` is also the source URL stack traces and source maps name.
     */
    void loadBundle(const std::string& location);

    /**
     * Calls `HMRClient.setup` for a `dev=true` bundle loaded from a dev server (#79), which connects it to Metro's
     * `/hot` socket; any other `location` is left alone. Only the window host calls it: the open socket and the
     * client's heartbeat would keep a headless run from ever reaching quiescence.
     */
    void startHotModuleReplacement(const std::string& location);
    void drainJavaScriptThread();

    /**
     * Blocks the JavaScript thread, and the caller with it, for `duration`. This is the automation channel's
     * `HangForTesting` (#214): the driver's proof that a wedged app is observable rather than mistaken for a
     * slow one, so the block has to be the real thing — the response only goes out once the thread is free
     * again, which is what makes the driver's read time out. See *The automation channel* in
     * docs/cpp-toolchain.md.
     */
    void blockJavaScriptThread(std::chrono::milliseconds duration);

    /**
     * Whether the bundle has called `globalThis.__rnlMarkTestPassed()`, the headless assertion protocol
     * react-native-windows drives through `TestModule.markTestPassed` (#214, #236): a logic test asserts in
     * JavaScript and says so, and the harness needs no screenshot to grade it.
     */
    bool hasMarkedTestPassed() const;
    bool runUntilQuiescent(std::chrono::milliseconds budget);
    bool hasReportedFatalError() const;

    /** `TurboModuleRegistry::isReloadRequested`: the bundle asked `DevSettings` to reload it (#81). */
    bool isReloadRequested() const;

    /**
     * Runs one frame's `requestAnimationFrame` callbacks, on the JavaScript thread, stamped with `now`.
     *
     * The dispatch is posted rather than run here for the same reason the event beat is: the caller is the frame
     * thread and the callbacks are JavaScript. `now` is carried across rather than re-read on the other side, so
     * every callback of one frame sees one timestamp, and it is the same instant the frame clock measured and
     * `LinuxAnimationChoreographer::tick` hands the animation backend. See *requestAnimationFrame* in
     * docs/cpp-toolchain.md.
     *
     * The same frame ticks worklets (#136) here, on the frame thread itself, because that is worklets' UI thread.
     *
     * A turn early in the refresh (#1005), which is one that paints a mount, ticks worklets only: JavaScript's
     * `requestAnimationFrame` always waits for the refresh.
     */
    void dispatchAnimationFrames(std::chrono::steady_clock::time_point now, bool isEarlyTurn = false);

    /**
     * Whether a `requestAnimationFrame` callback or worklets' frame work is outstanding, for the frame clock's
     * pending-work signal (see *Frame clock* in docs/cpp-toolchain.md): both only run on a frame the window draws,
     * so a window with one pending has to draw or the callback never runs.
     *
     * A JS timer is not one (#703). `HostTimerRegistry` fires it on its own thread, and whatever it changes reaches
     * the window as mount damage, so an app holding a 60 s interval does not keep an idle window presenting.
     */
    bool hasPendingFrameRequests() const;

private:
    const std::thread::id owningThread_{std::this_thread::get_id()};
    std::shared_ptr<facebook::react::MessageQueueThread> javaScriptThread_;
    AnimationFrameQueue animationFrameQueue_;
    HostTimerRegistry* timerRegistry_{nullptr};
    std::shared_ptr<facebook::react::TimerManager> timerManager_;
    JsErrorReporter errorReporter_;
    std::shared_ptr<std::atomic<bool>> hasMarkedTestPassed_{std::make_shared<std::atomic<bool>>(false)};
    HermesJSRuntimeFactory runtimeFactory_;
    std::unique_ptr<facebook::react::ReactInstance> reactInstance_;
    std::shared_ptr<facebook::react::NativeAnimatedNodesManagerProvider> animatedNodesManagerProvider_;
    std::unique_ptr<TurboModuleRegistry> turboModuleRegistry_;
    std::string assetsDirectory_;
};

} // namespace react_native_linux
