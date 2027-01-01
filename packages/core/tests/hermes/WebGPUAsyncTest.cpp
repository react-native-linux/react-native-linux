#include "Promise.h"
#include "api/GPUDevice.h"
#include "async/RuntimeContext.h"

#ifdef RNL_ENABLE_WEBGPU_SHARING
#include "../FrameWakeTestSupport.h"
#include "../SceneTestSupport.h"
#include "ReactHost.h"
#include "ScenePainter.h"
#include "SurfaceRegistry.h"
#include "WebGPUReadback.h"
#include "WebGPUSharedImage.h"
#include "api/GPUCanvasContext.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkImage.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPixmap.h"
#include "include/core/SkSurface.h"
#include "webgpu/webgpu_cpp.h"

#include <chrono>
#include <future>
#include <optional>
#endif

#include <ReactCommon/CallInvoker.h>
#include <gtest/gtest.h>
#include <hermes/hermes.h>
#include <jsi/instrumentation.h>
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

class WebGPUWorkerDeviceTest : public ::testing::Test {
protected:
    WebGPUWorkerDeviceTest() {
        runtime->global().setProperty(*runtime, "__RUNTIME_KIND", 3);
        runtime->evaluateJavaScript(
            std::make_shared<jsi::StringBuffer>("var ticks = [], messages = [];"
                                                "globalThis.setTimeout = (tick) => ticks.push(tick);"),
            "worker.js");
        auto context = RuntimeContext::getOrCreate(*runtime, {});
        auto device = std::make_shared<rnwgpu::GPUDevice>(nullptr, context, "", rnwgpu::GPUDevice::Origin::Requested);
        runtime->global().setProperty(*runtime, "device", rnwgpu::GPUDevice::create(*runtime, device));
        weakContext = context;
        weakDevice = device;
    }

    auto evaluate(const char* source) {
        return runtime->evaluateJavaScript(std::make_shared<jsi::StringBuffer>(source), "worker.js");
    }

    void reportError() { weakDevice.lock()->notifyUncapturedError(wgpu::ErrorType::Validation, "late"); }

    std::unique_ptr<jsi::Runtime> runtime = facebook::hermes::makeHermesRuntime();
    std::weak_ptr<RuntimeContext> weakContext;
    std::weak_ptr<rnwgpu::GPUDevice> weakDevice;
};

TEST_F(WebGPUWorkerDeviceTest, UncapturedErrorReachesTheListenerWithTheNextAwaitedOperation) {
    evaluate("device.addEventListener('uncapturederror', ({ error }) => messages.push(error.message))");
    reportError();
    EXPECT_EQ(evaluate("ticks.length").asNumber(), 0);
    start(*weakContext.lock());
    evaluate("ticks.shift()()");
    EXPECT_EQ(evaluate("messages.join()").asString(*runtime).utf8(*runtime), "late");
}

TEST_F(WebGPUWorkerDeviceTest, RuntimeTeardownReleasesADeviceWhoseErrorWasNeverDelivered) {
    reportError();
    runtime.reset();
    EXPECT_TRUE(weakDevice.expired());
    EXPECT_TRUE(weakContext.expired());
}

TEST_F(WebGPUWorkerDeviceTest, QueuedErrorIsDeliveredAfterTheAppDropsTheDevice) {
    evaluate("device.addEventListener('uncapturederror', ({ error }) => messages.push(error.message))");
    reportError();
    evaluate("device = null");
    runtime->instrumentation().collectGarbage("test");
    start(*weakContext.lock());
    evaluate("ticks.shift()()");
    EXPECT_EQ(evaluate("messages.join()").asString(*runtime).utf8(*runtime), "late");
}

TEST_F(WebGPUWorkerDeviceTest, RuntimeTeardownReleasesADeviceInAnUndeliveredResult) {
    start(*weakContext.lock()).resolve([device = weakDevice.lock()](auto&) { return jsi::Value(!!device); });
    runtime.reset();
    EXPECT_TRUE(weakDevice.expired());
    EXPECT_TRUE(weakContext.expired());
}

