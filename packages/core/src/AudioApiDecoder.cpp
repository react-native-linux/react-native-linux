#include "AudioApiDecoder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <fdk-aac/aacdecoder_lib.h>
#include <new>
#include <span>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace react_native_linux {
namespace {

using audioapi::Err;
using audioapi::Ok;
using audioapi::decoding::DecoderResult;
using audioapi::decoding::EncodedMemorySource;
using audioapi::decoding::LocalFileSource;

static_assert(sizeof(INT_PCM) == sizeof(std::int16_t));

constexpr std::size_t kMaximumSamplesPerUnit = std::size_t{8} * 2048;
constexpr std::size_t kUnitsBeforeSeekTarget = 2;
constexpr int kUsac = 42;
constexpr const char* kMp4 = "MP4";
constexpr const char* kOutOfMemory = "Cannot decode: out of memory";

std::shared_ptr<const int> openFile(const std::string& path) {
    return {new int(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK)), [](const int* file) {
                if (*file >= 0) {
                    ::close(*file);
                }
                delete file;
            }};
}

bool readFully(int file, std::uint64_t offset, std::span<std::uint8_t> destination) {
    while (!destination.empty()) {
        const ssize_t count = ::pread(file, destination.data(), destination.size(), static_cast<off_t>(offset));
        if (count <= 0) {
            return false;
        }
        offset += static_cast<std::uint64_t>(count);
        destination = destination.subspan(static_cast<std::size_t>(count));
    }
    return true;
}

/** Empty for what is miniaudio's to try. */
std::string kindOf(std::string_view start) {
    if (start.size() >= 8 && start.substr(4, 4) == "ftyp") {
        return kMp4;
    }
    if (start.starts_with("OggS")) {
        return "Ogg";
    }
    if (start.starts_with("#EXTM3U")) {
        return "HLS";
    }
    // An MPEG frame header whose layer is zero, which no MP3 has.
    if (start.size() >= 2 && start[0] == '\xFF' && (start[1] & '\xF6') == '\xF0') {
        return "ADTS";
    }
    return {};
}

} // namespace

AudioApiDecoder::~AudioApiDecoder() { close(); }

void AudioApiDecoder::CloseDecoder::operator()(AAC_DECODER_INSTANCE* decoder) const noexcept {
    ::aacDecoder_Close(decoder);
}

void AudioApiDecoder::releaseImpl() {
    decoder_.reset();
    input_ = nullptr;
    units_ = {};
}

DecoderResult AudioApiDecoder::open(const LocalFileSource& source) try {
    const std::shared_ptr<const int> file = openFile(source.path);

    struct stat status {};

    if (*file < 0 || ::fstat(*file, &status) != 0) {
        return Err(std::string());
    }
    if (!S_ISREG(status.st_mode)) {
        return Err("Cannot decode this on Linux: directory or device");
    }
    return openInput([file](std::uint64_t offset,
                            std::span<std::uint8_t> destination) { return readFully(*file, offset, destination); },
                     static_cast<std::uint64_t>(status.st_size));
} catch (const std::bad_alloc&) {

    return Err(kOutOfMemory);
}

DecoderResult AudioApiDecoder::open(const EncodedMemorySource& source) try {
    const auto data = std::make_shared<const std::vector<std::uint8_t>>(source.data);
    return openInput(
        [data](std::uint64_t offset, std::span<std::uint8_t> destination) {
            if (offset > data->size() || destination.size() > data->size() - offset) {
                return false;
            }
            std::memcpy(destination.data(), data->data() + offset, destination.size());
            return true;
        },
        data->size());
} catch (const std::bad_alloc&) {

    return Err(kOutOfMemory);
}

