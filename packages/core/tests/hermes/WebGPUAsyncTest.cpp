#include "Promise.h"
#include "async/RuntimeContext.h"

#include <ReactCommon/CallInvoker.h>
#include <gtest/gtest.h>
#include <hermes/hermes.h>
#include <thread>
#include <vector>

namespace react_native_linux {
namespace {
using rnwgpu::async::AsyncTaskHandle;
using rnwgpu::async::RuntimeContext;

class DeferredInvoker final : public facebook::react::CallInvoker {
public:
    void invokeAsync(facebook::react::CallFunc&& job) noexcept override { jobs.push_back(std::move(job)); }

    void invokeSync(facebook::react::CallFunc&&) override { FAIL(); }

    std::vector<facebook::react::CallFunc> jobs;
};

struct Pending {
    AsyncTaskHandle::ResolveFunction resolve;
    std::weak_ptr<rnwgpu::Promise> promise;
};

Pending start(RuntimeContext& context) {
    Pending result;
    auto task = context.postTask([&](const auto& resolve, const auto&) {
        result.resolve = resolve;
        return std::nullopt;
    });
    rnwgpu::Promise::createPromise(context.runtime(), [&](auto&, auto promise) {
        result.promise = promise;
        task.attachPromise(promise);
    });
    return result;
}

TEST(WebGPUAsyncTest, QueuedAndLateSettlementsNeverReachTheNextRuntime) {
    auto first = facebook::hermes::makeHermesRuntime();
    auto invoker = std::make_shared<DeferredInvoker>();
    RuntimeContext::registerMainRuntime(first.get(), invoker);
    auto context = RuntimeContext::getOrCreate(*first, {});
    auto queued = start(*context);
    auto late = start(*context);
    bool ran = false;
    auto action = [&](auto&) {
        ran = true;
        return jsi::Value::undefined();
    };
    std::jthread([&] { queued.resolve(action); }).join();
    context->post([&](auto&) { ran = true; });
    EXPECT_EQ(invoker->jobs.size(), 2U);
    EXPECT_FALSE(queued.promise.expired());
    RuntimeContext::registerMainRuntime(nullptr, nullptr);
    first.reset();
    ASSERT_TRUE(queued.promise.expired());
    ASSERT_TRUE(late.promise.expired());

    auto second = facebook::hermes::makeHermesRuntime();
    auto replacement = std::make_shared<DeferredInvoker>();
    RuntimeContext::registerMainRuntime(second.get(), replacement);
    std::jthread([&] { late.resolve(action); }).join();
    for (auto& job : invoker->jobs)
        job(*second);
    EXPECT_TRUE(replacement->jobs.empty());
    EXPECT_FALSE(ran);
    RuntimeContext::registerMainRuntime(nullptr, nullptr);
}

TEST(WebGPUAsyncTest, MailboxTeardownReleasesPendingPromisesWhileContextSurvives) {
    auto runtime = facebook::hermes::makeHermesRuntime();
    runtime->global().setProperty(*runtime, "__RUNTIME_KIND", 3);
    runtime->global().setProperty(*runtime, "setTimeout", runtime->global().getProperty(*runtime, "Object"));
    auto context = RuntimeContext::getOrCreate(*runtime, {});
    auto pending = start(*context);
    EXPECT_FALSE(pending.promise.expired());
    pending.resolve({});
    runtime.reset();
    EXPECT_TRUE(pending.promise.expired());
}
} // namespace
} // namespace react_native_linux
