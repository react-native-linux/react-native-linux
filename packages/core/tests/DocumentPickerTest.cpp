#include "DocumentPicker.h"

#include "ExpoFileSystem.h"
#include "PeerBus.h"

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>
#include <unistd.h>

namespace {

using react_native_linux::FileSystemEntryKind;
using react_native_linux::fileUriFromPath;
using react_native_linux::mimeTypeForFileName;
using react_native_linux::pickedDocument;
using react_native_linux::test_support::failureOf;

class DocumentPickerTest : public ::testing::Test {
protected:
    void SetUp() override {
        directory_ = std::filesystem::temp_directory_path() / ("rnl-picker-" + std::to_string(::getpid()));
        std::filesystem::remove_all(directory_);
        std::filesystem::create_directories(directory_);
        globs_ = write("globs2", "# comment\n"
                                 "not a line\n"
                                 "80:text/x-literal:README\n"
                                 "60:application/pdf:*.pdf:cs\n"
                                 "50:text/plain:*.txt\n"
                                 "10:text/x-other:*.txt\n");
    }

    void TearDown() override { std::filesystem::remove_all(directory_); }

    std::filesystem::path write(const std::string& name, const std::string& contents) {
        std::ofstream(directory_ / name) << contents;

        return directory_ / name;
    }

    std::string uriOf(const std::filesystem::path& path) { return fileUriFromPath(path, FileSystemEntryKind::File); }

    std::filesystem::path directory_;
    std::filesystem::path globs_;
};

TEST_F(DocumentPickerTest, NamesAMimeTypeByTheExtensionAlone) {
    EXPECT_EQ(mimeTypeForFileName("notes.TXT", globs_), "text/plain");
    EXPECT_EQ(mimeTypeForFileName("report.pdf", globs_), "application/pdf");
    EXPECT_EQ(mimeTypeForFileName("unknown.bin", globs_), std::nullopt);
    EXPECT_EQ(mimeTypeForFileName("README", globs_), std::nullopt);
    EXPECT_EQ(mimeTypeForFileName("notes.txt", directory_ / "missing"), std::nullopt);
}

TEST_F(DocumentPickerTest, CopiesIntoTheCacheUnderANewNameAndKeepsTheOriginalName) {
    const std::filesystem::path source = write("50% звіт off.txt", "half");
    const std::filesystem::path cache = directory_ / "cache";

    const auto first = pickedDocument(uriOf(source), cache, globs_);
    const auto second = pickedDocument(uriOf(source), cache, globs_);

    EXPECT_EQ(first.name, "50% звіт off.txt");
    EXPECT_EQ(first.size, 4U);
    EXPECT_GT(first.lastModified, 0);
    EXPECT_EQ(first.mimeType, "text/plain");
    EXPECT_NE(first.uri, second.uri);
    EXPECT_TRUE(first.uri.starts_with(uriOf(cache)));
    EXPECT_TRUE(first.uri.ends_with(".txt"));
    EXPECT_EQ(std::filesystem::file_size(react_native_linux::pathFromFileUri(first.uri)), 4U);
}

TEST_F(DocumentPickerTest, ReturnsTheOriginalUriWhenNothingIsToBeCopied) {
    const std::filesystem::path source = write("a b.bin", "");

    const auto document = pickedDocument(uriOf(source), std::nullopt, globs_);

    EXPECT_EQ(document.uri, uriOf(source));
    EXPECT_EQ(document.mimeType, std::nullopt);
}

TEST_F(DocumentPickerTest, RefusesWhatIsNotAReadableLocalFile) {
    const std::filesystem::path locked = write("locked.txt", "x");

    std::filesystem::permissions(locked, std::filesystem::perms::none);

    EXPECT_EQ(failureOf([&] { (void)pickedDocument("sftp://host/a", std::nullopt, globs_); }),
              "the file chooser returned 'sftp://host/a', which is not a local file");
    EXPECT_EQ(failureOf([&] { (void)pickedDocument(uriOf(directory_), std::nullopt, globs_); }),
              "'" + directory_.filename().string() + "' is not a readable file");
    EXPECT_EQ(failureOf([&] { (void)pickedDocument(uriOf(directory_ / "gone"), std::nullopt, globs_); }),
              "'gone' is not a readable file");

    // The superuser reads a file whatever its mode says.
    if (::geteuid() != 0) {
        EXPECT_EQ(failureOf([&] { (void)pickedDocument(uriOf(locked), std::nullopt, globs_); }),
                  "'locked.txt' is not a readable file");
    }
}

} // namespace
