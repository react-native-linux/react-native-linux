#pragma once

#include "FrameWake.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

namespace facebook::jsi {
class Runtime;
}

namespace wgpu {
class Device;
class Texture;
struct SurfaceConfiguration;
} // namespace wgpu

namespace react_native_linux {
struct DecodedImageFrames;
struct WebGPUDevice;
struct WebGPUSharedImage;
void setWebGPUDevice(WebGPUDevice device);
void clearWebGPUDevice();
/** Returns whether a canvas waits for the GPU, which wakes nobody: the frame loop has to come back and look. */
bool pollWebGPUFrames();
std::function<bool()> webGPUFramePending(facebook::jsi::Runtime& runtime);
using PublishCanvas = std::function<void(std::shared_ptr<const DecodedImageFrames>)>;
void attachWebGPUCanvas(int contextId, int width, int height, PublishCanvas publish);
void resizeWebGPUCanvas(int contextId, int width, int height);
void detachWebGPUCanvas(int contextId);

// SurfaceInfo stages on the presenting runtime. Attach runs at mount, completion inline or on Dawn's waiter.
// The frame thread polls and drops borrowed images. Device or publication lock precedes the canvas lock.
// The frame thread keeps each image alive through retirement until its last scene snapshot releases the token.
// Scenes only read copies. The thread that drops a frame's last pending, submitting or latest copy destroys its source
// texture, and Dawn frees the memory once the GPU has finished submitted work.
// Only the publication lock crosses into the scene so device teardown cannot clear a newer readback.
class WebGPUReadback : public std::enable_shared_from_this<WebGPUReadback> {
public:
    void configure(const wgpu::SurfaceConfiguration& config);
    void stage(wgpu::Texture& texture, const wgpu::SurfaceConfiguration& config);

    void retire(std::function<void()> schedule = {}) {
        std::lock_guard lock(mutex_);
        ++generation_;
        shared_.discard();
        route_ = Probe;
        announced_ = Probe;
        rejectedBy_ = 0;
        owed_ = {};
        schedule_ = std::move(schedule);
    }

    bool attached() {
        std::lock_guard lock(mutex_);
        return static_cast<bool>(publish_);
    }

    void attach(PublishCanvas publish) {
        std::lock_guard lock(mutex_);
        publish_ = std::move(publish);
        if (!publish_) {
            shared_.discard();
        }
        retry();
    }

    void pace(facebook::jsi::Runtime& runtime);

    bool full() {
        std::unique_lock lock(mutex_, std::try_to_lock);
        return !lock || (publish_ && shared_.pending.size() + bool(submitting_) + bool(owed_) >= 2);
    }

    void poll() {
        std::unique_lock lock(mutex_, std::try_to_lock);
        if (!lock)
            return;
        auto check = poll_;
        lock.unlock();
        if (check)
            check();
    }

    void submit() {
        std::unique_lock lock(mutex_);
        retryPosted_ = false;
        if (!canSubmit()) {
            return;
        }
        busy_ = true;
        auto generation = generation_;
        auto copy = std::exchange(owed_, {});
        shared_.latest = {};
        submitting_ = copy;
        lock.unlock();
        copy(generation);
    }

private:
    friend class WebGPUReadbackTest;
    friend class WebGPUAsyncTestDevice;
    friend void setWebGPUDevice(WebGPUDevice);
    friend bool pollWebGPUFrames();
    friend void clearWebGPUDevice();
    static inline std::mutex deviceMutex_;
    static inline std::set<std::shared_ptr<WebGPUReadback>> activeCanvases_;
    static bool publishReady(std::unique_lock<std::mutex>& deviceLock, std::shared_ptr<void> (*poll)(WebGPUReadback&));
    bool share(const wgpu::Device& device, const wgpu::Texture& texture, bool opaque, uint64_t generation);

    enum Route { Probe, Sharing, Readback };

