#include "WebGPUReadback.h"

#include "SceneTestSupport.h"

#include <gtest/gtest.h>
#include <latch>
#include <map>
#include <mutex>
#include <optional>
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
        sources_[width] = texture;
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

    auto holdCanvas() { return std::unique_lock(canvas_.mutex_); }

    struct Frame {
        int value{};
        bool ready{};
        bool failAcquire{};
        bool released{};
        std::optional<bool> acquired{false};
        std::thread::id dropped;
    };

    void presentShared(int value) {
        auto texture = std::make_shared<int>(value);
        sources_[value] = texture;
        canvas_.offer(texture, [this](const std::shared_ptr<int>& snapshot, uint64_t generation) {
            submitted_.push_back(*snapshot);
            if (canvas_.route_ == WebGPUReadback::Readback) {
                auto frame = std::make_shared<DecodedImageFrames>();
                frame->frames.emplace_back(snapshot);
                return canvas_.finish(generation, frame);
            }
            auto* slot = canvas_.shared_.freeSlot();
            ASSERT_NE(slot, nullptr);
            auto& frame = frames_[*snapshot];
            frame.value = *snapshot;
            slots_[slot] = &frame;
            canvas_.push(*slot);
            canvas_.finish(generation, nullptr);
        });
        canvas_.submit();
    }

    void pollShared() {
        auto token = canvas_.pollShared([&](auto& slot) { return slots_.at(&slot)->ready; },
                                        [&](auto& slot) -> std::shared_ptr<void> {
                                            auto* frame = slots_.at(&slot);
                                            if (frame->failAcquire) {
                                                return {};
                                            }
                                            auto pixels = std::make_shared<int>(frame->value);
                                            return std::shared_ptr<void>(pixels.get(), [frame, pixels](void*) {
                                                frame->dropped = std::this_thread::get_id();
                                            });
                                        },
                                        [&](auto& slot) { return slots_.at(&slot)->released; },
                                        [&](auto& slot) { return slots_.at(&slot)->acquired; });
        if (token) {
            auto frame = std::make_shared<DecodedImageFrames>();
            frame->frames.emplace_back(std::move(token));
            canvas_.busy_ = true;
            canvas_.finish(canvas_.generation_, std::move(frame), true);
        }
    }

    void fallback() { canvas_.fallback("copy"); }

    std::vector<int> heldSources() {
        std::vector<int> held;
        for (const auto& [value, source] : sources_) {
            if (!source.expired()) {
                held.push_back(value);
            }
        }
        return held;
    }

    auto freeSlot() { return canvas_.shared_.freeSlot(); }

    std::map<int, std::weak_ptr<int>> sources_;
    std::map<int, Frame> frames_;
    std::map<void*, Frame*> slots_;
    WebGPUReadback canvas_;
    std::function<void()> duringPublish_;
    std::function<void(bool)> complete_;
    std::vector<int> submitted_;
    std::vector<int> displayed_;
    int scheduled_{};
};

TEST_F(WebGPUReadbackTest, SharedImageReturnsFromFabricButDropsOnFrameThreadBeforeSlotReuse) {
    RetainedScene scene;
    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 64, .height = 64});
    canvas_.attach([&](auto frame) { scene.damageImageSource("tile.png", frame); });
    presentShared(1);
    presentShared(2);
    presentShared(3);
    for (int value : {1, 2}) {
        addChild(scene, kSurfaceTag, makeImage(2, Rect{.origin = {}, .size = {32, 32}}, "tile.png", {}));
        auto& frame = frames_.at(value);
        frame.ready = true;
        pollShared();
        {
            const auto snapshot = scene.snapshot();
            ASSERT_EQ(snapshot.size(), 1U);
            ASSERT_TRUE(snapshot.front().image);
            EXPECT_EQ(*std::static_pointer_cast<int>(snapshot.front().image->pixels), frame.value);
        }
        EXPECT_EQ(freeSlot(), nullptr);
        std::jthread([&] { scene.deleteNode(2); }).join();
        EXPECT_EQ(frame.dropped, std::thread::id{});
        pollShared();
        EXPECT_EQ(frame.dropped, std::this_thread::get_id());
        EXPECT_EQ(freeSlot(), nullptr);
        frame.released = value == 1;
        frame.acquired = value == 2;
        pollShared();
        EXPECT_EQ(freeSlot(), nullptr);
        frame.released = true;
        frame.acquired = true;
        pollShared();
        if (value == 1) {
            presentShared(4);
        } else {
            EXPECT_NE(freeSlot(), nullptr);
        }
    }
}

