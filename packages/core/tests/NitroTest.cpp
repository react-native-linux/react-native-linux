#include "FrameWakeTestSupport.h"
#include "LinuxUIScheduler.h"

#include <NitroModules/NitroLogger.hpp>
#include <NitroModules/ThreadUtils.hpp>
#include <gtest/gtest.h>
#include <memory>
#include <stdexcept>
#include <thread>

namespace react_native_linux {
namespace {

using margelo::nitro::Logger;
using margelo::nitro::LogLevel;
using margelo::nitro::ThreadUtils;

TEST(NitroTest, ThreadNamesRoundTripWithinTheLinuxLimit) {
    std::thread([] {
        ThreadUtils::setThreadName("nitro-worker");
        EXPECT_EQ(ThreadUtils::getThreadName(), "nitro-worker");
        ThreadUtils::setThreadName("nitro-worker-123456");
        EXPECT_EQ(ThreadUtils::getThreadName(), "nitro-worker-12");
    }).join();
}

TEST(NitroTest, LogsFormattedMessagesWithTheirLevelAndTag) {
    testing::internal::CaptureStderr();
    Logger::log(LogLevel::Debug, "probe", "value %d", 42);
    Logger::log(LogLevel::Info, "probe", "started");
    Logger::log(LogLevel::Warning, "probe", "late");
    Logger::log(LogLevel::Error, "probe", "failed");
    EXPECT_EQ(testing::internal::GetCapturedStderr(), "[nitro:Debug] probe: value 42\n"
                                                      "[nitro:Info] probe: started\n"
                                                      "[nitro:Warning] probe: late\n"
                                                      "[nitro:Error] probe: failed\n");
}

TEST(NitroTest, RejectsSynchronousDispatchEvenOnTheUIThread) {
    const auto scheduler = std::make_shared<LinuxUIScheduler>();
    bindNitroUIScheduler(scheduler);
    ASSERT_TRUE(ThreadUtils::isUIThread());
    const auto dispatcher = ThreadUtils::createUIThreadDispatcher();

    try {
        dispatcher->runSync([] { ADD_FAILURE() << "The synchronous job ran"; });
        FAIL() << "Expected synchronous UI dispatch to throw";
    } catch (const std::runtime_error& error) {
        EXPECT_STREQ(error.what(), "UIThreadDispatcher::runSync() is not implemented!");
    }
    EXPECT_FALSE(scheduler->hasPendingJobs());
}

TEST(NitroTest, DispatchRequiresALiveScheduler) {
    const auto dispatcher = ThreadUtils::createUIThreadDispatcher();
    auto scheduler = std::make_shared<LinuxUIScheduler>();
    bindNitroUIScheduler(scheduler);
    int runs = 0;
    takeFrameWake();
    std::thread([&] {
        EXPECT_FALSE(ThreadUtils::isUIThread());
        dispatcher->runAsync([&] { ++runs; });
    }).join();
    EXPECT_TRUE(takeFrameWake());
    EXPECT_EQ(runs, 0);
    scheduler->triggerUI();
    EXPECT_EQ(runs, 1);
    scheduler.reset();
    EXPECT_FALSE(ThreadUtils::isUIThread());
    const auto capture = std::make_shared<int>();
    dispatcher->runAsync([capture] { ++*capture; });
    EXPECT_EQ(*capture, 0);
    EXPECT_EQ(capture.use_count(), 1);
}

} // namespace
} // namespace react_native_linux
