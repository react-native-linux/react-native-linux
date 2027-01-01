#include "FrameJournal.h"

#include "FrameClock.h"

#include <chrono>
#include <cstdint>
#include <ctime>
#include <gtest/gtest.h>
#include <optional>

namespace {

using react_native_linux::FrameJournal;

constexpr uint64_t kMillisecond = 1'000'000;
constexpr uint64_t kPaintHangThreshold = 16 * kMillisecond;
constexpr uint64_t kTotalHangThreshold = 33 * kMillisecond;

FrameJournal buildJournal() { return FrameJournal(kPaintHangThreshold, kTotalHangThreshold); }

std::optional<FrameJournal::ClosedFrame> submitAndResolve(FrameJournal& journal,
                                                          std::optional<uint64_t> presentedNanoseconds) {
    journal.recordDrawOutcome(true, 1);
    return journal.recordFeedback(1, presentedNanoseconds);
}

/**
 * Opens an interval at `damageAtNanoseconds` and closes it at `presentedAtNanoseconds`, the input cases' tail.
 */
FrameJournal::ClosedFrame closeOneInterval(FrameJournal& journal, uint64_t damageAtNanoseconds,
                                           uint64_t presentedAtNanoseconds) {
    journal.recordDamage(damageAtNanoseconds);
    const std::optional<FrameJournal::ClosedFrame> closed = submitAndResolve(journal, presentedAtNanoseconds);

    EXPECT_TRUE(closed.has_value());

    return closed.value_or(FrameJournal::ClosedFrame{});
}

TEST(FrameJournalTest, AnEmptyJournalSummarisesToZeroes) {
    const FrameJournal::Summary summary = buildJournal().summarise();

    EXPECT_EQ(summary.frames, 0U);
    EXPECT_EQ(summary.hangs, 0U);
    EXPECT_EQ(summary.medianNanoseconds, 0U);
    EXPECT_EQ(summary.percentile95Nanoseconds, 0U);
    EXPECT_EQ(summary.maximumNanoseconds, 0U);
}

TEST(FrameJournalTest, APresentWithNothingDirtyIsAnIdleBoundaryWithNoSample) {
    FrameJournal journal = buildJournal();

    const std::optional<FrameJournal::ClosedFrame> closed = submitAndResolve(journal, 5 * kMillisecond);

    EXPECT_FALSE(closed.has_value());
    EXPECT_EQ(journal.summarise().frames, 0U);
}

TEST(FrameJournalTest, ASingleInvalidationProducesOneDirtyAt) {
    FrameJournal journal = buildJournal();

    journal.recordDamage(1 * kMillisecond);
    const std::optional<FrameJournal::ClosedFrame> closed = submitAndResolve(journal, 9 * kMillisecond);

    ASSERT_TRUE(closed.has_value());
    EXPECT_EQ(closed->dirtyToPresentNanoseconds, 8U * kMillisecond);
    EXPECT_FALSE(closed->isHang);
}

TEST(FrameJournalTest, CoalescedInvalidationsProduceOneDirtyAtFromTheFirst) {
    FrameJournal journal = buildJournal();

    journal.recordDamage(1 * kMillisecond);
    EXPECT_EQ(journal.pendingInvalidations(), 1U);

    journal.recordDamage(2 * kMillisecond);
    journal.recordDamage(3 * kMillisecond);
    EXPECT_EQ(journal.pendingInvalidations(), 3U);

    const std::optional<FrameJournal::ClosedFrame> closed = submitAndResolve(journal, 9 * kMillisecond);

    ASSERT_TRUE(closed.has_value());
    // From the first damage (1 ms), not the last (3 ms): coalescing must not move dirtyAt.
    EXPECT_EQ(closed->dirtyToPresentNanoseconds, 8U * kMillisecond);
    EXPECT_EQ(journal.pendingInvalidations(), 0U);
}

void submitOverlappingFrames(FrameJournal& journal) {
    journal.recordInput(2, 1);
    journal.recordDamage(2);
    journal.recordPaintStart(3);
    journal.recordPaintEnd(5);
    journal.recordDrawOutcome(true, 44);

    journal.recordInput(3, 6);
    journal.recordDamage(8);
    journal.recordPaintStart(9);
    journal.recordPaintEnd(12);
    journal.recordDrawOutcome(true, 17);
}

TEST(FrameJournalTest, AnEarlyPaintKeepsItsOwnDirtyEdgePaintSpanAndInput) {
    FrameJournal journal = buildJournal();
    submitOverlappingFrames(journal);

    const auto first = journal.recordFeedback(44, 16);
    const auto second = journal.recordFeedback(17, 26);

    ASSERT_TRUE(first);
    EXPECT_EQ(first->dirtyToPresentNanoseconds, 14U);
    EXPECT_EQ(first->paintNanoseconds, 2U);
    EXPECT_EQ(first->inputToPresentNanoseconds, 15U);
    EXPECT_EQ(first->inputEvents, 2U);
    ASSERT_TRUE(second);
    EXPECT_EQ(second->dirtyToPresentNanoseconds, 18U);
    EXPECT_EQ(second->paintNanoseconds, 3U);
    EXPECT_EQ(second->inputToPresentNanoseconds, 20U);
    EXPECT_EQ(second->inputEvents, 3U);
    EXPECT_EQ(journal.summarise().frames, 2U);
}

TEST(FrameJournalTest, FeedbackCanArriveInReverseOrder) {
    FrameJournal journal = buildJournal();
    submitOverlappingFrames(journal);

    const auto second = journal.recordFeedback(17, 26);
    const auto first = journal.recordFeedback(44, 16);
    ASSERT_TRUE(second);
    EXPECT_EQ(second->dirtyToPresentNanoseconds, 18U);
    ASSERT_TRUE(first);
    EXPECT_EQ(first->dirtyToPresentNanoseconds, 14U);
    EXPECT_FALSE(journal.recordFeedback(44, 16));
}

TEST(FrameJournalTest, DiscardDropsOnlyTheMatchingIntervalAndItsInput) {
    FrameJournal journal = buildJournal();
    submitOverlappingFrames(journal);
    journal.recordInput(4, 13);

    EXPECT_FALSE(journal.recordFeedback(44, std::nullopt));
    EXPECT_FALSE(journal.recordFeedback(44, 16));
    const auto second = journal.recordFeedback(17, 26);
    ASSERT_TRUE(second);
    EXPECT_EQ(second->dirtyToPresentNanoseconds, 18U);
    EXPECT_EQ(second->paintNanoseconds, 3U);
    EXPECT_EQ(second->inputToPresentNanoseconds, 20U);
    EXPECT_EQ(second->inputEvents, 3U);
    const auto third = closeOneInterval(journal, 27, 30);
    EXPECT_EQ(third.inputEvents, 4U);
    EXPECT_EQ(third.inputToPresentNanoseconds, 17U);
    EXPECT_EQ(journal.summarise().frames, 2U);
}

TEST(FrameJournalTest, StartupAndCleanFeedbackCannotCloseDamageWaitingForASuccessfulAcquire) {
    FrameJournal journal = buildJournal();
    journal.recordDrawOutcome(true, 2);
    journal.recordInput(1, 1);
    journal.recordDamage(2);
    journal.recordDrawOutcome(false, std::nullopt);
    journal.recordDrawOutcome(true, std::nullopt);
    EXPECT_FALSE(journal.recordFeedback(99, 3));
    EXPECT_FALSE(journal.recordFeedback(2, 4));
    journal.recordDamage(5);
    EXPECT_EQ(journal.pendingInvalidations(), 2U);
    journal.recordPaintStart(6);
    journal.recordPaintEnd(8);
    journal.recordDrawOutcome(true, 3);
    journal.recordDrawOutcome(true, 4);
    EXPECT_FALSE(journal.recordFeedback(4, 9));
    EXPECT_FALSE(journal.recordFeedback(98, std::nullopt));
    const auto frame = journal.recordFeedback(3, 11);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->dirtyToPresentNanoseconds, 9U);
    EXPECT_EQ(frame->inputToPresentNanoseconds, 10U);
    EXPECT_EQ(frame->paintNanoseconds, 2U);
}