TEST_F(WebGPUWorkerDeviceTest, RuntimeTeardownReleasesAnIdleDevice) {
    runtime.reset();
    EXPECT_TRUE(weakDevice.expired());
    EXPECT_TRUE(weakContext.expired());
}
} // namespace

#ifdef RNL_ENABLE_WEBGPU_SHARING
class WebGPUAsyncTestDevice : public ::testing::Test {
protected:
    void activate() { WebGPUReadback::activeCanvases_.insert(canvas); }

    void TearDown() override {
        canvas->attach({});
        clearWebGPUDevice();
    }

    auto holdDevice() { return std::unique_lock(WebGPUReadback::deviceMutex_, std::try_to_lock); }

    bool active() { return WebGPUReadback::activeCanvases_.contains(canvas); }

    void beginReadback() {
        canvas->fallback("copy");
        canvas->busy_ = true;
    }

    void publish(bool shared) { canvas->finish(0, std::make_shared<DecodedImageFrames>(), shared); }

    void submit() { canvas->push(*canvas->shared_.freeSlot()); }

    void simulatePendingMap() {
        canvas->offer(scheduled, [](int, uint64_t) {});
        canvas->submit();
        canvas->offer(scheduled, [](int, uint64_t) {});
        canvas->poll_ = [this] { canvas->finish(canvas->generation_, nullptr); };
    }

    void watch() {
        canvas->retire([this] { ++scheduled; });
        canvas->attach([this](auto frame) {
            if (frame) {
                ++displayed;
            }
        });
        activate();
    }

    void offerShared(int value, bool clearAfterPush = false) {
        canvas->offer(value, [this, clearAfterPush](int source, uint64_t generation) {
            submitted.push_back(source);
            submit();
            if (clearAfterPush && submitted.size() == 1) {
                clearWebGPUDevice();
            }
            canvas->finish(generation, nullptr);
        });
    }

    void clearBeforePush(int value) {
        canvas->offer(value, [this](int source, uint64_t generation) {
            clearWebGPUDevice();
            submitted.push_back(source);
            EXPECT_FALSE(canvas->share({}, {}, false, generation));
            EXPECT_EQ(canvas->route_, WebGPUReadback::Probe);
            canvas->finish(generation, std::make_shared<DecodedImageFrames>());
        });
        canvas->submit();
    }

    void replaceRenderer() { setWebGPUDevice({.device = reinterpret_cast<VkDevice>(1)}); }

    void presentRejected(int value, const wgpu::Device& device) {
        canvas->offer(value, [this, device](int source, uint64_t generation) {
            submitted.push_back(source);
            EXPECT_FALSE(canvas->share(device, {}, false, generation));
            canvas->finish(generation, std::make_shared<DecodedImageFrames>());
        });
        canvas->submit();
    }

    bool probing() { return canvas->route_ == WebGPUReadback::Probe; }

    uint64_t rejectedBy() { return canvas->rejectedBy_; }

    static wgpu::Device deviceWithoutSharing() {
        auto instance = wgpu::CreateInstance();
        wgpu::Adapter adapter;
        const wgpu::RequestAdapterOptions options{.backendType = wgpu::BackendType::Null};
        instance.WaitAny(instance.RequestAdapter(&options, wgpu::CallbackMode::WaitAnyOnly,
                                                 [&](wgpu::RequestAdapterStatus, wgpu::Adapter result,
                                                     wgpu::StringView) { adapter = std::move(result); }),
                         0);
        return adapter ? adapter.CreateDevice() : nullptr;
    }

    void publishPair(PublishCanvas publish) {
        auto other = std::make_shared<WebGPUReadback>();
        auto lock = holdDevice();
        ASSERT_TRUE(lock.owns_lock());
        for (auto& target : {canvas, other}) {
            target->attach(publish);
            WebGPUReadback::activeCanvases_.insert(target);
        }
        WebGPUReadback::publishReady(lock,
                                     [](WebGPUReadback&) -> std::shared_ptr<void> { return std::make_shared<int>(1); });
        other->attach({});
    }

