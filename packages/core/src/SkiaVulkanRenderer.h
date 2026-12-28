#pragma once

#include "GpuResourceInvalidation.h"
#include "RendererLadder.h"
#include "RetainedScene.h"
#include "SurfaceCommitGate.h"
#include "VulkanResultPolicy.h"
#include "WaylandWindow.h"
#include "WindowRenderer.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkSurface.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/vk/VulkanExtensions.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <vector>
#include <vulkan/vulkan_core.h>

class SkCanvas;

namespace react_native_linux {

/** Persistent renderer handles and Skia resources after purging the unlocked cache. */
struct RetainedGpuResources {
    int resourceCount{0};
    size_t resourceBytes{0};
    size_t swapchainImages{0};
    size_t semaphoreCount{0};
};

/**
 * The Ganesh Vulkan half of the window: one `VkInstance`, one `VkDevice`, one FIFO swapchain on a
 * `VK_KHR_wayland_surface`, and one `GrDirectContext` built on that device.
 *
 * Each swapchain image is wrapped directly as an `SkSurface` through `GrBackendRenderTargets::MakeVk`, so Skia
 * renders straight into the presented image and there is no offscreen surface and no blit. Skia owns every image
 * barrier: `GrDirectContext::flush` is given a `MutableTextureState` requesting `VK_IMAGE_LAYOUT_PRESENT_SRC_KHR`,
 * which is the whole of the layout handling this class performs. The structure follows Skia's own
 * `tools/window/VulkanWindowContext.cpp`, including the extra backbuffer that lets a command buffer retire before
 * its semaphore is reused.
 *
 * Presentation is `vkQueuePresentKHR`, which is what attaches a buffer to the `wl_surface` and commits it. The
 * frame callback for the next frame must therefore be requested before `drawFrame` returns to the run loop, which
 * is why `drawFrame` takes the window rather than a bare surface handle.
 *
 * Partial redraw is where the swapchain stops being an implementation detail. `vkAcquireNextImageKHR` hands back
 * whichever image is free, so the pixels already in it are not last frame's — they are from the last frame that
 * used *that* image, several frames ago. This class therefore keeps one damage list per swapchain image, adds
 * every frame's damage to all of them, and hands the acquired image its own accumulated list, which is the
 * buffer-age approach without the extension: the region a given image has to repaint is everything that changed
 * since that image was last drawn. A new swapchain seeds every list with the full surface, so the first frame
 * after startup or a resize is a full repaint by construction. `VK_KHR_incremental_present` and
 * `wl_surface.damage_buffer` would additionally tell the compositor what changed; neither is bound here.
 *
 * An image that owes nothing is not drawn at all, and such a frame bypasses Skia rather than flushing it with no
 * work. `GrDirectContext::flush` documents that it returns `GrSemaphoresSubmitted::kNo` when it submits no
 * semaphores, and that the client must then not have the GPU wait on the semaphores it passed in — which is
 * exactly what `vkQueuePresentKHR` does with the render semaphore. An idle frame is therefore one empty
 * `vkQueueSubmit` that waits on the acquire semaphore and signals the render semaphore, which is the whole of a
 * frame that draws nothing; the image keeps the `VK_IMAGE_LAYOUT_PRESENT_SRC_KHR` the last flush left it in.
 *
 * `captureNextFrame` is the window golden's producer. The frame it arms copies the swapchain image back into a
 * host-visible buffer and writes it as a PNG, between Skia's submit and `vkQueuePresentKHR`. That gap is the only
 * point at which the application still owns the image and knows its layout, which is why the capture is a mode of
 * `drawFrame` rather than a second read of an already-presented image. The captured picture is complete because
 * of the per-image damage rule above: an acquired image either owes a repaint, which it has just been given, or
 * owes nothing, which means it already holds the current scene.
 *
 * No frame attaches a buffer on its own authority either. Every frame opens by asking `surfaceCommitActionFor`
 * whether it may, from the configure the window has acknowledged, whether the swapchain's extent still agrees
 * with it, how many acquires have starved in a row, and whether the compositor discarded the last content update.
 * That is the whole of what keeps this window from being mapped and never shown, in one table rather than in four
 * guards; the recoveries it prescribes — rebuild at the configured extent, rebuild with one more image, repaint
 * and present again — are carried out here. See *Surface commit ordering* in docs/cpp-toolchain.md.
 *
 * No `VkResult` on the acquire/present path is handled ad hoc. Both call sites ask `vulkanRecoveryFor` what the
 * result means and `applyRecovery` carries it out, which is what keeps the answer for a result the renderer has
 * never seen in production — a lost surface on an output hotplug, a lost device on resume — a reviewed table
 * entry rather than a missing `if`. See *VkResult policy* in docs/cpp-toolchain.md.
 *
 * The invalidation contract for a lost device is `GpuResourceInvalidation.h` and this class is its only executor.
 * `recreateDevice` walks `kGpuCachedResources` in order and drops every entry the table marks device-owned before
 * the `VkDevice` behind them is destroyed, so no handle created on the lost device can reach the fresh one; the
 * entries the table marks as held in host memory are re-uploaded on first use and are deliberately untouched.
 * `dropDeviceOwnedResource` switches over the enumeration without a default, which makes a cache added to this
 * process later a compile error here rather than a garbled frame after a resume.
 *
 * Threading contract: every member runs on the thread that owns the process run loop, the same thread the Wayland
 * connection is dispatched on. Nothing here is safe to call concurrently.
 */
class SkiaVulkanRenderer final : public WindowRenderer {
public:
    SkiaVulkanRenderer(wl_display* waylandDisplay, wl_surface* waylandSurface, WindowSize initialSize,
                       RendererRung rung);
    SkiaVulkanRenderer(const SkiaVulkanRenderer&) = delete;
    SkiaVulkanRenderer(SkiaVulkanRenderer&&) = delete;
    SkiaVulkanRenderer& operator=(const SkiaVulkanRenderer&) = delete;
    SkiaVulkanRenderer& operator=(SkiaVulkanRenderer&&) = delete;
    ~SkiaVulkanRenderer() noexcept override;

