#include "AutomationProtocol.h"
#include "ReactHost.h"

#include <cxxreact/JSBigString.h>
#include <gtest/gtest.h>
#include <jsi/jsi.h>
#include <memory>
#include <utility>

#include <react/renderer/runtimescheduler/RuntimeScheduler.h>
#include <react/utils/OnScopeExit.h>

namespace react_native_linux {
namespace {

TEST(RuntimeSchedulerErrorTest, ReportsBundleErrorAndRunsCleanupOnceBeforeShutdown) {
    automationErrorLog().clear();
    int cleanupCount = 0;
    ReactHost host;
    auto& scheduler = *host.reactInstance().getRuntimeScheduler();
    constexpr char bundle[] = RNL_CORE_PACKAGE_DIR "/test-bundles/throws.js";

    host.reactInstance().loadScript(
        facebook::react::JSBigFileString::fromPath(bundle), bundle, [&](facebook::jsi::Runtime&) {
            auto scheduleCleanup = [&] { scheduler.scheduleWork([&](facebook::jsi::Runtime&) { ++cleanupCount; }); };
            auto cleanup =
                std::make_shared<facebook::react::OnScopeExit<decltype(scheduleCleanup)>>(std::move(scheduleCleanup));
            scheduler.scheduleTask(facebook::react::SchedulerPriority::LowPriority,
                                   [cleanup = std::move(cleanup)](facebook::jsi::Runtime&) {
                                       ADD_FAILURE() << "The failed bundle should discard this task";
                                   });
        });
    host.drainJavaScriptThread();

    EXPECT_EQ(cleanupCount, 1);
    EXPECT_TRUE(host.hasReportedFatalError());
    const auto errors = automationErrorLog().list();
    ASSERT_EQ(errors.size(), 1U);
    EXPECT_EQ(errors.front().source, "javascript");
    EXPECT_TRUE(errors.front().message.ends_with("react-native-linux: intentional bundle failure"));
}

} // namespace
} // namespace react_native_linux
