#include "FrameWake.h"

#include <cerrno>
#include <cstdint>
#include <sys/eventfd.h>
#include <system_error>
#include <unistd.h>

namespace react_native_linux {

FrameWake& FrameWake::shared() {
    static FrameWake frameWake;

    return frameWake;
}

FrameWake::FrameWake() : descriptor_(::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {
    if (descriptor_ < 0) { // COV_EXCL: eventfd fails only when the process is out of descriptors or memory
        throw std::system_error(errno, std::generic_category(), "FrameWake: eventfd"); // COV_EXCL: see the line above
    } // COV_EXCL: see the line above
}

FrameWake::~FrameWake() { ::close(descriptor_); }

void FrameWake::signal() noexcept {
    if (!isSignalled_.exchange(true)) {
        ::eventfd_write(descriptor_, 1);
    }
}

bool FrameWake::drain() noexcept {
    eventfd_t signals = 0;

    // Read before the flag is cleared: the other order could consume a new signal's write and leave its flag set,
    // and nothing would write again.
    ::eventfd_read(descriptor_, &signals);

    return isSignalled_.exchange(false);
}

bool FrameWake::isSignalled() const noexcept { return isSignalled_; }

int FrameWake::descriptor() const noexcept { return descriptor_; }

} // namespace react_native_linux