DecoderResult AudioApiDecoder::openInput(AudioInput input, std::uint64_t size) {
    close();
    std::string start(std::min<std::uint64_t>(size, 8), '\0');
    if (!input(0, {reinterpret_cast<std::uint8_t*>(start.data()), start.size()})) {
        return Err(std::string());
    }
    if (const std::string kind = kindOf(start); kind != kMp4) {
        return Err(kind.empty() ? kind : "Cannot decode this on Linux: " + kind);
    }
    std::variant<Mp4Audio, std::string> audio = readMp4Audio(input, size);
    if (const std::string* problem = std::get_if<std::string>(&audio)) {
        return Err("Cannot decode: " + *problem);
    }
    input_ = std::move(input);
    encoded_.resize(kMaximumUnitSize);
    decoded_.resize(kMaximumSamplesPerUnit);
    std::string problem = prepare(std::get<Mp4Audio>(std::move(audio)));
    open_ = problem.empty();
    if (!open_) {
        return Err(std::move(problem));
    }
    return Ok(audioapi::None);
}

/** Decodes up to the first good unit, because only the decoder's output says the rate and the channels. */
std::string AudioApiDecoder::prepare(Mp4Audio audio) {
    units_ = std::move(audio.units);
    decoder_.reset(::aacDecoder_Open(TT_MP4_RAW, 1));
    UCHAR* configuration = audio.decoderConfig.data();
    const UINT configurationSize = static_cast<UINT>(audio.decoderConfig.size());
    if (!decoder_ || ::aacDecoder_ConfigRaw(decoder_.get(), &configuration, &configurationSize) != AAC_DEC_OK) {
        return "Cannot decode: AAC of a kind the installed fdk-aac does not support";
    }
    const CStreamInfo& stream = *::aacDecoder_GetStreamInfo(decoder_.get());
    if (stream.aot == kUsac) {
        return "Cannot decode: xHE-AAC";
    }
    ::aacDecoder_SetParam(decoder_.get(), AAC_PCM_LIMITER_ENABLE, 0);
    // By default it changes the loudness of files that carry one, which can clip without the limiter.
    ::aacDecoder_SetParam(decoder_.get(), AAC_DRC_REFERENCE_LEVEL, -1);
    // The default method delays the sound by a frame.
    ::aacDecoder_SetParam(decoder_.get(), AAC_CONCEAL_METHOD, 1);

    if (std::ranges::none_of(units_, [this](const Mp4Unit& unit) { return decodeUnit(unit); })) {
        return "Cannot decode: no AAC unit is intact";
    }
    // Fedora and Ubuntu ship fdk-aac without HE-AAC. It then gives half the rate and no treble, and reports no error.
    if (stream.sampleRate < stream.extSamplingRate) {
        return "Cannot decode: HE-AAC, which this system's fdk-aac is built without. Install the complete library "
               "or convert the file to AAC-LC";
    }
    outputChannels_ = stream.numChannels;
    outputSampleRate_ = stream.sampleRate;
    framesPerUnit_ = static_cast<std::size_t>(stream.frameSize);
    drainedUnits_ = (stream.outputDelay + framesPerUnit_ - 1) / framesPerUnit_ + 1;

    const auto rate = static_cast<std::uint32_t>(outputSampleRate_);
    const std::uint64_t skipped = scaleRounded(audio.skip.ticks, audio.skip.timescale, rate);
    const std::uint64_t decoded = units_.size() * framesPerUnit_;
    if (skipped >= decoded) {
        return "Cannot decode: MP4 file without sound";
    }
    start_ = skipped + stream.outputDelay;
    totalPcmFrames_ = std::min(scaleRounded(audio.length.ticks, audio.length.timescale, rate), decoded - skipped);
    restartAt(0);
    return {};
}

