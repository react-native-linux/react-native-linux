#pragma once

#include <audioapi/decoding/DecoderFactory.h>
#include <audioapi/dsp/r8brain/Resampler.hpp>
#include <audioapi/utils/AudioBuffer.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace react_native_linux {

/**
 * Another decoder's sound at another rate, exactly as long as it was. To the converter the sound goes on before its
 * first and after its last frame with that frame, because silence there would make a loop click. Threading contract:
 * one thread at a time.
 */
class AudioApiResampler final : public audioapi::decoding::AudioDecoderBackend {
public:
    AudioApiResampler(audioapi::decoding::DecoderPtr source, int sampleRate);

    std::size_t readPcmFrames(float* interleaved, std::size_t frameCount) override;
    audioapi::decoding::DecoderResult seekToTime(double seconds) override;
    void close() override;
    /** Also after a seek that failed, which ends the sound: a file source would ask a closed decoder for ever. */
    [[nodiscard]] bool isOpen() const override;

private:
    audioapi::decoding::DecoderResult restartAt(std::uint64_t frame);
    bool convertNext();

    audioapi::decoding::DecoderPtr source_;
    std::uint32_t sourceRate_;
    /** The shortest runs of frames that last equally long on both sides. */
    std::uint64_t sourceStep_;
    std::uint64_t outputStep_;

    std::unique_ptr<r8b::MultiChannelResampler> converter_;
    std::vector<float> block_;
    std::size_t blockFrames_{0};
    std::vector<float> edgeFrame_;
    std::unique_ptr<audioapi::AudioBuffer> input_;
    std::unique_ptr<audioapi::AudioBuffer> output_;
    std::size_t outputFrames_{0};
    std::size_t outputOffset_{0};

    std::uint64_t framesBeforeSound_{0};
    std::uint64_t framesToDrop_{0};
    std::uint64_t sourcePosition_{0};
    bool hasEnded_{false};
};

/** `decoder` as it is if it has that rate already or `sampleRate` is 0. Refuses a rate no converter should see. */
audioapi::decoding::CreateDecoderResult atSampleRate(audioapi::decoding::CreateDecoderResult decoder, int sampleRate);

} // namespace react_native_linux
