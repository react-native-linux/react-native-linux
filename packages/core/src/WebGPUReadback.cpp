#include "WebGPUReadback.h"

#include "RetainedScene.h"
#include "SurfaceRegistry.h"
#include "WebGPURuntime.h"
#include "async/RuntimeContext.h"
#include "include/core/SkData.h"
#include "include/core/SkImage.h"

#include <ReactCommon/CallInvoker.h>
#include <stdexcept>
#ifdef RNL_ENABLE_WEBGPU_SHARING
#include "WebGPUSharedImage.h"
#include "include/gpu/ganesh/GrDirectContext.h"

#include <tuple>
#endif

namespace react_native_linux {
using rnwgpu::async::RuntimeContext;

using PendingCanvases = std::set<std::weak_ptr<WebGPUReadback>, std::owner_less<>>;
constexpr facebook::jsi::UUID kPendingCanvases(0x10f2d743, 0x4ab3, 0x4255, 0xaaf1, 0x6c293a459cb4ULL);

static bool hasPendingCanvases(PendingCanvases& canvases) {
    std::erase_if(canvases, [](const auto& weak) {
        auto canvas = weak.lock();
        return !canvas || !canvas->full();
    });
    return !canvases.empty();
}

std::function<bool()> webGPUFramePending(facebook::jsi::Runtime& runtime) {
    auto canvases = std::make_shared<PendingCanvases>();
    runtime.setRuntimeData(kPendingCanvases, canvases);
    return [canvases] { return hasPendingCanvases(*canvases); };
}

void WebGPUReadback::pace(facebook::jsi::Runtime& runtime) {
    if (!full())
        return;
    if (!runtime.getRuntimeData(kPendingCanvases)) {
        constexpr auto name = "__rnlWebGPUFramePending";
        runtime.global().setProperty(
            runtime, name,
            facebook::jsi::Function::createFromHostFunction(
                runtime, facebook::jsi::PropNameID::forAscii(runtime, name), 0,
                [pending = webGPUFramePending(runtime)](auto&, const auto&, const auto*, size_t) {
                    return facebook::jsi::Value(pending());
                }));
    }
    auto canvases = std::static_pointer_cast<PendingCanvases>(runtime.getRuntimeData(kPendingCanvases));
    hasPendingCanvases(*canvases);
    canvases->insert(weak_from_this());
}

#ifdef RNL_ENABLE_WEBGPU_SHARING
static WebGPUDevice renderer{};
static uint64_t rendererVersion{};

void setWebGPUDevice(WebGPUDevice device) {
    std::lock_guard lock(WebGPUReadback::deviceMutex_);
    renderer = device;
    ++rendererVersion;
}

void clearWebGPUDevice() {
    std::unique_lock deviceLock(WebGPUReadback::deviceMutex_);
    renderer = {};
    auto retiring = std::exchange(WebGPUReadback::activeCanvases_, {});
    deviceLock.unlock();
    for (auto& canvas : retiring) {
        std::lock_guard publication(canvas->publication_);
        std::unique_lock lock(canvas->mutex_);
        auto publish = canvas->publish_;
        auto retiringSlots = std::exchange(canvas->shared_, {});
        if (!canvas->owed_) {
            canvas->owed_ = std::move(retiringSlots.latest);
        }
        canvas->route_ = WebGPUReadback::Probe;
        canvas->retry();
        lock.unlock();
        if (std::exchange(canvas->sharedFrame_, false) && publish) {
            publish(nullptr);
        }
    }
}

bool WebGPUReadback::share(const wgpu::Device& device, const wgpu::Texture& texture, bool opaque, uint64_t generation) {
    std::lock_guard deviceLock(deviceMutex_);
    std::lock_guard lock(mutex_);
    if (generation != generation_ || !publish_) {
        return true;
    }
    if (route_ == Readback) {
        return false;
    }
    if (!renderer.device) {
        return fallback("no-vulkan-device", Probe);
    }
    if (route_ == Probe) {
        if (rejectedBy_ == rendererVersion) {
            return false;
        }
        if (auto reason = webGPUSharingFailure(renderer, device)) {
            rejectedBy_ = rendererVersion;
            return fallback(reason, Probe);
        }
        activeCanvases_.insert(shared_from_this());
    }
    auto& slot = *shared_.freeSlot();
    if (!copyWebGPUImage(slot.resource, renderer, device, texture, opaque)) {
        return fallback("copy");
    }
    push(slot);
    route_ = Sharing;
    if (std::exchange(announced_, Sharing) != Sharing) {
        std::fprintf(stderr, "[WebGPU] route=shared\n");
    }
    return true;
}

bool pollWebGPUFrames() {
    std::unique_lock deviceLock(WebGPUReadback::deviceMutex_, std::try_to_lock);
    if (!deviceLock) {
        return true;
    }
    if (WebGPUReadback::activeCanvases_.empty()) {
        return false;
    }
    if (renderer.context) {
        renderer.context->checkAsyncWorkCompletion();
    }
    return WebGPUReadback::publishReady(deviceLock, [](WebGPUReadback& canvas) {
        return canvas.pollShared([](auto& slot) { return webGPUReady(*slot.resource); },
                                 [](auto& slot) { return acquireWebGPUImage(*slot.resource); },
                                 [](auto& slot) { return webGPUReleased(*slot.resource); },
                                 [](auto& slot) { return webGPUAcquired(*slot.resource); });
    });
}

bool WebGPUReadback::publishReady(std::unique_lock<std::mutex>& deviceLock,
                                  std::shared_ptr<void> (*poll)(WebGPUReadback&)) {
    std::vector<std::tuple<std::shared_ptr<WebGPUReadback>, uint64_t, std::shared_ptr<void>>> ready;
    bool isWaiting = false;
    for (auto entry = activeCanvases_.begin(); entry != activeCanvases_.end();) {
        auto canvas = *entry++;
        std::lock_guard lock(canvas->mutex_);
        if (canvas->busy_ && canvas->route_ != Readback) {
            isWaiting = true;
            continue;
        }
        if (auto token = poll(*canvas)) {
            canvas->busy_ = true;
            ready.emplace_back(canvas, canvas->generation_, std::move(token));
        } else if (std::ranges::all_of(canvas->shared_.slots, [](auto& slot) { return slot.state == Slot::Free; })) {
            canvas->shared_.slots = {};
            if (canvas->route_ != Readback) {
                canvas->route_ = Probe;
            }
            activeCanvases_.erase(canvas);
        }
        isWaiting = isWaiting || canvas->isWaitingForGpu();
    }
    deviceLock.unlock();
    for (auto& [canvas, generation, token] : ready) {
        auto frame = std::make_shared<DecodedImageFrames>();
        frame->frames.emplace_back(std::move(token));
        canvas->finish(generation, std::move(frame), true);
    }

    return isWaiting;
}
#endif

void attachWebGPUCanvas(int contextId, int width, int height, PublishCanvas publish) {
    rnwgpu::SurfaceRegistry::getInstance().attachLinuxCanvas(contextId, rnwgpu::WebGPURuntime::shared().instance(),
                                                             width, height, std::move(publish));
}

void resizeWebGPUCanvas(int contextId, int width, int height) {
    if (auto info = rnwgpu::SurfaceRegistry::getInstance().getSurfaceInfo(contextId)) {
        info->resize(width, height);
    }
}

void detachWebGPUCanvas(int contextId) {
    auto& registry = rnwgpu::SurfaceRegistry::getInstance();
    if (auto info = registry.getSurfaceInfo(contextId)) {
        info->readback->attach({});
        registry.removeSurfaceInfoIfDetached(contextId);
    }
}

void WebGPUReadback::configure(const wgpu::SurfaceConfiguration& config) {
    if (!config.device.HasFeature(wgpu::FeatureName::ImplicitDeviceSynchronization))
        throw std::runtime_error("WebGPUView requires implicitDeviceSynchronization: true");
    if (config.format != wgpu::TextureFormat::RGBA8Unorm && config.format != wgpu::TextureFormat::BGRA8Unorm)
        throw std::runtime_error("WebGPUView supports only rgba8unorm and bgra8unorm");
    // retry() holds the readback lock. The main CallInvoker queues this callback and never runs it inline.
    retire([weak = weak_from_this(), host = std::weak_ptr(RuntimeContext::mainInvoker())] {
        if (auto invoker = host.lock())
            invoker->invokeAsync([weak] {
                if (auto canvas = weak.lock())
                    canvas->submit();
            });
    });
}

void WebGPUReadback::stage(wgpu::Texture& texture, const wgpu::SurfaceConfiguration& config) {
    std::shared_ptr<wgpu::Texture> frame(new wgpu::Texture(std::exchange(texture, {})), [](wgpu::Texture* released) {
        released->Destroy();
        delete released;
    });
    offer(frame, [this, device = config.device, alpha = config.alphaMode](const std::shared_ptr<wgpu::Texture>& source,
                                                                          uint64_t generation) {
        const auto& sourceTexture = *source;
#ifdef RNL_ENABLE_WEBGPU_SHARING
        if (share(device, sourceTexture, alpha == wgpu::CompositeAlphaMode::Opaque, generation)) {
            return finish(generation, nullptr);
        }
#else
        {
            std::lock_guard lock(mutex_);
            if (generation == generation_) {
                fallback("no-vulkan-device");
            }
        }
#endif
        auto instance = device.GetAdapter().GetInstance();
        const uint32_t width = sourceTexture.GetWidth(), height = sourceTexture.GetHeight(),
                       stride = (width * 4U + 255U) & ~255U;
        wgpu::BufferDescriptor descriptor{.usage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::MapRead,
                                          .size = uint64_t(stride) * height};
        auto buffer = device.CreateBuffer(&descriptor);
        auto encoder = device.CreateCommandEncoder();
        wgpu::TexelCopyTextureInfo copySource{.texture = sourceTexture};
        wgpu::TexelCopyBufferInfo destination{.layout = {.bytesPerRow = stride}, .buffer = buffer};
        wgpu::Extent3D size{width, height, 1};
        encoder.CopyTextureToBuffer(&copySource, &destination, &size);
        auto commands = encoder.Finish();
        device.GetQueue().Submit(1, &commands);
        auto color = sourceTexture.GetFormat() == wgpu::TextureFormat::RGBA8Unorm ? kRGBA_8888_SkColorType
                                                                                  : kBGRA_8888_SkColorType;
        auto mapped = [weak = weak_from_this(), buffer, generation, width, height, stride, color,
                       alpha](wgpu::MapAsyncStatus status, wgpu::StringView) {
            auto canvas = weak.lock();
            if (!canvas)
                return;
            if (status != wgpu::MapAsyncStatus::Success)
                return canvas->finish(generation, nullptr);
            auto pixels = SkData::MakeUninitialized(buffer.GetSize());
            auto result = buffer.ReadMappedRange(0, pixels->writable_data(), pixels->size());
            buffer.Unmap();
            if (result != wgpu::Status::Success)
                return canvas->finish(generation, nullptr);
            if (alpha == wgpu::CompositeAlphaMode::Opaque) {
                auto* bytes = static_cast<uint8_t*>(pixels->writable_data());
                for (size_t i = 3; i < pixels->size(); i += 4)
                    bytes[i] = 255;
            }
            auto info = SkImageInfo::Make(width, height, color, kPremul_SkAlphaType);
            auto image = SkImages::RasterFromData(info, std::move(pixels), stride);
            if (!image)
                return canvas->finish(generation, nullptr);
            auto frame = std::make_shared<DecodedImageFrames>();
            frame->frames.emplace_back(image.release(), [](SkImage* image) { image->unref(); });
            canvas->finish(generation, std::move(frame));
        };
        auto future = buffer.MapAsync(wgpu::MapMode::Read, 0, descriptor.size, wgpu::CallbackMode::WaitAnyOnly,
                                      std::move(mapped));
        {
            std::lock_guard guard(mutex_);
            poll_ = [instance, future] { instance.WaitAny(future, 0); };
        }
        RuntimeContext::awaitFuture(instance, future);
    });
}

} // namespace react_native_linux
