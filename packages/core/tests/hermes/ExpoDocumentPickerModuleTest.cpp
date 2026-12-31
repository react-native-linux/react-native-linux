#include "ExpoDocumentPickerModule.h"

#include "../ScopedEnvironment.h"
#include "ExpoFileSystem.h"
#include "OnJavaScriptThread.h"
#include "ReactHost.h"

#include <atomic>
#include <chrono>
#include <cxxreact/JSBigString.h>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace react_native_linux {
namespace {

/** What expo-document-picker 58's `getDocumentAsync` passes to its native module. */
constexpr char kUpstreamCalls[] = R"JAVASCRIPT(
var ExpoDocumentPicker = globalThis.nativeModuleProxy.ExpoDocumentPicker;
var lines = [];
var pick = async (options) => {
  try {
    const result = await ExpoDocumentPicker.getDocumentAsync(
      { type: ['*/*'], copyToCacheDirectory: true, multiple: false, base64: true, ...options });
    // The keys in a fixed order: a `folly::dynamic` object has none of its own.
    lines.push(JSON.stringify(result, ['canceled', 'assets', 'uri', 'name', 'size', 'lastModified', 'mimeType']));
  } catch (error) {
    lines.push(error.code ? error.code + ': ' + error.message : error.message);
  }
};
var finish = () => { globalThis.pickerTrace = lines.join('\n'); };
)JAVASCRIPT";

