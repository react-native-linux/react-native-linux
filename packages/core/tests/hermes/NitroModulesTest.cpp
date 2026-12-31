#include "OnJavaScriptThread.h"
#include "ReactHost.h"
#include "WorkletsModule.h"

#include <NitroModules/HybridObject.hpp>
#include <NitroModules/HybridObjectRegistry.hpp>
#include <NitroModules/JSIConverter.hpp>
#include <NitroModules/Promise.hpp>
#include <NitroModules/ThreadUtils.hpp>
#include <atomic>
#include <cxxreact/JSBigString.h>
#include <functional>
#include <gtest/gtest.h>
#include <latch>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <worklets/WorkletRuntime/WorkletRuntime.h>

namespace react_native_linux {
namespace {

namespace nitro = margelo::nitro;
using nitro::ThreadUtils;

class NitroProbe final : public nitro::HybridObject {
public:
    static inline int disposals = 0;

    NitroProbe() : HybridObject("NitroProbe") {}

    void dispose() override { ++disposals; }

    std::size_t getExternalMemorySize() noexcept override {
        ++memoryReads_;
        return 0;
    }

private:
    void loadHybridMethods() override {
        HybridObject::loadHybridMethods();
        registerHybrids(this, [](nitro::Prototype& prototype) {
            prototype.registerHybridMethod("increment", &NitroProbe::increment);
            prototype.registerHybridMethod("nextFrame", &NitroProbe::nextFrame);
            prototype.registerHybridGetter("memoryReads", &NitroProbe::memoryReads);
        });
    }

    double increment(double value) { return value + 1; }

    double memoryReads() { return memoryReads_; }

    std::shared_ptr<nitro::Promise<double>> nextFrame(double value) {
        auto promise = nitro::Promise<double>::create();
        ThreadUtils::createUIThreadDispatcher()->runAsync([promise, value] { promise->resolve(value); });
        return promise;
    }

