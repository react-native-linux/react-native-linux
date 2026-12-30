#pragma once

#include <functional>
#include <memory>
#include <thread>
#include <worklets/Tools/UIScheduler.h>

namespace react_native_linux {

/**
 * react-native-worklets' UI thread on Linux is the frame thread (ADR-0003, #135): the thread that constructs this
 * scheduler, which in a window is the run loop's thread that paints and presents.
 *
 * Threading contract: `scheduleOnUI` may be called from any thread. On the frame thread it runs the job inline, as
 * `IOSUIScheduler` does on the main thread; from any other thread it queues the job, and the frame thread runs
 * every queued job once when it calls upstream's `triggerUI` during the frame. Only the frame thread may call
 * `discardPendingJobs` during teardown after the JS thread quits. It destroys queued jobs without running them.
 * `hasPendingJobs` may be read from any thread.
 */
class LinuxUIScheduler final : public worklets::UIScheduler {
public:
    void scheduleOnUI(std::function<void()> job) override;
    void discardPendingJobs();

    /** Whether a job is queued for the next `triggerUI`, for the frame clock's pending-work signal. */
    bool hasPendingJobs() const;

    bool queryIsOnUIThread() const override;

private:
    const std::thread::id frameThread_{std::this_thread::get_id()};
};

/** Core always builds Worklets. The frame thread unbinds its scheduler only after concurrent Nitro posts finish. */
void bindNitroUIScheduler(std::weak_ptr<LinuxUIScheduler> scheduler);

} // namespace react_native_linux