    void poll(SkSurface& surface) {
        auto ready = [](auto&) { return true; };
        auto token = canvas->pollShared(
            ready,
            [&](auto&) {
                return std::shared_ptr<void>(surface.makeImageSnapshot().release(),
                                             [](SkImage* image) { image->unref(); });
            },
            ready, [](auto&) { return std::optional<bool>{true}; });
        if (token) {
            auto frame = std::make_shared<DecodedImageFrames>();
            frame->frames.emplace_back(std::move(token));
            canvas->finish(canvas->generation_, frame, true);
        }
    }

    std::shared_ptr<WebGPUReadback> canvas = std::make_shared<WebGPUReadback>();
    std::vector<int> submitted;
    int displayed{};
    int scheduled{};
};

TEST_F(WebGPUAsyncTestDevice, FramePacingIsLocalToThePresentingRuntimeAndDropsRetiredCanvases) {
    auto main = facebook::hermes::makeHermesRuntime();
    auto worker = facebook::hermes::makeHermesRuntime();
    auto pending = webGPUFramePending(*main);
    auto surface = std::make_shared<rnwgpu::SurfaceInfo>(nullptr, 1, 1);
    canvas = surface->readback;
    auto context = std::make_shared<rnwgpu::GPUCanvasContext>(nullptr, surface, 1, 1);
    worker->global().setProperty(*worker, "__RUNTIME_KIND", 3);
    worker->global().setProperty(*worker, "context", rnwgpu::GPUCanvasContext::create(*worker, context));
    const auto present = [&] {
        worker->evaluateJavaScript(std::make_shared<jsi::StringBuffer>("context.present()"), "worker.js");
    };
    watch();
    present();
    constexpr auto name = "__rnlWebGPUFramePending";
    EXPECT_FALSE(worker->global().hasProperty(*worker, name));
    beginReadback();
    offerShared(1);
    present();
    const auto workerPending = [&] {
        return worker->global().getPropertyAsFunction(*worker, name).call(*worker).getBool();
    };
    EXPECT_TRUE(workerPending());
    EXPECT_FALSE(pending());
    publish(false);
    EXPECT_EQ(scheduled, 1);
    EXPECT_FALSE(workerPending());
    present();
    EXPECT_EQ(submitted, std::vector<int>{1});
    submit();
    present();
    canvas->pace(*main);
    EXPECT_TRUE(pending());
    auto first = canvas;
    canvas = std::make_shared<WebGPUReadback>();
    surface->readback = canvas;
    watch();
    submit();
    submit();
    present();
    first->attach({});
    EXPECT_TRUE(workerPending());
    EXPECT_FALSE(pending());
    main.reset();
    main = facebook::hermes::makeHermesRuntime();
    EXPECT_FALSE(webGPUFramePending(*main)());
    EXPECT_TRUE(workerPending());
    clearWebGPUDevice();
    EXPECT_FALSE(workerPending());
}

TEST_F(WebGPUAsyncTestDevice, PresentDefersTheNextAnimationFrameUntilTheCanvasDrains) {
    ReactHost host;
    attachWebGPUCanvas(1, 1, 1, {});
    canvas = rnwgpu::SurfaceRegistry::getInstance().getSurfaceInfo(1)->readback;
    watch();
    submit();
    submit();
    constexpr auto script = R"JS(
globalThis.nativeModuleProxy.WebGPUModule.install();
RNWebGPU.MakeWebGPUCanvasContext(1, 1, 1).present();
requestAnimationFrame(globalThis.__rnlMarkTestPassed);
)JS";
    host.loadScript(std::make_unique<facebook::react::JSBigStdString>(script), "present.js");
    host.drainJavaScriptThread();
    const auto tick = [&] {
        host.dispatchAnimationFrames(std::chrono::steady_clock::now());
        host.drainJavaScriptThread();
    };
    tick();
    EXPECT_TRUE(host.hasPendingFrameRequests());
    EXPECT_FALSE(host.hasMarkedTestPassed());
    clearWebGPUDevice();
    tick();
    EXPECT_TRUE(host.hasMarkedTestPassed());
    EXPECT_FALSE(host.hasPendingFrameRequests());
    detachWebGPUCanvas(1);
}

