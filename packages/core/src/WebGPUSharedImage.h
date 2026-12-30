#pragma once

#include <memory>
#include <optional>
#include <vulkan/vulkan.h>

class GrDirectContext;

namespace wgpu {
class Device;
class Texture;
} // namespace wgpu

namespace react_native_linux {
struct WebGPUSharedImage;

struct WebGPUDevice {
    VkPhysicalDevice physical;
    VkDevice device;
    VkQueue queue;
    uint32_t family;
    GrDirectContext* context;
};

// A lost device can leave submitted work in use.
// https://docs.vulkan.org/spec/latest/chapters/devsandqueues.html#devsandqueues-lost-device
constexpr bool webGPUAcquireSubmitted(VkResult result) {
    return result == VK_SUCCESS || result == VK_ERROR_DEVICE_LOST;
}

bool webGPUDeviceExtensions(VkPhysicalDevice);
const char* webGPUSharingFailure(const WebGPUDevice&, const wgpu::Device&);
// Producer owns a free slot through submit. Only the frame thread acquires and retires it.
bool copyWebGPUImage(std::shared_ptr<WebGPUSharedImage>&, const WebGPUDevice&, const wgpu::Device&,
                     const wgpu::Texture&, bool opaque);
bool webGPUReady(WebGPUSharedImage&);
std::shared_ptr<void> acquireWebGPUImage(WebGPUSharedImage&);
bool webGPUReleased(WebGPUSharedImage&);
std::optional<bool> webGPUAcquired(WebGPUSharedImage&);
} // namespace react_native_linux
