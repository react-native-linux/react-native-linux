#pragma once

#include <ReactCommon/TurboModule.h>
#include <memory>

namespace rnwgpu {
class RNWebGPUManager;
} // namespace rnwgpu

namespace react_native_linux {

/** `install` runs on the JavaScript thread. The host invalidates after that thread stops and before destroying the
 * runtime.
 */
class WebGPUModule final : public facebook::react::TurboModule {
public:
    explicit WebGPUModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker);
    void invalidate() noexcept;

private:
    std::shared_ptr<rnwgpu::RNWebGPUManager> manager_;
};

} // namespace react_native_linux