    bool fallback(const char* reason, Route next = Readback) {
        if (std::exchange(announced_, Readback) != Readback) {
            std::fprintf(stderr, "[WebGPU] route=readback reason=%s\n", reason);
        }
        if (!busy_ && !owed_) {
            owed_ = std::move(shared_.latest);
        }
        shared_.discard();
        route_ = next;
        return false;
    }

    struct Slot {
        enum { Free, Pending, Discarded, Borrowed } state = Free;

        std::shared_ptr<WebGPUSharedImage> resource;
        std::shared_ptr<void> image;
        std::weak_ptr<void> token;
    };

    struct {
        std::array<Slot, 3> slots;
        std::vector<Slot*> pending;
        std::function<void(uint64_t)> latest;

        Slot* freeSlot() {
            auto slot = std::ranges::find(slots, Slot::Free, &Slot::state);
            return slot == slots.end() ? nullptr : &*slot;
        }

        void discard() {
            latest = {};
            for (auto* slot : pending) {
                slot->state = Slot::Discarded;
            }
            pending.clear();
        }
    } shared_;

    void push(Slot& slot) {
        slot.state = Slot::Pending;
        shared_.pending.push_back(&slot);
        shared_.latest = std::exchange(submitting_, {});
        FrameWake::shared().signal();
    }

    std::shared_ptr<void> pollShared(auto producerReady, auto acquire, auto released, auto acquireComplete) {
        for (auto& slot : shared_.slots) {
            if (slot.state == Slot::Discarded && producerReady(slot)) {
                slot.state = Slot::Free;
            }
            if (slot.state == Slot::Borrowed) {
                if (slot.token.expired()) {
                    slot.image.reset();
                }
                const auto completion = acquireComplete(slot);
                if (!completion.has_value() && route_ != Readback) {
                    fallback("fence");
                }
                if (!slot.image && completion.value_or(false) && released(slot)) {
                    slot.state = Slot::Free;
                }
            }
        }
        auto& pending = shared_.pending;
        Slot* newest = nullptr;
        while (!pending.empty() && producerReady(*pending.front())) {
            if (newest) {
                newest->state = Slot::Free;
            }
            newest = pending.front();
            pending.erase(pending.begin());
        }
        if (!newest) {
            retry();
            return {};
        }
        newest->state = Slot::Borrowed;
        newest->image = acquire(*newest);
        if (!newest->image) {
            fallback("acquire");
            retry();
            return {};
        }
        std::shared_ptr<void> token(newest->image.get(), [](void*) {});
        newest->token = token;
        return token;
    }

    void offer(auto& texture, auto copy) {
        std::lock_guard lock(mutex_);
        owed_ = std::bind_front(std::move(copy), std::exchange(texture, {}));
    }

    void finish(uint64_t generation, std::shared_ptr<const DecodedImageFrames> frame, bool shared = false) {
        std::lock_guard publication(publication_);
        std::unique_lock lock(mutex_);
        poll_ = {};
        submitting_ = {};
        if (generation == generation_ && publish_ && frame) {
            sharedFrame_ = shared;
            auto publish = publish_;
            lock.unlock();
            publish(std::move(frame));
            lock.lock();
        }
        busy_ = false;
        retry();
    }

    bool isWaitingForGpu() {
        return busy_ || owed_ || std::ranges::any_of(shared_.slots, [](const auto& slot) {
                   return slot.state == Slot::Pending || slot.state == Slot::Discarded;
               });
    }

    bool canSubmit() { return publish_ && !busy_ && owed_ && (route_ == Readback || shared_.freeSlot()); }

    void retry() {
        if (canSubmit() && !std::exchange(retryPosted_, true)) {
            schedule_();
        }
    }

    std::mutex mutex_;
    std::mutex publication_;

    Route route_ = Probe, announced_ = Probe;

    bool sharedFrame_{};
    bool retryPosted_{};
    std::function<void()> poll_, schedule_;
    std::function<void(uint64_t)> owed_, submitting_;
    PublishCanvas publish_;
    uint64_t generation_{}, rejectedBy_{};
    bool busy_{};
};
} // namespace react_native_linux
