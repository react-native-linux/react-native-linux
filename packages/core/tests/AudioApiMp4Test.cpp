#include "AudioApiMp4.h"

#include <algorithm>
#include <functional>
#include <gtest/gtest.h>
#include <new>

namespace react_native_linux {
namespace {

std::string number(std::uint64_t value, int size) {
    std::string bytes;
    for (int shift = (size - 1) * 8; shift >= 0; shift -= 8) {
        bytes += static_cast<char>(value >> static_cast<unsigned>(shift));
    }
    return bytes;
}

std::string u32(std::uint64_t value) { return number(value, 4); }

std::string box(const std::string& type, const std::string& body) { return u32(body.size() + 8) + type + body; }

std::string longBox(const std::string& type, const std::string& body) {
    return u32(1) + type + number(body.size() + 16, 8) + body;
}

/** A table box: version and flags, the number of entries, the entries. */
std::string table(const std::string& type, const std::vector<std::string>& entries, std::uint32_t version = 0) {
    std::string body = number(version, 1) + number(0, 3) + u32(entries.size());
    for (const std::string& entry : entries) {
        body += entry;
    }
    return box(type, body);
}

std::string descriptor(char tag, const std::string& body) {
    return tag + std::string("\x80\x80", 2) + static_cast<char>(body.size()) + body;
}

std::string esds(std::uint8_t objectType = 0x40, std::uint8_t flags = 0) {
    const std::string decoder = number(objectType, 1) + std::string(12, '\0') + descriptor(5, "\x12\x08");
    return box("esds", u32(0) + descriptor(3, number(1, 2) + number(flags, 1) + descriptor(4, decoder)));
}

std::string soundEntry(const std::string& extensions, std::uint16_t version = 0, const std::string& type = "mp4a") {
    constexpr int kExtraSizes[] = {0, 16, 36};
    return box(type, std::string(8, '\0') + number(version, 2) + std::string(18, '\0') +
                         std::string(version < 3 ? kExtraSizes[version] : 0, '\0') + extensions);
}

std::string run(std::uint32_t firstChunk, std::uint32_t units, std::uint32_t description = 1) {
    return u32(firstChunk) + u32(units) + u32(description);
}

std::string edit(std::uint64_t duration, std::int64_t start, std::uint32_t speed = 0x10000) {
    return u32(duration) + u32(static_cast<std::uint64_t>(start)) + u32(speed);
}

std::string appleTag(const std::string& numbers, const std::string& name = "iTunSMPB") {
    const std::string tag = box("----", box("name", u32(0) + name) + box("data", u32(1) + u32(0) + numbers));
    return box("udta", box("meta", u32(0) + box("ilst", tag)));
}

/** Five units of 10 bytes and 1000 ticks in chunks of 2, 2 and 1. A test changes what it is about. */
struct File {
    std::string movieHeader = box("mvhd", u32(0) + u32(0) + u32(0) + u32(1000));
    std::string mediaHeader = box("mdhd", u32(0) + u32(0) + u32(0) + u32(44100));
    std::string handler = box("hdlr", u32(0) + u32(0) + "soun");
    std::string edits;
    std::string descriptions = table("stsd", {soundEntry(esds())});
    std::string times = table("stts", {u32(5) + u32(1000)});
    std::string sizes = box("stsz", u32(0) + u32(0) + u32(5) + u32(10) + u32(10) + u32(10) + u32(10) + u32(10));
    std::string runs = table("stsc", {run(1, 2), run(3, 1)});
    std::string offsets = table("stco", {u32(16), u32(36), u32(56)});
    std::string beforeTrack;
    std::string tags;

    std::string index() const {
        const std::string samples = box("stbl", descriptions + times + sizes + runs + offsets);
        const std::string media = box("mdia", mediaHeader + handler + box("minf", samples));
        return box("moov", movieHeader + beforeTrack + box("trak", edits + media) + tags);
    }

