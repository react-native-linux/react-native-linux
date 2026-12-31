#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace react_native_linux {

/** freedesktop's shared-mime-info database, the one MIME type table this platform reads. */
inline constexpr char kSystemMimeGlobs[] = "/usr/share/mime/globs2";

/** What a file chooser is asked for; no `mimeTypes` means any file. */
struct FileChooserRequest {
    bool multiple{false};
    std::vector<std::string> mimeTypes;
};

/** One entry of `expo-document-picker`'s `assets`. */
struct PickedDocument {
    std::string uri;
    std::string name;
    std::uintmax_t size{0};
    std::int64_t lastModified{0};
    std::optional<std::string> mimeType;
};

/** The type `globs` gives a file of this name by its extension; `nullopt` when it names none. */
[[nodiscard]] std::optional<std::string> mimeTypeForFileName(std::string_view name, const std::filesystem::path& globs);

/**
 * The file at the chooser's `uri`, copied under a new name into `copyInto` when there is one, as
 * `expo-document-picker` copies into its cache. Throws for anything but a readable regular file on this machine, and
 * for a copy that fails or that `stopping` cuts short.
 */
[[nodiscard]] PickedDocument pickedDocument(const std::string& uri,
                                            const std::optional<std::filesystem::path>& copyInto,
                                            const std::filesystem::path& mimeGlobs, const std::atomic<bool>& stopping);

} // namespace react_native_linux