TEST_F(WebGPUReadbackTest, RetiredImageRemainsReadableThroughTheLastSceneSnapshot) {
    RetainedScene scene;
    scene.createSurfaceRoot(kSurfaceTag, Size{.width = 64, .height = 64});
    addChild(scene, kSurfaceTag, makeImage(2, Rect{.origin = {}, .size = {32, 32}}, "tile.png", {}));
    canvas_.attach([&](auto frame) { scene.damageImageSource("tile.png", frame); });
    presentShared(42);
    auto& frame = frames_.at(42);
    frame.ready = true;
    frame.released = true;
    frame.acquired = true;
    pollShared();
    {
        const auto snapshot = scene.snapshot();
        ASSERT_EQ(snapshot.size(), 1U);
        ASSERT_TRUE(snapshot.front().image);
        std::jthread([&] {
            canvas_.retire();
            scene.deleteNode(2);
        }).join();
        pollShared();
        EXPECT_EQ(frame.dropped, std::thread::id{});
        EXPECT_EQ(*std::static_pointer_cast<int>(snapshot.front().image->pixels), 42);
    }
    pollShared();
    EXPECT_EQ(frame.dropped, std::this_thread::get_id());
}

TEST_F(WebGPUReadbackTest, ReadbackReleasesSourcesWhenReplacedCopiedOrFailed) {
    mount();
    present(1);
    present(2);
    present(3);
    EXPECT_EQ(heldSources(), (std::vector<int>{1, 3}));
    complete();
    EXPECT_EQ(heldSources(), std::vector<int>{3});
    retry();
    complete(false);
    EXPECT_TRUE(heldSources().empty());
}

TEST_F(WebGPUReadbackTest, SharingKeepsOnlyTheLatestSourceUntilItIsReplayedOrUnmounted) {
    mount();
    presentShared(1);
    presentShared(2);
    EXPECT_EQ(heldSources(), std::vector<int>{2});
    frames_.at(1).ready = true;
    frames_.at(2).ready = true;
    pollShared();
    EXPECT_EQ(heldSources(), std::vector<int>{2});
    fallback();
    EXPECT_EQ(heldSources(), std::vector<int>{2});
    canvas_.submit();
    EXPECT_EQ(submitted_, (std::vector<int>{1, 2, 2}));
    EXPECT_TRUE(heldSources().empty());
    configure();
    presentShared(3);
    EXPECT_EQ(heldSources(), std::vector<int>{3});
    canvas_.attach({});
    EXPECT_TRUE(heldSources().empty());
}

TEST_F(WebGPUReadbackTest, UnmountedCanvasKeepsOneOwedSourceUntilRetired) {
    present(1);
    present(2);
    EXPECT_EQ(heldSources(), std::vector<int>{2});
    canvas_.retire();
    EXPECT_TRUE(heldSources().empty());
}

TEST_F(WebGPUReadbackTest, FailedAcquireReplaysOneShotSourceExactlyOnceAsReadback) {
    mount();
    presentShared(37);
    frames_.at(37).ready = true;
    frames_.at(37).failAcquire = true;
    pollShared();
    pollShared();
    ASSERT_EQ(scheduled_, 1);
    retry();
    pollShared();
    EXPECT_EQ(submitted_, (std::vector<int>{37, 37}));
    EXPECT_EQ(displayed_, std::vector<int>{37});
    EXPECT_EQ(scheduled_, 0);
}

