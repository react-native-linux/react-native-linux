#include "LinuxUIScheduler.h"

#include "FrameWake.h"

#include <utility>

namespace react_native_linux {

void LinuxUIScheduler::scheduleOnUI(std::function<void()> job) {
    if (isOnUIThread()) {
        job();

        return;
    }

    worklets::UIScheduler::scheduleOnUI(std::move(job));
    FrameWake::shared().signal();
}

void LinuxUIScheduler::discardPendingJobs() {
    while (!uiJobs_.empty()) {
        (void)uiJobs_.pop();
    }
}

bool LinuxUIScheduler::hasPendingJobs() const { return !uiJobs_.empty(); }

bool LinuxUIScheduler::queryIsOnUIThread() const { return std::this_thread::get_id() == frameThread_; }

} // namespace react_native_linux