    double memoryReads_{0};
};

void evaluate(ReactHost& host, const char* script) {
    host.loadScript(std::make_unique<facebook::react::JSBigStdString>(script), "NitroModulesTest.js");
    host.drainJavaScriptThread();
    EXPECT_FALSE(host.hasReportedFatalError());
}

TEST(NitroModulesTest, OneRegistrationServesConsecutiveHostsWithTheirOwnJavaScriptDispatchers) {
    nitro::HybridObjectRegistry::registerHybridObjectConstructor("NitroProbe",
                                                                 [] { return std::make_shared<NitroProbe>(); });
    for (int hostNumber = 0; hostNumber < 2; ++hostNumber) {
        ReactHost host;
        evaluate(host, R"JAVASCRIPT(
const error = globalThis.nativeModuleProxy.NitroModules.install();
if (error !== undefined) throw new Error(error);
globalThis.probe = globalThis.NitroModulesProxy.createHybridObject('NitroProbe');
const result = probe.increment(41);
probe.nextFrame(17).then(value => { globalThis.trace = [result, value].join(','); });
)JAVASCRIPT");
        EXPECT_TRUE(host.hasPendingFrameRequests());
        host.dispatchAnimationFrames({});
        EXPECT_EQ(awaitGlobalString(host, "trace"), "42,17");
    }
    nitro::HybridObjectRegistry::unregisterHybridObjectConstructor("NitroProbe");
}

TEST(NitroModulesTest, ProxyIdentifiesNativeObjectsAndReadsTheirMemorySize) {
    nitro::HybridObjectRegistry::registerHybridObjectConstructor("NitroProbe",
                                                                 [] { return std::make_shared<NitroProbe>(); });
    ReactHost host;
    evaluate(host, R"JAVASCRIPT(
const error = globalThis.nativeModuleProxy.NitroModules.install();
if (error !== undefined) throw new Error(error);
const proxy = globalThis.NitroModulesProxy;
const probe = proxy.createHybridObject('NitroProbe');
const other = proxy.createHybridObject('NitroProbe');
const boxed = proxy.box(probe);
const buffer = proxy.createNativeArrayBuffer(4);
new Uint8Array(buffer).set([1, 2, 3, 4]);
const reads = probe.memoryReads;
const updated = proxy.updateMemorySize(probe);
globalThis.trace = JSON.stringify({
  version: proxy.version,
  buildType: proxy.buildType === ('__type' in probe ? 'debug' : 'release'),
  registered: [proxy.hasHybridObject('NitroProbe'), proxy.hasHybridObject('Missing')],
  listed: proxy.getAllHybridObjectNames().filter(name => name === 'NitroProbe'),
  isHybridObject: [probe, boxed, {}].map(value => proxy.isHybridObject(value)),
  hasNativeState: [probe, {}].map(value => proxy.hasNativeState(value)),
  unboxed: boxed.unbox() === probe,
  updated: [updated === probe, probe.memoryReads > reads],
  buffer: Array.from(new Uint8Array(buffer)),
  equals: [probe.equals(probe), probe.equals(other)],
  text: [probe.name, probe.toString()],
});
)JAVASCRIPT");
    EXPECT_EQ(awaitGlobalString(host, "trace"),
              R"({"version":"0.37.2","buildType":true,"registered":[true,false],"listed":["NitroProbe"],)"
              R"("isHybridObject":[true,false,false],"hasNativeState":[true,false],"unboxed":true,)"
              R"("updated":[true,true],"buffer":[1,2,3,4],"equals":[true,false],)"
              R"("text":["NitroProbe","[HybridObject NitroProbe]"]})");
    nitro::HybridObjectRegistry::unregisterHybridObjectConstructor("NitroProbe");
}

TEST(NitroModulesTest, DisposeReleasesTheNativeObjectAndDetachesItFromJavaScript) {
    nitro::HybridObjectRegistry::registerHybridObjectConstructor("NitroProbe",
                                                                 [] { return std::make_shared<NitroProbe>(); });
    NitroProbe::disposals = 0;
    ReactHost host;
    evaluate(host, R"JAVASCRIPT(
const error = globalThis.nativeModuleProxy.NitroModules.install();
if (error !== undefined) throw new Error(error);
const proxy = globalThis.NitroModulesProxy;
const allocated = () => proxy.debug_getTotalAllocatedHybridObjects();
const before = allocated();
const disposed = proxy.createHybridObject('NitroProbe');
const kept = proxy.createHybridObject('NitroProbe');
const created = allocated() - before;
disposed.dispose();
gc();
// Hermes releases native state on its finalizer thread.
const deadline = Date.now() + 5000;
while (allocated() - before > 1 && Date.now() < deadline) {}
let call = 'still attached';
try { disposed.increment(1); } catch { call = 'throws'; }
globalThis.trace = [created, allocated() - before, call, proxy.isHybridObject(disposed), kept.increment(1)].join(',');
)JAVASCRIPT");
#ifdef NITRO_DEBUG
    EXPECT_EQ(awaitGlobalString(host, "trace"), "2,1,throws,false,2");
#else
    EXPECT_EQ(awaitGlobalString(host, "trace"), "0,0,throws,false,2");
#endif
    EXPECT_EQ(NitroProbe::disposals, 1);
    nitro::HybridObjectRegistry::unregisterHybridObjectConstructor("NitroProbe");
}

TEST(NitroModulesTest, ReturnsInstallationFailureToJavaScript) {
    ReactHost host;
    evaluate(host, R"JAVASCRIPT(
Object.defineProperty(globalThis, 'NitroModulesProxy', {
  set() { throw new Error('NitroModulesProxy is unavailable'); },
});
const error = globalThis.nativeModuleProxy.NitroModules.install();
globalThis.trace = typeof error === 'string' ? error : 'missing error';
)JAVASCRIPT");
    EXPECT_NE(awaitGlobalString(host, "trace").find("NitroModulesProxy"), std::string::npos);
}

TEST(NitroModulesTest, RetainedDispatcherQueuesJavaScriptWorkerAndUIJobsOnTheNewHostInOrder) {
    auto first = std::make_unique<ReactHost>();
    const auto dispatcher = ThreadUtils::createUIThreadDispatcher();
    const auto previousScheduler = first->worklets().uiScheduler();
    first.reset();
    EXPECT_FALSE(ThreadUtils::isUIThread());

    ReactHost host;
    evaluate(host, "void 0;");
    const auto owner = std::this_thread::get_id();
    std::string order;
    const auto post = [&](char origin) {
        dispatcher->runAsync([&, origin] {
            EXPECT_EQ(std::this_thread::get_id(), owner);
            order += origin;
        });
    };
    EXPECT_FALSE(onJavaScriptThread<bool>(host, [&](facebook::jsi::Runtime&) {
        post('J');
        return ThreadUtils::isUIThread();
    }));
    std::thread([&] {
        EXPECT_FALSE(ThreadUtils::isUIThread());
        post('W');
    }).join();
    EXPECT_TRUE(ThreadUtils::isUIThread());
    post('U');
    EXPECT_TRUE(order.empty());
    EXPECT_FALSE(previousScheduler->hasPendingJobs());
    host.dispatchAnimationFrames({});
    EXPECT_EQ(order, "JWU");
}

TEST(NitroModulesTest, WorkerDispatchDuringTeardownLeavesQueuedCapturesOnTheFrameThread) {
    struct FrameCapture {
        const std::thread::id owner{std::this_thread::get_id()};

        ~FrameCapture() { EXPECT_EQ(std::this_thread::get_id(), owner); }
    };

    auto host = std::make_unique<ReactHost>();
    const auto scheduler = host->worklets().uiScheduler();
    const auto dispatcher = ThreadUtils::createUIThreadDispatcher();
    auto capture = std::make_shared<FrameCapture>();
    const std::weak_ptr<FrameCapture> pending = capture;
    std::latch posted(1);
    std::atomic_bool stopped{false};
    std::thread worker([&] {
        dispatcher->runAsync([capture = std::move(capture)] { ADD_FAILURE() << "Pending job ran"; });
        posted.count_down();
        while (!stopped.load()) {
            EXPECT_FALSE(ThreadUtils::isUIThread());
            dispatcher->runAsync([] { ADD_FAILURE() << "Worker job ran"; });
            std::this_thread::yield();
        }
    });

    posted.wait();
    EXPECT_TRUE(host->hasPendingFrameRequests());
    EXPECT_FALSE(pending.expired());
    host.reset();
    stopped.store(true);
    EXPECT_FALSE(scheduler->hasPendingJobs());
    worker.join();
    EXPECT_TRUE(pending.expired());
    EXPECT_FALSE(ThreadUtils::isUIThread());
}

TEST(NitroModulesTest, WorkletsCallbackUsesTheUIRuntimeDispatcher) {
    ReactHost host;
    evaluate(host, R"JAVASCRIPT(
const error = globalThis.nativeModuleProxy.NitroModules.install();
if (error !== undefined) throw new Error(error);
const worklets = globalThis.nativeModuleProxy.WorkletsModule;
worklets.installTurboModule(false);
const stub = ['(function () {})', 'stub.js', ''];
const registry = ['(function () { globalThis.__customSerializationRegistry = []; })', 'registry.js', ''];
globalThis.__workletsModuleProxy.loadUnpackersWithCode(...registry, ...stub, ...stub, ...stub, ...stub, ...stub);
worklets.start();
)JAVASCRIPT");
    const auto uiRuntime = host.worklets().uiWorkletRuntime();
    ASSERT_NE(uiRuntime, nullptr);
    const auto postCallback = uiRuntime->runSync([](facebook::jsi::Runtime& runtime) {
        const auto source =
            std::make_shared<facebook::jsi::StringBuffer>("globalThis.calls = 0; () => ++globalThis.calls");
        const auto callback = nitro::JSIConverter<std::function<void()>>::fromJSI(
            runtime, runtime.evaluateJavaScript(source, "callback.js"));
        callback();
        EXPECT_EQ(runtime.global().getProperty(runtime, "calls").getNumber(), 0);
        return callback;
    });
    EXPECT_TRUE(host.hasPendingFrameRequests());
    host.dispatchAnimationFrames({});
    uiRuntime->runSync([](facebook::jsi::Runtime& runtime) {
        EXPECT_EQ(runtime.global().getProperty(runtime, "calls").getNumber(), 1);
    });
    postCallback();
    EXPECT_TRUE(host.worklets().uiScheduler()->hasPendingJobs());
}

} // namespace
} // namespace react_native_linux
