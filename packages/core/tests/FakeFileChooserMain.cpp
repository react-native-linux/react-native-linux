#include "FakeBusService.h"
#include "FakeFileChooser.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

/**
 * `rnl_fake_portal`: `FakeFileChooser` on the session bus, owning `org.freedesktop.portal.Desktop`. Its first chooser
 * picks two files it writes under `$XDG_RUNTIME_DIR`, with a space, a percent sign and non-ASCII in their names, and
 * every later one is cancelled. It prints `[fake-portal] ready` once it owns the name, and runs until killed.
 */
namespace {

int onCall(sd_bus_message* message, void* userData, sd_bus_error* /*error*/) {
    if (sd_bus_message_is_method_call(message, "org.freedesktop.portal.FileChooser", "OpenFile") <= 0) {
        return 0;
    }

    static_cast<react_native_linux::FakeFileChooser*>(userData)->answer(message);

    return 1;
}

} // namespace

int main() {
    const char* runtimeDirectory = std::getenv("XDG_RUNTIME_DIR");
    const react_native_linux::SessionBus bus = react_native_linux::openSessionBus();

    if (runtimeDirectory == nullptr || bus == nullptr) {
        std::cerr << "[fake-portal] no session bus or runtime directory\n";

        return 1;
    }

    const std::filesystem::path directory = std::filesystem::path(runtimeDirectory) / "picked";

    std::filesystem::create_directories(directory);
    std::ofstream(directory / "50% off.txt") << "half";
    std::ofstream(directory / "звіт.pdf") << "%PDF-1.7";

    const std::string base = "file://" + directory.string();
    react_native_linux::FakeFileChooser::Behavior picking;

    picking.selections = {{base + "/50%25%20off.txt", base + "/%D0%B7%D0%B2%D1%96%D1%82.pdf"}};
    picking.log = [](const std::string& line) { std::cout << "[fake-portal] " << line << std::endl; };

    react_native_linux::FakeFileChooser chooser(picking);

    if (sd_bus_add_filter(bus.get(), nullptr, &onCall, &chooser) < 0) {
        std::cerr << "[fake-portal] cannot watch the bus\n";

        return 1;
    }

    return react_native_linux::serveSessionBus(bus.get(), "fake-portal", "org.freedesktop.portal.Desktop");
}