    std::string bytes() const { return box("ftyp", "") + box("mdat", std::string(50, 'u')) + index(); }
};

std::variant<Mp4Audio, std::string> read(const std::string& file) {
    return readMp4Audio(
        [&file](std::uint64_t offset, std::span<std::uint8_t> destination) {
            if (offset + destination.size() > file.size()) {
                return false;
            }
            std::copy_n(file.begin() + static_cast<std::ptrdiff_t>(offset), destination.size(), destination.begin());
            return true;
        },
        file.size());
}

/** "skip/timescale length/timescale offset:size …", or the problem. */
std::string summary(const std::string& file) {
    const std::variant<Mp4Audio, std::string> result = read(file);
    if (const std::string* problem = std::get_if<std::string>(&result)) {
        return *problem;
    }
    const Mp4Audio& audio = std::get<Mp4Audio>(result);
    EXPECT_EQ(audio.decoderConfig, (std::vector<std::uint8_t>{0x12, 0x08}));
    std::string text = std::to_string(audio.skip.ticks) + "/" + std::to_string(audio.skip.timescale) + " " +
                       std::to_string(audio.length.ticks) + "/" + std::to_string(audio.length.timescale);
    for (const Mp4Unit& unit : audio.units) {
        text += " " + std::to_string(unit.offset) + ":" + std::to_string(unit.size);
    }
    return text;
}

constexpr const char* kUnits = " 16:10 26:10 36:10 46:10 56:10";
constexpr const char* kDamaged = "damaged MP4 file";

struct Case {
    const char* name;
    std::function<void(File&)> change;
    std::string expected;
};

class AudioApiMp4Test : public ::testing::TestWithParam<Case> {};

TEST_P(AudioApiMp4Test, Reads) {
    File file;
    GetParam().change(file);
    EXPECT_EQ(summary(file.bytes()), GetParam().expected);
}

const Case kTimes[] = {
    {"WithoutAnEdit", [](File&) {}, std::string("0/44100 5000/44100") + kUnits},
    {"EditThatIsShorter", [](File& file) { file.edits = box("edts", table("elst", {edit(50, 1024)})); },
     std::string("1024/44100 50/1000") + kUnits},
    {"EditThatIsLonger", [](File& file) { file.edits = box("edts", table("elst", {edit(5000, 1024)})); },
     std::string("1024/44100 3976/44100") + kUnits},
    {"EditRoundedDown", [](File& file) { file.edits = box("edts", table("elst", {edit(90, 1024)})); },
     std::string("1024/44100 3976/44100") + kUnits},
    {"EditOneTickShorter", [](File& file) { file.edits = box("edts", table("elst", {edit(89, 1024)})); },
     std::string("1024/44100 89/1000") + kUnits},
    {"EditToTheEnd", [](File& file) { file.edits = box("edts", table("elst", {edit(0, 1024)})); },
     std::string("1024/44100 3976/44100") + kUnits},
    {"EmptyEditFirst", [](File& file) { file.edits = box("edts", table("elst", {edit(70, -1), edit(50, 1024)})); },
     std::string("1024/44100 50/1000") + kUnits},
    {"OnlyAnEmptyEdit", [](File& file) { file.edits = box("edts", table("elst", {edit(70, -1)})); },
     std::string("0/44100 5000/44100") + kUnits},
    {"LongHeadersAndEdit",
     [](File& file) {
         file.movieHeader = box("mvhd", number(1, 1) + std::string(19, '\0') + u32(1000));
         file.mediaHeader = box("mdhd", number(1, 1) + std::string(19, '\0') + u32(44100));
         file.edits = box("edts", table("elst",
                                        {number(9, 8) + number(UINT64_MAX, 8) + u32(0x10000),
                                         number(50, 8) + number(1024, 8) + u32(0x10000)},
                                        1));
     },
     std::string("1024/44100 50/1000") + kUnits},
    {"SeveralEdits", [](File& file) { file.edits = box("edts", table("elst", {edit(50, 0), edit(50, 1024)})); },
     "MP4 sound with several edits"},
    {"EditWithASpeed", [](File& file) { file.edits = box("edts", table("elst", {edit(50, 0, 0x20000)})); },
     "MP4 sound with a changed speed"},
    {"EditBeyondTheSound", [](File& file) { file.edits = box("edts", table("elst", {edit(50, 5001)})); }, kDamaged},
    {"EditOfEverything", [](File& file) { file.edits = box("edts", table("elst", {edit(50, 5000)})); },
     "MP4 file without sound"},
    {"AppleTag", [](File& file) { file.tags = appleTag(" 00000000 00000840 000002C0 0000000000000800 00000000"); },
     std::string("2112/44100 2048/44100") + kUnits},
    {"AppleTagOverAnEdit",
     [](File& file) {
         file.edits = box("edts", table("elst", {edit(50, 1024)}));
         file.tags = appleTag(" 00000000 00000840 000002C0 0000000000000800");
     },
     std::string("2112/44100 2048/44100") + kUnits},
    {"AppleTagTooLong", [](File& file) { file.tags = appleTag(" 00000000 00000840 000002C0 0000000000000B49"); },
     std::string("0/44100 5000/44100") + kUnits},
    {"AppleTagThatSkipsTooMuch",
     [](File& file) { file.tags = appleTag(" 00000000 00001389 000002C0 0000000000000001"); },
     std::string("0/44100 5000/44100") + kUnits},
    {"AppleTagWithoutALength", [](File& file) { file.tags = appleTag(" 00000000 00000840 000002C0 0000000000000000"); },
     std::string("0/44100 5000/44100") + kUnits},
    {"AppleTagWithoutNumbers", [](File& file) { file.tags = appleTag("none"); },
     std::string("0/44100 5000/44100") + kUnits},
    {"AppleTagWithoutText", [](File& file) { file.tags = appleTag(""); }, std::string("0/44100 5000/44100") + kUnits},
    {"AnotherTag", [](File& file) { file.tags = appleTag(" 00000000 00000840 000002C0 0000000000000800", "iTunNORM"); },
     std::string("0/44100 5000/44100") + kUnits},
    {"UserDataWithoutTags", [](File& file) { file.tags = box("udta", u32(0)); },
     std::string("0/44100 5000/44100") + kUnits},
    {"EmptyMetadata", [](File& file) { file.tags = box("udta", box("meta", u32(0))); },
     std::string("0/44100 5000/44100") + kUnits},
    {"QuickTimeMetadata", [](File& file) { file.tags = box("udta", box("meta", box("hdlr", std::string(25, '\0')))); },
     std::string("0/44100 5000/44100") + kUnits},
    {"DamagedUserData", [](File& file) { file.tags = box("udta", u32(500) + "meta"); },
     std::string("0/44100 5000/44100") + kUnits},
    {"MoreTimesThanUnits",
     [](File& file) { file.times = table("stts", {u32(4) + u32(1000), u32(0xFFFFFFFF) + u32(10)}); },
     std::string("0/44100 4010/44100") + kUnits},
    {"ZeroTimescale", [](File& file) { file.mediaHeader = box("mdhd", std::string(16, '\0')); }, kDamaged},
};

const Case kStructures[] = {
    {"LongOffsets", [](File& file) { file.offsets = table("co64", {number(16, 8), number(36, 8), number(56, 8)}); },
     std::string("0/44100 5000/44100") + kUnits},
    {"Mpeg2", [](File& file) { file.descriptions = table("stsd", {soundEntry(esds(0x67))}); },
     std::string("0/44100 5000/44100") + kUnits},
    {"OneSizeForAll", [](File& file) { file.sizes = box("stsz", u32(0) + u32(10) + u32(5)); },
     std::string("0/44100 5000/44100") + kUnits},
    {"ShorterLastChunk", [](File& file) { file.runs = table("stsc", {run(1, 2)}); },
     std::string("0/44100 5000/44100") + kUnits},
    {"AVideoTrackFirst",
     [](File& file) { file.beforeTrack = box("trak", box("mdia", box("hdlr", u32(0) + u32(0) + "vide"))); },
     std::string("0/44100 5000/44100") + kUnits},
    {"QuickTimeWave",
     [](File& file) { file.descriptions = table("stsd", {soundEntry(box("wave", box("frma", "mp4a") + esds()), 1)}); },
     std::string("0/44100 5000/44100") + kUnits},
    {"UnknownEntryVersion", [](File& file) { file.descriptions = table("stsd", {soundEntry(esds(), 3)}); }, kDamaged},
    {"EntryCutShort", [](File& file) { file.descriptions = table("stsd", {box("mp4a", std::string(12, '\0'))}); },
     kDamaged},
    {"NoEntry", [](File& file) { file.descriptions = box("stsd", u32(0) + u32(1)); }, kDamaged},
    {"TwoEntries", [](File& file) { file.descriptions = table("stsd", {soundEntry(esds()), soundEntry(esds())}); },
     "MP4 sound that changes its format"},
    {"AnotherCodec", [](File& file) { file.descriptions = table("stsd", {soundEntry("", 0, "alac")}); },
     "MP4 sound of type alac"},
    {"Encrypted", [](File& file) { file.descriptions = table("stsd", {soundEntry(esds(), 0, "enca")}); },
     "MP4 sound of type enca"},
    {"Mp3InMp4", [](File& file) { file.descriptions = table("stsd", {soundEntry(esds(0x6B))}); },
     "MP4 sound other than AAC, object type 107"},
    {"AnotherStream", [](File& file) { file.descriptions = table("stsd", {soundEntry(esds(0x40, 0x80))}); },
     "MP4 sound that depends on another stream"},
    {"WithoutADecoderConfiguration",
     [](File& file) { file.descriptions = table("stsd", {soundEntry(box("esds", u32(0) + descriptor(4, "")))}); },
     "MP4 sound without a decoder configuration"},
    {"EndlessDescriptorSize",
     [](File& file) {
         file.descriptions = table("stsd", {soundEntry(box("esds", u32(0) + "\x03" + std::string(8, '\x80')))});
     },
     kDamaged},
    {"WithoutEsds", [](File& file) { file.descriptions = table("stsd", {soundEntry("")}); }, "MP4 file without esds"},
    {"Fragmented", [](File& file) { file.beforeTrack = box("mvex", ""); }, "fragmented MP4 file"},
    {"OnlyVideo", [](File& file) { file.handler = box("hdlr", u32(0) + u32(0) + "vide"); }, "MP4 file without sound"},
    {"BoxLargerThanItsParent", [](File& file) { file.tags = u32(9) + "udta"; }, kDamaged},
    {"BoxSmallerThanItsHeader", [](File& file) { file.tags = u32(7) + "udta"; }, kDamaged},
};

const Case kBounds[] = {
    {"CutOffAtTheEnd", [](File& file) { file.offsets = table("stco", {u32(16), u32(36), u32(1U << 20U)}); },
     "0/44100 4000/44100 16:10 26:10 36:10 46:10"},
    {"CutOffWithATag",
     [](File& file) {
         file.offsets = table("stco", {u32(16), u32(36), u32(1U << 20U)});
         file.tags = appleTag(" 00000000 00000840 00000000 0000000000000B48");
     },
     "2112/44100 1888/44100 16:10 26:10 36:10 46:10"},
    {"NothingLeft", [](File& file) { file.offsets = table("stco", {u32(1U << 20U), u32(1U << 20U), u32(1U << 20U)}); },
     "MP4 file without sound"},
    {"OutsideInTheMiddle", [](File& file) { file.offsets = table("stco", {u32(16), u32(1U << 20U), u32(56)}); },
     kDamaged},
    {"ChunksThatShareBytes",
     [](File& file) {
         file.sizes = box("stsz", u32(0) + u32(500) + u32(5));
         file.offsets = table("stco", {u32(0), u32(0), u32(0)});
         file.tags = box("free", std::string(600, '\0'));
     },
     kDamaged},
    {"FourBillionUnits", [](File& file) { file.sizes = box("stsz", u32(0) + u32(1) + u32(0xFFFFFFFF)); },
     "MP4 sound above 6 hours"},
    {"MoreSizesThanTheBoxHolds",
     [](File& file) { file.sizes = box("stsz", u32(0) + u32(0) + u32(6) + std::string(20, '\1')); }, kDamaged},
    {"MoreChunksThanTheBoxHolds",
     [](File& file) { file.offsets = box("stco", u32(0) + u32(4) + std::string(12, '\1')); }, kDamaged},
    {"EmptyUnit", [](File& file) { file.sizes = box("stsz", u32(0) + u32(0) + u32(5) + std::string(20, '\0')); },
     "MP4 sound with an empty unit or one above 8 KB"},
    {"LargeUnit", [](File& file) { file.sizes = box("stsz", u32(0) + u32(8193) + u32(5)); },
     "MP4 sound with an empty unit or one above 8 KB"},
    {"FewerUnitsInChunks", [](File& file) { file.runs = table("stsc", {run(1, 1)}); }, kDamaged},
    {"RunsThatStartLate", [](File& file) { file.runs = table("stsc", {run(2, 2)}); }, kDamaged},
    {"RunsThatGoBack", [](File& file) { file.runs = table("stsc", {run(1, 2), run(1, 2)}); }, kDamaged},
    {"RunsBeyondTheChunks", [](File& file) { file.runs = table("stsc", {run(1, 2), run(9, 2)}); }, kDamaged},
    {"EmptyRun", [](File& file) { file.runs = table("stsc", {run(1, 0)}); }, kDamaged},
    {"RunOfAnotherDescription", [](File& file) { file.runs = table("stsc", {run(1, 2, 2)}); }, kDamaged},
};

const auto nameOf = [](const ::testing::TestParamInfo<Case>& info) { return std::string(info.param.name); };
INSTANTIATE_TEST_SUITE_P(Times, AudioApiMp4Test, ::testing::ValuesIn(kTimes), nameOf);
INSTANTIATE_TEST_SUITE_P(Structures, AudioApiMp4Test, ::testing::ValuesIn(kStructures), nameOf);
INSTANTIATE_TEST_SUITE_P(Bounds, AudioApiMp4Test, ::testing::ValuesIn(kBounds), nameOf);

TEST(AudioApiMp4IndexTest, FindsTheIndexAnywhere) {
    File file;
    const std::string media = box("mdat", std::string(50, 'u'));
    file.offsets = table("stco", {u32(file.index().size() + 8)});
    file.runs = table("stsc", {run(1, 5)});
    file.offsets = table("stco", {u32(file.index().size() + 8)});
    EXPECT_TRUE(std::holds_alternative<Mp4Audio>(read(file.index() + media)));

    std::string openEnd = File().bytes();
    openEnd.replace(openEnd.find("moov") - 4, 4, u32(0));
    EXPECT_EQ(summary(openEnd), std::string("0/44100 5000/44100") + kUnits);

    File shifted;
    shifted.offsets = table("stco", {u32(24), u32(44), u32(64)});
    EXPECT_EQ(summary(box("ftyp", "") + longBox("mdat", std::string(50, 'u')) + shifted.index()),
              "0/44100 5000/44100 24:10 34:10 44:10 54:10 64:10");
}

TEST(AudioApiMp4IndexTest, RefusesAFileWithoutAUsableIndex) {
    const std::string file = File().bytes();
    EXPECT_EQ(summary(""), "MP4 file without an index");
    EXPECT_EQ(summary(box("ftyp", "")), "MP4 file without an index");
    EXPECT_EQ(summary(file.substr(0, 40)), "MP4 file without an index");
    EXPECT_EQ(summary(file.substr(0, file.size() - 1)), "MP4 file cut off in its index");
    EXPECT_EQ(summary(u32(3) + "free" + std::string(8, '\0')), kDamaged);
    EXPECT_EQ(summary(box("moov", std::string((16U << 20U) - 7, '\0'))), "MP4 index above 16 MB");
}

TEST(AudioApiMp4IndexTest, ReportsInputThatCannotBeRead) {
    const std::string file = File().bytes();
    for (const std::uint64_t readable : {std::uint64_t{0}, std::uint64_t{file.find("moov") + 12}}) {
        const auto result = readMp4Audio(
            [&](std::uint64_t offset, std::span<std::uint8_t> destination) {
                std::copy_n(file.begin() + static_cast<std::ptrdiff_t>(offset), destination.size(),
                            destination.begin());
                return offset + destination.size() <= readable;
            },
            file.size());
        EXPECT_EQ(std::get<std::string>(result), "MP4 file cannot be read");
    }
}

TEST(AudioApiMp4IndexTest, ReportsThatTheMemoryIsFull) {
    const auto result =
        readMp4Audio([](std::uint64_t, std::span<std::uint8_t>) -> bool { throw std::bad_alloc(); }, 100);
    EXPECT_EQ(std::get<std::string>(result), "out of memory");
}

TEST(AudioApiMp4IndexTest, SurvivesEveryChangedByteOfTheIndex) {
    File file;
    file.edits = box("edts", table("elst", {edit(50, 1024)}));
    file.tags = appleTag(" 00000000 00000840 000002C0 0000000000000800");
    const std::string original = file.bytes();
    for (std::size_t position = 0; position < original.size(); ++position) {
        for (const char value : {'\0', '\1', '\x7F', '\xFF'}) {
            std::string changed = original;
            changed[position] = value;
            const std::variant<Mp4Audio, std::string> result = read(changed);
            if (const Mp4Audio* audio = std::get_if<Mp4Audio>(&result)) {
                for (const Mp4Unit& unit : audio->units) {
                    EXPECT_LE(unit.offset + unit.size, original.size());
                }
            }
        }
        read(original.substr(0, position));
    }
}

TEST(AudioApiMp4IndexTest, ScalesWithoutOverflow) {
    EXPECT_EQ(scaleRounded(8821, 44100, 48000), 9601U);
    EXPECT_EQ(scaleRounded(1, 2, 1), 1U);
    EXPECT_EQ(scaleRounded(1, 3, 1), 0U);
    EXPECT_EQ(scaleRounded(UINT64_MAX, 1, 2), UINT64_MAX);
    EXPECT_EQ(scaleRounded(UINT64_MAX / 768000, 768000, 768000), UINT64_MAX / 768000);
}

} // namespace
} // namespace react_native_linux
