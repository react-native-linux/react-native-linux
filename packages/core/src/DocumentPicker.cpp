#include "DocumentPicker.h"

#include "ExpoCrypto.h"
#include "ExpoFileSystem.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fcntl.h>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace react_native_linux {

namespace {

constexpr std::int64_t kMillisecondsPerSecond = 1000;
constexpr std::int64_t kNanosecondsPerMillisecond = 1'000'000;
constexpr std::size_t kCopyChunkBytes = 1024UL * 1024UL;
constexpr std::size_t kMaximumFileNameBytes = 255;

/** `source`'s bytes in a new file `to`, in chunks so that `stopping` ends a long copy. A failed copy leaves no file. */
std::uintmax_t copyUnlessStopping(std::FILE& source, const std::filesystem::path& to, const std::string& name,
                                  const std::atomic<bool>& stopping) {
    std::ofstream copy(to, std::ios::binary);
    std::vector<char> chunk(kCopyChunkBytes);
    std::uintmax_t copied = 0;

    while (!stopping.load() && copy && std::feof(&source) == 0 && std::ferror(&source) == 0) {
        const std::size_t count = std::fread(chunk.data(), 1, chunk.size(), &source);

        copy.write(chunk.data(), static_cast<std::streamsize>(count));
        copied += count;
    }

    copy.close();

    if (std::feof(&source) == 0 || !copy) {
        std::filesystem::remove(to);

        throw std::runtime_error("'" + name + "' could not be copied");
    }

    return copied;
}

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
                              const std::filesystem::path& mimeGlobs, const std::atomic<bool>& stopping) {
    if (!uri.starts_with("file:")) {
        throw std::runtime_error("the file chooser returned '" + uri + "', which is not a local file");
    }

    std::filesystem::path path = pathFromFileUri(uri);
    const std::string name = path.filename().string();

    // Opened once and checked by its descriptor, so what is copied is what was checked; a FIFO cannot block the open.
    const std::unique_ptr<std::FILE, int (*)(std::FILE*)> source(
        ::fdopen(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK), "rb"), &std::fclose);

    struct stat status {};

    if (source == nullptr || ::fstat(::fileno(source.get()), &status) != 0 || !S_ISREG(status.st_mode)) {
        throw std::runtime_error("'" + name + "' is not a readable file");
    }

    auto size = static_cast<std::uintmax_t>(status.st_size);

    if (copyInto.has_value()) {
        std::filesystem::create_directories(copyInto.value());
        // The copy does not keep its source's mode, so the directory keeps a private file private.
        std::filesystem::permissions(copyInto.value(), std::filesystem::perms::owner_all);

        const std::string identifier = randomUuid();
        const std::string extension = path.extension().string();
        const bool keepsExtension = identifier.size() + extension.size() <= kMaximumFileNameBytes;
        const std::filesystem::path copy = copyInto.value() / (keepsExtension ? identifier + extension : identifier);

        size = copyUnlessStopping(*source, copy, name, stopping);
        path = copy;
    }

    return {.uri = fileUriFromPath(path, FileSystemEntryKind::File),
            .name = name,
            .size = size,
            .lastModified =
                status.st_mtim.tv_sec * kMillisecondsPerSecond + status.st_mtim.tv_nsec / kNanosecondsPerMillisecond,
            .mimeType = mimeTypeForFileName(name, mimeGlobs)};
}

} // namespace react_native_linux