TEST(FrameJournalTest, AFailedPresentRetriesWithoutNewDamageAndOnlyTheRetryClosesTheInterval) {
    react_native_linux::FrameClock clock;
    FrameJournal journal = buildJournal();
    const std::chrono::steady_clock::time_point start{};

    journal.recordInput(1, 0);
    journal.recordDamage(kMillisecond);
    clock.recordDrawOutcome(false);
    journal.recordDrawOutcome(false, 7);

    ASSERT_TRUE(clock.onFallbackTimeout(start + std::chrono::milliseconds(16), false).shouldDraw);
    clock.recordDrawOutcome(true);
    journal.recordDrawOutcome(true, 8);

    EXPECT_FALSE(journal.recordFeedback(7, 24 * kMillisecond));
    const auto frame = journal.recordFeedback(8, 24 * kMillisecond);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->dirtyToPresentNanoseconds, 23 * kMillisecond);
    EXPECT_EQ(frame->inputToPresentNanoseconds, 24 * kMillisecond);
    EXPECT_EQ(journal.summarise().frames, 1U);
    EXPECT_FALSE(clock.onFallbackTimeout(start + std::chrono::milliseconds(32), false).shouldDraw);
}

TEST(FrameJournalTest, ClosingAnIntervalStartsTheNextOneClean) {
    FrameJournal journal = buildJournal();

    journal.recordDamage(1 * kMillisecond);
    submitAndResolve(journal, 9 * kMillisecond);

    const std::optional<FrameJournal::ClosedFrame> secondClose = submitAndResolve(journal, 20 * kMillisecond);

    EXPECT_FALSE(secondClose.has_value());
}