    void resize(WindowSize size) override;
    void injectSwapchainLossOnNextFrame() noexcept;
    void injectDeviceLossOnNextFrame() noexcept;

    /**
     * The device this renderer came up on, as `RendererLadder.h`'s driver identity: the record persisted for the
     * next launch carries it, and a change to it is what puts that launch back on the top rung.
     */
    const std::string& driverIdentity() const noexcept;

    /** Forces one `SurfaceCommitState` field on the next frame only, so `--window-debug` reaches each action. */
    void injectSurfaceCommitFaultOnNextFrame(SurfaceCommitFault fault) noexcept;

    /** What `surfaceCommitActionFor` returned on the most recent `drawFrame`, for the `--window-debug` trace. */
    SurfaceCommitAction lastSurfaceCommitAction() const noexcept;

    /**
     * The teardown probe of #76: waits for submitted GPU work, purges every resource Skia's cache holds unlocked,
     * then reports what is left. A texture an unloaded instance still references survives the purge, which is the
     * still-reachable leak ASan cannot see. Without the wait, a frame still in flight holds its resources and the
     * count depends on timing. The wait and the cache refill cost a frame, so this runs only where an instance has
     * just been unloaded.
     */
    RetainedGpuResources purgeAndMeasureRetainedResources();
    void captureNextFrame(std::string outputPath) override;
    [[nodiscard]] bool hasPendingCapture() const noexcept override;
    bool drawFrame(WaylandWindow& window, const SceneDamage& frameDamage,
                   const std::function<void(SkCanvas&, WindowSize, const SceneDamage&)>& paint) override;

private:
    struct Backbuffer {
        VkSemaphore renderSemaphore{VK_NULL_HANDLE};
        VkSemaphore idleAcquireSemaphore{VK_NULL_HANDLE};
        uint32_t imageIndex{0};
    };

