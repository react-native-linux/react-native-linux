#include "SvgPainter.h"

#include "SvgContent.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkPathEffect.h"
#include "include/core/SkRRect.h"
#include "include/effects/SkDashPathEffect.h"
#include "include/utils/SkParsePath.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace react_native_linux {
namespace {

struct Viewport {
    float width, height, diagonal;
};

SkPath shapePath(const SvgNode& node, Viewport viewport) {
    if (node.component == "RNSVGPath") {
        if (node.path.empty()) {
            return {};
        }
        if (node.path.find('\0') == std::string::npos) {
            if (auto path = SkParsePath::FromSVGString(node.path.c_str()); path && path->isFinite()) {
                return *path;
            }
        }
        warnSvg("RNSVGPath d (invalid SVG path data, skipping shape)");
        return {};
    }
    const float x = svgLength(node.x, viewport.width);
    const float y = svgLength(node.y, viewport.height);
    const float width = svgLength(node.width, viewport.width);
    const float height = svgLength(node.height, viewport.height);
    const float radiusX = svgLength(node.radiusX, viewport.width);
    const float radiusY = svgLength(node.radiusY, viewport.height);
    SkPathBuilder path;
    if (node.component == "RNSVGLine") {
        path.moveTo(x, y).lineTo(width, height);
    } else if (node.component == "RNSVGRect" && width > 0 && height > 0) {
        path.addRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(x, y, width, height), std::min(radiusX, width / 2),
                                          std::min(radiusY, height / 2)));
    } else if (node.component == "RNSVGCircle") {
        const float radius = svgLength(node.radiusX, viewport.diagonal);
        if (radius > 0) {
            path.addCircle(x, y, radius);
        }
    } else if (node.component == "RNSVGEllipse" && radiusX > 0 && radiusY > 0) {
        path.addOval(SkRect::MakeLTRB(x - radiusX, y - radiusY, x + radiusX, y + radiusY));
    }
    return path.detach();
}

void paintShape(SkCanvas& canvas, const SvgNode& node, const SvgStyle& style, Viewport viewport) {
    auto path = shapePath(node, viewport);
    if (path.isEmpty() || !path.isFinite()) {
        return;
    }
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setColor(style.fill.value_or(style.color));
    if (paint.getAlpha() && style.fillOpacity > 0) {
        path.setFillType(style.fillRule == 0 ? SkPathFillType::kEvenOdd : SkPathFillType::kWinding);
        paint.setAlphaf(paint.getAlphaf() * std::min(style.fillOpacity, 1.0F));
        canvas.drawPath(path, paint);
    }
    paint.setColor(style.stroke.value_or(style.color));
    const float width = svgLength(style.strokeWidth, viewport.diagonal);
    if (!paint.getAlpha() || !(style.strokeOpacity > 0) || width <= 0) {
        return;
    }
    paint.setAlphaf(paint.getAlphaf() * std::min(style.strokeOpacity, 1.0F));
    paint.setStyle(SkPaint::kStroke_Style);
    paint.setStrokeWidth(width);
    paint.setStrokeCap(static_cast<SkPaint::Cap>(std::clamp(style.strokeLinecap, 0, 2)));
    paint.setStrokeJoin(static_cast<SkPaint::Join>(std::clamp(style.strokeLinejoin, 0, 2)));
    paint.setStrokeMiter(style.strokeMiterlimit);
    if (style.strokeDasharray && !style.strokeDasharray->empty()) {
        std::vector<float> intervals;
        intervals.reserve(style.strokeDasharray->size());
        for (const auto& interval : *style.strokeDasharray) {
            intervals.push_back(svgLength(interval, viewport.diagonal));
        }
        paint.setPathEffect(SkDashPathEffect::Make(intervals, style.strokeDashoffset));
    }
    canvas.drawPath(path, paint);
}

void paintNode(SkCanvas& canvas, const SvgNode& node, const SvgStyle& parent, Viewport viewport) {
    if (!(node.opacity > 0)) {
        return;
    }
    SkAutoCanvasRestore restore(&canvas, true);
    const auto& matrix = node.matrix;
    if (!matrix.empty()) {
        if (matrix.size() != 6 || !std::ranges::all_of(matrix, [](float value) { return std::isfinite(value); })) {
            warnSvg("matrix (expected six finite numbers)");
            return;
        }
        canvas.concat(SkMatrix::MakeAll(matrix[0], matrix[2], matrix[4], matrix[1], matrix[3], matrix[5], 0, 0, 1));
    }
    if (node.opacity < 1) {
        canvas.saveLayerAlphaf(nullptr, node.opacity);
    }
    const auto style = svgStyle(node, parent);
    if (node.isRoot || node.component == "RNSVGGroup") {
        for (const auto& child : node.children) {
            paintNode(canvas, *child, style, viewport);
        }
    } else {
        paintShape(canvas, node, style, viewport);
    }
}

} // namespace

void paintSvg(SkCanvas& canvas, const SvgNode& root, const facebook::react::Rect& frame) {
    const auto [width, height] = frame.size;
    const auto transform = svgViewport(root, width, height);
    if (!(transform.scaleX > 0 && transform.scaleY > 0)) {
        return;
    }
    SkAutoCanvasRestore restore(&canvas, true);
    canvas.translate(frame.origin.x, frame.origin.y);
    canvas.clipRect(SkRect::MakeWH(width, height));
    canvas.translate(transform.translateX, transform.translateY);
    canvas.scale(transform.scaleX, transform.scaleY);
    const float userWidth = width / transform.scaleX;
    const float userHeight = height / transform.scaleY;
    SvgStyle initial;
    initial.color = SK_ColorBLACK;
    paintNode(canvas, root, initial,
              {userWidth, userHeight, std::hypot(userWidth, userHeight) / std::numbers::sqrt2_v<float>});
}

} // namespace react_native_linux
