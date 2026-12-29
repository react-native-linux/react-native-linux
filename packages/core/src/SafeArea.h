#pragma once

#include <folly/dynamic.h>

#include <react/renderer/graphics/Rect.h>

namespace react_native_linux {

/** Every decoration mode has zero insets. `contentExtentOf` already excludes the client-side title bar. */
inline folly::dynamic safeAreaMetrics(const facebook::react::Rect& frame) {
    const folly::dynamic insets = folly::dynamic::object("top", 0)("right", 0)("bottom", 0)("left", 0);

    return folly::dynamic::object("insets", insets)("verticalCornerAdaptedInsets",
                                                    insets)("horizontalCornerAdaptedInsets", insets)(
        "frame", folly::dynamic::object("x", frame.origin.x)("y", frame.origin.y)("width", frame.size.width)(
                     "height", frame.size.height));
}

} // namespace react_native_linux