TEST_F(WebGPUReadbackTest, FailedAcquirePrefersNewerOwedFrameAndDiscardsPendingCopies) {
    mount();
    for (int value = 1; value <= 4; ++value) {
        presentShared(value);
    }
    frames_.at(1).ready = true;
    frames_.at(1).failAcquire = true;
    EXPECT_TRUE(canvas_.full());
    pollShared();
    EXPECT_FALSE(canvas_.full());
    ASSERT_EQ(scheduled_, 1);
    retry();
    frames_.at(2).ready = true;
    frames_.at(3).ready = true;
    pollShared();
    EXPECT_EQ(displayed_, std::vector<int>{4});
}

TEST_F(WebGPUReadbackTest, BusyReadbackRetiresOldSlotAndRejectsLateSharedPublication) {
    mount();
    presentShared(1);
    presentShared(2);
    presentShared(3);
    auto& first = frames_.at(1);
    first.ready = true;
    pollShared();
    fallback();
    present(4);
    first.acquired = true;
    first.released = true;
    pollShared();
    ASSERT_NE(freeSlot(), nullptr);
    EXPECT_EQ(slots_.at(freeSlot()), &first);
    complete();
    frames_.at(2).ready = true;
    frames_.at(3).ready = true;
    pollShared();
    EXPECT_EQ(displayed_, (std::vector<int>{1, 4}));
}

TEST_F(WebGPUReadbackTest, SharedIdlePollRetriesOnlyLatestOwedFrameAndConsumesReadyPrefix) {
    mount();
    for (int value = 1; value <= 5; ++value) {
        presentShared(value);
    }
    EXPECT_EQ(submitted_, (std::vector<int>{1, 2, 3}));
    frames_.at(2).ready = true;
    pollShared();
    EXPECT_TRUE(displayed_.empty());
    EXPECT_EQ(scheduled_, 0);
    frames_.at(1).ready = true;
    pollShared();
    pollShared();
    EXPECT_EQ(displayed_, std::vector<int>{2});
    EXPECT_TRUE(canvas_.full());
    ASSERT_EQ(scheduled_, 1);
    retry();
    EXPECT_EQ(submitted_, (std::vector<int>{1, 2, 3, 5}));
    frames_.at(5).ready = true;
    pollShared();
    EXPECT_EQ(displayed_, std::vector<int>{2});
    frames_.at(3).ready = true;
    pollShared();
    EXPECT_FALSE(canvas_.full());
    EXPECT_EQ(displayed_, (std::vector<int>{2, 5}));
    EXPECT_EQ(scheduled_, 0);
}

TEST_F(WebGPUReadbackTest, SharedUnshownFramesCannotOvertakeReadbackAfterFallbackOrConfigure) {
    mount();
    presentShared(1);
    fallback();
    present(2, true);
    frames_.at(1).ready = true;
    pollShared();
    EXPECT_EQ(displayed_, std::vector<int>{2});
    configure();
    presentShared(3);
    configure();
    present(4, true);
    frames_.at(3).ready = true;
    pollShared();
    EXPECT_EQ(displayed_, (std::vector<int>{2, 4}));
}

TEST_F(WebGPUReadbackTest, ImportFailureKeepsReadbackUntilConfigure) {
    mount();
    presentShared(1);
    fallback();
    presentShared(2);
    presentShared(3);
    EXPECT_EQ(displayed_, (std::vector<int>{2, 3}));
    configure();
    presentShared(4);
    EXPECT_EQ(displayed_, (std::vector<int>{2, 3}));
    frames_.at(4).ready = true;
    pollShared();
    EXPECT_EQ(displayed_, (std::vector<int>{2, 3, 4}));
}

TEST_F(WebGPUReadbackTest, SharedFenceErrorKeepsSlotAndLetsOwedAndNewReadbacksThrough) {
    std::shared_ptr<const DecodedImageFrames> displayed;
    canvas_.attach([&](auto frame) {
        displayed = std::move(frame);
        displayed_.push_back(*std::static_pointer_cast<int>(displayed->frames.front()));
    });
    presentShared(1);
    presentShared(2);
    presentShared(3);
    auto& first = frames_.at(1);
    first.ready = true;
    pollShared();
    first.acquired.reset();
    present(4, true);
    EXPECT_EQ(displayed_, std::vector<int>{1});
    pollShared();
    pollShared();
    ASSERT_EQ(scheduled_, 1);
    EXPECT_EQ(freeSlot(), nullptr);
    retry();
    first.released = true;
    pollShared();
    present(5, true);
    EXPECT_EQ(displayed_, (std::vector<int>{1, 4, 5}));
    EXPECT_EQ(freeSlot(), nullptr);
    first.acquired = true;
    pollShared();
    auto* reclaimed = freeSlot();
    ASSERT_NE(reclaimed, nullptr);
    EXPECT_EQ(slots_.at(reclaimed), &first);
}

