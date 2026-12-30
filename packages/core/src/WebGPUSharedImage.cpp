#include "WebGPUSharedImage.h"

#include "include/core/SkColorSpace.h"
#include "include/core/SkImage.h"
#include "include/gpu/ganesh/GrBackendSurface.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/SkImageGanesh.h"
#include "include/gpu/ganesh/vk/GrVkBackendSurface.h"
#include "include/gpu/ganesh/vk/GrVkTypes.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <dawn/native/VulkanBackend.h>
#include <fcntl.h>
#include <linux/sync_file.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vector>

namespace react_native_linux {
namespace {
constexpr auto kOpaqueMemoryHandle = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
constexpr auto kSyncFileHandle = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
constexpr auto kImageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                             VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
constexpr VkPipelineStageFlags kAcquireStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
} // namespace

bool webGPUDeviceExtensions(VkPhysicalDevice physical) {
    uint32_t count = 0;
    if (vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr) != VK_SUCCESS) {
        return false;
    }
    std::vector<VkExtensionProperties> extensions(count);
    if (vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, extensions.data()) != VK_SUCCESS) {
        return false;
    }
    auto hasExtension = [&](const char* name) {
        return std::ranges::any_of(
            extensions, [&](const auto& extension) { return std::strcmp(extension.extensionName, name) == 0; });
    };
    return hasExtension(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME) &&
           hasExtension(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
}