/** True if `decoded_` holds the unit's sound. */
bool AudioApiDecoder::decodeUnit(const Mp4Unit& unit) {
    const unsigned flags = std::exchange(nextFlags_, 0U);
    UCHAR* data = encoded_.data();
    const UINT size = unit.size;
    UINT left = size;
    if (input_(unit.offset, std::span(encoded_).first(size)) &&
        ::aacDecoder_Fill(decoder_.get(), &data, &size, &left) == AAC_DEC_OK && left == 0 &&
        ::aacDecoder_DecodeFrame(decoder_.get(), decoded_.data(), static_cast<INT>(decoded_.size()), flags) ==
            AAC_DEC_OK) {
        return true;
    }
    ::aacDecoder_SetParam(decoder_.get(), AAC_TPDEC_CLEAR_BUFFER, 1);
    return false;
}

/** A damaged unit becomes silence. False at the end, which is also where the format changes. */
bool AudioApiDecoder::decodeNext() {
    if (nextUnit_ >= units_.size() + drainedUnits_) {
        return false;
    }
    bool isGood = false;
    if (nextUnit_ < units_.size()) {
        isGood = decodeUnit(units_[nextUnit_]);
    } else if (::aacDecoder_DecodeFrame(decoder_.get(), decoded_.data(), static_cast<INT>(decoded_.size()),
                                        AACDEC_FLUSH) != AAC_DEC_OK) {
        return false;
    } else {
        isGood = true;
    }
    const CStreamInfo& stream = *::aacDecoder_GetStreamInfo(decoder_.get());
    if (!isGood) {
        std::ranges::fill(decoded_, std::int16_t{0});
    } else if (stream.sampleRate != outputSampleRate_ || stream.numChannels != outputChannels_ ||
               static_cast<std::size_t>(stream.frameSize) != framesPerUnit_) {
        nextUnit_ = units_.size() + drainedUnits_;
        hasDecoded_ = false;
        return false;
    }
    ++nextUnit_;
    hasDecoded_ = true;
    return true;
}

void AudioApiDecoder::restartAt(std::size_t unit) {
    nextUnit_ = unit;
    hasDecoded_ = false;
    nextFlags_ = AACDEC_CLRHIST;
    ::aacDecoder_SetParam(decoder_.get(), AAC_TPDEC_CLEAR_BUFFER, 1);
}

std::size_t AudioApiDecoder::readPcmFrames(float* interleaved, std::size_t frameCount) {
    if (!open_ || interleaved == nullptr) {
        return 0;
    }
    const auto channels = static_cast<std::size_t>(outputChannels_);
    const std::size_t wanted = std::min(frameCount, totalPcmFrames_ - static_cast<std::size_t>(framePosition_));
    std::size_t done = 0;
    while (done < wanted) {
        const std::uint64_t position = start_ + static_cast<std::uint64_t>(framePosition_);
        if (!hasDecoded_ || position >= nextUnit_ * framesPerUnit_) {
            if (!decodeNext()) {
                break;
            }
            continue;
        }
        const std::size_t offset = position - (nextUnit_ - 1) * framesPerUnit_;
        const std::size_t count = std::min(framesPerUnit_ - offset, wanted - done);
        std::transform(decoded_.begin() + static_cast<std::ptrdiff_t>(offset * channels),
                       decoded_.begin() + static_cast<std::ptrdiff_t>((offset + count) * channels),
                       interleaved + done * channels,
                       [](std::int16_t sample) { return static_cast<float>(sample) / 32768.0F; });
        done += count;
        framePosition_ += static_cast<std::int64_t>(count);
    }
    return done;
}

DecoderResult AudioApiDecoder::seekToTime(double seconds) {
    if (!open_ || !std::isfinite(seconds)) {
        return Err("Cannot seek");
    }
    const double end = static_cast<double>(totalPcmFrames_);
    framePosition_ = std::llround(std::clamp(seconds * outputSampleRate_, 0.0, end));
    const std::size_t unit = (start_ + static_cast<std::uint64_t>(framePosition_)) / framesPerUnit_;
    restartAt(unit - std::min(unit, kUnitsBeforeSeekTarget));
    return Ok(audioapi::None);
}

} // namespace react_native_linux
