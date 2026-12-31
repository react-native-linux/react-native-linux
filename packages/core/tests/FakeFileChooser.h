#pragma once

// jscpd:ignore-start — the includes of the other fake portal services, not logic.
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <systemd/sd-bus.h>
#include <utility>
#include <vector>

// jscpd:ignore-end

namespace react_native_linux {

/**
 * An `org.freedesktop.portal.FileChooser` that records what it is asked and answers at once, for
 * `FileChooserPortalTest` (on a socket pair) and the `expo-document-picker` e2e (`rnl_fake_portal`, on a private
 * session bus).
 *
 * Threading contract: `answer` runs on the thread that processes the bus; `requests` may be read from any thread.
 */
class FakeFileChooser final {
public:
    struct Request {
        std::string parentWindow;
        std::string title;
        bool multiple{false};
        std::vector<std::string> mimeTypes;
    };

    struct Behavior {
        /** What each call picks, in order; once they run out every chooser is cancelled. */
        std::vector<std::vector<std::string>> selections;
        /** The `Response` code of a cancelled chooser: 1 is Cancel, 2 a closed window. */
        std::uint32_t cancelCode{1};
        bool failsCalls{false};
        bool neverResponds{false};
        /**
         * Before responding, another name loses its owner and then the portal's name changes from the first to the
         * second; a caller that takes that for the portal leaving never reads the response.
         */
        std::optional<std::pair<std::string, std::string>> ownerChange;
        std::function<void(const std::string& line)> log;
    };

    explicit FakeFileChooser(Behavior behavior);

    /** Answers `call`, an `OpenFile`, and emits its `Response` after the reply. */
    void answer(sd_bus_message* call);

    [[nodiscard]] std::vector<Request> requests() const;

private:
    Behavior behavior_;
    mutable std::mutex mutex_;
    std::vector<Request> requests_;
};

} // namespace react_native_linux
