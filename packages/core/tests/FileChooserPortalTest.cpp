#include "FileChooserPortal.h"

#include "FakeFileChooser.h"
#include "PeerBus.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

using react_native_linux::FakeFileChooser;
using react_native_linux::FileChooserPortal;
using react_native_linux::test_support::failingWith;
using react_native_linux::test_support::failureOf;
using react_native_linux::test_support::PeerBus;

/** A `FakeFileChooser` on a `PeerBus`, and a portal client connected to it. */
struct Rig {
    explicit Rig(FakeFileChooser::Behavior behavior) : chooser(std::move(behavior)) {}

    std::optional<std::vector<std::string>> open(const react_native_linux::FileChooserRequest& request = {}) {
        const std::atomic<bool> stopping{false};

        return FileChooserPortal(peer.opener()).openFiles(request, stopping);
    }

    FakeFileChooser chooser;
    PeerBus peer{[this](sd_bus_message* call) {
        chooser.answer(call);

        return true;
    }};
};

TEST(FileChooserPortalTest, ReturnsWhatTheUserPickedAndAsksWithNoParentWindow) {
    Rig rig({.selections = {{"file:///tmp/a%20b", "file:///tmp/c"}}});

    EXPECT_EQ(rig.open({.multiple = true, .mimeTypes = {"image/*", "application/pdf"}}),
              (std::vector<std::string>{"file:///tmp/a%20b", "file:///tmp/c"}));

    const std::vector<FakeFileChooser::Request> requests = rig.chooser.requests();

    ASSERT_EQ(requests.size(), 1U);
    EXPECT_EQ(requests[0].parentWindow, "");
    EXPECT_EQ(requests[0].title, "Open Files");
    EXPECT_TRUE(requests[0].multiple);
    EXPECT_EQ(requests[0].mimeTypes, (std::vector<std::string>{"image/*", "application/pdf"}));
}

TEST(FileChooserPortalTest, AsksForOneFileOfAnyTypeWithoutAFilter) {
    Rig rig({.selections = {{"file:///tmp/a"}}});

    EXPECT_EQ(rig.open(), std::vector<std::string>{"file:///tmp/a"});
    EXPECT_EQ(rig.chooser.requests()[0].title, "Open File");
    EXPECT_FALSE(rig.chooser.requests()[0].multiple);
    EXPECT_TRUE(rig.chooser.requests()[0].mimeTypes.empty());
}

TEST(FileChooserPortalTest, ACancelledOrClosedChooserPicksNothing) {
    EXPECT_EQ(Rig({}).open(), std::nullopt);
    EXPECT_EQ(Rig({.cancelCode = 2}).open(), std::nullopt);
}

TEST(FileChooserPortalTest, StopsWaitingWhenTheApplicationCloses) {
    Rig rig({.neverResponds = true});
    std::atomic<bool> stopping{false};
    std::thread closing([&stopping] {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        stopping.store(true);
    });

    EXPECT_EQ(FileChooserPortal(rig.peer.opener()).openFiles({}, stopping), std::nullopt);
    closing.join();
}

TEST(FileChooserPortalTest, ThrowsWithoutABusWhenRefusedOrWhenThePortalLeaves) {
    const std::atomic<bool> stopping{false};

    EXPECT_NE(failureOf([&] {
                  (void)FileChooserPortal(failingWith(-ENOENT)).openFiles({}, stopping);
              }).find("cannot open the session bus"),
              std::string::npos);
    EXPECT_EQ(failureOf([] { (void)Rig({.failsCalls = true}).open(); }),
              "the FileChooser portal refused it: org.freedesktop.DBus.Error.AccessDenied");
    EXPECT_EQ(failureOf([] { (void)Rig({.leaves = true}).open(); }),
              "the FileChooser portal went away while its chooser was open");
}

} // namespace
