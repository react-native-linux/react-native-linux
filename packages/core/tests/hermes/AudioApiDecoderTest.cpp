#include "AudioApiResampler.h"

#include <algorithm>
#include <audioapi/decoding/AudioDecoding.h>
#include <audioapi/decoding/DecoderFactory.h>
#include <cmath>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#if !__has_feature(address_sanitizer) && !__has_feature(thread_sanitizer)
#define RNL_IS_FAST
#endif

namespace react_native_linux {
namespace {

using audioapi::decoding::AudioDecoderBackend;
using audioapi::decoding::CreateDecoderResult;
using audioapi::decoding::DecoderPtr;
using audioapi::decoding::EncodedMemorySource;
using audioapi::decoding::LocalFileSource;
using Samples = std::vector<float>;

/**
 * scripts/make-test-audio.ts makes the sounds. "noise" repeats nowhere, so it matches itself at one
 * position only.
 */
std::string asset(const std::string& name) { return std::string(RNL_TEST_ASSET_DIR "/rnl-test-") + name; }

std::vector<std::uint8_t> bytesOf(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

DecoderPtr open(const std::string& name, int sampleRate) {
    CreateDecoderResult result = audioapi::decoding::createDecoder(LocalFileSource{asset(name), sampleRate});
    EXPECT_TRUE(result.is_ok()) << name << ": " << (result.is_ok() ? "" : result.unwrap_err());
    return std::move(result).unwrap();
}

/** The first channel of what is left, read in pieces that fit no frame size. */
Samples readAll(AudioDecoderBackend& decoder) {
    const auto channels = static_cast<std::size_t>(decoder.outputChannels());
    Samples chunk(777 * channels);
    Samples samples;
    while (const std::size_t frames = decoder.readPcmFrames(chunk.data(), 777)) {
        for (std::size_t frame = 0; frame < frames; ++frame) {
            samples.push_back(chunk[frame * channels]);
        }
    }
    return samples;
}

Samples noise(std::size_t count, int span) {
    Samples samples;
    for (std::uint32_t state = 1; samples.size() < count;) {
        state = (state * 1103515245U + 12345U) & 0x7FFFFFFFU;
        samples.push_back(
            static_cast<float>(static_cast<int>((state >> 15U) % static_cast<unsigned>(span)) - span / 2) / 32768.0F);
    }
    return samples;
}

/** How many frames `decoded` is late, judged by 1024 frames from `start` on. */
int offsetOf(const Samples& original, const Samples& decoded, int start = 3000) {
    double best = 0;
    int offset = -9999;
    for (int lag = -1300; lag <= 1300; ++lag) {
        double likeness = 0;
        for (int index = start; index < start + 1024; ++index) {
            likeness +=
                original.at(static_cast<std::size_t>(index)) * decoded.at(static_cast<std::size_t>(index + lag));
        }
        if (likeness > best) {
            best = likeness;
            offset = lag;
        }
    }
    return offset;
}

float largestDifference(const Samples& left, const Samples& right) {
    EXPECT_EQ(left.size(), right.size());
    float largest = 0;
    for (std::size_t index = 0; index < std::min(left.size(), right.size()); ++index) {
        largest = std::max(largest, std::abs(left[index] - right[index]));
    }
    return largest;
}

std::string problemOf(const CreateDecoderResult& result) { return result.is_ok() ? "" : result.unwrap_err(); }

std::string nameOf(const ::testing::TestParamInfo<const char*>& info) {
    std::string name = info.param;
    std::ranges::replace_if(name, [](char character) { return std::isalnum(character) == 0; }, '_');
    return name;
}

class AudioApiPositionTest : public ::testing::TestWithParam<const char*> {};

/** Fedora and Ubuntu ship fdk-aac without HE-AAC, which then has to say so. */
bool isRefusedHeAac(const std::string& name) {
    return name == "noise-he.m4a" &&
           problemOf(audioapi::decoding::createDecoder(LocalFileSource{asset(name), 0})) ==
               "Cannot decode: HE-AAC, which this system's fdk-aac is built without. Install the complete library "
               "or convert the file to AAC-LC";
}

TEST_P(AudioApiPositionTest, StartsAndEndsWithTheOriginal) {
    if (isRefusedHeAac(GetParam())) {
        GTEST_SKIP() << "the installed fdk-aac is built without HE-AAC";
    }
    for (const int rate : {0, 44100, 48000}) {
        const std::size_t length = rate == 48000 ? 9600 : 8820;
        const Samples original = rate == 48000 ? readAll(*open("noise.flac", rate)) : noise(8820, 16384);
        const DecoderPtr decoder = open(GetParam(), rate);
        EXPECT_EQ(decoder->getTotalPcmFrameCount(), length);
        EXPECT_FLOAT_EQ(decoder->getDurationInSeconds(), 0.2F);
        const Samples samples = readAll(*decoder);
        ASSERT_EQ(samples.size(), length) << rate;
        EXPECT_EQ(offsetOf(original, samples), 0) << rate;

        const DecoderPtr fromMemory =
            audioapi::decoding::createDecoder(EncodedMemorySource{bytesOf(asset(GetParam())), rate}).unwrap();
        EXPECT_EQ(readAll(*fromMemory), samples);
    }
}

INSTANTIATE_TEST_SUITE_P(Formats, AudioApiPositionTest,
                         ::testing::Values("noise.m4a", "noise-edit.m4a", "noise-he.m4a", "noise-cbr.mp3",
                                           "noise-vbr.mp3", "noise.flac"),
                         nameOf);

TEST(AudioApiDecoderTest, KeepsEverySampleOfAFlac) {
    EXPECT_EQ(readAll(*open("noise.flac", 0)), noise(8820, 16384));
    EXPECT_EQ(readAll(*open("noise-8821.flac", 48000)).size(), 9601U);
}

/** FFmpeg wrote the length of these 900 frames as 20 ms, which are 882. */
TEST(AudioApiDecoderTest, KeepsTheFramesAnEditRoundsAway) { EXPECT_EQ(readAll(*open("tiny.m4a", 0)).size(), 900U); }

TEST(AudioApiDecoderTest, KeepsTheOrderOfSixChannels) {
    const DecoderPtr decoder = open("surround.m4a", 0);
    ASSERT_EQ(decoder->outputChannels(), 6);
    Samples samples(9600 * 6);
    ASSERT_EQ(decoder->readPcmFrames(samples.data(), 9600), 9600U);
    const std::vector<int> frequencies{500, 1000, 1500, 60, 2000, 2500};
    for (std::size_t channel = 0; channel < 6; ++channel) {
        int crossings = 0;
        for (std::size_t frame = 2401; frame < 7201; ++frame) {
            crossings += samples[(frame - 1) * 6 + channel] < 0 && samples[frame * 6 + channel] >= 0 ? 1 : 0;
        }
        EXPECT_NEAR(crossings * 10, frequencies[channel], 10) << channel;
    }
}

class AudioApiLoopTest : public ::testing::TestWithParam<const char*> {};

/** The tone has whole periods and starts at its peak. */
TEST_P(AudioApiLoopTest, HasNoStepAtItsSeam) {
    const Samples own = readAll(*open(GetParam(), 0));
    const Samples resampled = readAll(*open(GetParam(), 48000));
    ASSERT_EQ(own.size(), 4410U);
    ASSERT_EQ(resampled.size(), 4800U);
    EXPECT_LT(std::abs(own.front() - own.back()), 0.04F);
    EXPECT_LT(std::abs(resampled.front() - resampled.back()), std::abs(own.front() - own.back()) + 0.01F);
}

INSTANTIATE_TEST_SUITE_P(Formats, AudioApiLoopTest, ::testing::Values("loop.m4a", "loop.mp3", "loop.flac"), nameOf);

class AudioApiSeekTest : public ::testing::TestWithParam<const char*> {};

TEST_P(AudioApiSeekTest, GoesOnAsIfItHadDecodedStraightThrough) {
    for (const int rate : {0, 48000}) {
        const DecoderPtr decoder = open(GetParam(), rate);
        const Samples straight = readAll(*decoder);
        const double actualRate = decoder->outputSampleRate();
        const std::size_t length = straight.size();
        for (const std::size_t frame : {length, length - 100, std::size_t{0}, length / 2, std::size_t{1}, length * 2}) {
            ASSERT_TRUE(decoder->seekToTime(static_cast<double>(frame) / actualRate).is_ok());
            const std::size_t target = std::min(frame, length);
            EXPECT_NEAR(decoder->getCurrentPositionInSeconds(), static_cast<double>(target) / actualRate, 1e-6);
            EXPECT_LE(largestDifference({straight.begin() + static_cast<std::ptrdiff_t>(target), straight.end()},
                                        readAll(*decoder)),
                      rate == 0 ? 0.0F : 1e-4F)
                << frame << " at " << rate;
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Formats, AudioApiSeekTest,
                         ::testing::Values("noise.m4a", "noise-edit.m4a", "noise-cbr.mp3", "noise-vbr.mp3",
                                           "noise.flac", "noise-192k.flac"),
                         nameOf);

/** Its treble may come back later than its bass, so only the position is exact. */
TEST(AudioApiDecoderTest, SeeksInHeAac) {
    if (isRefusedHeAac("noise-he.m4a")) {
        GTEST_SKIP() << "the installed fdk-aac is built without HE-AAC";
    }
    const DecoderPtr decoder = open("noise-he.m4a", 0);
    ASSERT_TRUE(decoder->seekToTime(4410 / 44100.0).is_ok());
    const Samples rest = readAll(*decoder);
    ASSERT_EQ(rest.size(), 4410U);
    const Samples original = noise(8820, 16384);
    EXPECT_EQ(offsetOf({original.begin() + 4410, original.end()}, rest, 1500), 0);
}

/** One change or cut at a time in files of two or three coded frames, each decoded to its end. */
class AudioApiDamageTest : public ::testing::TestWithParam<const char*> {};

TEST_P(AudioApiDamageTest, NeverCrashes) {
    const std::vector<std::uint8_t> original = bytesOf(asset(GetParam()));
    const auto decode = [](std::vector<std::uint8_t> bytes) {
        const CreateDecoderResult result =
            audioapi::decoding::createDecoder(EncodedMemorySource{std::move(bytes), 48000});
        return result.is_ok() ? readAll(*result.unwrap()).size() : 0;
    };
    ASSERT_GT(decode(original), 0U);
    for (std::size_t position = 0; position < original.size(); ++position) {
        std::vector<std::uint8_t> changed = original;
        changed[position] ^= 0xFF;
        EXPECT_LT(decode(changed), std::size_t{1} << 24U);
        decode({original.begin(), original.begin() + static_cast<std::ptrdiff_t>(position)});
    }
}

INSTANTIATE_TEST_SUITE_P(Formats, AudioApiDamageTest, ::testing::Values("tiny.m4a", "tiny.mp3", "tiny.flac"), nameOf);

TEST(AudioApiDecoderTest, KeepsTheLengthOverADamagedUnit) {
    std::vector<std::uint8_t> bytes = bytesOf(asset("noise.m4a"));
    const auto media = std::search(bytes.begin(), bytes.end(), std::begin("mdat"), std::end("mdat") - 1);
    std::fill_n(media + 700, 300, std::uint8_t{0xFF});
    const DecoderPtr decoder = audioapi::decoding::createDecoder(EncodedMemorySource{bytes, 0}).unwrap();
    const Samples samples = readAll(*decoder);
    ASSERT_EQ(samples.size(), 8820U);
    EXPECT_EQ(offsetOf(noise(8820, 16384), samples, 6400), 0);
}

std::vector<std::uint8_t> text(const std::string& value) { return {value.begin(), value.end()}; }

std::vector<std::uint8_t> replaced(const std::string& name, const std::string& from, const std::string& to) {
    std::vector<std::uint8_t> bytes = bytesOf(asset(name));
    std::ranges::copy(to, std::search(bytes.begin(), bytes.end(), from.begin(), from.end()));
    return bytes;
}

struct RefusedCase {
    const char* name;
    std::vector<std::uint8_t> bytes;
    const char* problem;
};

class AudioApiRefusalTest : public ::testing::TestWithParam<RefusedCase> {};

TEST_P(AudioApiRefusalTest, NamesTheProblem) {
    EXPECT_EQ(problemOf(audioapi::decoding::createDecoder(EncodedMemorySource{GetParam().bytes, 48000})),
              GetParam().problem);
}

/** A FLAC keeps its rate in 20 bits behind 18 bytes. */
std::vector<std::uint8_t> flacWithOneHertz() {
    std::vector<std::uint8_t> bytes = bytesOf(asset("tiny.flac"));
    bytes[18] = 0;
    bytes[19] = 0;
    bytes[20] = static_cast<std::uint8_t>(0x10U | (bytes[20] & 0x0FU));
    return bytes;
}

std::string littleEndian(std::uint32_t value) {
    return {static_cast<char>(value), static_cast<char>(value >> 8U), static_cast<char>(value >> 16U),
            static_cast<char>(value >> 24U)};
}

/** Mono, 8 bits. */
std::vector<std::uint8_t> wave(std::uint32_t rate, std::uint32_t claimedFrames, std::size_t frames) {
    using std::string_literals::operator""s;
    return text("RIFF"s + littleEndian(36 + claimedFrames) + "WAVEfmt \x10\0\0\0\1\0\1\0"s + littleEndian(rate) +
                littleEndian(rate) + "\1\0\x08\0data"s + littleEndian(claimedFrames) + std::string(frames, '\x90'));
}

INSTANTIATE_TEST_SUITE_P(
    Inputs, AudioApiRefusalTest,
    ::testing::Values(
        RefusedCase{"Ogg", text("OggS and more"), "Cannot decode this on Linux: Ogg"},
        RefusedCase{"Hls", text("#EXTM3U\n"), "Cannot decode this on Linux: HLS"},
        RefusedCase{"Adts", text("\xFF\xF1 and more"), "Cannot decode this on Linux: ADTS"},
        RefusedCase{"Alac", replaced("noise.m4a", "mp4a", "alac"), "Cannot decode: MP4 sound of type alac"},
        RefusedCase{"Encrypted", replaced("noise.m4a", "mp4a", "enca"), "Cannot decode: MP4 sound of type enca"},
        RefusedCase{"WaveOfOneHertz", wave(1, 4, 4), "Cannot decode: a sample rate of 1 Hz"},
        RefusedCase{"FlacOfOneHertz", flacWithOneHertz(), "Cannot decode: a sample rate of 1 Hz"},
        RefusedCase{"Junk", text(std::string(4096, 'x')),
                    "Cannot decode encoded memory: unsupported or invalid audio format"}),
    [](const auto& info) { return std::string(info.param.name); });

#ifdef RNL_IS_FAST
/** 350 seconds at 3 kHz are a megabyte, and a gigabyte at 768 kHz. That takes the sanitizers too long. */
TEST(AudioApiDecoderTest, RefusesToFillTheMemory) {
    const std::vector<std::uint8_t> sound = wave(3000, 0x1005F0, 0x1005F0);
    const auto result = audioapi::audiodecoding::decodeWithMemoryBlock(sound.data(), sound.size(), 768000);
    ASSERT_TRUE(result.is_err());
    EXPECT_EQ(result.unwrap_err(), "Cannot decode: too long to decode into memory");
}
#endif

TEST(AudioApiDecoderTest, EndsWhereAShortenedWaveEnds) {
    const auto read = [](std::size_t frames) {
        const DecoderPtr decoder =
            audioapi::decoding::createDecoder(EncodedMemorySource{wave(24000, 1000, frames), 48000}).unwrap();
        return std::pair{readAll(*decoder).size(), readAll(*decoder).size()};
    };
    EXPECT_EQ(read(600), (std::pair<std::size_t, std::size_t>{1200, 0}));
    EXPECT_EQ(read(0), (std::pair<std::size_t, std::size_t>{0, 0}));
}

/** Seeks once, when the resampler starts. */
class SourceThatSeeksOnce final : public audioapi::decoding::AudioDecoderBackend {
public:
    SourceThatSeeksOnce() {
        outputChannels_ = 1;
        outputSampleRate_ = 24000;
        totalPcmFrames_ = 24000;
    }

    std::size_t readPcmFrames(float* interleaved, std::size_t frameCount) override {
        std::fill_n(interleaved, frameCount, 0.5F);
        return frameCount;
    }

    audioapi::decoding::DecoderResult seekToTime(double /*seconds*/) override {
        if (std::exchange(hasStarted_, true)) {
            return audioapi::Err("gone");
        }
        return audioapi::Ok(audioapi::None);
    }

    void close() override {}

    [[nodiscard]] bool isOpen() const override { return true; }

private:
    bool hasStarted_{false};
};

/** An open decoder without sound is at its end, which a file source ends with. A closed one it would ask forever. */
TEST(AudioApiDecoderTest, IsSilentButOpenAfterAFailedSeek) {
    const DecoderPtr decoder =
        atSampleRate(audioapi::Ok(DecoderPtr(std::make_unique<SourceThatSeeksOnce>())), 48000).unwrap();
    Samples samples(1000);
    ASSERT_EQ(decoder->readPcmFrames(samples.data(), samples.size()), samples.size());
    EXPECT_TRUE(decoder->seekToTime(0.5).is_err());
    EXPECT_EQ(decoder->readPcmFrames(samples.data(), samples.size()), 0U);
    EXPECT_TRUE(decoder->isOpen());
}

TEST(AudioApiDecoderTest, RefusesARateAboveTheConverters) {
    EXPECT_EQ(problemOf(audioapi::decoding::createDecoder(LocalFileSource{asset("tiny.flac"), 768001})),
              "Cannot decode: a sample rate of 768001 Hz");
}

/** A skip of 2^64 + 25184 frames at the file's rate, within 100000 units that last as long as they can. */
TEST(AudioApiDecoderTest, RefusesASkipThatOverflows) {
    using std::string_literals::operator""s;
    std::vector<std::uint8_t> bytes = bytesOf(asset("noise.m4a"));
    const auto overwrite = [&bytes](const std::string& name, std::ptrdiff_t offset, const std::string& value) {
        std::ranges::copy(value, std::search(bytes.begin(), bytes.end(), name.begin(), name.end()) + offset);
    };
    const std::string units = "\0\1\x86\xA0"s;
    overwrite("mdhd", 16, "\0\0\0\1"s);
    overwrite("stts", 12, units + "\xFF\xFF\xFF\xFF");
    overwrite("stsc", 16, units);
    overwrite("stsz", 8, "\0\0\0\4"s + units);
    overwrite(" 00000000 00000840", 0, " 0 17C6F8C751F18 0 1                        ");
    bytes.resize(bytes.size() + 400000);
    EXPECT_EQ(problemOf(audioapi::decoding::createDecoder(EncodedMemorySource{bytes, 0})),
              "Cannot decode: MP4 file without sound");
}

TEST(AudioApiDecoderTest, RefusesADirectory) {
    EXPECT_EQ(problemOf(audioapi::decoding::createDecoder(LocalFileSource{"/tmp", 0})),
              "Cannot decode this on Linux: directory or device");
}

} // namespace
} // namespace react_native_linux
