#include "FakeBusService.h"
#include "FakeNotificationDaemon.h"

#include <iostream>
#include <string>

/**
 * `rnl_fake_notifications`: `FakeNotificationDaemon` on the session bus, owning `org.freedesktop.Notifications` and
 * clicking every notification it shows, so the `expo-notifications` e2e sees the call the window makes and the
 * response that comes back. It prints `[fake-notifications] ready` once it owns the name, and runs until killed.
 */
int main() {
    const react_native_linux::SessionBus bus = react_native_linux::openSessionBus();

    if (bus == nullptr) {
        std::cerr << "[fake-notifications] no session bus\n";

        return 1;
    }

    react_native_linux::FakeNotificationDaemon::Behavior clicking;

    clicking.invokedAction = "default";
    clicking.log = [](const std::string& line) { std::cout << "[fake-notifications] " << line << std::endl; };

    const react_native_linux::FakeNotificationDaemon daemon(bus.get(), clicking);

    return react_native_linux::serveSessionBus(bus.get(), "fake-notifications", "org.freedesktop.Notifications");
}