    bool applySurfaceCommitAction(SurfaceCommitAction action, const WaylandWindow& window);
    facebook::react::Rect fullSurfaceRect() const noexcept;
    void applyRecovery(VulkanRecovery recovery, VkResult result, const char* operation);
    void recreateSurface();
    void recreateDevice();
    void dropDeviceOwnedResource(GpuCachedResource resource);
    std::optional<VkResult> takeInjectedAcquireResult() noexcept;
    void createInstance();
    void createWaylandSurface();
    void selectPhysicalDevice();
    void createDevice();
    void createDirectContext();
    void createSwapchain();
    VkSemaphore createSemaphore();
    void destroySemaphore(VkSemaphore semaphore) noexcept;
    void createBackbuffers(VkFormat imageFormat, VkImageUsageFlags imageUsage);
    void destroyBackbuffers() noexcept;
    void submitIdleFrame(VkSemaphore acquireSemaphore, Backbuffer& backbuffer);
    uint32_t findHostVisibleMemoryType(uint32_t acceptedMemoryTypes) const;
    void copyImageToPng(uint32_t imageIndex, const std::string& outputPath);

    RendererRung rung_{kTopRendererRung};
    std::string driverIdentity_;
    wl_display* waylandDisplay_{nullptr};
    wl_surface* waylandSurface_{nullptr};
    VkInstance instance_{VK_NULL_HANDLE};
    VkSurfaceKHR vulkanSurface_{VK_NULL_HANDLE};
    VkPhysicalDevice physicalDevice_{VK_NULL_HANDLE};
    VkDevice device_{VK_NULL_HANDLE};
    VkQueue queue_{VK_NULL_HANDLE};
    uint32_t queueFamilyIndex_{0};
    VkPhysicalDeviceFeatures deviceFeatures_{};
    skgpu::VulkanExtensions extensions_;
    sk_sp<GrDirectContext> directContext_;
    VkSwapchainKHR swapchain_{VK_NULL_HANDLE};
    VkFormat swapchainFormat_{VK_FORMAT_UNDEFINED};
    VkImageUsageFlags swapchainImageUsage_{0};
    WindowSize requestedSize_;
    WindowSize swapchainSize_;
    /**
     * The largest image the surface allows, read when the swapchain was created. A buffer scaled past it (#51) is
     * clamped there, and the clamped extent is the one a configure is matched against, so an unattainable size
     * presents the largest buffer the viewport can scale up rather than recreating the same swapchain forever.
     */
    WindowSize maximumImageExtent_{std::numeric_limits<uint32_t>::max(), std::numeric_limits<uint32_t>::max()};
    std::string pendingCapturePath_;
    std::vector<VkImage> images_;
    std::vector<sk_sp<SkSurface>> imageSurfaces_;
    std::vector<SceneDamage> imageDamage_;
    std::vector<Backbuffer> backbuffers_;
    size_t ownedSemaphores_{0};
    size_t currentBackbufferIndex_{0};
    uint32_t extraSwapchainImages_{0};
    uint32_t consecutiveAcquireStarvations_{0};
    SurfaceCommitFault pendingSurfaceCommitFault_{SurfaceCommitFault::None};
    SurfaceCommitAction lastSurfaceCommitAction_{SurfaceCommitAction::AttachBuffer};
    std::deque<VkResult> debugInjectedAcquireResults_;
};

/**
 * The driver identity of the machine, read before any renderer is brought up: a throwaway `VkInstance`, the
 * physical devices it enumerates, and each one's name and driver version. It creates no `VkDevice` and touches no
 * surface, which is what makes it cheap enough to run before the ladder decides where to start — and the ladder
 * needs it there, because the record it reads is only meaningful while the driver behind it has not changed.
 *
 * Empty when there is no Vulkan at all, which is itself a stable identity: a machine with no loader and a machine
 * whose loader was removed both answer the same thing and both keep their persisted decision.
 */
std::string probeVulkanDriverIdentity() noexcept;

} // namespace react_native_linux
