#include "DocumentPicker.h"

#include "ExpoFileSystem.h"
#include "PeerBus.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>
#include <sys/resource.h>
#include <sys/stat.h>
#include <thread>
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
    std::atomic<bool> stopping_{false};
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

    const auto first = pickedDocument(uriOf(source), cache, globs_, stopping_);
    const auto second = pickedDocument(uriOf(source), cache, globs_, stopping_);

    EXPECT_EQ(first.name, "50% звіт off.txt");
    EXPECT_EQ(first.size, 4U);
    EXPECT_GT(first.lastModified, 0);
    EXPECT_EQ(first.mimeType, "text/plain");
    EXPECT_NE(first.uri, second.uri);
    EXPECT_EQ(std::filesystem::status(cache).permissions(), std::filesystem::perms::owner_all);
    EXPECT_TRUE(first.uri.starts_with(uriOf(cache)));
    EXPECT_TRUE(first.uri.ends_with(".txt"));
    EXPECT_EQ(std::filesystem::file_size(react_native_linux::pathFromFileUri(first.uri)), 4U);
}

TEST_F(DocumentPickerTest, ReturnsTheOriginalUriWhenNothingIsToBeCopied) {
    const std::filesystem::path source = write("a b.bin", "");

    const auto document = pickedDocument(uriOf(source), std::nullopt, globs_, stopping_);

    EXPECT_EQ(document.uri, uriOf(source));
    EXPECT_EQ(document.mimeType, std::nullopt);
}

TEST_F(DocumentPickerTest, RefusesWhatIsNotAReadableLocalFile) {
    const std::filesystem::path locked = write("locked.txt", "x");

    std::filesystem::permissions(locked, std::filesystem::perms::none);

    EXPECT_EQ(failureOf([&] { (void)pickedDocument("sftp://host/a", std::nullopt, globs_, stopping_); }),
              "the file chooser returned 'sftp://host/a', which is not a local file");
    EXPECT_EQ(failureOf([&] { (void)pickedDocument(uriOf(directory_), std::nullopt, globs_, stopping_); }),
              "'" + directory_.filename().string() + "' is not a readable file");
    EXPECT_EQ(failureOf([&] { (void)pickedDocument(uriOf(directory_ / "gone"), std::nullopt, globs_, stopping_); }),
              "'gone' is not a readable file");

    // Opening a FIFO for reading blocks until something writes to it, unless the open does not block.
    ASSERT_EQ(::mkfifo((directory_ / "pipe").c_str(), S_IRUSR | S_IWUSR), 0);
    EXPECT_EQ(failureOf([&] { (void)pickedDocument(uriOf(directory_ / "pipe"), std::nullopt, globs_, stopping_); }),
              "'pipe' is not a readable file");

    // The superuser reads a file whatever its mode says.
    if (::geteuid() != 0) {
        EXPECT_EQ(failureOf([&] { (void)pickedDocument(uriOf(locked), std::nullopt, globs_, stopping_); }),
                  "'locked.txt' is not a readable file");
    }
}

TEST_F(DocumentPickerTest, StopsACopyThatIsUnderWayAndRemovesIt) {
    const auto source = write("large.bin", "");
    const auto cache = directory_ / "cache";
    std::filesystem::resize_file(source, std::uintmax_t{2} << 30U);
    std::thread closing([&] {
        const auto isWriting = [&] {
            return std::filesystem::exists(cache) && !std::filesystem::is_empty(cache) &&
                   std::filesystem::directory_iterator(cache)->file_size() > 0;
        };

        while (!isWriting()) {
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        }

        stopping_.store(true);
    });

    EXPECT_EQ(failureOf([&] { (void)pickedDocument(uriOf(source), cache, globs_, stopping_); }),
              "'large.bin' could not be copied");
    closing.join();
    EXPECT_TRUE(std::filesystem::is_empty(cache));
}

TEST_F(DocumentPickerTest, RemovesACopyItCannotFinish) {
    const auto source = write("notes.txt", std::string(64, 'x'));
    const auto cache = directory_ / "cache";

    struct rlimit unlimited {};

    ASSERT_EQ(::getrlimit(RLIMIT_FSIZE, &unlimited), 0);

    const struct rlimit tiny {
        16, unlimited.rlim_max
    };

    const auto previous = std::signal(SIGXFSZ, SIG_IGN);

    ASSERT_EQ(::setrlimit(RLIMIT_FSIZE, &tiny), 0);

    const std::string failure = failureOf([&] { (void)pickedDocument(uriOf(source), cache, globs_, stopping_); });

    ASSERT_EQ(::setrlimit(RLIMIT_FSIZE, &unlimited), 0);
    (void)std::signal(SIGXFSZ, previous);
    EXPECT_EQ(failure, "'notes.txt' could not be copied");
    EXPECT_TRUE(std::filesystem::is_empty(cache));
}

TEST_F(DocumentPickerTest, LeavesOutAnExtensionThatWouldMakeTheNameOfTheCopyTooLong) {
    const std::string name = "a." + std::string(250, 'x');
    const auto document = pickedDocument(uriOf(write(name, "long")), directory_ / "cache", globs_, stopping_);

    EXPECT_EQ(document.name, name);
    EXPECT_EQ(document.uri.find('.', uriOf(directory_).size()), std::string::npos);
}

} // namespace
