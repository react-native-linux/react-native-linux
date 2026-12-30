#include "WebGPUReadback.h"

#include "RetainedScene.h"
#include "SurfaceRegistry.h"
#include "WebGPURuntime.h"
#include "async/RuntimeContext.h"
#include "include/core/SkData.h"
#include "include/core/SkImage.h"

#include <ReactCommon/CallInvoker.h>
#include <stdexcept>

namespace react_native_linux {
using rnwgpu::async::RuntimeContext;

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
    offer(texture, [this, device = config.device, alpha = config.alphaMode](const wgpu::Texture& sourceTexture,
                                                                            uint64_t generation) {
        auto instance = device.GetAdapter().GetInstance();
        const uint32_t width = sourceTexture.GetWidth(), height = sourceTexture.GetHeight(),
                       stride = (width * 4U + 255U) & ~255U;
        wgpu::BufferDescriptor descriptor{.usage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::MapRead,
                                          .size = uint64_t(stride) * height};
        auto buffer = device.CreateBuffer(&descriptor);
        auto encoder = device.CreateCommandEncoder();
        wgpu::TexelCopyTextureInfo source{.texture = sourceTexture};
        wgpu::TexelCopyBufferInfo destination{.layout = {.bytesPerRow = stride}, .buffer = buffer};
        wgpu::Extent3D size{width, height, 1};
        encoder.CopyTextureToBuffer(&source, &destination, &size);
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