TEST_F(WebGPUAsyncTestDevice, DeferredFrameDoesNotPollTheMapOrKeepTheCanvasAlive) {
    auto runtime = facebook::hermes::makeHermesRuntime();
    auto pending = webGPUFramePending(*runtime);
    watch();
    simulatePendingMap();
    canvas->pace(*runtime);
    EXPECT_TRUE(pending());
    EXPECT_EQ(scheduled, 0);
    canvas->poll();
    EXPECT_EQ(scheduled, 1);
    watch();
    EXPECT_FALSE(pending());
    submit();
    submit();
    canvas->pace(*runtime);
    EXPECT_TRUE(pending());
    const std::weak_ptr<WebGPUReadback> weak = canvas;
    clearWebGPUDevice();
    canvas = std::make_shared<WebGPUReadback>();
    EXPECT_TRUE(weak.expired());
    EXPECT_FALSE(pending());
}

TEST_F(WebGPUAsyncTestDevice, ProducerTakingDeviceLockDuringFirstPublicationCannotStarveSecond) {
    std::promise<void> acquired, release;
    std::future<void> producer;
    constexpr auto timeout = std::chrono::seconds(2);
    publishPair([&](auto) {
        if (++displayed == 1) {
            producer = std::async(std::launch::async, [&] {
                auto lock = holdDevice();
                EXPECT_TRUE(lock);
                acquired.set_value();
                EXPECT_EQ(release.get_future().wait_for(timeout), std::future_status::ready);
            });
            EXPECT_EQ(acquired.get_future().wait_for(timeout), std::future_status::ready);
        }
    });
    release.set_value();
    ASSERT_TRUE(producer.valid());
    producer.get();
    EXPECT_EQ(displayed, 2);
}

TEST_F(WebGPUAsyncTestDevice, ClearBeforePushSelectsReadbackOnceThenAllowsSimulatedSharedFrame) {
    watch();
    testing::internal::CaptureStderr();
    clearBeforePush(1);
    EXPECT_EQ(testing::internal::GetCapturedStderr(), "[WebGPU] route=readback reason=no-vulkan-device\n");
    EXPECT_EQ(displayed, 1);
    EXPECT_EQ(scheduled, 0);
    offerShared(2);
    canvas->submit();
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(1, 1));
    poll(*surface);
    EXPECT_EQ(displayed, 2);
    EXPECT_EQ(submitted, (std::vector<int>{1, 2}));
}

TEST_F(WebGPUAsyncTestDevice, IncompatibleRendererIsProbedOnceUntilReplacedOrConfigured) {
    canvas->attach([this](auto) { ++displayed; });
    const auto device = deviceWithoutSharing();
    ASSERT_TRUE(device);
    replaceRenderer();
    testing::internal::CaptureStderr();
    presentRejected(1, device);
    const auto first = rejectedBy();
    presentRejected(2, nullptr);
    EXPECT_EQ(rejectedBy(), first);
    clearWebGPUDevice();
    replaceRenderer();
    presentRejected(3, device);
    EXPECT_GT(rejectedBy(), first);
    EXPECT_EQ(testing::internal::GetCapturedStderr(), "[WebGPU] route=readback reason=missing-shared-features\n");
    EXPECT_EQ(displayed, 3);
    EXPECT_FALSE(active());
    EXPECT_TRUE(probing());
    canvas->retire();
    EXPECT_EQ(rejectedBy(), 0U);
}

TEST_F(WebGPUAsyncTestDevice, ClearAfterPushBeforeFinishRetriesOnce) {
    watch();
    offerShared(1, true);
    canvas->submit();
    ASSERT_EQ(scheduled, 1);
    canvas->submit();
    EXPECT_EQ(submitted, (std::vector<int>{1, 1}));
    EXPECT_EQ(scheduled, 1);
}

