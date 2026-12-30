#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

#include <react/renderer/mounting/MountingCoordinator.h>
#include <react/renderer/scheduler/SchedulerDelegateImpl.h>

namespace react_native_linux {

/**
 * Pulls and applies each mounting transaction under one mutex, so transactions reach the scene in the order the
 * coordinator diffed them (#843). Upstream leaves that ordering to the platform.
 *
 * Threading contract: rendering runs on whichever thread committed, the JavaScript or the frame thread. The
 * after-mount callback runs on that thread too, after the mutex is released, because a mount hook may commit.
 * The mutex is recursive because an event sent while a transaction is applied can commit on the same thread.
 */
class SerializedSchedulerDelegate final : public facebook::react::SchedulerDelegateImpl {
public:
    SerializedSchedulerDelegate(const std::shared_ptr<facebook::react::IMountingManager>& mountingManager,
                                std::function<void(facebook::react::SurfaceId)> onAfterMount)
        : SchedulerDelegateImpl(mountingManager), mountingManager_(mountingManager),
          onAfterMount_(std::move(onAfterMount)) {}

private:
    void schedulerShouldRenderTransactions(
        const std::shared_ptr<const facebook::react::MountingCoordinator>& mountingCoordinator) override {
        const facebook::react::SurfaceId surfaceId = mountingCoordinator->getSurfaceId();

        {
            const std::lock_guard<std::recursive_mutex> guard(mountMutex_);
            std::optional<facebook::react::MountingTransaction> transaction = mountingCoordinator->pullTransaction();

            if (!transaction.has_value() || transaction->getMutations().empty()) {
                return;
            }

            mountingManager_->executeMount(surfaceId, std::move(*transaction));
        }

        onAfterMount_(surfaceId);
    }

    std::recursive_mutex mountMutex_;
    const std::shared_ptr<facebook::react::IMountingManager> mountingManager_;
    const std::function<void(facebook::react::SurfaceId)> onAfterMount_;
};

} // namespace react_native_linux
