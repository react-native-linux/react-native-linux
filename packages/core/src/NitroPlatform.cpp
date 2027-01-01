#include "FrameWake.h"
#include "LinuxUIScheduler.h"

#include <NitroModules/NitroLogger.hpp>
#include <NitroModules/ThreadUtils.hpp>
#include <array>
#include <iostream>
#include <mutex>
#include <pthread.h>
#include <stdexcept>
#include <utility>

namespace {

constexpr size_t kThreadNameSize = 16;
std::mutex schedulerMutex;
std::weak_ptr<react_native_linux::LinuxUIScheduler> currentScheduler;

} // namespace

void react_native_linux::bindNitroUIScheduler(std::weak_ptr<LinuxUIScheduler> scheduler) {
    const std::lock_guard lock(schedulerMutex);
    currentScheduler = std::move(scheduler);
}

namespace margelo::nitro {

void Logger::nativeLog([[maybe_unused]] LogLevel level, [[maybe_unused]] const char* tag,
                       [[maybe_unused]] const std::string& message) {
#ifdef NITRO_DEBUG
    constexpr std::array levels{"Debug", "Info", "Warning", "Error"};
    std::cerr << std::string("[nitro:") + levels.at(static_cast<size_t>(level)) + "] " + tag + ": " + message + '\n';
#endif
}

std::string ThreadUtils::getThreadName() {
    char name[kThreadNameSize]{};
    pthread_getname_np(pthread_self(), name, sizeof(name));
    return name;
}

void ThreadUtils::setThreadName(const std::string& name) {
    pthread_setname_np(pthread_self(), name.substr(0, kThreadNameSize - 1).c_str());
}

bool ThreadUtils::isUIThread() {
    const std::lock_guard lock(schedulerMutex);
    const auto scheduler = currentScheduler.lock();
    return scheduler && scheduler->queryIsOnUIThread();
}

std::shared_ptr<Dispatcher> ThreadUtils::createUIThreadDispatcher() {
    class UIThreadDispatcher final : public Dispatcher {
        void runSync(std::function<void()>&&) override {
            throw std::runtime_error("UIThreadDispatcher::runSync() is not implemented!");
        }

        void runAsync(std::function<void()>&& job) override {
            const std::lock_guard lock(schedulerMutex);
            if (const auto scheduler = currentScheduler.lock()) {
                scheduler->worklets::UIScheduler::scheduleOnUI(std::move(job));
                react_native_linux::FrameWake::shared().signal();
            }
        }
    };

    return std::make_shared<UIThreadDispatcher>();
}

} // namespace margelo::nitro
