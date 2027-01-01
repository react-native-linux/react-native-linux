#include "AnimationFrameQueue.h"

#include "FrameWake.h"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <mutex>
#include <utility>
#include <vector>

namespace react_native_linux {

uint64_t AnimationFrameQueue::request(Callback callback) {
    const std::lock_guard<std::mutex> guard(mutex_);
    const uint64_t requestHandle = nextHandle_;

    ++nextHandle_;
    pendingRequests_.push_back(Request{.handle = requestHandle, .callback = std::move(callback)});
    FrameWake::shared().signal();

    return requestHandle;
}

void AnimationFrameQueue::cancel(uint64_t requestHandle) {
    const std::lock_guard<std::mutex> guard(mutex_);

    std::erase_if(pendingRequests_,
                  [requestHandle](const Request& request) { return request.handle == requestHandle; });

    for (Request& request : dispatchingRequests_) {
        if (request.handle == requestHandle) {
            request.callback = nullptr;
        }
    }
}

bool AnimationFrameQueue::hasPendingRequests() const {
    const std::lock_guard<std::mutex> guard(mutex_);

    return !pendingRequests_.empty() || isDispatching_;
}

void AnimationFrameQueue::clear() {
    const std::lock_guard<std::mutex> guard(mutex_);

    pendingRequests_.clear();
    dispatchingRequests_.clear();
}

size_t AnimationFrameQueue::dispatchFrame(double frameTimestampMilliseconds) {
    if (framePending_ && framePending_()) {
        return 0;
    }
    std::unique_lock<std::mutex> lock(mutex_);

    dispatchingRequests_.swap(pendingRequests_);
    isDispatching_ = true;

    size_t dispatchedCount = 0;
    std::exception_ptr firstFailure;

    // The size is re-read every iteration under the lock, and a cancelled entry is emptied rather than erased, so
    // a callback that registers or cancels while this loop is unlocked can never move the entries behind it.
    for (size_t index = 0; index < dispatchingRequests_.size(); ++index) {
        const Callback callback = dispatchingRequests_[index].callback;

        lock.unlock();

        // A throwing callback does not cancel the rest of its frame, which is what browsers do: the exception is
        // reported and the remaining callbacks still run. The first one is kept and rethrown once the frame is
        // complete and the state is clean, so the host's error reporting still sees it and no later frame is left
        // believing a dispatch is still in flight. Catching here rather than unwinding through a scope guard is
        // also what keeps every line of this function reachable for the coverage gate.
        try {
            if (callback) {
                callback(frameTimestampMilliseconds);
                ++dispatchedCount;
            }
        } catch (...) {
            if (firstFailure == nullptr) {
                firstFailure = std::current_exception();
            }
        }

        lock.lock();
    }

    dispatchingRequests_.clear();
    isDispatching_ = false;
    lock.unlock();

    if (firstFailure != nullptr) {
        std::rethrow_exception(firstFailure);
    }

    return dispatchedCount;
}

} // namespace react_native_linux
