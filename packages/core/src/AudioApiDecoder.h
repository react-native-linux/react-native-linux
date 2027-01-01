#pragma once

#include "AudioApiMp4.h"

#include <audioapi/decoding/DecoderFactory.h>
#include <audioapi/decoding/backends/OsDecoderBase.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct AAC_DECODER_INSTANCE;

namespace react_native_linux {

/**
 * The package's operating-system decoder on Linux: AAC in MP4 files, through the system's fdk-aac. It delivers the
 * file's own rate. Threading contract: one thread at a time.
 */
class AudioApiDecoder final : public audioapi::decoding::OsDecoderBase {
public:
    /** What kind of file it is, by its first bytes. Empty for one that is miniaudio's to try. */
    static std::string recognises(const audioapi::decoding::LocalFileSource& source);
    static std::string recognises(const audioapi::decoding::EncodedMemorySource& source);

    AudioApiDecoder() = default;
    ~AudioApiDecoder() override;
    DELETE_COPY_AND_MOVE(AudioApiDecoder);

    audioapi::decoding::DecoderResult open(const audioapi::decoding::LocalFileSource& source);
    audioapi::decoding::DecoderResult open(const audioapi::decoding::EncodedMemorySource& source);

    std::size_t readPcmFrames(float* interleaved, std::size_t frameCount) override;
    audioapi::decoding::DecoderResult seekToTime(double seconds) override;

private:
    struct CloseDecoder {
        void operator()(AAC_DECODER_INSTANCE* decoder) const noexcept;
    };

    std::string openInput(const std::string& kind, AudioInput input, std::uint64_t size);
    std::string prepare(Mp4Audio audio);
    bool decodeUnit(const Mp4Unit& unit);
    bool decodeNext();
    void restartAt(std::size_t unit);
    void releaseImpl() override;

    AudioInput input_;
    std::vector<Mp4Unit> units_;
    std::unique_ptr<AAC_DECODER_INSTANCE, CloseDecoder> decoder_;
    std::vector<std::uint8_t> encoded_;
    std::vector<std::int16_t> decoded_;

    std::size_t framesPerUnit_{0};
    std::size_t drainedUnits_{0};
    /** Where the sound starts in what the decoder gives. */
    std::uint64_t start_{0};
    /** `decoded_` holds the unit before this one. */
    std::size_t nextUnit_{0};
    bool hasDecoded_{false};
    unsigned nextFlags_{0};
};

} // namespace react_native_linux
