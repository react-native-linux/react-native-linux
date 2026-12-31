#pragma once

#include "DocumentPicker.h"
#include "OpenUriPortal.h"
#include "SdBus.h"

#include <atomic>
#include <chrono>
#include <optional>
#include <string>
#include <systemd/sd-bus.h>
#include <vector>

namespace react_native_linux {

/**
 * The xdg-desktop-portal's `org.freedesktop.portal.FileChooser` on the session bus (#650). The parent window handle is
 * empty, so the chooser is not modal to the application's window; a handle needs xdg-foreign (see the docs).
 *
 * Each call has its own connection: the portal dismisses a chooser as soon as its caller leaves the bus, so returning
 * early takes the dialog with it.
 */
class FileChooserPortal final {
public:
    explicit FileChooserPortal(SdBusOpener openBus = sd_bus_open_user,
                               std::chrono::microseconds timeout = kPortalCallTimeout);

    /**
     * Blocks until the user answers, so never on the JavaScript thread. Returns the chosen URIs, or `nullopt` when the
     * chooser was dismissed or `stopping` turned true. Throws when the portal cannot be asked, or leaves the bus
     * while its chooser is open.
     */
    [[nodiscard]] std::optional<std::vector<std::string>> openFiles(const FileChooserRequest& request,
                                                                    const std::atomic<bool>& stopping) const;

private:
    SdBusOpener openBus_;
    std::chrono::microseconds timeout_;
};

} // namespace react_native_linux