class ExpoDocumentPickerModuleTest : public ::testing::Test {
protected:
    void SetUp() override {
        root_ = std::filesystem::temp_directory_path() /
                ("rnl-document-picker-" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
        std::filesystem::remove_all(root_);
        std::filesystem::create_directories(root_);
        std::ofstream(root_ / "notes.txt") << "text";
        std::ofstream(root_ / "globs2") << "50:text/plain:*.txt\n";
    }

    void TearDown() override { std::filesystem::remove_all(root_); }

    void configure(ReactHost& reactHost) const {
        reactHost.fileSystem().applicationDirectory = root_ / "org.example.app";
        reactHost.documentPicking().mimeGlobs = root_ / "globs2";
    }

    static void alwaysPicks(ReactHost& reactHost, std::vector<std::string> uris) {
        reactHost.documentPicking().choose = [uris = std::move(uris)](const FileChooserRequest&,
                                                                      const std::atomic<bool>&) {
            return std::optional(uris);
        };
    }

    static void load(ReactHost& reactHost, const std::string& probe) {
        reactHost.loadScript(std::make_unique<facebook::react::JSBigStdString>(kUpstreamCalls), "PickerCalls.js");
        reactHost.loadScript(std::make_unique<facebook::react::JSBigStdString>(probe), "PickerProbe.js");
    }

    std::filesystem::path root_;
    ScopedEnvironment cacheHome_{"XDG_CACHE_HOME", "/nonexistent"};
};

TEST_F(ExpoDocumentPickerModuleTest, AnswersWithTheChosenFilesAndWithCanceled) {
    const ScopedEnvironment cacheHome("XDG_CACHE_HOME", (root_ / "cache").c_str());
    const std::string original = "file://" + (root_ / "notes.txt").string();
    std::vector<FileChooserRequest> requests;
    ReactHost reactHost;

    configure(reactHost);
    reactHost.documentPicking().choose = [&](const FileChooserRequest& request,
                                             const std::atomic<bool>&) -> std::optional<std::vector<std::string>> {
        requests.push_back(request);

        if (requests.size() == 3) {
            return std::nullopt;
        }

        return std::vector<std::string>{original};
    };
    load(reactHost, "(async () => {"
                    "  await pick({ type: ['text/plain', 'image/*'], multiple: true });"
                    "  await pick({ type: ['image/*', '*/*'], copyToCacheDirectory: false });"
                    "  await pick({});"
                    "  finish();"
                    "})();");

    const std::string trace = awaitGlobalString(reactHost, "pickerTrace");
    const std::string copies = R"({"canceled":false,"assets":[{)";

    EXPECT_TRUE(trace.starts_with(copies)) << trace;
    EXPECT_NE(trace.find(R"("uri":"file://)" + (root_ / "cache" / "org.example.app" / "DocumentPicker").string()),
              std::string::npos)
        << trace;
    EXPECT_NE(trace.find(R"("uri":")" + original + '"'), std::string::npos) << trace;
    EXPECT_NE(trace.find(R"("name":"notes.txt")"), std::string::npos) << trace;
    EXPECT_NE(trace.find(R"("mimeType":"text/plain")"), std::string::npos) << trace;
    EXPECT_NE(trace.find(R"("size":4)"), std::string::npos) << trace;
    EXPECT_TRUE(trace.ends_with(R"({"canceled":true,"assets":null})")) << trace;
    ASSERT_EQ(requests.size(), 3U);
    EXPECT_TRUE(requests[0].multiple);
    EXPECT_EQ(requests[0].mimeTypes, (std::vector<std::string>{"text/plain", "image/*"}));
    EXPECT_TRUE(requests[1].mimeTypes.empty());
}

TEST_F(ExpoDocumentPickerModuleTest, RemovesTheCopiesItMadeWhenALaterPickFails) {
    const ScopedEnvironment cacheHome("XDG_CACHE_HOME", (root_ / "cache").c_str());
    ReactHost reactHost;

    configure(reactHost);
    alwaysPicks(reactHost, {"file://" + (root_ / "notes.txt").string(), "file://" + (root_ / "gone.txt").string()});
    load(reactHost, "(async () => {"
                    "  await pick({ multiple: true });"
                    "  await pick({ multiple: true, copyToCacheDirectory: false });"
                    "  finish();"
                    "})();");

    const std::string failure = "Failed to pick a document: 'gone.txt' is not a readable file";

    EXPECT_EQ(awaitGlobalString(reactHost, "pickerTrace"), failure + "\n" + failure);
    EXPECT_TRUE(std::filesystem::is_empty(root_ / "cache" / "org.example.app" / "DocumentPicker"));
    EXPECT_TRUE(std::filesystem::exists(root_ / "notes.txt"));
}

TEST_F(ExpoDocumentPickerModuleTest, RejectsASecondCallWhileAChooserIsOpen) {
    std::atomic<bool> isAnswered{false};
    ReactHost reactHost;

    configure(reactHost);
    reactHost.documentPicking().choose = [&](const FileChooserRequest&,
                                             const std::atomic<bool>&) -> std::optional<std::vector<std::string>> {
        while (!isAnswered.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        return std::nullopt;
    };
    load(reactHost, "var first = pick({ copyToCacheDirectory: false });"
                    "pick({ copyToCacheDirectory: false }).then(() => { globalThis.busyTrace = lines.join(); });"
                    "first.then(finish);");

    EXPECT_EQ(awaitGlobalString(reactHost, "busyTrace"),
              "ERR_PICKING_IN_PROGRESS: Different document picking in progress. Await other document picking first.");
    isAnswered.store(true);
    EXPECT_TRUE(awaitGlobalString(reactHost, "pickerTrace").ends_with(R"({"canceled":true,"assets":null})"));
}

TEST_F(ExpoDocumentPickerModuleTest, RejectsWithoutAPortalOrACacheDirectory) {
    ReactHost reactHost;

    load(reactHost, "(async () => {"
                    "  await pick({ copyToCacheDirectory: false });"
                    "  await pick({ copyToCacheDirectory: false });"
                    "  await pick({});"
                    "  try { ExpoDocumentPicker.getDocumentAsync(); } catch (error) { lines.push('threw'); }"
                    "  finish();"
                    "})();");

    const std::string refused = "Failed to pick a document: this host has no desktop portal to pick files through\n";

    EXPECT_EQ(awaitGlobalString(reactHost, "pickerTrace"),
              refused + refused + "ERR_UNAVAILABLE: This host has no cache directory to copy documents into.\nthrew");
}

TEST_F(ExpoDocumentPickerModuleTest, ClosingTheApplicationStopsAnOpenChooserAndCopiesNothing) {
    const ScopedEnvironment cacheHome("XDG_CACHE_HOME", (root_ / "cache").c_str());
    std::atomic<bool> isWaiting{false};
    std::atomic<bool> wasStopped{false};

    {
        ReactHost reactHost;

        configure(reactHost);
        reactHost.documentPicking().choose =
            [&](const FileChooserRequest&,
                const std::atomic<bool>& stopping) -> std::optional<std::vector<std::string>> {
            isWaiting.store(true);

            while (!stopping.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }

            wasStopped.store(true);

            return std::vector<std::string>{"file://" + (root_ / "notes.txt").string()};
        };
        load(reactHost, "pick({});");

        while (!isWaiting.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    EXPECT_TRUE(wasStopped.load());
    EXPECT_TRUE(std::filesystem::is_empty(root_ / "cache" / "org.example.app" / "DocumentPicker"));
}

} // namespace
} // namespace react_native_linux
