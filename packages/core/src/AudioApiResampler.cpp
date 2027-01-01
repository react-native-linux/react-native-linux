#include "AudioApiResampler.h"

#include "AudioApiMp4.h"

#include <algorithm>
#include <cmath>
#include <new>
#include <numeric>
#include <string>
#include <utility>

namespace react_native_linux {
namespace {

using audioapi::Err;
using audioapi::Ok;
using audioapi::decoding::CreateDecoderResult;
using audioapi::decoding::DecoderPtr;
using audioapi::decoding::DecoderResult;

constexpr int kBlockFrames = 2048;
constexpr std::uint64_t kSettlingFrames = 512;
constexpr int kMinimumRate = 3000;
constexpr int kMaximumRate = 768000;
constexpr double kFarthestSeek = 1ULL << 40U;

std::uint64_t roundUpToMultiple(std::uint64_t value, std::uint64_t step) { return (value + step - 1) / step * step; }

} // namespace

AudioApiResampler::AudioApiResampler(DecoderPtr source, int sampleRate)
    : source_(std::move(source)), sourceRate_(static_cast<std::uint32_t>(source_->outputSampleRate())) {
    const auto rate = static_cast<std::uint32_t>(sampleRate);
    const std::uint32_t divisor = std::gcd(sourceRate_, rate);
    sourceStep_ = sourceRate_ / divisor;
    outputStep_ = rate / divisor;
    outputChannels_ = source_->outputChannels();
    outputSampleRate_ = sampleRate;
    totalPcmFrames_ = scaleRounded(source_->getTotalPcmFrameCount(), sourceRate_, rate);
    block_.resize(std::size_t{kBlockFrames} * static_cast<std::size_t>(outputChannels_));
    input_ = std::make_unique<audioapi::AudioBuffer>(kBlockFrames, outputChannels_, static_cast<float>(sourceRate_));
    edgeFrame_.reserve(static_cast<std::size_t>(outputChannels_));
}

DecoderResult AudioApiResampler::restartAt(std::uint64_t frame) {
    converter_.reset();
    outputFrames_ = 0;
    outputOffset_ = 0;
    try {
        converter_ =
            std::make_unique<r8b::MultiChannelResampler>(sourceRate_, outputSampleRate_, outputChannels_, kBlockFrames);
        output_ = std::make_unique<audioapi::AudioBuffer>(static_cast<std::size_t>(converter_->getMaxOutLen()),
                                                          outputChannels_, static_cast<float>(outputSampleRate_));
    } catch (const std::bad_alloc&) {
        converter_.reset();
        return Err("Cannot decode: out of memory");
    }

    const std::uint64_t settling = roundUpToMultiple(
        scaleRounded(kSettlingFrames, std::min(sourceRate_, static_cast<std::uint32_t>(outputSampleRate_)),
                     sourceRate_),
        sourceStep_);
    const std::uint64_t target = frame / outputStep_ * sourceStep_;
    framesBeforeSound_ = settling - std::min(settling, target);
    sourcePosition_ = target - std::min(settling, target);
    framesToDrop_ = frame % outputStep_ + settling / sourceStep_ * outputStep_;
    framePosition_ = static_cast<std::int64_t>(frame);
    blockFrames_ = 0;
    edgeFrame_.clear();
    hasEnded_ = false;
    return source_->seekToTime(static_cast<double>(sourcePosition_) / sourceRate_);
}

/** Feeds the converter once, which may give nothing yet. False if the source has no frame at all. */
bool AudioApiResampler::convertNext() {
    const auto channels = static_cast<std::size_t>(outputChannels_);
    if (blockFrames_ == 0 && !hasEnded_) {
        blockFrames_ = source_->readPcmFrames(block_.data(), kBlockFrames);
        sourcePosition_ += blockFrames_;
        hasEnded_ = blockFrames_ == 0;
        if (edgeFrame_.empty()) {
            if (hasEnded_) {
                return false;
            }
            edgeFrame_.assign(block_.begin(), block_.begin() + outputChannels_);
        }
    }

    std::size_t frames = kBlockFrames;
    if (framesBeforeSound_ > 0 || hasEnded_) {
        if (!hasEnded_) {
            frames = std::min<std::uint64_t>(framesBeforeSound_, kBlockFrames);
            framesBeforeSound_ -= frames;
        }
        for (std::size_t channel = 0; channel < channels; ++channel) {
            std::fill_n(input_->getChannel(channel)->begin(), frames, edgeFrame_[channel]);
        }
    } else {
        frames = std::exchange(blockFrames_, 0);
        input_->deinterleaveFrom(block_.data(), 0, frames);
        std::copy_n(block_.begin() + static_cast<std::ptrdiff_t>((frames - 1) * channels), channels,
                    edgeFrame_.begin());
    }

    outputFrames_ = static_cast<std::size_t>(converter_->process(*input_, static_cast<int>(frames), *output_));
    outputOffset_ = std::min<std::uint64_t>(framesToDrop_, outputFrames_);
    framesToDrop_ -= outputOffset_;
    return true;
}

std::size_t AudioApiResampler::readPcmFrames(float* interleaved, std::size_t frameCount) {
    if (!isOpen() || interleaved == nullptr) {
        return 0;
    }
    const auto channels = static_cast<std::size_t>(outputChannels_);
    std::size_t done = 0;
    while (done < frameCount) {
        if (outputOffset_ == outputFrames_) {
            if (!convertNext()) {
                break;
            }
            continue;
        }
        std::size_t count = std::min(outputFrames_ - outputOffset_, frameCount - done);
        if (hasEnded_) {
            const std::uint64_t length =
                scaleRounded(sourcePosition_, sourceRate_, static_cast<std::uint32_t>(outputSampleRate_));
            const auto position = static_cast<std::uint64_t>(framePosition_);
            count = std::min<std::uint64_t>(count, length - std::min(length, position));
            if (count == 0) {
                break;
            }
        }
        for (std::size_t channel = 0; channel < channels; ++channel) {
            const float* const samples = output_->getChannel(channel)->begin() + outputOffset_;
            for (std::size_t frame = 0; frame < count; ++frame) {
                interleaved[(done + frame) * channels + channel] = samples[frame];
            }
        }
        done += count;
        outputOffset_ += count;
        framePosition_ += static_cast<std::int64_t>(count);
    }
    return done;
}

DecoderResult AudioApiResampler::seekToTime(double seconds) {
    if (!source_->isOpen() || !std::isfinite(seconds)) {
        return Err("Cannot seek");
    }
    const double end = totalPcmFrames_ > 0 ? static_cast<double>(totalPcmFrames_) : kFarthestSeek;
    return restartAt(static_cast<std::uint64_t>(std::llround(std::clamp(seconds * outputSampleRate_, 0.0, end))));
}

void AudioApiResampler::setPreferThroughput(bool preferThroughput) { source_->setPreferThroughput(preferThroughput); }

void AudioApiResampler::close() {
    source_->close();
    converter_.reset();
    resetOpenMetadata();
}

bool AudioApiResampler::isOpen() const { return converter_ != nullptr; }

CreateDecoderResult atSampleRate(CreateDecoderResult decoder, int sampleRate) {
    if (decoder.is_err()) {
        return decoder;
    }
    DecoderPtr source = std::move(decoder).unwrap();
    const int sourceRate = source->outputSampleRate();
    for (const int rate : {sourceRate, sampleRate == 0 ? sourceRate : sampleRate}) {
        if (rate < kMinimumRate || rate > kMaximumRate) {
            return Err("Cannot decode: a sample rate of " + std::to_string(rate) + " Hz");
        }
    }
    if (sampleRate == 0 || sampleRate == sourceRate) {
        return Ok(std::move(source));
    }
    try {
        auto resampler = std::make_unique<AudioApiResampler>(std::move(source), sampleRate);
        if (const DecoderResult started = resampler->seekToTime(0); started.is_err()) {
            return Err(started.unwrap_err());
        }
        return Ok(DecoderPtr(std::move(resampler)));
    } catch (const std::bad_alloc&) {
        return Err("Cannot decode: out of memory");
    }
}

} // namespace react_native_linux