TEST(FrameJournalTest, ADiscardAbandonsTheSubmittedIntervalWithoutASample) {
    FrameJournal journal = buildJournal();

    journal.recordDamage(1 * kMillisecond);
    EXPECT_FALSE(submitAndResolve(journal, std::nullopt).has_value());

    const std::optional<FrameJournal::ClosedFrame> closed = submitAndResolve(journal, 9 * kMillisecond);

    EXPECT_FALSE(closed.has_value());
    EXPECT_EQ(journal.pendingInvalidations(), 0U);
}

TEST(FrameJournalTest, ADiscardWithoutDamageIsANoOp) {
    FrameJournal journal = buildJournal();

    EXPECT_FALSE(submitAndResolve(journal, std::nullopt).has_value());

    EXPECT_EQ(journal.pendingInvalidations(), 0U);
}

TEST(FrameJournalTest, AFreshIntervalAfterADiscardIsTimedFromItsOwnDirtyAt) {
    FrameJournal journal = buildJournal();

    journal.recordDamage(1 * kMillisecond);
    EXPECT_FALSE(submitAndResolve(journal, std::nullopt).has_value());

    journal.recordDamage(10 * kMillisecond);
    const std::optional<FrameJournal::ClosedFrame> closed = submitAndResolve(journal, 15 * kMillisecond);

    ASSERT_TRUE(closed.has_value());
    EXPECT_EQ(closed->dirtyToPresentNanoseconds, 5U * kMillisecond);
}

TEST(FrameJournalTest, PaintTimestampsWithNoOpenIntervalAreANoOp) {
    FrameJournal journal = buildJournal();

    journal.recordPaintStart(1 * kMillisecond);
    journal.recordPaintEnd(2 * kMillisecond);

    journal.recordDamage(3 * kMillisecond);
    const std::optional<FrameJournal::ClosedFrame> closed = submitAndResolve(journal, 4 * kMillisecond);

    ASSERT_TRUE(closed.has_value());
    EXPECT_FALSE(closed->paintNanoseconds.has_value());
}

