#include "DocumentPicker.h"

#include "ExpoCrypto.h"
#include "ExpoFileSystem.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace react_native_linux {

namespace {

constexpr std::int64_t kMillisecondsPerSecond = 1000;
constexpr std::int64_t kNanosecondsPerMillisecond = 1'000'000;

} // namespace

std::optional<std::string> mimeTypeForFileName(std::string_view name, const std::filesystem::path& globs) {
    std::string extension = std::filesystem::path(name).extension().string();

    std::ranges::transform(extension, extension.begin(),
                           [](unsigned char character) { return std::tolower(character); });

    const std::string wanted = "*" + extension;
    std::ifstream database(globs);
    std::string line;

    // `weight:type:glob[:flags]`, which `update-mime-database` writes highest weight first.
    while (std::getline(database, line)) {
        const std::size_t typeStart = line.find(':') + 1;
        const std::size_t globStart = line.find(':', typeStart) + 1;

        if (line.substr(globStart, line.find(':', globStart) - globStart) == wanted) {
            return line.substr(typeStart, globStart - typeStart - 1);
        }
    }

    return std::nullopt;
}

PickedDocument pickedDocument(const std::string& uri, const std::optional<std::filesystem::path>& copyInto,
                              const std::filesystem::path& mimeGlobs) {
    if (!uri.starts_with("file:")) {
        throw std::runtime_error("the file chooser returned '" + uri + "', which is not a local file");
    }

    std::filesystem::path path = pathFromFileUri(uri);
    const std::string name = path.filename().string();

    struct stat status {};

    if (::stat(path.c_str(), &status) != 0 || !S_ISREG(status.st_mode) || ::access(path.c_str(), R_OK) != 0) {
        throw std::runtime_error("'" + name + "' is not a readable file");
    }

    if (copyInto.has_value()) {
        std::filesystem::create_directories(copyInto.value());
        const std::filesystem::path copy = copyInto.value() / (randomUuid() + path.extension().string());

        std::filesystem::copy_file(path, copy);
        path = copy;
    }

    return {.uri = fileUriFromPath(path, FileSystemEntryKind::File),
            .name = name,
            .size = static_cast<std::uintmax_t>(status.st_size),
            .lastModified =
                status.st_mtim.tv_sec * kMillisecondsPerSecond + status.st_mtim.tv_nsec / kNanosecondsPerMillisecond,
            .mimeType = mimeTypeForFileName(name, mimeGlobs)};
}

} // namespace react_native_linux
