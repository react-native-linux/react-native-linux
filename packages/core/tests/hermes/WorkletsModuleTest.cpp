#include "WorkletsModule.h"

#include "LinuxUIScheduler.h"
#include "ReactHost.h"

#include <atomic>
#include <chrono>
#include <cxxreact/JSBigString.h>
#include <future>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <thread>
#include <worklets/WorkletRuntime/WorkletRuntime.h>

namespace react_native_linux {
namespace {

// The six unpackers worklets' JavaScript loads before `start` are stubs here, one of them seeding the registry the
// UI runtime reads custom serializables from: this suite proves the host, and the
// worklets JavaScript that serializes real worklets arrives with the Babel plugin and Metro resolution of #137.
constexpr char kInstallAndStart[] = R"JAVASCRIPT(
const worklets = globalThis.nativeModuleProxy.WorkletsModule;
const attempt = (call) => { try { return `returned ${call()}`; } catch (error) { return `threw ${error.message}`; } };
const stub = ['(function () {})', 'stub.js', ''];
const registry = ['(function () { globalThis.__customSerializationRegistry = []; })', 'registry.js', ''];

globalThis.workletsTrace = {
  install: attempt(() => worklets.installTurboModule(false)),
  proxy: typeof globalThis.__workletsModuleProxy,
};
globalThis.__workletsModuleProxy.loadUnpackersWithCode(...registry, ...stub, ...stub, ...stub, ...stub, ...stub);
globalThis.workletsTrace.start = attempt(() => worklets.start());
globalThis.workletsTrace.slowAnimations = attempt(() => worklets.toggleSlowAnimationsOnUIRuntime());
)JAVASCRIPT";

constexpr char kBundle[] = R"JAVASCRIPT(
globalThis.createWorker = (name, locking) => {
  const proxy = globalThis.__workletsModuleProxy;
  const init = proxy.createSerializableWorklet({__workletHash: proxy.createSerializableNumber(1)}, false);
  return proxy.createWorkletRuntime(name, init, true, undefined, false, locking, false);
};
globalThis.__r = id => {
  if (id === -2) {
    globalThis.__customSerializationRegistry = [];
    globalThis.__valueUnpacker = () => () => {};
    globalThis.workletsTrace = [id, globalThis.__RUNTIME_KIND];
    if (globalThis.__RUNTIME_KIND === 3) globalThis.nativeLoggingHook('worker loaded', 1);
    return;
  }
  const worklets = globalThis.nativeModuleProxy.WorkletsModule;
  worklets.installTurboModule(true);
  try {
    globalThis.workletsTrace = worklets.start();
  } catch (error) {
    globalThis.workletsTrace = error.message;
  }
};
globalThis.__r(0);
)JAVASCRIPT";

struct LoadBarrier {
    std::atomic<bool> blockNextRead{false};
    std::promise<void> reading;
    std::promise<void> resume;
};

class BlockingBundle final : public facebook::react::JSBigStdString {
public:
    explicit BlockingBundle(LoadBarrier& barrier) : JSBigStdString(kBundle), barrier_(barrier) {}

    const char* c_str() const override {
        if (barrier_.blockNextRead.exchange(false)) {
            barrier_.reading.set_value();
            barrier_.resume.get_future().wait();
        }
        return JSBigStdString::c_str();
    }

private:
    LoadBarrier& barrier_;
};

constexpr char kRequestTwoFrames[] = R"JAVASCRIPT(
globalThis.frames = [];
globalThis.__nativeRequestAnimationFrame((first) => {
  globalThis.frames.push(first);
  globalThis.__nativeRequestAnimationFrame((second) => { globalThis.frames.push(second); });
});
globalThis.frames;
)JAVASCRIPT";

constexpr std::chrono::steady_clock::time_point kFirstTick{std::chrono::milliseconds(1000)};
constexpr std::chrono::steady_clock::time_point kSecondTick{std::chrono::milliseconds(1016)};

std::string javaScriptTrace(ReactHost& reactHost) {
    std::promise<std::string> trace;

    reactHost.reactInstance().getBufferedRuntimeExecutor()([&trace](facebook::jsi::Runtime& runtime) {
        trace.set_value(runtime.global()
                            .getPropertyAsObject(runtime, "JSON")
                            .getPropertyAsFunction(runtime, "stringify")
                            .call(runtime, runtime.global().getProperty(runtime, "workletsTrace"))
                            .getString(runtime)
                            .utf8(runtime));
    });

    return trace.get_future().get();
}