TEST_F(WebGPUAsyncTestDevice, ClearAfterPublicationResubmitsTheDisplayedSourceOnce) {
    watch();
    offerShared(1);
    canvas->submit();
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(1, 1));
    poll(*surface);
    ASSERT_EQ(displayed, 1);
    clearWebGPUDevice();
    ASSERT_EQ(scheduled, 1);
    canvas->submit();
    canvas->submit();
    EXPECT_EQ(submitted, (std::vector<int>{1, 1}));
    EXPECT_EQ(scheduled, 1);
}

TEST_F(WebGPUAsyncTestDevice, ClearDuringNewCopyNeverReplaysThePreviousSource) {
    watch();
    offerShared(1);
    canvas->submit();
    clearBeforePush(2);
    canvas->submit();
    EXPECT_EQ(submitted, (std::vector<int>{1, 2}));
    EXPECT_EQ(displayed, 1);
    EXPECT_EQ(scheduled, 0);
}

TEST_F(WebGPUAsyncTestDevice, ClearRetriesUnpublishedSourceUnlessANewerOneIsOwed) {
    for (bool newer : {false, true}) {
        watch();
        offerShared(1);
        canvas->submit();
        if (newer) {
            offerShared(2);
        }
        clearWebGPUDevice();
        ASSERT_EQ(scheduled, 1);
        canvas->submit();
        EXPECT_EQ(submitted, (std::vector<int>{1, newer ? 2 : 1}));
        scheduled = 0;
        submitted.clear();
    }
}

TEST_F(WebGPUAsyncTestDevice, DeviceClearDropsSharedFrameButPreservesNewerReadback) {
    std::shared_ptr<const DecodedImageFrames> displayed;
    canvas->attach([&](auto frame) { displayed = std::move(frame); });
    activate();
    publish(true);
    ASSERT_TRUE(displayed);
    clearWebGPUDevice();
    EXPECT_FALSE(displayed);
    activate();
    publish(true);
    publish(false);
    const auto readback = displayed;
    clearWebGPUDevice();
    EXPECT_TRUE(readback);
    EXPECT_EQ(displayed, readback);
}

TEST_F(WebGPUAsyncTestDevice, PollSkipsContendedDeviceThenRetiresEmptySlotsDuringReadback) {
    activate();
    beginReadback();
    auto lock = holdDevice();
    ASSERT_TRUE(lock.owns_lock());
    auto poll = std::async(std::launch::async, pollWebGPUFrames);
    EXPECT_EQ(poll.wait_for(std::chrono::seconds(2)), std::future_status::ready);
    EXPECT_TRUE(active());
    lock.unlock();
    EXPECT_TRUE(poll.get());
    pollWebGPUFrames();
    EXPECT_FALSE(active());
    EXPECT_FALSE(pollWebGPUFrames());
}

// #711: a sleeping frame loop polls the GPU for a canvas's new frame only once something woke it.
TEST_F(WebGPUAsyncTestDevice, ASharedFrameWakesTheFrameLoop) {
    watch();
    takeFrameWake();
    submit();
    EXPECT_TRUE(takeFrameWake());
    EXPECT_FALSE(takeFrameWake());
}

TEST_F(WebGPUAsyncTestDevice, RetainedSnapshotPaintsAfterRetirementAndNodeDeletion) {
    RetainedScene scene;
    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 64, .height = 64});
    addChild(scene, kSurfaceTag, makeImage(2, Rect{.origin = {}, .size = {32, 32}}, "tile.png", {}));
    canvas->attach([&](auto frame) { scene.damageImageSource("tile.png", frame); });
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(32, 32));
    surface->getCanvas()->clear(SK_ColorRED);
    submit();
    poll(*surface);
    const auto snapshot = scene.snapshot();
    canvas->retire();
    scene.deleteNode(2);
    poll(*surface);
    surface->getCanvas()->clear(SK_ColorBLUE);
    paintScene(*surface->getCanvas(), snapshot, {});
    SkPixmap pixels;
    ASSERT_TRUE(surface->peekPixels(&pixels));
    EXPECT_EQ(pixels.getColor(16, 16), SK_ColorRED);
}
#endif
} // namespace react_native_linux
