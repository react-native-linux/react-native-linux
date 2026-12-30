#pragma once

#include "BackdropProps.h"
#include "include/core/SkRect.h"
#include "include/core/SkRefCnt.h"

class SkImageFilter;

namespace react_native_linux {

/** A Gaussian of `sigma` where the ramp is at full strength, over `band` in the canvas' local coordinates. */
sk_sp<SkImageFilter> makeProgressiveBlur(float sigma, const BackdropRamp& ramp, const SkRect& band,
                                         sk_sp<SkImageFilter> input);

} // namespace react_native_linux