TEST(FrameJournalTest, AnUnmatchedPaintTimestampCarriesNoPaintSpan) {
    FrameJournal startOnly = buildJournal();
    startOnly.recordDamage(1 * kMillisecond);
    startOnly.recordPaintStart(2 * kMillisecond);

    FrameJournal endOnly = buildJournal();
    endOnly.recordDamage(1 * kMillisecond);
    endOnly.recordPaintEnd(2 * kMillisecond);

    const std::optional<FrameJournal::ClosedFrame> closedFromStartOnly = submitAndResolve(startOnly, 9 * kMillisecond);
    const std::optional<FrameJournal::ClosedFrame> closedFromEndOnly = submitAndResolve(endOnly, 9 * kMillisecond);

    ASSERT_TRUE(closedFromStartOnly.has_value());
    ASSERT_TRUE(closedFromEndOnly.has_value());
    EXPECT_FALSE(closedFromStartOnly->paintNanoseconds.has_value());
    EXPECT_FALSE(closedFromEndOnly->paintNanoseconds.has_value());
}

TEST(FrameJournalTest, AClosedFrameCarriesThePaintSpan) {
    FrameJournal journal = buildJournal();

    journal.recordDamage(1 * kMillisecond);
    journal.recordPaintStart(2 * kMillisecond);
    journal.recordPaintEnd(5 * kMillisecond);
    const std::optional<FrameJournal::ClosedFrame> closed = submitAndResolve(journal, 9 * kMillisecond);

    ASSERT_TRUE(closed.has_value());
    ASSERT_TRUE(closed->paintNanoseconds.has_value());
    EXPECT_EQ(closed->paintNanoseconds.value(), 3U * kMillisecond);
}

TEST(FrameJournalTest, APaintPastItsOwnThresholdHangsEvenUnderTheTotalBudget) {
    FrameJournal journal = buildJournal();

    journal.recordDamage(0);
    journal.recordPaintStart(1 * kMillisecond);
    journal.recordPaintEnd(1 * kMillisecond + kPaintHangThreshold + kMillisecond);
    const std::optional<FrameJournal::ClosedFrame> closed =
        submitAndResolve(journal, 1 * kMillisecond + kPaintHangThreshold + 2 * kMillisecond);

    ASSERT_TRUE(closed.has_value());
    ASSERT_TRUE(closed->paintNanoseconds.has_value());
    EXPECT_GT(closed->paintNanoseconds.value(), kPaintHangThreshold);
    EXPECT_LT(closed->dirtyToPresentNanoseconds, kTotalHangThreshold);
    EXPECT_TRUE(closed->isHang);
}

TEST(FrameJournalTest, ATotalPastItsOwnThresholdHangsEvenWithAShortPaint) {
    FrameJournal journal = buildJournal();

    journal.recordDamage(0);
    journal.recordPaintStart(kTotalHangThreshold);
    journal.recordPaintEnd(kTotalHangThreshold + kMillisecond);
    const std::optional<FrameJournal::ClosedFrame> closed =
        submitAndResolve(journal, kTotalHangThreshold + 2 * kMillisecond);

    ASSERT_TRUE(closed.has_value());
    ASSERT_TRUE(closed->paintNanoseconds.has_value());
    EXPECT_LT(closed->paintNanoseconds.value(), kPaintHangThreshold);
    EXPECT_GT(closed->dirtyToPresentNanoseconds, kTotalHangThreshold);
    EXPECT_TRUE(closed->isHang);
}

TEST(FrameJournalTest, NeitherThresholdCrossedIsNotAHang) {
    FrameJournal journal = buildJournal();

    journal.recordDamage(0);
    journal.recordPaintStart(1 * kMillisecond);
    journal.recordPaintEnd(2 * kMillisecond);
    const std::optional<FrameJournal::ClosedFrame> closed = submitAndResolve(journal, 3 * kMillisecond);

    ASSERT_TRUE(closed.has_value());
    EXPECT_FALSE(closed->isHang);
}

TEST(FrameJournalTest, PercentilesAndTheHangCountAccumulateOverMultipleClosedFrames) {
    FrameJournal journal = buildJournal();

    // Four ordinary frames, then one that hangs on the total trigger.
    for (uint64_t index = 0; index < 4; ++index) {
        const uint64_t base = index * 100 * kMillisecond;

        journal.recordDamage(base);
        submitAndResolve(journal, base + (index + 1) * kMillisecond);
    }

    journal.recordDamage(400 * kMillisecond);
    submitAndResolve(journal, 400 * kMillisecond + kTotalHangThreshold + kMillisecond);

    const FrameJournal::Summary summary = journal.summarise();

    EXPECT_EQ(summary.frames, 5U);
    EXPECT_EQ(summary.hangs, 1U);
    EXPECT_EQ(summary.maximumNanoseconds, kTotalHangThreshold + kMillisecond);
}

