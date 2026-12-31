#include "FakeFileChooser.h"

#include <cstring>
#include <utility>

namespace react_native_linux {

namespace {

constexpr char kRequestInterface[] = "org.freedesktop.portal.Request";

std::vector<std::string> readMimeTypes(sd_bus_message* message) {
    std::vector<std::string> mimeTypes;
    const char* label = nullptr;
    const char* mimeType = nullptr;
    std::uint32_t kind = 0;

    sd_bus_message_enter_container(message, 'v', "a(sa(us))");
    sd_bus_message_enter_container(message, 'a', "(sa(us))");

    while (sd_bus_message_enter_container(message, 'r', "sa(us)") > 0) {
        sd_bus_message_read(message, "s", &label);
        sd_bus_message_enter_container(message, 'a', "(us)");

        while (sd_bus_message_read(message, "(us)", &kind, &mimeType) > 0) {
            mimeTypes.emplace_back(mimeType);
        }

        sd_bus_message_exit_container(message);
        sd_bus_message_exit_container(message);
    }

    sd_bus_message_exit_container(message);
    sd_bus_message_exit_container(message);

    return mimeTypes;
}

FakeFileChooser::Request readRequest(sd_bus_message* call) {
    FakeFileChooser::Request request;
    const char* parentWindow = nullptr;
    const char* title = nullptr;
    const char* key = nullptr;
    int multiple = 0;

    sd_bus_message_read(call, "ss", &parentWindow, &title);
    request.parentWindow = parentWindow;
    request.title = title;
    sd_bus_message_enter_container(call, 'a', "{sv}");

    while (sd_bus_message_enter_container(call, 'e', "sv") > 0) {
        sd_bus_message_read(call, "s", &key);

        if (std::strcmp(key, "multiple") == 0) {
            sd_bus_message_read(call, "v", "b", &multiple);
            request.multiple = multiple != 0;
        } else {
            request.mimeTypes = readMimeTypes(call);
        }

        sd_bus_message_exit_container(call);
    }

    sd_bus_message_exit_container(call);

    return request;
}

void respond(sd_bus* bus, const std::string& handle, std::uint32_t code, const std::vector<std::string>& uris) {
    sd_bus_message* signal = nullptr;

    sd_bus_message_new_signal(bus, &signal, handle.c_str(), kRequestInterface, "Response");
    sd_bus_message_append(signal, "u", code);
    sd_bus_message_open_container(signal, 'a', "{sv}");
    sd_bus_message_append(signal, "{sv}", "writable", "b", 1);
    sd_bus_message_open_container(signal, 'e', "sv");
    sd_bus_message_append(signal, "s", "uris");
    sd_bus_message_open_container(signal, 'v', "as");
    sd_bus_message_open_container(signal, 'a', "s");

    for (const std::string& uri : uris) {
        sd_bus_message_append(signal, "s", uri.c_str());
    }

    for (int container = 0; container < 4; ++container) {
        sd_bus_message_close_container(signal);
    }

    sd_bus_send(bus, signal, nullptr);
    sd_bus_message_unref(signal);
}

/** As the broker would say it: the client takes `NameOwnerChanged` from no other sender. */
void changeOwner(sd_bus* bus, const char* name, const std::string& from, const std::string& to) {
    sd_bus_message* signal = nullptr;

    sd_bus_message_new_signal(bus, &signal, "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameOwnerChanged");
    sd_bus_message_set_sender(signal, "org.freedesktop.DBus");
    sd_bus_message_append(signal, "sss", name, from.c_str(), to.c_str());
    sd_bus_send(bus, signal, nullptr);
    sd_bus_message_unref(signal);
}

} // namespace

FakeFileChooser::FakeFileChooser(Behavior behavior) : behavior_(std::move(behavior)) {}

std::vector<FakeFileChooser::Request> FakeFileChooser::requests() const {
    const std::lock_guard<std::mutex> lock(mutex_);

    return requests_;
}

void FakeFileChooser::answer(sd_bus_message* call) {
    const Request request = readRequest(call);
    std::size_t index = 0;

    {
        const std::lock_guard<std::mutex> lock(mutex_);

        index = requests_.size();
        requests_.push_back(request);
    }

    if (behavior_.log) {
        behavior_.log("OpenFile parent='" + request.parentWindow + "' multiple=" + (request.multiple ? "1" : "0"));
    }

    if (behavior_.failsCalls) {
        sd_bus_reply_method_errorf(call, SD_BUS_ERROR_ACCESS_DENIED, "injected failure");

        return;
    }

    sd_bus* const bus = sd_bus_message_get_bus(call);
    const std::string handle = "/org/freedesktop/portal/desktop/request/fake/" + std::to_string(index);

    sd_bus_reply_method_return(call, "o", handle.c_str());

    if (behavior_.ownerChange.has_value()) {
        changeOwner(bus, "org.example.Other", ":1.7", "");
        changeOwner(bus, "org.freedesktop.portal.Desktop", behavior_.ownerChange->first, behavior_.ownerChange->second);
    }

    if (!behavior_.neverResponds) {
        const bool picks = index < behavior_.selections.size();

        // Another request's answer, which a caller must not take for its own.
        respond(bus, handle + "/other", 0, {"file:///elsewhere"});
        respond(bus, handle, picks ? 0 : behavior_.cancelCode,
                picks ? behavior_.selections[index] : std::vector<std::string>{});
    }
}

} // namespace react_native_linux
