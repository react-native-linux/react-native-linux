#include "AudioApiMp4.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <limits>
#include <new>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace react_native_linux {
namespace {

__extension__ using Wide = unsigned __int128;
using Bytes = std::span<const std::uint8_t>;

constexpr std::uint64_t kMaximumIndexSize = 16U << 20U;
constexpr std::uint32_t kMaximumUnits = 1U << 20U;
constexpr std::size_t kBoxHeaderSize = 8;
constexpr std::size_t kLongBoxHeaderSize = 16;
constexpr std::size_t kEntryCountSize = 8;
constexpr const char* kDamaged = "damaged MP4 file";
constexpr std::uint8_t kMpeg4Audio = 0x40;
constexpr std::uint8_t kMpeg2LowComplexityAudio = 0x67;

void require(bool condition, std::string_view problem) {
    if (!condition) {
        throw std::runtime_error(std::string(problem));
    }
}

Bytes slice(Bytes bytes, std::size_t offset, std::size_t size) {
    require(offset <= bytes.size() && size <= bytes.size() - offset, kDamaged);
    return bytes.subspan(offset, size);
}

std::uint64_t number(Bytes bytes, std::size_t offset, std::size_t size) {
    std::uint64_t value = 0;
    for (const std::uint8_t byte : slice(bytes, offset, size)) {
        value = value << 8U | byte;
    }
    return value;
}

std::uint32_t number32(Bytes bytes, std::size_t offset) { return static_cast<std::uint32_t>(number(bytes, offset, 4)); }

struct BoxHeader {
    std::string type;
    std::size_t length;
    std::uint64_t boxSize;
};

/** `left` is what a box without a size takes. */
BoxHeader readBoxHeader(Bytes bytes, std::uint64_t left) {
    const Bytes type = slice(bytes, 4, 4);
    BoxHeader header{{type.begin(), type.end()}, kBoxHeaderSize, number32(bytes, 0)};
    if (header.boxSize == 1) {
        header.length = kLongBoxHeaderSize;
        header.boxSize = number(bytes, kBoxHeaderSize, 8);
    } else if (header.boxSize == 0) {
        header.boxSize = left;
    }
    require(header.boxSize >= header.length, kDamaged);
    return header;
}

struct Box {
    std::string type;
    Bytes body;
};

/** Takes the next box off the front of `bytes`. What is too short for a header ends the list. */
std::optional<Box> takeBox(Bytes& bytes) {
    if (bytes.size() < kBoxHeaderSize) {
        return std::nullopt;
    }
    const BoxHeader header = readBoxHeader(bytes, bytes.size());
    require(header.boxSize <= bytes.size(), kDamaged);
    Box box{header.type, bytes.subspan(header.length, header.boxSize - header.length)};
    bytes = bytes.subspan(header.boxSize);
    return box;
}

std::optional<Bytes> findChild(Bytes parent, std::string_view type) {
    while (const std::optional<Box> box = takeBox(parent)) {
        if (box->type == type) {
            return box->body;
        }
    }
    return std::nullopt;
}

Bytes child(Bytes parent, std::string_view type) {
    const std::optional<Bytes> body = findChild(parent, type);
    require(body.has_value(), "MP4 file without " + std::string(type));
    return *body;
}

/** The count at the start of a table, once its entries are known to fit behind it. */
std::uint32_t entryCount(Bytes table, std::size_t entrySize) {
    const std::uint32_t count = number32(table, 4);
    slice(table, kEntryCountSize, count * entrySize);
    return count;
}

std::vector<std::uint8_t> readIndex(const AudioInput& input, std::uint64_t size) {
    for (std::uint64_t offset = 0; offset < size && size - offset >= kBoxHeaderSize;) {
        const std::uint64_t left = size - offset;
        std::array<std::uint8_t, kLongBoxHeaderSize> bytes{};
        const std::span start = std::span(bytes).first(std::min<std::uint64_t>(bytes.size(), left));
        require(input(offset, start), "MP4 file cannot be read");
        const BoxHeader header = readBoxHeader(start, left);
        if (header.type == "moov") {
            require(header.boxSize <= left, "MP4 file cut off in its index");
            require(header.boxSize <= kMaximumIndexSize, "MP4 index above 16 MB");
            std::vector<std::uint8_t> index(header.boxSize);
            require(input(offset, index), "MP4 file cannot be read");
            return index;
        }
        require(header.boxSize <= left, "MP4 file without an index");
        offset += header.boxSize;
    }
    throw std::runtime_error("MP4 file without an index");
}

Bytes soundTrack(Bytes index) {
    while (const std::optional<Box> box = takeBox(index)) {
        if (box->type == "trak" && number32(child(child(box->body, "mdia"), "hdlr"), 8) == 0x736F756E) {
            return box->body;
        }
    }
    throw std::runtime_error("MP4 file without sound");
}

/** Takes the next descriptor of an `esds` box, with the tag it has to have. */
Bytes takeDescriptor(Bytes& bytes, std::uint8_t tag) {
    require(number(bytes, 0, 1) == tag, "MP4 sound without a decoder configuration");
    std::size_t header = 1;
    std::size_t size = 0;
    for (bool more = true; more; ++header) {
        require(header <= 4, kDamaged);
        const std::uint64_t byte = number(bytes, header, 1);
        size = size << 7U | (byte & 0x7FU);
        more = (byte & 0x80U) != 0;
    }
    const Bytes body = slice(bytes, header, size);
    bytes = bytes.subspan(header + size);
    return body;
}

std::vector<std::uint8_t> decoderConfiguration(Bytes sampleDescriptions) {
    require(number32(sampleDescriptions, 4) == 1, "MP4 sound that changes its format");
    Bytes entries = sampleDescriptions.subspan(kEntryCountSize);
    const std::optional<Box> entry = takeBox(entries);
    require(entry.has_value(), kDamaged);
    require(entry->type == "mp4a", "MP4 sound of type " + entry->type);

    constexpr std::array<std::size_t, 3> kEntryHeaderSizes{28, 44, 64};
    const std::uint64_t version = number(entry->body, 8, 2);
    require(version < kEntryHeaderSizes.size(), kDamaged);
    const std::size_t headerSize = kEntryHeaderSizes.at(version);
    const Bytes extensions =
        slice(entry->body, headerSize, entry->body.size() - std::min(headerSize, entry->body.size()));
    const std::optional<Bytes> wave = findChild(extensions, "wave");
    Bytes stream = child(wave.value_or(extensions), "esds");

    stream = stream.subspan(std::min<std::size_t>(4, stream.size()));
    Bytes description = takeDescriptor(stream, 3);
    const std::uint64_t flags = number(description, 2, 1);
    require((flags & 0xE0U) == 0, "MP4 sound that depends on another stream");
    description = description.subspan(3);
    Bytes decoder = takeDescriptor(description, 4);
    const std::uint64_t objectType = number(decoder, 0, 1);
    require(objectType == kMpeg4Audio || objectType == kMpeg2LowComplexityAudio,
            "MP4 sound other than AAC, object type " + std::to_string(objectType));
    decoder = slice(decoder, 13, decoder.size() - std::min<std::size_t>(13, decoder.size()));
    const Bytes configuration = takeDescriptor(decoder, 5);
    return {configuration.begin(), configuration.end()};
}

std::vector<Mp4Unit> readUnits(Bytes samples, std::uint64_t fileSize) {
    const Bytes sizes = child(samples, "stsz");
    const std::uint32_t sharedSize = number32(sizes, 4);
    const std::uint32_t count = number32(sizes, 8);
    require(count <= kMaximumUnits, "MP4 sound above 6 hours");
    slice(sizes, 12, sharedSize == 0 ? std::size_t{count} * 4 : 0);

    const Bytes runs = child(samples, "stsc");
    const std::uint32_t runCount = entryCount(runs, 12);
    const std::optional<Bytes> longOffsets = findChild(samples, "co64");
    const Bytes offsets = longOffsets ? *longOffsets : child(samples, "stco");
    const std::size_t offsetSize = longOffsets ? 8 : 4;
    const std::uint32_t chunkCount = entryCount(offsets, offsetSize);

    std::vector<Mp4Unit> units;
    units.reserve(count);
    std::uint32_t nextChunk = 1;
    for (std::uint32_t run = 0; run < runCount; ++run) {
        const Bytes entry = slice(runs, kEntryCountSize + std::size_t{run} * 12, 12);
        const std::uint32_t endChunk =
            run + 1 < runCount ? number32(runs, kEntryCountSize + (std::size_t{run} + 1) * 12) : chunkCount + 1;
        const std::uint32_t unitsPerChunk = number32(entry, 4);
        require(number32(entry, 0) == nextChunk && endChunk > nextChunk && endChunk <= chunkCount + 1 &&
                    unitsPerChunk > 0 && number32(entry, 8) == 1,
                kDamaged);
        for (; nextChunk < endChunk; ++nextChunk) {
            std::uint64_t offset =
                number(offsets, kEntryCountSize + (std::size_t{nextChunk} - 1) * offsetSize, offsetSize);
            for (std::uint32_t unit = 0; unit < unitsPerChunk && units.size() < count; ++unit) {
                const std::uint32_t size = sharedSize == 0 ? number32(sizes, 12 + units.size() * 4) : sharedSize;
                require(size > 0 && size <= kMaximumUnitSize, "MP4 sound with an empty unit or one above 8 KB");
                units.push_back({offset, size});
                offset += size;
            }
        }
    }
    require(units.size() == count, kDamaged);

    const auto isInside = [fileSize](const Mp4Unit& unit) {
        return unit.offset <= fileSize && unit.size <= fileSize - unit.offset;
    };
    while (!units.empty() && !isInside(units.back())) {
        units.pop_back();
    }
    std::uint64_t total = 0;
    for (const Mp4Unit& unit : units) {
        total += unit.size;
        require(isInside(unit) && total <= fileSize, kDamaged);
    }
    return units;
}

/** How long the first `unitCount` units last. */
std::uint64_t durationOf(Bytes times, std::size_t unitCount) {
    const std::uint32_t entries = entryCount(times, 8);
    std::uint64_t ticks = 0;
    for (std::uint32_t entry = 0; entry < entries; ++entry) {
        const std::size_t offset = kEntryCountSize + std::size_t{entry} * 8;
        const std::uint64_t count = std::min<std::uint64_t>(number32(times, offset), unitCount);
        ticks += count * number32(times, offset + 4);
        unitCount -= count;
    }
    return ticks;
}

struct Range {
    std::uint64_t skip;
    Mp4Time length;
};

/** The one part an edit list leaves of `total` ticks. */
Range editedRange(Bytes edits, Mp4Time total, std::uint32_t movieTimescale) {
    const bool isLong = number(edits, 0, 1) == 1;
    const std::size_t width = isLong ? 8 : 4;
    const std::size_t entrySize = width * 2 + 4;
    const std::uint64_t emptyEdit = isLong ? UINT64_MAX : UINT32_MAX;
    const std::uint32_t count = entryCount(edits, entrySize);
    std::optional<Range> range;
    for (std::uint32_t edit = 0; edit < count; ++edit) {
        const Bytes entry = slice(edits, kEntryCountSize + edit * entrySize, entrySize);
        const std::uint64_t duration = number(entry, 0, width);
        const std::uint64_t start = number(entry, width, width);
        if (start == emptyEdit) {
            continue;
        }
        require(!range, "MP4 sound with several edits");
        require(number32(entry, width * 2) == 0x10000, "MP4 sound with a changed speed");
        require(start <= total.ticks, kDamaged);
        const std::uint64_t rest = total.ticks - start;
        // FFmpeg rounds the duration down to a movie tick, so an edit that ends within the last one means the end.
        const bool isShorter = duration != 0 && (Wide{duration} + 1) * total.timescale <= Wide{rest} * movieTimescale;
        range = {start, isShorter ? Mp4Time{duration, movieTimescale} : Mp4Time{rest, total.timescale}};
    }
    return range.value_or(Range{0, total});
}

/** What Apple's encoder writes as text in place of an edit list: zero, skip, padding, length. Damaged tags are none. */
std::optional<Range> taggedRange(Bytes index, Mp4Time total) try {
    const std::optional<Bytes> userData = findChild(index, "udta");
    const std::optional<Bytes> metadata = userData ? findChild(*userData, "meta") : std::nullopt;
    Bytes tags = metadata && metadata->size() > 4 ? findChild(metadata->subspan(4), "ilst").value_or(Bytes{}) : Bytes{};
    while (const std::optional<Box> tag = takeBox(tags)) {
        const Bytes name = findChild(tag->body, "name").value_or(Bytes{});
        const Bytes data = findChild(tag->body, "data").value_or(Bytes{});
        if (!std::string_view(reinterpret_cast<const char*>(name.data()), name.size()).ends_with("iTunSMPB") ||
            data.size() <= kEntryCountSize) {
            continue;
        }
        std::istringstream text(std::string(data.begin() + kEntryCountSize, data.end()));
        std::uint64_t zero = 0;
        std::uint64_t skip = 0;
        std::uint64_t padding = 0;
        std::uint64_t length = 0;
        if (text >> std::hex >> zero >> skip >> padding >> length && length > 0 && skip <= total.ticks &&
            length <= total.ticks - skip) {
            return Range{skip, {length, total.timescale}};
        }
    }
    return std::nullopt;
} catch (const std::runtime_error&) {

    return std::nullopt;
}

Mp4Audio readTrack(const AudioInput& input, std::uint64_t fileSize) {
    const std::vector<std::uint8_t> file = readIndex(input, fileSize);
    Bytes rest = file;
    const Bytes index = takeBox(rest).value_or(Box{}).body;
    require(!findChild(index, "mvex"), "fragmented MP4 file");
    const Bytes track = soundTrack(index);
    const Bytes media = child(track, "mdia");
    const Bytes samples = child(child(media, "minf"), "stbl");

    const auto timescaleOf = [](Bytes header) {
        const std::uint32_t timescale = number32(header, number(header, 0, 1) == 1 ? 20 : 12);
        require(timescale > 0, kDamaged);
        return timescale;
    };
    const std::uint32_t timescale = timescaleOf(child(media, "mdhd"));
    const Bytes times = child(samples, "stts");

    Mp4Audio audio{decoderConfiguration(child(samples, "stsd")), readUnits(samples, fileSize), {}, {}};
    const Mp4Time total{durationOf(times, number32(child(samples, "stsz"), 8)), timescale};
    const Bytes edits = findChild(track, "edts").value_or(Bytes{});
    const std::optional<Bytes> editList = findChild(edits, "elst");
    Range range{0, total};
    if (const std::optional<Range> tagged = taggedRange(index, total)) {
        range = *tagged;
    } else if (editList) {
        range = editedRange(*editList, total, timescaleOf(child(index, "mvhd")));
    }

    const std::uint64_t present = durationOf(times, audio.units.size());
    require(range.skip < present, "MP4 file without sound");
    const std::uint64_t left = present - range.skip;
    audio.skip = {range.skip, timescale};
    audio.length = Wide{range.length.ticks} * timescale > Wide{left} * range.length.timescale ? Mp4Time{left, timescale}
                                                                                              : range.length;
    return audio;
}

} // namespace

std::variant<Mp4Audio, std::string> readMp4Audio(const AudioInput& input, std::uint64_t size) {
    try {
        return readTrack(input, size);
    } catch (const std::bad_alloc&) {
        return "out of memory";
    } catch (const std::runtime_error& error) {
        return error.what();
    }
}

std::uint64_t scaleRounded(std::uint64_t value, std::uint32_t from, std::uint32_t to) noexcept {
    const Wide scaled = (Wide{value} * to * 2 + from) / (Wide{from} * 2);
    return static_cast<std::uint64_t>(std::min<Wide>(scaled, std::numeric_limits<std::uint64_t>::max()));
}

} // namespace react_native_linux