const char* webGPUSharingFailure(const WebGPUDevice& host, const wgpu::Device& device) {
    if (!device.HasFeature(wgpu::FeatureName::SharedTextureMemoryOpaqueFD) ||
        !device.HasFeature(wgpu::FeatureName::SharedFenceSyncFD)) {
        return "missing-shared-features";
    }
    constexpr auto incompatible = "incompatible-device";
    if (!vkGetDeviceProcAddr(host.device, "vkGetMemoryFdKHR") ||
        !vkGetDeviceProcAddr(host.device, "vkImportSemaphoreFdKHR")) {
        return incompatible;
    }
    VkPhysicalDeviceIDProperties vulkanIdentifiers{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceProperties2 properties{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
                                           .pNext = &vulkanIdentifiers};
    vkGetPhysicalDeviceProperties2(host.physical, &properties);
    dawn::native::vulkan::AdapterPropertiesVulkanUUIDs adapterIdentifiers;
    wgpu::AdapterInfo info;
    info.nextInChain = &adapterIdentifiers;
    return properties.properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU &&
                   device.GetAdapter().GetInfo(&info) == wgpu::Status::Success &&
                   info.backendType == wgpu::BackendType::Vulkan &&
                   !std::memcmp(vulkanIdentifiers.deviceUUID, adapterIdentifiers.deviceUUID.data(), VK_UUID_SIZE) &&
                   !std::memcmp(vulkanIdentifiers.driverUUID, adapterIdentifiers.driverUUID.data(), VK_UUID_SIZE)
               ? nullptr
               : incompatible;
}

struct WebGPUSharedImage {
    WebGPUDevice host;
    wgpu::Device producer;
    wgpu::SharedTextureMemory shared;
    wgpu::Texture destination;
    VkImage image{};
    VkDeviceMemory memory{};
    VkCommandPool commandPool{};
    VkCommandBuffer commandBuffer{};
    VkSemaphore readySemaphore{};
    VkFence acquireFence{};
    VkImageLayout oldLayout{};
    VkImageLayout newLayout{};
    VkFormat format{};
    sk_sp<SkRefCnt> releaseToken = sk_make_sp<SkRefCnt>();
    bool opaque{};
    bool acquireSubmitted{};
    bool failed{};
    int syncDescriptor = -1;

    ~WebGPUSharedImage() {
        if (syncDescriptor >= 0) {
            close(syncDescriptor);
        }
        vkDestroyFence(host.device, acquireFence, nullptr);
        vkDestroySemaphore(host.device, readySemaphore, nullptr);
        vkDestroyCommandPool(host.device, commandPool, nullptr);
        vkDestroyImage(host.device, image, nullptr);
        vkFreeMemory(host.device, memory, nullptr);
    }

    bool create(const wgpu::Texture& source) {
        auto [physical, device, queue, family, context] = host;
        format =
            source.GetFormat() == wgpu::TextureFormat::RGBA8Unorm ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_B8G8R8A8_UNORM;
        VkExternalMemoryImageCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, nullptr,
                                                 kOpaqueMemoryHandle};
        const VkImageCreateInfo imageInfo{
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .pNext = &external,
            .flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = format,
            .extent = {source.GetWidth(), source.GetHeight(), 1},
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .usage = kImageUsage,
        };
        VkPhysicalDeviceExternalImageFormatInfo handle{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,
                                                       nullptr, kOpaqueMemoryHandle};
        const VkPhysicalDeviceImageFormatInfo2 query = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
                                                        &handle,
                                                        format,
                                                        imageInfo.imageType,
                                                        imageInfo.tiling,
                                                        kImageUsage,
                                                        imageInfo.flags};
        VkExternalImageFormatProperties externalProperties{.sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
        VkImageFormatProperties2 properties{.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,
                                            .pNext = &externalProperties};
        constexpr auto requiredFeatures =
            VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT | VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT;
        auto createHandle = [device](auto createObject, const auto& info, auto& output) {
            const auto result = createObject(device, &info, nullptr, &output);
            if (result != VK_SUCCESS) {
                output = {};
            }
            return result == VK_SUCCESS;
        };
        if (vkGetPhysicalDeviceImageFormatProperties2(physical, &query, &properties) != VK_SUCCESS ||
            (externalProperties.externalMemoryProperties.externalMemoryFeatures & requiredFeatures) !=
                requiredFeatures ||
            imageInfo.extent.width > properties.imageFormatProperties.maxExtent.width ||
            imageInfo.extent.height > properties.imageFormatProperties.maxExtent.height ||
            !createHandle(vkCreateImage, imageInfo, image)) {
            return false;
        }
        VkMemoryRequirements requirements;
        vkGetImageMemoryRequirements(device, image, &requirements);
        VkPhysicalDeviceMemoryProperties types;
        vkGetPhysicalDeviceMemoryProperties(physical, &types);
        uint32_t memoryTypeIndex = 0;
        while (memoryTypeIndex < types.memoryTypeCount &&
               (!(requirements.memoryTypeBits & (1u << memoryTypeIndex)) ||
                !(types.memoryTypes[memoryTypeIndex].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))) {
            ++memoryTypeIndex;
        }
        VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, nullptr, image,
                                                VK_NULL_HANDLE};
        VkExportMemoryAllocateInfo exportInfo{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, &dedicated,
                                              kOpaqueMemoryHandle};
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &exportInfo, requirements.size,
                                      memoryTypeIndex};
        auto exportMemory = reinterpret_cast<PFN_vkGetMemoryFdKHR>(vkGetDeviceProcAddr(device, "vkGetMemoryFdKHR"));
        if (memoryTypeIndex == types.memoryTypeCount || !createHandle(vkAllocateMemory, allocate, memory) ||
            vkBindImageMemory(device, image, memory, 0) != VK_SUCCESS) {
            return false;
        }
        VkMemoryGetFdInfoKHR memoryInfo{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, nullptr, memory, kOpaqueMemoryHandle};
        int descriptor;
        if (exportMemory(device, &memoryInfo, &descriptor) != VK_SUCCESS) {
            return false;
        }
        wgpu::SharedTextureMemoryOpaqueFDDescriptor memoryImport({.vkImageCreateInfo = &imageInfo,
                                                                  .memoryFD = descriptor,
                                                                  .memoryTypeIndex = memoryTypeIndex,
                                                                  .allocationSize = requirements.size,
                                                                  .dedicatedAllocation = true});
        wgpu::SharedTextureMemoryDescriptor importInfo{.nextInChain = &memoryImport};
        shared = producer.ImportSharedTextureMemory(&importInfo);
        close(descriptor);
        wgpu::SharedTextureMemoryProperties actual;
        if (!shared || shared.GetProperties(&actual) != wgpu::Status::Success) {
            return false;
        }
        wgpu::TextureDescriptor texture{
            .usage = wgpu::TextureUsage::CopyDst, .size = actual.size, .format = actual.format};
        destination = shared.CreateTexture(&texture);
        VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr,
                                         VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, family};
        if (!destination || !createHandle(vkCreateCommandPool, poolInfo, commandPool)) {
            return false;
        }
        VkCommandBufferAllocateInfo buffer{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, commandPool,
                                           VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        VkSemaphoreCreateInfo semaphore{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VkFenceCreateInfo completion{.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        return vkAllocateCommandBuffers(device, &buffer, &commandBuffer) == VK_SUCCESS &&
               createHandle(vkCreateSemaphore, semaphore, readySemaphore) &&
               createHandle(vkCreateFence, completion, acquireFence);
    }
};

bool copyWebGPUImage(std::shared_ptr<WebGPUSharedImage>& slot, const WebGPUDevice& host, const wgpu::Device& device,
                     const wgpu::Texture& source, bool opaque) {
    if (!slot || slot->failed || slot->producer.Get() != device.Get() ||
        slot->destination.GetWidth() != source.GetWidth() || slot->destination.GetHeight() != source.GetHeight() ||
        slot->destination.GetFormat() != source.GetFormat()) {
        slot = std::make_shared<WebGPUSharedImage>();
        slot->host = host;
        slot->producer = device;
        if (!slot->create(source)) {
            slot.reset();
            return false;
        }
    }
    auto& image = *slot;
    image.acquireSubmitted = false;
    image.opaque = opaque;
    image.failed = true;
    if (image.syncDescriptor >= 0) {
        close(image.syncDescriptor);
        image.syncDescriptor = -1;
    }
    wgpu::SharedTextureMemoryVkImageLayoutBeginState discard;
    wgpu::SharedTextureMemoryBeginAccessDescriptor begin{.nextInChain = &discard, .initialized = false};
    if (image.shared.BeginAccess(image.destination, &begin) != wgpu::Status::Success) {
        return false;
    }
    auto encoder = device.CreateCommandEncoder();
    wgpu::TexelCopyTextureInfo copySource{.texture = source};
    wgpu::TexelCopyTextureInfo copyDestination{.texture = image.destination};
    wgpu::Extent3D size{source.GetWidth(), source.GetHeight(), 1};
    encoder.CopyTextureToTexture(&copySource, &copyDestination, &size);
    auto commands = encoder.Finish();
    device.GetQueue().Submit(1, &commands);
    wgpu::SharedTextureMemoryVkImageLayoutEndState layout;
    wgpu::SharedTextureMemoryEndAccessState end;
    end.nextInChain = &layout;
    if (image.shared.EndAccess(image.destination, &end) != wgpu::Status::Success || !end.initialized ||
        end.fenceCount == 0) {
        return false;
    }
    image.oldLayout = static_cast<VkImageLayout>(layout.oldLayout);
    image.newLayout = static_cast<VkImageLayout>(layout.newLayout);
    wgpu::SharedFenceSyncFDExportInfo syncFile;
    wgpu::SharedFenceExportInfo fenceInfo{.nextInChain = &syncFile};
    end.fences[0].ExportInfo(&fenceInfo);
    if (fenceInfo.type != wgpu::SharedFenceType::SyncFD) {
        return false;
    }
    if (syncFile.handle != -1) {
        image.syncDescriptor = fcntl(syncFile.handle, F_DUPFD_CLOEXEC, 0);
        if (image.syncDescriptor < 0) {
            return false;
        }
    }
    image.failed = false;
    return true;
}

bool webGPUReady(WebGPUSharedImage& image) {
    if (image.syncDescriptor == -1) {
        return true;
    }
    pollfd event{image.syncDescriptor, POLLIN, 0};
    int result = poll(&event, 1, 0);
    if (!result || (result < 0 && errno == EINTR)) {
        return false;
    }
    sync_file_info fileInfo{};
    image.failed = event.revents != POLLIN || ioctl(image.syncDescriptor, SYNC_IOC_FILE_INFO, &fileInfo) < 0 ||
                   fileInfo.status != 1;
    return true;
}

std::shared_ptr<void> acquireWebGPUImage(WebGPUSharedImage& image) {
    if (image.failed) {
        return {};
    }
    image.failed = true;
    auto [physical, device, queue, family, context] = image.host;
    const VkImportSemaphoreFdInfoKHR importInfo = {VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,
                                                   nullptr,
                                                   image.readySemaphore,
                                                   VK_SEMAPHORE_IMPORT_TEMPORARY_BIT,
                                                   kSyncFileHandle,
                                                   image.syncDescriptor};
    auto importFence =
        reinterpret_cast<PFN_vkImportSemaphoreFdKHR>(vkGetDeviceProcAddr(device, "vkImportSemaphoreFdKHR"));
    if (importFence(device, &importInfo) != VK_SUCCESS) {
        return {};
    }
    image.syncDescriptor = -1;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                   VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
    if (vkBeginCommandBuffer(image.commandBuffer, &begin) != VK_SUCCESS) {
        return {};
    }
    VkImageMemoryBarrier barrier{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                 .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT,
                                 .oldLayout = image.oldLayout,
                                 .newLayout = image.newLayout,
                                 .srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL,
                                 .dstQueueFamilyIndex = family,
                                 .image = image.image,
                                 .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(image.commandBuffer, kAcquireStage, kAcquireStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.oldLayout = barrier.newLayout;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(image.commandBuffer, kAcquireStage, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &barrier);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 1,      &image.readySemaphore, &kAcquireStage, 1,
                        &image.commandBuffer,          0,       nullptr};
    if (vkEndCommandBuffer(image.commandBuffer) != VK_SUCCESS ||
        vkResetFences(device, 1, &image.acquireFence) != VK_SUCCESS) {
        return {};
    }
    const auto submitted = vkQueueSubmit(queue, 1, &submit, image.acquireFence);
    // A lost device can leave submitted work in use.
    // https://docs.vulkan.org/spec/latest/chapters/devsandqueues.html#devsandqueues-lost-device
    image.acquireSubmitted = submitted == VK_SUCCESS || submitted == VK_ERROR_DEVICE_LOST;
    if (submitted != VK_SUCCESS) {
        return {};
    }
    GrVkImageInfo info;
    info.fImage = image.image;
    info.fImageLayout = barrier.newLayout;
    info.fFormat = image.format;
    info.fImageUsageFlags = kImageUsage;
    info.fLevelCount = 1;
    info.fCurrentQueueFamily = family;
    auto texture = GrBackendTextures::MakeVk(image.destination.GetWidth(), image.destination.GetHeight(), info);
    auto color = image.format == VK_FORMAT_B8G8R8A8_UNORM ? kBGRA_8888_SkColorType : kRGBA_8888_SkColorType;
    auto borrowed = SkImages::BorrowTextureFrom(
        context, texture, kTopLeft_GrSurfaceOrigin, image.opaque ? kRGB_888x_SkColorType : color,
        image.opaque ? kOpaque_SkAlphaType : kPremul_SkAlphaType, nullptr,
        [](void* token) { static_cast<SkRefCnt*>(token)->unref(); }, SkRef(image.releaseToken.get()));
    image.failed = !borrowed;
    return {borrowed.release(), [](SkImage* value) { SkSafeUnref(value); }};
}

bool webGPUReleased(WebGPUSharedImage& image) { return image.releaseToken->unique(); }

std::optional<bool> webGPUAcquired(WebGPUSharedImage& image) {
    if (!image.acquireSubmitted) {
        return true;
    }
    const auto status = vkGetFenceStatus(image.host.device, image.acquireFence);
    if (status == VK_SUCCESS || status == VK_NOT_READY) {
        image.acquireSubmitted = status == VK_NOT_READY;
        return !image.acquireSubmitted;
    }
    image.failed = true;
    return std::nullopt;
}
} // namespace react_native_linux
