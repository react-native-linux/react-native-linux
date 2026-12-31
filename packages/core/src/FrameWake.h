#pragma once

#include <atomic>

namespace react_native_linux {

/**
 * Wakes the frame loop from its idle wait (#711). Whatever hands the loop work it cannot see on a file descriptor
 * calls `signal` after publishing that work, and the loop polls `descriptor` beside the Wayland socket.
 *
 * There is one per process because there is one frame loop per process, and it outlives every reload.
 *
 * Threading contract: `signal` runs on any thread and only the first one since the last `drain` writes. `drain` runs
 * on the frame thread, before the loop looks for work: a `signal` it absorbs published its work before that look, and
 * a later one makes the descriptor readable again.
 */
class FrameWake final {
public:
    static FrameWake& shared();

    FrameWake();
    ~FrameWake();
    FrameWake(const FrameWake&) = delete;
    FrameWake(FrameWake&&) = delete;
    FrameWake& operator=(const FrameWake&) = delete;
    FrameWake& operator=(FrameWake&&) = delete;

    void signal() noexcept;
    void drain() noexcept;
    int descriptor() const noexcept;

private:
    int descriptor_;
    std::atomic<bool> isSignalled_{false};
};

} // namespace react_native_linux
