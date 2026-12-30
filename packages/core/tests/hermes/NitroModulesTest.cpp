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
    NitroProbe() : HybridObject("NitroProbe") {}

private:
    void loadHybridMethods() override {
        HybridObject::loadHybridMethods();
        registerHybrids(this, [](nitro::Prototype& prototype) {
            prototype.registerHybridMethod("increment", &NitroProbe::increment);
            prototype.registerHybridMethod("nextFrame", &NitroProbe::nextFrame);
        });
    }

    double increment(double value) { return value + 1; }

    std::shared_ptr<nitro::Promise<double>> nextFrame(double value) {
        auto promise = nitro::Promise<double>::create();
        ThreadUtils::createUIThreadDispatcher()->runAsync([promise, value] { promise->resolve(value); });
        return promise;
    }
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
