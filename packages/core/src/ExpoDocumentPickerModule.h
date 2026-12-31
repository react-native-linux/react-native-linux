#pragma once

#include "DocumentPicker.h"
#include "SerialWorker.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace facebook::react {
class CallInvoker;
class TurboModule;
} // namespace facebook::react

namespace react_native_linux {

/**
 * What `ExpoDocumentPicker` picks files with. `WindowSession` points `choose` at the FileChooser portal
 * (`FileChooserPortal.h`); a host that leaves it alone says it has none.
 *
 * Threading contract: `choose`, `cacheDirectory` and `mimeGlobs` are assigned before the bundle runs. `choose` is
 * called only from `worker`, its own because a chooser stays open as long as the user likes, and must return soon after
 * `stopping` turns true, which the destructor sets before the worker joins. `isPicking` is set on the JavaScript thread
 * and cleared on the worker.
 */
struct DocumentPicking {
    std::function<std::optional<std::vector<std::string>>(const FileChooserRequest&, const std::atomic<bool>& stopping)>
        choose = [](const FileChooserRequest&, const std::atomic<bool>&) -> std::optional<std::vector<std::string>> {
        throw std::runtime_error("this host has no desktop portal to pick files through");
    };
    /** The application's cache directory, which copies go under; unset on a host that has none. */
    std::optional<std::filesystem::path> cacheDirectory;
    std::filesystem::path mimeGlobs = kSystemMimeGlobs;
    std::atomic<bool> isPicking{false};
    std::atomic<bool> stopping{false};
    SerialWorker worker{SerialWorker::OnDestroy::discardQueued};

    DocumentPicking() = default;
    DocumentPicking(const DocumentPicking&) = delete;
    DocumentPicking(DocumentPicking&&) = delete;
    DocumentPicking& operator=(const DocumentPicking&) = delete;
    DocumentPicking& operator=(DocumentPicking&&) = delete;

    ~DocumentPicking() { stopping.store(true); }
};

/**
 * `ExpoDocumentPicker`, the native module upstream expo-document-picker's JavaScript requires. `getDocumentAsync`
 * answers as Android's does: `copyToCacheDirectory` copies each file into `Paths.cache/DocumentPicker`, `base64` is
 * the web's alone, and a second call while a chooser is open rejects.
 */
std::shared_ptr<facebook::react::TurboModule>
makeExpoDocumentPickerModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker, DocumentPicking& picking);

} // namespace react_native_linux