TEST(FrameJournalTest, TheSampleRingKeepsOnlyTheMostRecentIntervals) {
    FrameJournal journal(kPaintHangThreshold, kTotalHangThreshold, 2);

    for (uint64_t index = 0; index < 4; ++index) {
        const uint64_t base = index * 100 * kMillisecond;

        journal.recordDamage(base);
        submitAndResolve(journal, base + (index + 1) * kMillisecond);
    }

    const FrameJournal::Summary summary = journal.summarise();

    // Cumulative counts see all four frames; the ring that feeds the percentiles keeps only the last two (3 ms
    // and 4 ms), so the maximum reported is 4 ms rather than the all-time 4 ms coincidentally equal here — see
    // the median below, which could only be 3.5 ms-rounding-down-to-3 if the first two samples had been evicted.
    EXPECT_EQ(summary.frames, 4U);
    EXPECT_EQ(summary.maximumNanoseconds, 4U * kMillisecond);
    EXPECT_EQ(summary.medianNanoseconds, 3U * kMillisecond);
}

TEST(FrameJournalTest, AClosedFrameLineOmitsThePaintFieldWithoutAPaintSpan) {
    const FrameJournal::ClosedFrame frame{
        .dirtyToPresentNanoseconds = 8 * kMillisecond, .paintNanoseconds = std::nullopt, .isHang = false};

    EXPECT_EQ(FrameJournal::formatClosedFrameLine(frame),
              "{\"journal\":true,\"dirtyToPresentNs\":8000000,\"hang\":false}");
}

TEST(FrameJournalTest, AClosedFrameLineCarriesThePaintFieldAndAHangFlag) {
    const FrameJournal::ClosedFrame frame{
        .dirtyToPresentNanoseconds = 40 * kMillisecond, .paintNanoseconds = 20 * kMillisecond, .isHang = true};

    EXPECT_EQ(FrameJournal::formatClosedFrameLine(frame),
              "{\"journal\":true,\"dirtyToPresentNs\":40000000,\"paintNs\":20000000,\"hang\":true}");
}

TEST(FrameJournalTest, ASummaryLineCarriesEveryField) {
    const FrameJournal::Summary summary{.frames = 238,
                                        .hangs = 1,
                                        .medianNanoseconds = 11 * kMillisecond,
                                        .percentile95Nanoseconds = 15 * kMillisecond,
                                        .maximumNanoseconds = 33 * kMillisecond};

    EXPECT_EQ(FrameJournal::formatSummaryLine(summary),
              "{\"journalSummary\":true,\"frames\":238,\"hangs\":1,\"p50Ns\":11000000,\"p95Ns\":15000000,"
              "\"maxNs\":33000000}");
}

TEST(FrameJournalTest, ATotalExactlyOnTheThresholdIsAHang) {
    FrameJournal journal = buildJournal();

    journal.recordDamage(1 * kMillisecond);
    const std::optional<FrameJournal::ClosedFrame> closed =
        submitAndResolve(journal, 1 * kMillisecond + kTotalHangThreshold);

    ASSERT_TRUE(closed.has_value());
    EXPECT_EQ(closed->dirtyToPresentNanoseconds, kTotalHangThreshold);
    EXPECT_TRUE(closed->isHang);
}

TEST(FrameJournalTest, APaintExactlyOnTheThresholdIsAHang) {
    FrameJournal journal = buildJournal();

    journal.recordDamage(1 * kMillisecond);
    journal.recordPaintStart(1 * kMillisecond);
    journal.recordPaintEnd(1 * kMillisecond + kPaintHangThreshold);
    const std::optional<FrameJournal::ClosedFrame> closed =
        submitAndResolve(journal, 1 * kMillisecond + kPaintHangThreshold + kMillisecond);

    ASSERT_TRUE(closed.has_value());
    EXPECT_EQ(closed->paintNanoseconds.value(), kPaintHangThreshold);
    EXPECT_LT(closed->dirtyToPresentNanoseconds, kTotalHangThreshold);
    EXPECT_TRUE(closed->isHang);
}

