#include "WebGPUModule.h"

#include "NativeBufferViewRegistry.h"
#include "RNWebGPUManager.h"
#include "async/RuntimeContext.h"

#include <iostream>
#include <stdexcept>
#include <string>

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

    void snapshotView(const rnwgpu::ViewSnapshotRequest&, std::function<void(Image)>, std::function<void(Frame)>,
                      Failure fail) override {
        fail(unsupported("view snapshot"));
    }

    Image createImageBitmap(std::string, double, double) override { reject("createImageBitmap"); }

    void createImageBitmapAsync(std::string, double, double, std::function<void(Image)>, Failure fail) override {
        fail(unsupported("createImageBitmap"));
    }

    Image createImageBitmapFromData(std::span<const uint8_t>) override { reject("createImageBitmap"); }

    void createImageBitmapFromDataAsync(std::span<const uint8_t>, std::function<void(Image)>, Failure fail) override {
        fail(unsupported("createImageBitmap"));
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
                self.manager_ = std::make_shared<rnwgpu::RNWebGPUManager>(&runtime, self.jsInvoker_,
                                                                          std::make_shared<LinuxPlatformContext>());
            }
            return facebook::jsi::Value(true);
        }};
}

void WebGPUModule::invalidate() noexcept {
    manager_.reset();
    if (rnwgpu::async::RuntimeContext::mainInvoker() == jsInvoker_) {
        rnwgpu::async::RuntimeContext::registerMainRuntime(nullptr, nullptr);
    }
}

} // namespace react_native_linux
