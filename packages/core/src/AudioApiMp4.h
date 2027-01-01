#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace react_native_linux {

/** Fills `destination` from `offset`, or answers false. */
using AudioInput = std::function<bool(std::uint64_t offset, std::span<std::uint8_t> destination)>;

/** More than any valid AAC frame of 8 channels, and less than fdk-aac takes at once. */
inline constexpr std::uint32_t kMaximumUnitSize = 8192;

struct Mp4Unit {
    std::uint64_t offset;
    std::uint32_t size;
};

struct Mp4Time {
    std::uint64_t ticks;
    std::uint32_t timescale;
};

/** The first sound track of an MP4 file, always AAC: what to decode, and which part of the output is the sound. */
struct Mp4Audio {
    std::vector<std::uint8_t> decoderConfig;
    std::vector<Mp4Unit> units;
    Mp4Time skip;
    Mp4Time length;
};

/** The track, or why there is none. Reads the index only, never a unit. */
std::variant<Mp4Audio, std::string> readMp4Audio(const AudioInput& input, std::uint64_t size);

/** `value` x `to` / `from`, half rounds up, and the largest number if it does not fit. */
std::uint64_t scaleRounded(std::uint64_t value, std::uint32_t from, std::uint32_t to) noexcept;

} // namespace react_native_linux
