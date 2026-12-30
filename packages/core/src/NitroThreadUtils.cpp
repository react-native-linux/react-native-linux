#include "LinuxUIScheduler.h"
#include "ThreadUtils.hpp"

#include <mutex>
#include <pthread.h>
#include <stdexcept>
#include <utility>

namespace {

constexpr size_t kThreadNameSize = 16;
std::mutex schedulerMutex;
std::weak_ptr<react_native_linux::LinuxUIScheduler> currentScheduler;

auto uiScheduler() {
    const std::lock_guard lock(schedulerMutex);
    return currentScheduler.lock();
}

} // namespace

void react_native_linux::bindNitroUIScheduler(std::weak_ptr<LinuxUIScheduler> scheduler) {
    const std::lock_guard lock(schedulerMutex);
    currentScheduler = std::move(scheduler);
}

namespace margelo::nitro {

std::string ThreadUtils::getThreadName() {
    char name[kThreadNameSize]{};
    pthread_getname_np(pthread_self(), name, sizeof(name));
    return name;
}

void ThreadUtils::setThreadName(const std::string& name) {
    pthread_setname_np(pthread_self(), name.substr(0, kThreadNameSize - 1).c_str());
}

bool ThreadUtils::isUIThread() {
    const auto scheduler = uiScheduler();
    return scheduler && scheduler->queryIsOnUIThread();
}

std::shared_ptr<Dispatcher> ThreadUtils::createUIThreadDispatcher() {
    class UIThreadDispatcher final : public Dispatcher {
        void runSync(std::function<void()>&&) override {
            throw std::runtime_error("UIThreadDispatcher::runSync() is not implemented!");
        }

        void runAsync(std::function<void()>&& job) override {
            if (const auto scheduler = uiScheduler()) {
                scheduler->worklets::UIScheduler::scheduleOnUI(std::move(job));
            }
        }
    };

    return std::make_shared<UIThreadDispatcher>();
}

} // namespace margelo::nitro
