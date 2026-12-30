#include "WebGPUReadback.h"

#include "RetainedScene.h"

#include <gtest/gtest.h>
#include <latch>
#include <mutex>
#include <thread>
#include <vector>

namespace react_native_linux {

class WebGPUReadbackTest : public ::testing::Test {
protected:
    void SetUp() override { configure(); }

    void configure() {
        canvas_.retire([this] { ++scheduled_; });
    }

    void mount() {
        canvas_.attach([this](std::shared_ptr<const DecodedImageFrames> frame) {
            displayed_.push_back(*std::static_pointer_cast<int>(frame->frames.front()));
            if (duringPublish_)
                duringPublish_();
        });
    }

    void present(int width, bool inlineMap = false) {
        canvas_.poll();
        auto texture = std::make_shared<int>(width);
        canvas_.offer(texture, [this, inlineMap](const std::shared_ptr<int>& snapshot, uint64_t generation) {
            const int width = *snapshot;
            submitted_.push_back(width);
            ASSERT_FALSE(complete_);
            complete_ = [this, width, generation](bool success) {
                auto frame = std::make_shared<DecodedImageFrames>();
                frame->frames.emplace_back(std::make_shared<int>(width));
                canvas_.finish(generation, success ? frame : nullptr);
            };
            if (inlineMap)
                complete();
        });
        EXPECT_FALSE(texture);
        canvas_.submit();
    }

    void complete(bool success = true) {
        ASSERT_TRUE(complete_);
        std::exchange(complete_, {})(success);
    }

    void retry() {
        ASSERT_GT(scheduled_, 0);
        --scheduled_;
        canvas_.submit();
    }

    void setPoll(std::function<void()> poll) { canvas_.poll_ = std::move(poll); }

    WebGPUReadback canvas_;
    std::function<void()> duringPublish_;
    std::function<void(bool)> complete_;
    std::vector<int> submitted_;
    std::vector<int> displayed_;
    int scheduled_{};
};

TEST_F(WebGPUReadbackTest, PresentsOnceBeforeMountAndCompletesInline) {
    present(257, true);
    EXPECT_TRUE(submitted_.empty());
    EXPECT_FALSE(canvas_.attached());
    mount();
    EXPECT_TRUE(canvas_.attached());
    retry();
    EXPECT_EQ(displayed_, std::vector<int>{257});
    canvas_.submit();
    EXPECT_EQ(submitted_, displayed_);
}

TEST_F(WebGPUReadbackTest, PollBypassesBlockedWaiter) {
    mount();
    present(15);
    std::once_flag mapCallback;
    const auto ready = [&] { std::call_once(mapCallback, [this] { complete(); }); };
    setPoll(ready);
    std::latch blocked{1}, unblock{1};
    std::jthread waiter([&] {
        blocked.count_down();
        unblock.wait();
        ready();
    });
    blocked.wait();
    present(33, true);
    const auto beforeRelease = displayed_;
    unblock.count_down();
    waiter.join();
    EXPECT_EQ(beforeRelease, (std::vector<int>{15, 33}));
    canvas_.poll();
    EXPECT_EQ(displayed_, (std::vector<int>{15, 33}));
    EXPECT_EQ(scheduled_, 0);
}

TEST_F(WebGPUReadbackTest, ResizingEveryFrameKeepsPublishingAndRetainsLastSnapshot) {
    mount();
    present(100);
    for (int width = 101; width <= 120; ++width) {
        present(width);
        if (width % 4 == 0) {
            complete();
            EXPECT_EQ(displayed_.back(), width - 4);
            retry();
        }
    }
    complete();
    EXPECT_EQ(displayed_, (std::vector<int>{100, 104, 108, 112, 116, 120}));
    EXPECT_EQ(submitted_, displayed_);
}

TEST_F(WebGPUReadbackTest, ReconfigureRetiresOwedButKeepsBusyUntilOldMapCompletes) {
    mount();
    present(10);
    present(20);
    configure();
    present(30, true);
    EXPECT_EQ(submitted_, std::vector<int>{10});
    complete();
    EXPECT_TRUE(displayed_.empty());
    retry();
    EXPECT_EQ(displayed_, std::vector<int>{30});
}

TEST_F(WebGPUReadbackTest, FailedMapRetriesLatestAndDelayedRetryDoesNotOverwriteNewerPresent) {
    mount();
    present(10);
    present(20);
    complete(false);
    present(30, true);
    retry();
    EXPECT_EQ(displayed_, std::vector<int>{30});
    EXPECT_EQ(submitted_, (std::vector<int>{10, 30}));
}

TEST_F(WebGPUReadbackTest, BusyThroughPublicationEvenWhenReconfiguredConcurrently) {
    mount();
    std::latch publishing{1}, resume{1};
    duringPublish_ = [&] {
        publishing.count_down();
        resume.wait();
    };
    present(11);
    std::jthread waiter([this] { complete(); });
    publishing.wait();
    configure();
    present(23, true);
    resume.count_down();
    waiter.join();
    duringPublish_ = {};
    retry();
    EXPECT_EQ(displayed_, (std::vector<int>{11, 23}));
}

TEST_F(WebGPUReadbackTest, RemountSubmitsTheLatestOwedFrameAndKeepsRendering) {
    mount();
    present(7);
    present(8, true);
    canvas_.attach({});
    complete();
    EXPECT_FALSE(canvas_.attached());
    EXPECT_TRUE(displayed_.empty());
    EXPECT_EQ(scheduled_, 0);
    mount();
    retry();
    present(9, true);
    EXPECT_EQ(displayed_, (std::vector<int>{8, 9}));
}

TEST_F(WebGPUReadbackTest, RemountWhileBusyWaitsForTheOutstandingMap) {
    mount();
    present(7);
    canvas_.attach({});
    present(8, true);
    mount();
    EXPECT_EQ(scheduled_, 0);
    complete();
    retry();
    EXPECT_EQ(displayed_, (std::vector<int>{7, 8}));
}

TEST_F(WebGPUReadbackTest, UnconfigureWithMapAndOwedFrameDiscardsBoth) {
    mount();
    present(7);
    present(8);
    canvas_.attach({});
    canvas_.retire();
    complete();
    EXPECT_FALSE(canvas_.attached());
    EXPECT_TRUE(displayed_.empty());
    EXPECT_EQ(scheduled_, 0);
}
} // namespace react_native_linux