void startWorklets(ReactHost& reactHost) {
    reactHost.loadScript(std::make_unique<facebook::react::JSBigStdString>(kInstallAndStart), "WorkletsModuleTest.js");
    reactHost.drainJavaScriptThread();
}

std::string evaluateOnWorkletRuntime(worklets::WorkletRuntime& workletRuntime, const char* source) {
    return workletRuntime.runSync([source](facebook::jsi::Runtime& runtime) {
        return runtime.global()
            .getPropertyAsObject(runtime, "JSON")
            .getPropertyAsFunction(runtime, "stringify")
            .call(runtime,
                  runtime.evaluateJavaScript(std::make_shared<facebook::jsi::StringBuffer>(source), "worklet.js"))
            .getString(runtime)
            .utf8(runtime);
    });
}

/**
 * #136: JavaScript installs the host as worklets' own `NativeWorklets` does. In ordinary mode the proxy
 * global appears, `start` initializes the UI runtime, and the iOS-only toggle throws as it does on iOS.
 */
TEST(WorkletsModuleTest, JavaScriptInstallsAndStartsTheProxy) {
    ReactHost reactHost;

    EXPECT_EQ(reactHost.worklets().uiWorkletRuntime(), nullptr);

    startWorklets(reactHost);

    EXPECT_EQ(javaScriptTrace(reactHost),
              R"({"install":"returned true","proxy":"object","start":"returned true",)"
              R"("slowAnimations":"threw Exception in HostFunction: [Worklets] toggleSlowAnimationsOnUIRuntime is not )"
              R"(supported on Linux."})");
    EXPECT_NE(reactHost.worklets().uiWorkletRuntime(), nullptr);
    EXPECT_FALSE(reactHost.hasReportedFatalError());
}

TEST(WorkletsModuleTest, MissingWorkletsEntryPointThrowsInJavaScript) {
    ReactHost host;
    std::string bundle(kBundle);
    bundle.insert(bundle.find("globalThis.__customSerializationRegistry"), "throw new Error('Missing module -2');");
    host.loadScript(std::make_unique<facebook::react::JSBigStdString>(bundle), "missing.js");
    host.drainJavaScriptThread();

    EXPECT_NE(javaScriptTrace(host).find("Missing module -2"), std::string::npos);
    EXPECT_FALSE(host.hasReportedFatalError());
}

TEST(WorkletsModuleTest, WorkerBundleErrorIsCatchableOnTheReactNativeRuntime) {
    ReactHost host;
    std::string bundle(kBundle);
    bundle.insert(bundle.find("globalThis.__customSerializationRegistry"),
                  "if (globalThis.__RUNTIME_KIND === 3) throw new Error('Worker bundle failed');");
    bundle.insert(bundle.find("} catch (error)"), "createWorker('worker', true);");
    host.loadScript(std::make_unique<facebook::react::JSBigStdString>(bundle), "worker-error.js");
    host.drainJavaScriptThread();
    ASSERT_FALSE(host.hasReportedFatalError());
    EXPECT_NE(javaScriptTrace(host).find("Worker bundle failed"), std::string::npos);
    host.loadScript(std::make_unique<facebook::react::JSBigStdString>("globalThis.workletsTrace = Math.max(1, 42);"),
                    "after-error.js");
    host.drainJavaScriptThread();
    EXPECT_EQ(javaScriptTrace(host), "42");
}

TEST(WorkletsModuleTest, WorkerLoadingBundleOutlivesReactHost) {
    LoadBarrier loading;
    auto host = std::make_unique<ReactHost>();
    host->loadScript(std::make_unique<BlockingBundle>(loading), "bundle.js");
    host->drainJavaScriptThread();
    ASSERT_EQ(javaScriptTrace(*host), "true");
    ASSERT_NE(host->worklets().uiWorkletRuntime(), nullptr);
    EXPECT_EQ(evaluateOnWorkletRuntime(*host->worklets().uiWorkletRuntime(), "globalThis.workletsTrace"), "[-2,2]");

    // A single-threaded loader avoids nesting worker creation inside the UI runtime lock.
    std::promise<std::shared_ptr<worklets::WorkletRuntime>> loader;
    host->reactInstance().getBufferedRuntimeExecutor()([&loader](facebook::jsi::Runtime& runtime) {
        const auto create = runtime.global().getPropertyAsFunction(runtime, "createWorker");
        loader.set_value(worklets::extractWorkletRuntime(runtime, create.call(runtime, "loader", false)));
    });
    auto source = loader.get_future().get();
    loading.blockNextRead = true;
    auto worker = std::async(std::launch::async, [source] {
        return evaluateOnWorkletRuntime(*source, "createWorker('worker', true).name");
    });
    const auto status = loading.reading.get_future().wait_for(std::chrono::seconds(5));
    host.reset();
    loading.resume.set_value();
    EXPECT_EQ(status, std::future_status::ready);
    EXPECT_EQ(worker.get(), R"("worker")");
}