TEST(FrameJournalTest, AZeroSampleCapacityIsClampedToOneRatherThanPoppingAnEmptyRing) {
    FrameJournal journal(kPaintHangThreshold, kTotalHangThreshold, 0);

    journal.recordDamage(0);
    submitAndResolve(journal, 1 * kMillisecond);
    journal.recordDamage(100 * kMillisecond);
    submitAndResolve(journal, 100 * kMillisecond + 2 * kMillisecond);

    const FrameJournal::Summary summary = journal.summarise();

    EXPECT_EQ(summary.frames, 2U);
    EXPECT_EQ(summary.maximumNanoseconds, 2U * kMillisecond);
    EXPECT_EQ(summary.medianNanoseconds, 2U * kMillisecond);
}

TEST(FrameJournalTest, AnIntervalOpenedByInputCarriesTheInputCount) {
    FrameJournal journal = buildJournal();

    journal.recordInput(2);
    EXPECT_EQ(closeOneInterval(journal, 1 * kMillisecond, 9 * kMillisecond).inputEvents, 2U);
}

TEST(FrameJournalTest, InputCountsAccumulateUntilTheDirtyEdgeConsumesThem) {
    FrameJournal journal = buildJournal();

    journal.recordInput(1);
    journal.recordInput(2);
    EXPECT_EQ(closeOneInterval(journal, 1 * kMillisecond, 9 * kMillisecond).inputEvents, 3U);
}

// #455: the earliest compositor event time the frame answered, measured to the presentation that answered it. A
// later batch can carry the earliest event, so the minimum across everything unanswered is what the frame reports.
TEST(FrameJournalTest, TheEarliestCompositorTimeAcrossBatchesIsWhatThePresentingFrameAnswers) {
    FrameJournal journal = buildJournal();

    journal.recordInput(2, 2 * kMillisecond);
    journal.recordInput(1, 5 * kMillisecond);
    journal.recordInput(1, 1 * kMillisecond);
    const FrameJournal::ClosedFrame closed = closeOneInterval(journal, 3 * kMillisecond, 9 * kMillisecond);

    ASSERT_TRUE(closed.inputToPresentNanoseconds.has_value());
    EXPECT_EQ(closed.inputToPresentNanoseconds.value(), 8U * kMillisecond);
}

TEST(FrameJournalTest, InputWithoutACompositorTimeProducesNoLatency) {
    FrameJournal journal = buildJournal();

    journal.recordInput(1);
    const FrameJournal::ClosedFrame closed = closeOneInterval(journal, 1 * kMillisecond, 9 * kMillisecond);

    EXPECT_FALSE(closed.inputToPresentNanoseconds.has_value());
}

TEST(FrameJournalTest, AnEventTimeAfterThePresentClampsTheLatencyToZeroRatherThanWrapping) {
    FrameJournal journal = buildJournal();

    journal.recordInput(1, 12 * kMillisecond);
    const FrameJournal::ClosedFrame closed = closeOneInterval(journal, 1 * kMillisecond, 9 * kMillisecond);

    ASSERT_TRUE(closed.inputToPresentNanoseconds.has_value());
    EXPECT_EQ(closed.inputToPresentNanoseconds.value(), 0U);
}

TEST(FrameJournalTest, NewDamageOnRetryChargesPendingInputToTheOpenIntervalOnce) {
    FrameJournal journal = buildJournal();

    journal.recordDamage(1);
    journal.recordInput(2, 3);
    journal.recordDamage(4);
    const auto frame = submitAndResolve(journal, 9);

    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->dirtyToPresentNanoseconds, 8U);
    EXPECT_EQ(frame->inputEvents, 2U);
    EXPECT_EQ(frame->inputToPresentNanoseconds, 6U);
    const auto next = closeOneInterval(journal, 10, 12);
    EXPECT_EQ(next.inputEvents, 0U);
    EXPECT_FALSE(next.inputToPresentNanoseconds);
}

