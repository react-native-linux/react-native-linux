#include <array>
#include <iostream>
#include <memory>

// https://unpkg.com/react-native-nitro-modules@0.37.2/cpp/core/platform/NitroLogger.hpp uses unique_ptr without
// <memory>.
#include "NitroLogger.hpp"

namespace margelo::nitro {

void Logger::nativeLog([[maybe_unused]] LogLevel level, [[maybe_unused]] const char* tag,
                       [[maybe_unused]] const std::string& message) {
#ifdef NITRO_DEBUG
    constexpr std::array levels{"Debug", "Info", "Warning", "Error"};
    std::cerr << std::string("[nitro:") + levels.at(static_cast<size_t>(level)) + "] " + tag + ": " + message + '\n';
#endif
}

} // namespace margelo::nitro
