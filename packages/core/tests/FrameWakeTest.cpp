#include "FrameWake.h"

#include "AnimationFrameQueue.h"
#include "Clipboard.h"
#include "FrameWakeTestSupport.h"
#include "LinuxAnimationChoreographer.h"
#include "LinuxMountingManager.h"

#include <atomic>
#include <functional>
#include <gtest/gtest.h>
#include <poll.h>
#include <string>
#include <sys/eventfd.h>
#include <thread>
#include <vector>

#include <react/renderer/mounting/ShadowView.h>

namespace react_native_linux {
namespace {

constexpr int kSignallingThreadCount = 4;
constexpr int kSignalsPerThread = 2000;
constexpr int kWakeBudgetMilliseconds = 5000;

TEST(FrameWakeTest, ItSleepsUntilSignalledAndAgainOnceDrained) {
    FrameWake frameWake;

    EXPECT_FALSE(takeFrameWake(frameWake));
    EXPECT_FALSE(frameWake.drain());
    frameWake.signal();
    EXPECT_TRUE(frameWake.isSignalled());
    EXPECT_TRUE(takeFrameWake(frameWake));
    EXPECT_FALSE(frameWake.isSignalled());
    EXPECT_FALSE(takeFrameWake(frameWake));
}

TEST(FrameWakeTest, ABusyProducerWritesOncePerWake) {
    FrameWake frameWake;
    eventfd_t writes = 0;

    frameWake.signal();
    frameWake.signal();
    frameWake.signal();

    ASSERT_EQ(::eventfd_read(frameWake.descriptor(), &writes), 0);
    EXPECT_EQ(writes, 1U);
}

/**
 * The loop's own shape: sleep, drain, look for work. A signal lost between two of those steps would leave published
 * work behind a sleeping loop, which this sees as a poll that runs out of its budget.
 */
TEST(FrameWakeTest, NoSignalFromAnotherThreadIsLostWhileTheLoopDrains) {
    FrameWake frameWake;
    std::atomic<int> published{0};
    std::vector<std::thread> producers;

    producers.reserve(kSignallingThreadCount);

    for (int thread = 0; thread < kSignallingThreadCount; ++thread) {
        producers.emplace_back([&frameWake, &published] {
            for (int signal = 0; signal < kSignalsPerThread; ++signal) {
                published.fetch_add(1);
                frameWake.signal();
            }
        });
    }

    int seen = 0;

    while (seen < kSignallingThreadCount * kSignalsPerThread) {
        pollfd descriptor{.fd = frameWake.descriptor(), .events = POLLIN, .revents = 0};

        if (poll(&descriptor, 1, kWakeBudgetMilliseconds) != 1) {
            break;
        }

        frameWake.drain();
        seen = published.load();
    }

    for (std::thread& producer : producers) {
        producer.join();
    }

    EXPECT_EQ(seen, kSignallingThreadCount * kSignalsPerThread);
}

struct Producer {
    std::string name;
    std::function<void()> publish;
};

class FrameWakeProducerTest : public ::testing::TestWithParam<Producer> {};

TEST_P(FrameWakeProducerTest, WakesASleepingLoop) {
    takeFrameWake();
    std::thread(GetParam().publish).join();

    EXPECT_TRUE(takeFrameWake());
}

facebook::react::ShadowView viewWithTag(facebook::react::Tag tag) {
    facebook::react::ShadowView shadowView;

    shadowView.tag = tag;

    return shadowView;
}

INSTANTIATE_TEST_SUITE_P(
    Producers, FrameWakeProducerTest,
    ::testing::Values(
        Producer{"AnimationFrameRequest", [] { AnimationFrameQueue().request([](double) {}); }},
        Producer{"AnimationResume", [] { LinuxAnimationChoreographer().resume(); }},
        Producer{"DecodedImage",
                 [] { LinuxMountingManager().damageImageSource("https://example.test/image.png", nullptr); }},
        Producer{"ViewCommand", [] { LinuxMountingManager().dispatchCommand(viewWithTag(2), "focus", {}); }},
        Producer{"AnimatedProps",
                 [] {
                     LinuxMountingManager mountingManager;

                     mountingManager.startSurface(1, {.width = 100, .height = 100});
                     mountingManager.synchronouslyUpdateViewOnUIThread(1, folly::dynamic::object("opacity", 0.5));
                 }},
        Producer{"CopiedText",
                 [] {
                     setClipboardText("copied");
                     setClipboardText({});
                 }}),
    [](const ::testing::TestParamInfo<Producer>& producer) { return producer.param.name; });

} // namespace
} // namespace react_native_linux