TEST(FrameJournalTest, RetriesSumInputCountsAndKeepTheEarliestTimeAcrossInvalidations) {
    FrameJournal journal = buildJournal();

    journal.recordInput(1, 2);
    journal.recordDamage(3);
    journal.recordInput(2, 1);
    journal.recordDamage(4);
    journal.recordInput(3, 5);
    journal.recordDamage(6);
    const auto frame = submitAndResolve(journal, 9);

    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->inputEvents, 6U);
    EXPECT_EQ(frame->inputToPresentNanoseconds, 8U);
}

TEST(FrameJournalTest, RetryWithoutNewDamageLeavesPendingInputForTheNextFrame) {
    FrameJournal journal = buildJournal();

    journal.recordInput(1);
    journal.recordDamage(1);
    journal.recordInput(2, 3);
    journal.recordPaintStart(4);
    journal.recordPaintEnd(5);
    const auto frame = submitAndResolve(journal, 9);

    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->inputEvents, 1U);
    EXPECT_FALSE(frame->inputToPresentNanoseconds);
    const auto next = closeOneInterval(journal, 10, 12);
    EXPECT_EQ(next.inputEvents, 2U);
    EXPECT_EQ(next.inputToPresentNanoseconds, 9U);
}

// Input nobody answered is still owed an answer: an idle-boundary present must not drop the charge.
TEST(FrameJournalTest, AnIdlePresentLeavesUnansweredInputChargedToTheNextInterval) {
    FrameJournal journal = buildJournal();

    journal.recordInput(1);
    EXPECT_FALSE(submitAndResolve(journal, 9 * kMillisecond).has_value());
    EXPECT_EQ(closeOneInterval(journal, 20 * kMillisecond, 25 * kMillisecond).inputEvents, 1U);
}

// The one charge that is lost: the interval that would have carried it was discarded, so nothing truthful can be
// said about which presentation answered it.
TEST(FrameJournalTest, InputChargedToAnAbandonedIntervalIsNotRechargedToTheNextOne) {
    FrameJournal journal = buildJournal();

    journal.recordInput(1);
    journal.recordDamage(1 * kMillisecond);
    EXPECT_FALSE(submitAndResolve(journal, std::nullopt).has_value());

    EXPECT_EQ(closeOneInterval(journal, 10 * kMillisecond, 15 * kMillisecond).inputEvents, 0U);
}

TEST(FrameJournalTest, AFrameThatAnsweredNoInputOmitsTheInputField) {
    FrameJournal journal = buildJournal();

    const FrameJournal::ClosedFrame closed = closeOneInterval(journal, 1 * kMillisecond, 9 * kMillisecond);

    EXPECT_EQ(closed.inputEvents, 0U);
    EXPECT_EQ(FrameJournal::formatClosedFrameLine(closed),
              "{\"journal\":true,\"dirtyToPresentNs\":8000000,\"hang\":false}");
}

TEST(FrameJournalTest, AFrameThatAnsweredInputNamesTheCountInItsLine) {
    FrameJournal journal = buildJournal();

    journal.recordInput(3);
    const FrameJournal::ClosedFrame closed = closeOneInterval(journal, 1 * kMillisecond, 9 * kMillisecond);

    EXPECT_EQ(FrameJournal::formatClosedFrameLine(closed),
              "{\"journal\":true,\"dirtyToPresentNs\":8000000,\"inputEvents\":3,\"hang\":false}");
}

TEST(FrameJournalTest, AFrameThatAnsweredTimedInputNamesTheLatencyInItsLine) {
    FrameJournal journal = buildJournal();

    journal.recordInput(1, 2 * kMillisecond);
    const FrameJournal::ClosedFrame closed = closeOneInterval(journal, 3 * kMillisecond, 9 * kMillisecond);

    EXPECT_EQ(FrameJournal::formatClosedFrameLine(closed),
              "{\"journal\":true,\"dirtyToPresentNs\":6000000,\"inputEvents\":1,\"inputToPresentNs\":7000000,"
              "\"hang\":false}");
}