TEST_F(WebGPUReadbackTest, AFrameStartsOnceTheGpuHasFinishedTheFrameBeforeTheLast) {
    mount();
    EXPECT_FALSE(canvas_.full());
    presentShared(1);
    EXPECT_FALSE(canvas_.full());
    presentShared(2);
    EXPECT_TRUE(canvas_.full());
    frames_.at(1).ready = true;
    pollShared();
    EXPECT_FALSE(canvas_.full());
    presentShared(3);
    EXPECT_TRUE(canvas_.full());
    configure();
    EXPECT_FALSE(canvas_.full());
}

TEST_F(WebGPUReadbackTest, OnePendingFrameAndOneCopyInProgressOrOwedFillTheCanvas) {
    mount();
    presentShared(1);
    EXPECT_FALSE(canvas_.full());
    present(2);
    EXPECT_TRUE(canvas_.full());
    present(3);
    complete();
    ASSERT_EQ(scheduled_, 1);
    EXPECT_TRUE(canvas_.full());
    frames_.at(1).ready = true;
    pollShared();
    EXPECT_FALSE(canvas_.full());
}

TEST_F(WebGPUReadbackTest, AFrameOwedWhileAllImagesAreBorrowedDefersTheNextDrawUntilOneIsReleased) {
    mount();
    for (int value = 1; value <= 3; ++value) {
        presentShared(value);
        frames_.at(value).ready = true;
        pollShared();
    }
    ASSERT_EQ(freeSlot(), nullptr);
    EXPECT_FALSE(canvas_.full());
    presentShared(4);
    EXPECT_TRUE(canvas_.full());
    frames_.at(1).acquired = true;
    frames_.at(1).released = true;
    pollShared();
    EXPECT_FALSE(canvas_.full());
    retry();
    EXPECT_EQ(submitted_, (std::vector<int>{1, 2, 3, 4}));
}

TEST_F(WebGPUReadbackTest, ContendedCanvasDefersWithoutWaitingForTheProducer) {
    auto lock = holdCanvas();
    std::jthread([&] { EXPECT_TRUE(canvas_.full()); }).join();
    lock.unlock();
    EXPECT_FALSE(canvas_.full());
}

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
    EXPECT_TRUE(canvas_.full());
    configure();
    EXPECT_FALSE(canvas_.full());
    present(30, true);
    EXPECT_TRUE(canvas_.full());
    EXPECT_EQ(submitted_, std::vector<int>{10});
    complete();
    EXPECT_FALSE(canvas_.full());
    EXPECT_TRUE(displayed_.empty());
    retry();
    EXPECT_EQ(displayed_, std::vector<int>{30});
}

TEST_F(WebGPUReadbackTest, CompletedMapLetsTheNextPresentSubmitBeforeTheRetryRuns) {
    mount();
    present(10);
    present(20);
    EXPECT_TRUE(canvas_.full());
    complete();
    ASSERT_EQ(scheduled_, 1);
    EXPECT_FALSE(canvas_.full());
    present(30, true);
    EXPECT_EQ(submitted_, (std::vector<int>{10, 30}));
    EXPECT_EQ(displayed_, (std::vector<int>{10, 30}));
}

TEST_F(WebGPUReadbackTest, FailedMapRetriesLatestAndDelayedRetryDoesNotOverwriteNewerPresent) {
    mount();
    present(10);
    present(20);
    EXPECT_TRUE(canvas_.full());
    complete(false);
    EXPECT_FALSE(canvas_.full());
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
    EXPECT_TRUE(canvas_.full());
    canvas_.attach({});
    EXPECT_FALSE(canvas_.full());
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
