#pragma once

#include <react/renderer/graphics/Rect.h>

class SkCanvas;

namespace react_native_linux {

struct SvgNode;
void paintSvg(SkCanvas& canvas, const SvgNode& root, const facebook::react::Rect& frame);

} // namespace react_native_linux