TEST(FrameJournalTest, APresentedThenDiscardedPairKeepsThePresentationsRecord) {
    FrameJournal journal = buildJournal();

    journal.recordDamage(0);
    journal.recordDrawOutcome(true, 1);
    journal.recordDamage(10 * kMillisecond);
    journal.recordDrawOutcome(true, 2);
    const auto closed = journal.recordFeedback(1, kTotalHangThreshold);
    EXPECT_FALSE(journal.recordFeedback(2, std::nullopt));
    journal.recordDamage(100 * kMillisecond);
    const std::optional<FrameJournal::ClosedFrame> next = submitAndResolve(journal, 105 * kMillisecond);

    ASSERT_TRUE(closed.has_value());
    EXPECT_TRUE(closed->isHang);
    ASSERT_TRUE(next.has_value());
    EXPECT_EQ(next->dirtyToPresentNanoseconds, 5U * kMillisecond);
    EXPECT_EQ(journal.summarise().frames, 2U);
    EXPECT_EQ(journal.summarise().hangs, 1U);
}

// The animation tick's own dirty edge (`WindowSession::tickAnimations`): damage recorded after the frame tick
// read a clean session still opens the interval the same frame's paint and present close.
TEST(FrameJournalTest, DamageRecordedAfterACleanFrameTickStillOpensThatFramesInterval) {
    FrameJournal journal = buildJournal();

    journal.recordDamage(2 * kMillisecond);
    journal.recordPaintStart(3 * kMillisecond);
    journal.recordPaintEnd(4 * kMillisecond);
    const std::optional<FrameJournal::ClosedFrame> closed = submitAndResolve(journal, 10 * kMillisecond);

    ASSERT_TRUE(closed.has_value());
    EXPECT_EQ(closed->dirtyToPresentNanoseconds, 8U * kMillisecond);
    EXPECT_EQ(closed->paintNanoseconds.value(), 1U * kMillisecond);
}

// #335's faster fallback pacing exposed this: the compositor's presentation clock and steady_clock drift
// between the per-batch offset samples, and a presented time a few microseconds before the dirty edge used to
// wrap a unsigned subtraction into a sample that poisoned every percentile and tripped the fail-closed parser.
TEST(FrameJournalTest, APresentedTimeInsideTheClockSkewClampsToZeroRatherThanWrapping) {
    FrameJournal journal = buildJournal();

    journal.recordDamage(1'000'000'000);
    const std::optional<FrameJournal::ClosedFrame> closed = submitAndResolve(journal, 999'999'980);

    ASSERT_TRUE(closed.has_value());
    EXPECT_EQ(closed->dirtyToPresentNanoseconds, 0U);
    EXPECT_FALSE(closed->isHang);
}

TEST(FrameJournalTest, ThePresentationClockOffsetIsZeroWhenThereIsNothingToConvert) {
    const uint32_t monotonic = static_cast<uint32_t>(CLOCK_MONOTONIC);

    EXPECT_EQ(react_native_linux::presentationClockOffsetNanoseconds(std::nullopt, 500, 900), 0);
    EXPECT_EQ(react_native_linux::presentationClockOffsetNanoseconds(monotonic, 500, 900), 0);
    EXPECT_EQ(react_native_linux::presentationClockOffsetNanoseconds(static_cast<uint32_t>(CLOCK_REALTIME),
                                                                     std::nullopt, 900),
              0);
}

TEST(FrameJournalTest, ThePresentationClockOffsetIsTheDifferenceBetweenTheTwoSamples) {
    const uint32_t realtime = static_cast<uint32_t>(CLOCK_REALTIME);

    EXPECT_EQ(react_native_linux::presentationClockOffsetNanoseconds(realtime, 500, 900), 400);
    EXPECT_EQ(react_native_linux::presentationClockOffsetNanoseconds(realtime, 900, 500), -400);
}

TEST(FrameJournalTest, ATimestampConvertsByTheOffsetAndClampsAtZero) {
    EXPECT_EQ(react_native_linux::toSteadyClockNanoseconds(1000, 0), 1000U);
    EXPECT_EQ(react_native_linux::toSteadyClockNanoseconds(1000, 400), 1400U);
    EXPECT_EQ(react_native_linux::toSteadyClockNanoseconds(1000, -400), 600U);
    EXPECT_EQ(react_native_linux::toSteadyClockNanoseconds(1000, -4000), 0U);
}

} // namespace
