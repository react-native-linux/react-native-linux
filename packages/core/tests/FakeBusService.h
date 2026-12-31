#pragma once

#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <systemd/sd-bus.h>

/** What the `main` of each fake desktop service on the e2e's private session bus shares. */
namespace react_native_linux {

struct SessionBusClose {
    void operator()(sd_bus* bus) const noexcept { sd_bus_flush_close_unref(bus); }
};

using SessionBus = std::unique_ptr<sd_bus, SessionBusClose>;

/** Null when there is no session bus. */
inline SessionBus openSessionBus() {
    sd_bus* opened = nullptr;

    return SessionBus(sd_bus_open_user(&opened) < 0 ? nullptr : opened);
}

/** Owns `name`, prints `[tag] ready`, and serves `bus` until killed. Returns only on failure. */
inline int serveSessionBus(sd_bus* bus, const std::string& tag, const char* name) {
    if (sd_bus_request_name(bus, name, 0) < 0) {
        std::cerr << "[" << tag << "] cannot own " << name << "\n";

        return 1;
    }

    std::cout << "[" << tag << "] ready" << std::endl;

    while (sd_bus_process(bus, nullptr) >= 0) {
        sd_bus_wait(bus, UINT64_MAX);
    }

    return 1;
}

} // namespace react_native_linux
