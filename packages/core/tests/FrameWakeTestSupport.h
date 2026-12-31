#pragma once

#include "FrameWake.h"

#include <poll.h>

namespace react_native_linux {

/** Whether the frame loop, asleep since the last call, would have been woken; it is asleep again afterwards. */
inline bool takeFrameWake(FrameWake& frameWake = FrameWake::shared()) {
    pollfd descriptor{.fd = frameWake.descriptor(), .events = POLLIN, .revents = 0};
    const bool isAwake = poll(&descriptor, 1, 0) == 1;

    frameWake.drain();

    return isAwake;
}

} // namespace react_native_linux
