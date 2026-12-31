#include "FileChooserPortal.h"

#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace react_native_linux {

namespace {

constexpr char kDestination[] = "org.freedesktop.portal.Desktop";
constexpr char kPath[] = "/org/freedesktop/portal/desktop";
constexpr char kInterface[] = "org.freedesktop.portal.FileChooser";
constexpr std::uint32_t kMimeTypeFilter = 1;
constexpr std::uint64_t kStoppingPollMicroseconds = 50'000;
constexpr char kPortalOwnerMatch[] = "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
                                     "member='NameOwnerChanged',arg0='org.freedesktop.portal.Desktop'";

using Message = std::unique_ptr<sd_bus_message, decltype(&sd_bus_message_unref)>;

/** What the signals of one call have said so far. */
struct Answer {
    std::string handle;
    std::optional<std::uint32_t> response;
    std::vector<std::string> uris;
    bool isPortalGone{false};
};

void readUris(sd_bus_message* message, std::vector<std::string>& uris) {
    const char* key = nullptr;
    const char* uri = nullptr;

    sd_bus_message_enter_container(message, 'a', "{sv}");

    while (sd_bus_message_enter_container(message, 'e', "sv") > 0) {
        sd_bus_message_read(message, "s", &key);

        if (std::strcmp(key, "uris") == 0) {
            sd_bus_message_enter_container(message, 'v', "as");
            sd_bus_message_enter_container(message, 'a', "s");

            while (sd_bus_message_read(message, "s", &uri) > 0) {
                uris.emplace_back(uri);
            }

            sd_bus_message_exit_container(message);
            sd_bus_message_exit_container(message);
        } else {
            sd_bus_message_skip(message, "v");
        }

        sd_bus_message_exit_container(message);
    }
}

int onResponse(sd_bus_message* message, void* userData, sd_bus_error* /*error*/) {
    auto* const answer = static_cast<Answer*>(userData);
    std::uint32_t response = 0;

    if (answer->handle == sd_bus_message_get_path(message) && sd_bus_message_read(message, "u", &response) > 0) {
        readUris(message, answer->uris);
        answer->response = response;
    }

    return 0;
}

/** The portal that took the call has left when its name had an owner; an empty one is a portal the call started. */
int onPortalOwnerChanged(sd_bus_message* message, void* userData, sd_bus_error* /*error*/) {
    const char* name = nullptr;
    const char* oldOwner = nullptr;

    if (sd_bus_message_read(message, "ss", &name, &oldOwner) > 0 && *oldOwner != '\0') {
        static_cast<Answer*>(userData)->isPortalGone = true;
    }

    return 0;
}

Message openFileCall(sd_bus* bus, const FileChooserRequest& request) {
    sd_bus_message* call = nullptr;

    sd_bus_message_new_method_call(bus, &call, kDestination, kPath, kInterface, "OpenFile");
    sd_bus_message_append(call, "ss", "", request.multiple ? "Open Files" : "Open File");
    sd_bus_message_open_container(call, 'a', "{sv}");
    sd_bus_message_append(call, "{sv}", "multiple", "b", static_cast<int>(request.multiple));

    if (!request.mimeTypes.empty()) {
        sd_bus_message_open_container(call, 'e', "sv");
        sd_bus_message_append(call, "s", "filters");
        sd_bus_message_open_container(call, 'v', "a(sa(us))");
        sd_bus_message_open_container(call, 'a', "(sa(us))");
        sd_bus_message_open_container(call, 'r', "sa(us)");
        sd_bus_message_append(call, "s", "Allowed files");
        sd_bus_message_open_container(call, 'a', "(us)");

        for (const std::string& mimeType : request.mimeTypes) {
            sd_bus_message_append(call, "(us)", kMimeTypeFilter, mimeType.c_str());
        }

        for (int container = 0; container < 5; ++container) {
            sd_bus_message_close_container(call);
        }
    }

    sd_bus_message_close_container(call);

    return {call, &sd_bus_message_unref};
}

} // namespace

FileChooserPortal::FileChooserPortal(SdBusOpener openBus, std::chrono::microseconds timeout)
    : openBus_(std::move(openBus)), timeout_(timeout) {}

std::optional<std::vector<std::string>> FileChooserPortal::openFiles(const FileChooserRequest& request,
                                                                     const std::atomic<bool>& stopping) const {
    Answer answer;
    sd_bus* opened = nullptr;
    const int connected = openBus_(&opened);
    const std::unique_ptr<sd_bus, decltype(&sd_bus_close_unref)> bus(opened, &sd_bus_close_unref);

    if (connected < 0) {
        throw std::system_error(-connected, std::generic_category(), "cannot open the session bus");
    }

    // Both matches go in before the call, so an answer that overtakes the reply is still queued for them.
    sd_bus_set_method_call_timeout(bus.get(), timeout_.count());
    sd_bus_match_signal(bus.get(), nullptr, nullptr, nullptr, "org.freedesktop.portal.Request", "Response", &onResponse,
                        &answer);
    sd_bus_add_match(bus.get(), nullptr, kPortalOwnerMatch, &onPortalOwnerChanged, &answer);

    SdBusError error;
    sd_bus_message* reply = nullptr;
    const Message call = openFileCall(bus.get(), request);
    const int called = sd_bus_call(bus.get(), call.get(), 0, &error.value, &reply);
    const Message owned(reply, &sd_bus_message_unref);
    const char* handle = nullptr;

    if (called < 0 || sd_bus_message_read(reply, "o", &handle) < 0) {
        sd_bus_error_set_errno(&error.value, called < 0 ? called : -EBADMSG);

        throw std::runtime_error(std::string("the FileChooser portal refused it: ") + error.value.name);
    }

    answer.handle = handle;

    while (!answer.response.has_value()) {
        if (stopping.load()) {
            return std::nullopt;
        }

        const int processed = sd_bus_process(bus.get(), nullptr);

        if (processed < 0 || answer.isPortalGone) {
            throw std::runtime_error("the FileChooser portal went away while its chooser was open");
        }

        if (processed == 0) {
            sd_bus_wait(bus.get(), kStoppingPollMicroseconds);
        }
    }

    // 1 is Cancel; xdg-desktop-portal-gtk answers 2 when the dialog's window is closed.
    if (answer.response.value() != 0) {
        return std::nullopt;
    }

    return std::move(answer.uris);
}

} // namespace react_native_linux
