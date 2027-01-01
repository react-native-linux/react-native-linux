#include "WebGPUModule.h"

#include "ImagePixels.h"
#include "NativeBufferViewRegistry.h"
#include "RNWebGPUManager.h"
#include "async/RuntimeContext.h"

#include <exception>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

std::string unsupported(const char* capability) {
    return std::string("[webgpu] ") + capability + " is unsupported on react-native-linux";
}

[[noreturn]] void reject(const char* capability) { throw std::runtime_error(unsupported(capability)); }

class LinuxPlatformContext final : public rnwgpu::PlatformContext {
    using Image = rnwgpu::ImageData;
    using Frame = rnwgpu::VideoFrameHandle;
    using Pixels = rnwgpu::VideoPixelFormat;
    using Failure = std::function<void(std::string)>;

public:
    explicit LinuxPlatformContext(react_native_linux::SerialWorker& decoder) : decoder_(decoder) {}

private:
    void snapshotView(const rnwgpu::ViewSnapshotRequest&, std::function<void(Image)>, std::function<void(Frame)>,
                      Failure fail) override {
        fail(unsupported("view snapshot"));
    }

    Image createImageBitmap(std::string, double, double) override { reject("createImageBitmap"); }

    void createImageBitmapAsync(std::string, double, double, std::function<void(Image)>, Failure fail) override {
        fail(unsupported("createImageBitmap from a Blob"));
    }

    Image createImageBitmapFromData(std::span<const uint8_t>) override { reject("createImageBitmap"); }

    void createImageBitmapFromDataAsync(std::span<const uint8_t> encoded, std::function<void(Image)> done,
                                        Failure fail) override {
        decoder_.post([bytes = std::vector<uint8_t>(encoded.begin(), encoded.end()), done = std::move(done),
                       fail = std::move(fail)] {
            std::optional<react_native_linux::ImagePixels> pixels =
                react_native_linux::decodeImagePixels(bytes, kUnpremul_SkAlphaType);

            if (!pixels.has_value()) {
                fail("[webgpu] createImageBitmap could not decode the bytes as PNG, JPEG, GIF or WebP");
                return;
            }

            try {
                done({.data = std::move(pixels->rgba),
                      .width = static_cast<size_t>(pixels->width),
                      .height = static_cast<size_t>(pixels->height),
                      .format = wgpu::TextureFormat::RGBA8Unorm,
                      .premultiplied = false});
            } catch (const std::exception& error) {
                fail(std::string("[webgpu] createImageBitmap failed: ") + error.what());
            }
        });
    }

    Frame loadVideoFrame(const std::string&) override { reject("loadVideoFrame"); }

    Frame createTestVideoFrame(uint32_t, uint32_t, Pixels) override { reject("createTestVideoFrame"); }

    Frame createNativeBuffer(uint32_t, uint32_t, wgpu::TextureFormat, bool) override { reject("NativeBufferView"); }

    std::unique_ptr<rnwgpu::IVideoPlayer> createVideoPlayer(const std::string&, Pixels) override {
        reject("createVideoPlayer");
    }

    Frame wrapNativeBuffer(void*) override { reject("wrapNativeBuffer"); }

    std::function<void(void*)> retainNativeWindow(void*) override { reject("a foreign native window"); }

    std::string writeTestVideoFile() override { reject("writeTestVideoFile"); }

    react_native_linux::SerialWorker& decoder_;
};

} // namespace

void rnwgpu::waitForSharedFence(wgpu::SharedFence, uint64_t, std::function<void(bool)> done) {
    std::cerr << unsupported("NativeBufferView fence wait") << "\n" << std::flush;
    done(false);
}

namespace react_native_linux {

WebGPUModule::WebGPUModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker)
    : TurboModule("WebGPUModule", std::move(jsInvoker)) {
    methodMap_["install"] = {
        0, [](facebook::jsi::Runtime& runtime, TurboModule& module, const facebook::jsi::Value*, size_t) {
            auto& self = static_cast<WebGPUModule&>(module);
            if (self.manager_ == nullptr) {
                self.decoder_ = std::make_unique<SerialWorker>(SerialWorker::OnDestroy::discardQueued);
                self.manager_ = std::make_shared<rnwgpu::RNWebGPUManager>(
                    &runtime, self.jsInvoker_, std::make_shared<LinuxPlatformContext>(*self.decoder_));
            }
            return facebook::jsi::Value(true);
        }};
}

void WebGPUModule::invalidate() noexcept {
    decoder_.reset();
    manager_.reset();
    if (rnwgpu::async::RuntimeContext::mainInvoker() == jsInvoker_) {
        rnwgpu::async::RuntimeContext::registerMainRuntime(nullptr, nullptr);
    }
}

} // namespace react_native_linux