/**
 * #136: a `requestAnimationFrame` from the UI worklet runtime fires on the next frame with that frame's timestamp,
 * and one registered while it fires waits for the frame after, rather than running re-entrantly.
 */
TEST(WorkletsModuleTest, UIRuntimeAnimationFramesFireOnTheNextTickWithItsTimestamp) {
    ReactHost reactHost;

    startWorklets(reactHost);
    const auto uiRuntime = reactHost.worklets().uiWorkletRuntime();
    ASSERT_NE(uiRuntime, nullptr);

    EXPECT_FALSE(reactHost.worklets().hasPendingWork());
    evaluateOnWorkletRuntime(*uiRuntime, kRequestTwoFrames);
    EXPECT_TRUE(reactHost.hasPendingFrameRequests());

    reactHost.dispatchAnimationFrames(kFirstTick);
    EXPECT_EQ(evaluateOnWorkletRuntime(*uiRuntime, "globalThis.frames"), "[1000]");
    EXPECT_TRUE(reactHost.worklets().hasPendingWork());

    reactHost.dispatchAnimationFrames(kSecondTick);
    EXPECT_EQ(evaluateOnWorkletRuntime(*uiRuntime, "globalThis.frames"), "[1000,1016]");
    EXPECT_FALSE(reactHost.worklets().hasPendingWork());
}

/** #1005: a turn early in the refresh runs the queued `runOnUI` jobs, and no JavaScript animation frame. */
TEST(WorkletsModuleTest, UIJobsRunWithoutAnAnimationFrame) {
    ReactHost reactHost;

    startWorklets(reactHost);
    reactHost.loadScript(std::make_unique<facebook::react::JSBigStdString>("requestAnimationFrame(() => {});"),
                         "frame.js");
    reactHost.drainJavaScriptThread();
    const auto uiScheduler = reactHost.worklets().uiScheduler();
    int runs = 0;
    std::thread([&uiScheduler, &runs] { uiScheduler->scheduleOnUI([&runs] { ++runs; }); }).join();

    reactHost.dispatchAnimationFrames(kFirstTick, true);
    reactHost.drainJavaScriptThread();

    EXPECT_EQ(runs, 1);
    EXPECT_TRUE(reactHost.hasPendingFrameRequests());

    reactHost.dispatchAnimationFrames(kSecondTick);
    reactHost.drainJavaScriptThread();
    EXPECT_FALSE(reactHost.hasPendingFrameRequests());
}

/** #136, run under ASan and TSan: an instance torn down with a worklet frame still pending leaves nothing behind. */
TEST(WorkletsModuleTest, TeardownWithAFramePendingIsClean) {
    auto reactHost = std::make_unique<ReactHost>();

    startWorklets(*reactHost);
    evaluateOnWorkletRuntime(*reactHost->worklets().uiWorkletRuntime(), kRequestTwoFrames);
    ASSERT_TRUE(reactHost->worklets().hasPendingWork());

    reactHost.reset();
}

/**
 * #703: a JS timer is not a frame request. A distant `setTimeout` keeps the instance from going quiescent, yet it
 * asks the window for no frames: what its callback changes reaches the window as mount damage when it fires.
 */
TEST(ReactHostFrameRequestsTest, APendingTimerIsNotAFrameRequest) {
    ReactHost reactHost;

    reactHost.loadScript(std::make_unique<facebook::react::JSBigStdString>("setTimeout(function () {}, 60000);"),
                         "ReactHostFrameRequestsTest.js");

    ASSERT_FALSE(reactHost.runUntilQuiescent(std::chrono::milliseconds(1)));
    EXPECT_FALSE(reactHost.hasPendingFrameRequests());
}

} // namespace
} // namespace react_native_linux
