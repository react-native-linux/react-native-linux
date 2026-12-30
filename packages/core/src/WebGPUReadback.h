#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>

namespace wgpu {
class Texture;
struct SurfaceConfiguration;
} // namespace wgpu

namespace react_native_linux {
struct DecodedImageFrames;
using PublishCanvas = std::function<void(std::shared_ptr<const DecodedImageFrames>)>;
void attachWebGPUCanvas(int contextId, int width, int height, PublishCanvas publish);
void resizeWebGPUCanvas(int contextId, int width, int height);
void detachWebGPUCanvas(int contextId);

// SurfaceInfo stages on the presenting runtime. Attach runs at mount, completion inline or on Dawn's waiter.
class WebGPUReadback : public std::enable_shared_from_this<WebGPUReadback> {
public:
    void configure(const wgpu::SurfaceConfiguration& config);
    void stage(wgpu::Texture& texture, const wgpu::SurfaceConfiguration& config);

    void retire(std::function<void()> schedule = {}) {
        std::lock_guard lock(mutex_);
        ++generation_;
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
        retry();
    }

    void poll() {
        std::unique_lock lock(mutex_);
        auto check = poll_;
        lock.unlock();
        if (check)
            check();
    }

    void submit() {
        std::unique_lock lock(mutex_);
        if (!publish_ || busy_ || !owed_)
            return;
        busy_ = true;
        auto generation = generation_;
        auto copy = std::exchange(owed_, {});
        lock.unlock();
        copy(generation);
    }

private:
    friend class WebGPUReadbackTest;

    void offer(auto& texture, auto copy) {
        std::lock_guard lock(mutex_);
        owed_ = std::bind_front(std::move(copy), std::exchange(texture, {}));
    }

    void finish(uint64_t generation, std::shared_ptr<const DecodedImageFrames> frame) {
        std::unique_lock lock(mutex_);
        poll_ = {};
        if (generation == generation_ && publish_ && frame) {
            auto publish = publish_;
            lock.unlock();
            publish(std::move(frame));
            lock.lock();
        }
        busy_ = false;
        retry();
    }

    void retry() {
        if (publish_ && !busy_ && owed_)
            schedule_();
    }

    std::mutex mutex_;
    std::function<void()> poll_, schedule_;
    std::function<void(uint64_t)> owed_;
    PublishCanvas publish_;
    uint64_t generation_{};
    bool busy_{};
};
} // namespace react_native_linux
