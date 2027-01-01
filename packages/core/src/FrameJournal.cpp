#include "FrameJournal.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <vector>

namespace react_native_linux {

namespace {

constexpr size_t kMinimumSampleCapacity = 1;

constexpr double kMedianFraction = 0.50;
constexpr double kPercentile95Fraction = 0.95;

/** Nearest-rank percentile, matching `FrameTiming`'s own — see that file for why no interpolation. */
uint64_t percentileNanoseconds(const std::vector<uint64_t>& sortedSamples, double fraction) {
    if (sortedSamples.empty()) {
        return 0;
    }

    const size_t rank = static_cast<size_t>(std::ceil(fraction * static_cast<double>(sortedSamples.size())));

    return sortedSamples[rank - 1];
}

} // namespace

FrameJournal::FrameJournal(uint64_t paintHangThresholdNanoseconds, uint64_t totalHangThresholdNanoseconds,
                           size_t sampleCapacity)
    : paintHangThresholdNanoseconds_(paintHangThresholdNanoseconds),
      totalHangThresholdNanoseconds_(totalHangThresholdNanoseconds),
      sampleCapacity_(std::max<size_t>(sampleCapacity, kMinimumSampleCapacity)) {}

void FrameJournal::recordDamage(uint64_t nowNanoseconds) {
    if (openInterval_.has_value()) {
        ++openInterval_->invalidationCount;

        return;
    }

    openInterval_ = OpenInterval{.dirtyAtNanoseconds = nowNanoseconds,
                                 .invalidationCount = 1,
                                 .inputEvents = pendingInputEvents_,
                                 .earliestInputNanoseconds = pendingEarliestInputNanoseconds_};
    pendingInputEvents_ = 0;
    pendingEarliestInputNanoseconds_.reset();
}

void FrameJournal::recordInput(uint64_t eventCount, std::optional<uint64_t> earliestEventNanoseconds) {
    pendingInputEvents_ += eventCount;

    if (earliestEventNanoseconds.has_value() &&
        (!pendingEarliestInputNanoseconds_.has_value() ||
         earliestEventNanoseconds.value() < pendingEarliestInputNanoseconds_.value())) {
        pendingEarliestInputNanoseconds_ = earliestEventNanoseconds;
    }
}

void FrameJournal::recordPaintStart(uint64_t nowNanoseconds) {
    if (openInterval_.has_value()) {
        openInterval_->paintStartNanoseconds = nowNanoseconds;
    }
}

void FrameJournal::recordPaintEnd(uint64_t nowNanoseconds) {
    if (openInterval_.has_value()) {
        openInterval_->paintEndNanoseconds = nowNanoseconds;
    }
}

void FrameJournal::recordSubmitted(uint32_t feedbackId) {
    if (!openInterval_) {
        return;
    }
    if (submitted_.size() == kMaxPendingFrames) {
        submitted_.erase(submitted_.begin());
    }
    openInterval_->feedbackId = feedbackId;
    submitted_.push_back(*openInterval_);
    openInterval_.reset();
}

std::optional<FrameJournal::ClosedFrame> FrameJournal::recordFeedback(uint32_t feedbackId,
                                                                      std::optional<uint64_t> presentationTime) {
    const auto found = std::ranges::find(submitted_, feedbackId, &OpenInterval::feedbackId);
    if (found == submitted_.end()) {
        return std::nullopt;
    }
    const OpenInterval interval = *found;
    submitted_.erase(found);
    if (!presentationTime) {
        return std::nullopt;
    }
    const uint64_t presentedNanoseconds = *presentationTime;

    // The presentation timestamp is converted from the compositor's clock into steady_clock's domain with an
    // offset sampled once per drain batch, and the two clocks drift relative to each other between samples —
    // skew of tens of microseconds can land the presented time a hair before the dirty edge, which as an
    // unsigned subtraction wraps to a number that poisons every percentile after it. A present that arrives
    // within the skew clamps to zero: the frame answered the dirty edge within the same tick.
    const uint64_t dirtyToPresentNanoseconds =
        presentedNanoseconds > interval.dirtyAtNanoseconds ? presentedNanoseconds - interval.dirtyAtNanoseconds : 0;
    std::optional<uint64_t> paintNanoseconds;
    bool isHang = dirtyToPresentNanoseconds >= totalHangThresholdNanoseconds_;

    if (interval.paintStartNanoseconds.has_value() && interval.paintEndNanoseconds.has_value()) {
        paintNanoseconds = interval.paintEndNanoseconds.value() - interval.paintStartNanoseconds.value();
        isHang = isHang || paintNanoseconds.value() >= paintHangThresholdNanoseconds_;
    }

    // The compositor's own event time to the presentation that answered it, clamped the same way the dirty edge
    // is: a present inside the clock skew is a zero, not an unsigned wrap.
    std::optional<uint64_t> inputToPresentNanoseconds;
    if (interval.earliestInputNanoseconds.has_value()) {
        const uint64_t earliestInputNanoseconds = interval.earliestInputNanoseconds.value();
        inputToPresentNanoseconds =
            presentedNanoseconds > earliestInputNanoseconds ? presentedNanoseconds - earliestInputNanoseconds : 0;
    }

    ++presentedFrames_;

    if (isHang) {
        ++hangCount_;
    }

    if (dirtyToPresentNanoseconds_.size() == sampleCapacity_) {
        dirtyToPresentNanoseconds_.pop_front();
    }

    dirtyToPresentNanoseconds_.push_back(dirtyToPresentNanoseconds);

    return ClosedFrame{.dirtyToPresentNanoseconds = dirtyToPresentNanoseconds,
                       .paintNanoseconds = paintNanoseconds,
                       .isHang = isHang,
                       .inputEvents = interval.inputEvents,
                       .inputToPresentNanoseconds = inputToPresentNanoseconds};
}

FrameJournal::Summary FrameJournal::summarise() const {
    std::vector<uint64_t> sortedSamples(dirtyToPresentNanoseconds_.begin(), dirtyToPresentNanoseconds_.end());
    std::sort(sortedSamples.begin(), sortedSamples.end());

    return Summary{
        .frames = presentedFrames_,
        .hangs = hangCount_,
        .medianNanoseconds = percentileNanoseconds(sortedSamples, kMedianFraction),
        .percentile95Nanoseconds = percentileNanoseconds(sortedSamples, kPercentile95Fraction),
        .maximumNanoseconds = sortedSamples.empty() ? 0 : sortedSamples.back(),
    };
}

uint64_t FrameJournal::pendingInvalidations() const noexcept {
    return openInterval_.has_value() ? openInterval_->invalidationCount : 0;
}

std::string FrameJournal::formatClosedFrameLine(const ClosedFrame& frame) {
    std::string line = "{\"journal\":true,\"dirtyToPresentNs\":" + std::to_string(frame.dirtyToPresentNanoseconds);

    if (frame.paintNanoseconds.has_value()) {
        line += ",\"paintNs\":" + std::to_string(frame.paintNanoseconds.value());
    }

    if (frame.inputEvents > 0) {
        line += ",\"inputEvents\":" + std::to_string(frame.inputEvents);
    }

    if (frame.inputToPresentNanoseconds.has_value()) {
        line += ",\"inputToPresentNs\":" + std::to_string(frame.inputToPresentNanoseconds.value());
    }

    line += frame.isHang ? std::string(",\"hang\":true") : std::string(",\"hang\":false");

    return line + "}";
}

int64_t presentationClockOffsetNanoseconds(std::optional<uint32_t> presentationClockId,
                                           std::optional<uint64_t> presentationClockNanoseconds,
                                           uint64_t steadyClockNanoseconds) {
    if (!presentationClockId.has_value() || presentationClockId.value() == static_cast<uint32_t>(CLOCK_MONOTONIC) ||
        !presentationClockNanoseconds.has_value()) {
        return 0;
    }

    return static_cast<int64_t>(steadyClockNanoseconds) - static_cast<int64_t>(presentationClockNanoseconds.value());
}

uint64_t toSteadyClockNanoseconds(uint64_t presentationTimestampNanoseconds, int64_t offsetNanoseconds) {
    const int64_t converted = static_cast<int64_t>(presentationTimestampNanoseconds) + offsetNanoseconds;

    return converted < 0 ? 0 : static_cast<uint64_t>(converted);
}

std::string FrameJournal::formatSummaryLine(const Summary& summary) {
    return "{\"journalSummary\":true,\"frames\":" + std::to_string(summary.frames) +
           ",\"hangs\":" + std::to_string(summary.hangs) + ",\"p50Ns\":" + std::to_string(summary.medianNanoseconds) +
           ",\"p95Ns\":" + std::to_string(summary.percentile95Nanoseconds) +
           ",\"maxNs\":" + std::to_string(summary.maximumNanoseconds) + "}";
}

} // namespace react_native_linux
