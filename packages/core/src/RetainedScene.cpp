#include "RetainedScene.h"

#include "ActivityIndicatorContent.h"
#include "BackdropProps.h"
#include "EditorModel.h"
#include "ImageContent.h"
#include "ScrollIndicator.h"
#include "SvgContent.h"
#include "SwitchContent.h"
#include "TextGeometry.h"
#include "TextInputComponent.h"

#include <react/renderer/attributedstring/AttributedString.h>
#include <react/renderer/attributedstring/TextAttributes.h>
#include <react/renderer/components/FBReactNativeSpec/Props.h>
#ifdef RNL_ENABLE_WEBGPU
#include <react/renderer/components/RNWgpuViewSpec/Props.h>
#endif
#include <react/renderer/components/image/ImageEventEmitter.h>
#include <react/renderer/components/image/ImageProps.h>
#include <react/renderer/components/image/ImageState.h>
#include <react/renderer/components/modal/ModalHostViewShadowNode.h>
#include <react/renderer/components/root/RootShadowNode.h>
#include <react/renderer/components/scrollview/ScrollViewProps.h>
#include <react/renderer/components/scrollview/ScrollViewState.h>
#include <react/renderer/components/text/ParagraphState.h>
#include <react/renderer/components/textinput/TextInputState.h>
#include <react/renderer/components/view/BaseViewProps.h>
#include <react/renderer/components/view/ViewProps.h>

// conversions.h names the PropsParserContext parameter in sixteen overloads that never read it, which -Wextra
// reports once each. It is upstream's header and the only declaration of fromRawValue for a Transform.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include <react/renderer/components/view/conversions.h>
#pragma GCC diagnostic pop

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <react/renderer/core/ConcreteState.h>
#include <react/renderer/core/PropsParserContext.h>
#include <react/renderer/core/RawValue.h>
#include <react/renderer/graphics/Color.h>
#include <react/renderer/graphics/Rect.h>
#include <react/renderer/graphics/Transform.h>
#include <react/renderer/graphics/rounding.h>
#include <react/renderer/imagemanager/primitives.h>
#include <react/utils/ContextContainer.h>

namespace react_native_linux {

#ifdef RNL_ENABLE_WEBGPU
std::optional<int> webGPUContextId(const facebook::react::ShadowView& shadowView) {
    if (const auto props = std::dynamic_pointer_cast<const facebook::react::WebGPUViewProps>(shadowView.props)) {
        return props->contextId;
    }
    return std::nullopt;
}

std::string webGPUCanvasUri(int contextId) { return "rnl-webgpu://" + std::to_string(contextId); }
#endif

/**
 * What a parent contributes to its children during the snapshot walk: the absolute origin their frames are
 * relative to, the transform they inherit, the opacity they inherit, and the clips they are cut by.
 */
struct ScenePaintState {
    facebook::react::Point origin{};
    SceneMatrix matrix{};
    float opacity{1.0F};
    std::vector<SceneClip> clips{};
};

/**
 * What one node contributes to a walk: the primitive it would paint, and the state its children inherit.
 */
struct SceneVisit {
    ScenePrimitive primitive;
    ScenePaintState childState;
};

facebook::react::Point mapPoint(const SceneMatrix& matrix, facebook::react::Point point) {
    return facebook::react::Point{.x = (matrix.scaleX * point.x) + (matrix.skewX * point.y) + matrix.translateX,
                                  .y = (matrix.skewY * point.x) + (matrix.scaleY * point.y) + matrix.translateY};
}

namespace {

template <typename Nodes>
void eraseChildTag(Nodes& nodes, facebook::react::Tag parentTag, facebook::react::Tag childTag) {
    const auto parent = nodes.find(parentTag);

    if (parent == nodes.end()) {
        return;
    }

    std::vector<facebook::react::Tag>& childTags = parent->second.childTags;
    childTags.erase(std::remove(childTags.begin(), childTags.end(), childTag), childTags.end());
}

constexpr size_t kFrameBufferSize = 128;
constexpr size_t kIndentWidth = 2;
constexpr uint32_t kAlphaShift = 24U;
constexpr uint32_t kRedShift = 16U;
constexpr uint32_t kGreenShift = 8U;
// The caret and the selection follow the same fixed accent the focus ring does, for the same reason: there is no
// theme service to ask, and reading the compositor's accent is an org.freedesktop.portal.Settings round trip.
// `cursorColor` and `selectionColor` override both, which is react-native-macos#1096.
constexpr uint32_t kDefaultCaretColorArgb = 0xFF599EFFU;
constexpr uint32_t kDefaultSelectionColorArgb = 0x59599EFFU;

// The `UISwitch` colours iOS draws in its dark appearance, which is the appearance this platform's one scene
// background is. `tintColor`, `onTintColor` and `thumbTintColor` — the props React Native's own `Switch.js`
// derives from `trackColor.false`, `trackColor.true` and `thumbColor` — override each of them.
constexpr uint32_t kSwitchDefaultTrackOffColorArgb = 0xFF39393DU;
constexpr uint32_t kSwitchDefaultTrackOnColorArgb = 0xFF34C759U;
constexpr uint32_t kSwitchDefaultThumbColorArgb = 0xFFFFFFFFU;

// A disabled control is drawn at half strength rather than in a fourth set of colours, so an app that gave the
// switch its own `trackColor` still recognises its switch when it is disabled. react-native-windows drops the
// custom colours entirely in that state; iOS keeps them and dims, and this follows iOS.
constexpr float kSwitchDisabledOpacity = 0.5F;

std::string formatFrame(const facebook::react::Rect& frame) {
    std::array<char, kFrameBufferSize> buffer{};

    std::snprintf(buffer.data(), buffer.size(), "(%.2f, %.2f, %.2f, %.2f)", static_cast<double>(frame.origin.x),
                  static_cast<double>(frame.origin.y), static_cast<double>(frame.size.width),
                  static_cast<double>(frame.size.height));

    return buffer.data();
}

std::string formatPoint(facebook::react::Point point) {
    std::array<char, kFrameBufferSize> buffer{};

    std::snprintf(buffer.data(), buffer.size(), "(%.2f, %.2f)", static_cast<double>(point.x),
                  static_cast<double>(point.y));

    return buffer.data();
}

/**
 * Composes two affine transforms so that `inner` is applied first and `outer` second.
 */
SceneMatrix composeMatrices(const SceneMatrix& outer, const SceneMatrix& inner) {
    return SceneMatrix{
        .scaleX = (outer.scaleX * inner.scaleX) + (outer.skewX * inner.skewY),
        .skewX = (outer.scaleX * inner.skewX) + (outer.skewX * inner.scaleY),
        .translateX = (outer.scaleX * inner.translateX) + (outer.skewX * inner.translateY) + outer.translateX,
        .skewY = (outer.skewY * inner.scaleX) + (outer.scaleY * inner.skewY),
        .scaleY = (outer.skewY * inner.skewX) + (outer.scaleY * inner.scaleY),
        .translateY = (outer.skewY * inner.translateX) + (outer.scaleY * inner.translateY) + outer.translateY};
}

SceneMatrix translationMatrix(float translateX, float translateY) {
    return SceneMatrix{.translateX = translateX, .translateY = translateY};
}

/**
 * React Native applies a view's transform about the centre of its frame, which is what `Transform::applyWithCenter`
 * encodes upstream. A custom `transformOrigin` is already folded into the matrix by `resolveTransform`.
 */
SceneMatrix matrixAboutCenter(const SceneMatrix& transform, facebook::react::Point center) {
    return composeMatrices(translationMatrix(center.x, center.y),
                           composeMatrices(transform, translationMatrix(-center.x, -center.y)));
}

/**
 * Reduces Fabric's resolved 4x4 transform to the 2D affine part. React Native stores the matrix so that a row
 * vector is multiplied from the left, so column 0 and column 1 of rows 0, 1 and 3 carry the whole affine.
 */
SceneMatrix toSceneMatrix(const facebook::react::Transform& transform) {
    return SceneMatrix{.scaleX = static_cast<float>(transform.matrix[0]),
                       .skewX = static_cast<float>(transform.matrix[4]),
                       .translateX = static_cast<float>(transform.matrix[12]),
                       .skewY = static_cast<float>(transform.matrix[1]),
                       .scaleY = static_cast<float>(transform.matrix[5]),
                       .translateY = static_cast<float>(transform.matrix[13])};
}

/**
 * A colour the scene has a reason to keep: a fully transparent one paints nothing, so it is stored as no colour
 * at all rather than as a colour whose alpha happens to be zero.
 */
std::optional<facebook::react::SharedColor> meaningfulColor(facebook::react::SharedColor color) {
    if (!facebook::react::isColorMeaningful(color)) {
        return std::nullopt;
    }

    return color;
}

/**
 * The `transform` operation array an animation frame carries, read back through the same `fromRawValue` overload
 * `ViewProps` parsing uses, so the fast path and the commit path cannot disagree about what an operation means.
 *
 * The parser context is inert: the transform parser takes it by reference and never reads it, and only the CSS
 * string form — which an operation array is not — would reach anything that does.
 */
facebook::react::Transform parseAnimatedTransform(const folly::dynamic& value) {
    const facebook::react::ContextContainer contextContainer;
    const facebook::react::PropsParserContext parserContext{0, contextContainer};
    facebook::react::Transform transform;

    facebook::react::fromRawValue(parserContext, facebook::react::RawValue{value}, transform);

    return transform;
}

uint32_t toArgb(facebook::react::SharedColor color, float opacity) {
    if (!facebook::react::isColorMeaningful(color)) {
        return 0;
    }

    const float scaledAlpha = static_cast<float>(facebook::react::alphaFromColor(color)) * opacity;
    const uint32_t alpha = static_cast<uint32_t>(std::lround(scaledAlpha));
    const uint32_t red = facebook::react::redFromColor(color);
    const uint32_t green = facebook::react::greenFromColor(color);
    const uint32_t blue = facebook::react::blueFromColor(color);

    return (alpha << kAlphaShift) | (red << kRedShift) | (green << kGreenShift) | blue;
}

/**
 * The same alpha multiplication `toArgb` performs, kept in React Native's own colour type because text colours
 * travel to the painter inside the `AttributedString` rather than as packed pixels.
 */
facebook::react::SharedColor scaleColorAlpha(facebook::react::SharedColor color, float opacity) {
    if (!facebook::react::isColorMeaningful(color)) {
        return color;
    }

    const float scaledAlpha = static_cast<float>(facebook::react::alphaFromColor(color)) * opacity;

    return facebook::react::colorFromRGBA(facebook::react::redFromColor(color), facebook::react::greenFromColor(color),
                                          facebook::react::blueFromColor(color),
                                          static_cast<uint8_t>(std::lround(scaledAlpha)));
}

facebook::react::Rect contentBox(const facebook::react::Rect& frame, const facebook::react::EdgeInsets& contentInsets) {
    return facebook::react::Rect{
        .origin =
            facebook::react::Point{.x = frame.origin.x + contentInsets.left, .y = frame.origin.y + contentInsets.top},
        .size = facebook::react::Size{.width = frame.size.width - contentInsets.left - contentInsets.right,
                                      .height = frame.size.height - contentInsets.top - contentInsets.bottom}};
}

/**
 * Resolves a node's text for one snapshot: the absolute content box the paragraph occupies, and the inherited
 * opacity folded into every colour a fragment can paint with.
 *
 * Copying the string first is what makes the colour rewrite safe: `Sealable` clears the seal on copy, so the
 * retained node's own content is never mutated.
 */
SceneTextContent resolveText(const SceneTextContent& text, const facebook::react::EdgeInsets& contentInsets,
                             const facebook::react::Rect& frame, float opacity) {
    SceneTextContent resolved = text;

    resolved.frame = contentBox(frame, contentInsets);

    if (opacity >= 1.0F) {
        return resolved;
    }

    facebook::react::AttributedString faded = *text.attributedString;

    for (facebook::react::AttributedString::Fragment& fragment : faded.getFragments()) {
        facebook::react::TextAttributes& attributes = fragment.textAttributes;

        attributes.foregroundColor = scaleColorAlpha(attributes.foregroundColor, opacity);
        attributes.backgroundColor = scaleColorAlpha(attributes.backgroundColor, opacity);
        attributes.textDecorationColor = scaleColorAlpha(attributes.textDecorationColor, opacity);
    }

    resolved.attributedString = std::make_shared<const facebook::react::AttributedString>(std::move(faded));

    return resolved;
}

/**
 * The same alpha multiplication `toArgb` performs, applied to an already packed colour. An image's tint is read
 * off the props once and folded down the tree per snapshot, so the retained node keeps the authored colour.
 */
uint32_t scaleArgbAlpha(uint32_t colorArgb, float opacity) {
    const uint32_t alpha = colorArgb >> kAlphaShift;

    if (alpha == 0U) {
        return 0;
    }

    const uint32_t scaledAlpha = static_cast<uint32_t>(std::lround(static_cast<float>(alpha) * opacity));

    return (scaledAlpha << kAlphaShift) | (colorArgb & ~(0xFFU << kAlphaShift));
}

// iOS' `shadowRadius` is the Gaussian sigma; CSS' blur radius is the full blur width, which is two sigmas. The
// quartet therefore maps onto `boxShadow` with the radius doubled, so the same design casts the same shadow
// whichever props it wrote.
constexpr float kSigmasPerBlurRadius = 2.0F;

/**
 * Every shadow a node casts, in paint order: the `boxShadow` list first, as authored, then the legacy quartet as
 * one more outset shadow when it says anything at all — a colour with some opacity. A quartet with
 * `shadowOpacity` at its default of zero casts nothing, which is what iOS does with it too.
 */
std::vector<SceneShadow> resolveShadows(const facebook::react::ViewProps& viewProps) {
    std::vector<SceneShadow> shadows;

    for (const facebook::react::BoxShadow& boxShadow : viewProps.boxShadow) {
        shadows.push_back(SceneShadow{.offsetX = boxShadow.offsetX,
                                      .offsetY = boxShadow.offsetY,
                                      .blurRadius = boxShadow.blurRadius,
                                      .spreadDistance = boxShadow.spreadDistance,
                                      .colorArgb = toArgb(boxShadow.color, 1.0F),
                                      .isInset = boxShadow.inset});
    }

    if (facebook::react::isColorMeaningful(viewProps.shadowColor) && viewProps.shadowOpacity > 0) {
        shadows.push_back(SceneShadow{.offsetX = viewProps.shadowOffset.width,
                                      .offsetY = viewProps.shadowOffset.height,
                                      .blurRadius = viewProps.shadowRadius * kSigmasPerBlurRadius,
                                      .spreadDistance = 0.0F,
                                      .colorArgb = toArgb(viewProps.shadowColor, viewProps.shadowOpacity),
                                      .isInset = false});
    }

    return shadows;
}

std::vector<SceneShadow> resolveShadowOpacity(const std::vector<SceneShadow>& shadows, float opacity) {
    std::vector<SceneShadow> resolved = shadows;

    for (SceneShadow& shadow : resolved) {
        shadow.colorArgb = scaleArgbAlpha(shadow.colorArgb, opacity);
    }

    return resolved;
}

/**
 * The one frame `image` is showing right now. The real source wins the instant it has a frame; until then, a
 * configured placeholder draws instead, at its own frame zero — a `defaultSource` or `loadingIndicatorSource` is
 * a still image on every platform that implements either, so there is no elapsed time to schedule it against. An
 * animated real source is wherever its own elapsed time has reached, which is `animatedImageFrameIndex` and
 * nothing else.
 */
std::shared_ptr<void> currentImageFrame(const SceneImageContent& image) {
    if (image.frames != nullptr && !image.frames->frames.empty()) {
        return image.frames->frames[animatedImageFrameIndex(*image.frames, image.elapsedMilliseconds)];
    }

    if (image.placeholderFrames != nullptr && !image.placeholderFrames->frames.empty()) {
        return image.placeholderFrames->frames.front();
    }

    return nullptr;
}

SceneImageContent resolveImage(const SceneImageContent& image, float opacity) {
    return SceneImageContent{.uri = image.uri,
                             .frames = image.frames,
                             .pixels = currentImageFrame(image),
                             .elapsedMilliseconds = image.elapsedMilliseconds,
                             .resizeMode = image.resizeMode,
                             .tintColorArgb = scaleArgbAlpha(image.tintColorArgb, opacity),
                             .opacity = opacity,
                             .blurRadius = image.blurRadius,
                             .capInsets = image.capInsets};
}

SceneEditorContent resolveEditor(const SceneEditorContent& editor, float opacity) {
    return SceneEditorContent{.state = editor.state,
                              .caretColorArgb = scaleArgbAlpha(editor.caretColorArgb, opacity),
                              .selectionColorArgb = scaleArgbAlpha(editor.selectionColorArgb, opacity),
                              .isPlaceholder = editor.isPlaceholder,
                              .isMultiline = editor.isMultiline};
}

/**
 * A disabled switch is every colour it would otherwise draw, at half alpha. The inherited opacity multiplies that
 * rather than replacing it, so a disabled switch inside a faded-out parent is faded twice, exactly as a disabled
 * control on any other platform is.
 */
SceneSwitchContent resolveSwitch(const SceneSwitchContent& content, float opacity) {
    const float resolvedOpacity = content.isDisabled ? opacity * kSwitchDisabledOpacity : opacity;

    return SceneSwitchContent{.isOn = content.isOn,
                              .isDisabled = content.isDisabled,
                              .thumbProgress = content.thumbProgress,
                              .trackOffColorArgb = scaleArgbAlpha(content.trackOffColorArgb, resolvedOpacity),
                              .trackOnColorArgb = scaleArgbAlpha(content.trackOnColorArgb, resolvedOpacity),
                              .thumbColorArgb = scaleArgbAlpha(content.thumbColorArgb, resolvedOpacity)};
}

SceneActivityIndicatorContent resolveActivityIndicator(const SceneActivityIndicatorContent& content, float opacity) {
    return SceneActivityIndicatorContent{.isAnimating = content.isAnimating,
                                         .hidesWhenStopped = content.hidesWhenStopped,
                                         .isLarge = content.isLarge,
                                         .elapsedMilliseconds = content.elapsedMilliseconds,
                                         .colorArgb = scaleArgbAlpha(content.colorArgb, opacity)};
}

SceneImageResizeMode toSceneImageResizeMode(facebook::react::ImageResizeMode resizeMode) {
    if (resizeMode == facebook::react::ImageResizeMode::Cover) {
        return SceneImageResizeMode::Cover;
    }

    if (resizeMode == facebook::react::ImageResizeMode::Contain) {
        return SceneImageResizeMode::Contain;
    }

    if (resizeMode == facebook::react::ImageResizeMode::Stretch) {
        return SceneImageResizeMode::Stretch;
    }

    if (resizeMode == facebook::react::ImageResizeMode::Repeat) {
        return SceneImageResizeMode::Repeat;
    }

    // `center` and `none` both draw the image at its natural size; upstream distinguishes them only for Android's
    // legacy scale types, which this renderer has no equivalent of.
    return SceneImageResizeMode::Center;
}

facebook::react::RectangleEdges<uint32_t> toArgbEdges(const facebook::react::BorderColors& colors, float opacity) {
    return facebook::react::RectangleEdges<uint32_t>{.left = toArgb(colors.left, opacity),
                                                     .top = toArgb(colors.top, opacity),
                                                     .right = toArgb(colors.right, opacity),
                                                     .bottom = toArgb(colors.bottom, opacity)};
}

/**
 * A border width the device grid can actually show. `StyleSheet.hairlineWidth` is `1 / PixelRatio`, so a border
 * that is one device pixel wide arrives here as a fraction of a point; drawn literally it becomes a fraction of a
 * pixel of coverage, which at small enough scales is indistinguishable from no border at all. That is
 * core#58054 — `hairlineWidth` borders that are "not always rendered".
 *
 * A width of exactly zero stays zero, because "no border" is not a thin one. Everything else is promoted to one
 * device pixel, which is what iOS and Android both do. The promotion lives here rather than in the painter so the
 * ring, the content box the ring leaves behind and the coverage gate all see the same number.
 */
facebook::react::Float visibleBorderWidth(facebook::react::Float width, facebook::react::Float pointScaleFactor) {
    if (width <= 0 || pointScaleFactor <= 0) {
        return width;
    }

    return std::max(width, 1.0F / pointScaleFactor);
}

facebook::react::BorderWidths visibleBorderWidths(const facebook::react::BorderWidths& widths,
                                                  facebook::react::Float pointScaleFactor) {
    return facebook::react::BorderWidths{.left = visibleBorderWidth(widths.left, pointScaleFactor),
                                         .top = visibleBorderWidth(widths.top, pointScaleFactor),
                                         .right = visibleBorderWidth(widths.right, pointScaleFactor),
                                         .bottom = visibleBorderWidth(widths.bottom, pointScaleFactor)};
}

facebook::react::CornerRadii contentCorner(const facebook::react::CornerRadii& corner,
                                           facebook::react::Float horizontal, facebook::react::Float vertical) {
    return facebook::react::CornerRadii{.vertical = std::max(corner.vertical - vertical, 0.0F),
                                        .horizontal = std::max(corner.horizontal - horizontal, 0.0F)};
}

/**
 * Whether the point is outside one corner's ellipse. `insetX` and `insetY` are its distances from the two edges
 * that meet at that corner, so the arc only cuts the box the corner's own two radii span, and the comparison is
 * the ellipse equation scaled by `(horizontal * vertical)^2` — no division, and therefore no zero-radius case.
 */
bool isOutsideCorner(const facebook::react::CornerRadii& corner, facebook::react::Float insetX,
                     facebook::react::Float insetY) {
    const facebook::react::Float overshootX = std::max(corner.horizontal - insetX, 0.0F) * corner.vertical;
    const facebook::react::Float overshootY = std::max(corner.vertical - insetY, 0.0F) * corner.horizontal;
    const facebook::react::Float radius = corner.horizontal * corner.vertical;

    return (overshootX * overshootX) + (overshootY * overshootY) > radius * radius;
}

bool isEdgeVisible(facebook::react::Float width, uint32_t colorArgb) {
    return width > 0 && (colorArgb >> kAlphaShift) != 0U;
}

bool isPrimitiveVisible(const ScenePrimitive& primitive) {
    return primitive.focusRing || primitive.backdropSigma > 0 || primitive.text.has_value() ||
           primitive.image.has_value() || primitive.switchControl.has_value() ||
           primitive.activityIndicator.has_value() || !primitive.backgroundImage.empty() ||
           (primitive.backgroundColorArgb >> kAlphaShift) != 0U ||
           isEdgeVisible(primitive.borderWidths.left, primitive.borderColorsArgb.left) ||
           isEdgeVisible(primitive.borderWidths.top, primitive.borderColorsArgb.top) ||
           isEdgeVisible(primitive.borderWidths.right, primitive.borderColorsArgb.right) ||
           isEdgeVisible(primitive.borderWidths.bottom, primitive.borderColorsArgb.bottom);
}

/**
 * Whether every number handed in is finite, which is issue #73's whole question.
 *
 * `std::isfinite` and not a comparison, because a comparison is the bug: `std::clamp(NaN, 0, 1)` is `NaN` and
 * `std::max(NaN, 0)` is `NaN`, so none of the clamps the readers above already apply reject one.
 */
bool allFinite(std::initializer_list<facebook::react::Float> values) {
    return std::all_of(values.begin(), values.end(), [](facebook::react::Float value) { return std::isfinite(value); });
}

/**
 * Refuses every non-finite geometric value a mounting transaction wrote onto `node`, replacing it with the
 * default the node would have had without the prop, and names each one for its caller to report.
 *
 * One pass at the end of `writeNode` rather than a guard inside each reader: `resolveTransform` and
 * `resolveBorderMetrics` resolve percentages against the frame, so a `NaN` frame produces a `NaN` matrix and
 * `NaN` radii, and checking the results catches the frame's poison and the props' own in the same place.
 * The fields are the ones issue #73 names that a `NaN` can actually reach — frame, transform, opacity, border
 * radii and scroll offset. Border *widths* are absent deliberately: they arrive only through `yogaStyle`, and
 * Yoga's `StyleLength::points` folds a `NaN` into undefined before we ever see it, so a branch here for them
 * would be dead code rather than a guard.
 */
void rejectNonFiniteValues(SceneNode& node, std::vector<RejectedNonFiniteProp>& rejected) {
    const auto reject = [&node, &rejected](std::string_view propName) {
        rejected.push_back(RejectedNonFiniteProp{.tag = node.tag, .propName = propName});
    };
    const facebook::react::Rect& frame = node.layoutMetrics.frame;
    const facebook::react::BorderRadii& radii = node.borderMetrics.borderRadii;

    if (!allFinite({frame.origin.x, frame.origin.y, frame.size.width, frame.size.height})) {
        node.layoutMetrics.frame = {};
        reject("frame");
    }

    if (!allFinite({node.transform.scaleX, node.transform.skewX, node.transform.translateX, node.transform.skewY,
                    node.transform.scaleY, node.transform.translateY})) {
        node.transform = {};
        reject("transform");
    }

    if (!std::isfinite(node.opacity)) {
        node.opacity = 1.0F;
        reject("opacity");
    }

    if (!allFinite({radii.topLeft.horizontal, radii.topLeft.vertical, radii.topRight.horizontal,
                    radii.topRight.vertical, radii.bottomLeft.horizontal, radii.bottomLeft.vertical,
                    radii.bottomRight.horizontal, radii.bottomRight.vertical})) {
        node.borderMetrics.borderRadii = {};
        reject("borderRadius");
    }

    if (node.scrollContentOffset.has_value() &&
        !allFinite({node.scrollContentOffset->x, node.scrollContentOffset->y})) {
        node.scrollContentOffset = facebook::react::Point{};
        reject("contentOffset");
    }
}

void readPaintProps(SceneNode& node, const facebook::react::ShadowView& shadowView) {
    const auto* backdrop = dynamic_cast<const BackdropProps*>(shadowView.props.get());
    node.backdropSigma = backdrop ? backdrop->backdropSigma : 0;
    node.backdropRamp = backdrop ? backdrop->backdropRamp : std::nullopt;
    const std::shared_ptr<const facebook::react::ViewProps> viewProps =
        std::dynamic_pointer_cast<const facebook::react::ViewProps>(shadowView.props);

    if (viewProps == nullptr) {
        node.backgroundColor = std::nullopt;
        node.backgroundImage.clear();
        node.shadows.clear();
        node.borderMetrics = {};
        node.transform = {};
        node.transformOrigin = {};
        node.opacity = 1.0F;
        node.pointerEvents = facebook::react::PointerEventsMode::Auto;
        node.clipsChildren = false;
        node.testId.clear();
        node.accessibilityLabel.clear();
        node.accessibility = {};

        return;
    }

    node.backgroundColor = meaningfulColor(viewProps->backgroundColor);

    // Copied rather than resolved: the gradient stops cannot be turned into a ramp without the CSS gradient line,
    // which needs Skia geometry. See *Gradients* in docs/cpp-toolchain.md.
    node.backgroundImage = viewProps->backgroundImage;
    node.shadows = resolveShadows(*viewProps);

    // resolveBorderMetrics is what iOS and Android call too: it cascades the per-edge and per-corner props,
    // converts percentage radii to points, and applies the CSS corner-overlap clamp.
    node.borderMetrics = viewProps->resolveBorderMetrics(shadowView.layoutMetrics);
    node.borderMetrics.borderWidths =
        visibleBorderWidths(node.borderMetrics.borderWidths, shadowView.layoutMetrics.pointScaleFactor);
    node.transform = toSceneMatrix(viewProps->resolveTransform(shadowView.layoutMetrics));
    node.transformOrigin = viewProps->transformOrigin;
    node.opacity = std::clamp(static_cast<float>(viewProps->opacity), 0.0F, 1.0F);
    node.pointerEvents = viewProps->pointerEvents;
    node.clipsChildren = viewProps->getClipsContentToBounds();
    node.testId = viewProps->testId;
    node.accessibilityLabel = viewProps->accessibilityLabel;
    node.accessibility = SceneAccessibility{.accessible = viewProps->accessible,
                                            .elementsHidden = viewProps->accessibilityElementsHidden,
                                            .importantForAccessibility = viewProps->importantForAccessibility,
                                            .role = viewProps->role,
                                            .accessibilityRole = viewProps->accessibilityRole,
                                            .hint = viewProps->accessibilityHint,
                                            .nativeId = viewProps->nativeId,
                                            .labelledBy = viewProps->accessibilityLabelledBy.value,
                                            .state = viewProps->accessibilityState,
                                            .value = viewProps->accessibilityValue};
}

/**
 * The paragraph inputs a `<Paragraph>` mounts with. React never mounts the nested `<Text>` and `<RawText>` shadow
 * nodes — they are not view-forming — so `ParagraphState`, which `ParagraphShadowNode::layout` fills in with the
 * flattened `AttributedString`, is the only place the text exists at the mounting layer.
 *
 * The state pointer is what identifies a paragraph, not the component name: `<Paragraph>` and
 * `<SelectableParagraph>` both carry this state and neither of the other components carries any.
 */
void readTextContent(SceneNode& node, const facebook::react::ShadowView& shadowView) {
    node.text = std::nullopt;

    const std::shared_ptr<const facebook::react::ConcreteState<facebook::react::ParagraphState>> paragraphState =
        std::dynamic_pointer_cast<const facebook::react::ConcreteState<facebook::react::ParagraphState>>(
            shadowView.state);

    if (paragraphState == nullptr || paragraphState->getData().attributedString.isEmpty()) {
        return;
    }

    node.text = SceneTextContent{.attributedString = std::make_shared<const facebook::react::AttributedString>(
                                     paragraphState->getData().attributedString),
                                 .paragraphAttributes = paragraphState->getData().paragraphAttributes};
}

facebook::react::AttributedString placeholderText(const TextInputProps& props) {
    facebook::react::AttributedString text;
    facebook::react::TextAttributes attributes = props.getEffectiveTextAttributes(1.0F);

    if (facebook::react::isColorMeaningful(props.placeholderTextColor)) {
        attributes.foregroundColor = props.placeholderTextColor;
    }

    text.setBaseTextAttributes(attributes);

    if (!props.placeholder.empty()) {
        text.appendFragment(facebook::react::AttributedString::Fragment{
            .string = props.placeholder, .textAttributes = attributes, .parentShadowView = {}});
    }

    return text;
}

bool isSameText(const std::shared_ptr<const facebook::react::AttributedString>& left,
                const std::shared_ptr<const facebook::react::AttributedString>& right) {
    return left == right || (left != nullptr && right != nullptr && left->isContentEqual(*right));
}

void writeEditorText(SceneNode& node, const facebook::react::AttributedString& value) {
    SceneEditorContent& editor = node.editor.value();

    editor.isPlaceholder = value.isEmpty();

    if (editor.isPlaceholder) {
        node.text.value().attributedString = editor.placeholder;

        return;
    }

    facebook::react::AttributedString displayed = value;

    if (editor.isSecure) {
        for (auto& fragment : displayed.getFragments()) {
            fragment.string = maskGraphemes(kPlatformTextSegmenter(fragment.string));
        }
    }

    node.text.value().attributedString =
        std::make_shared<const facebook::react::AttributedString>(std::move(displayed));
}

/**
 * The value a `<TextInput>` mounts with, and the colours its caret and selection are drawn in.
 *
 * The string is read off `TextInputState`, not off `props.text`, for the reason the scroll offset is read off
 * `ScrollViewState`: the state is what the platform writes back into when the user types, so it is the one
 * description of the field's contents that React, Yoga's measurement and the picture all share. A `props.text`
 * that has not been reconciled yet is by definition the value React thinks is current, which is not the same
 * thing — and drawing it is react-native-macos#2127, the caret jumping back mid-word.
 *
 * An empty value draws the placeholder instead, in `placeholderTextColor` when there is one. The placeholder is
 * resolved here rather than pushed into the state because upstream's `updateStateIfNeeded` treats a non-empty
 * state string as the field's content: a placeholder in there would become the value on the next commit.
 *
 * `publishedText` is what `setEditorState` last published for the field, and it wins over the state: a commit can carry
 * the text of an older key press, while React's own value reaches the picture through the `EditorModel` that adopts it.
 */
void readEditorContent(SceneNode& node, const facebook::react::ShadowView& shadowView,
                       const facebook::react::AttributedString* publishedText) {
    node.editor = std::nullopt;

    const std::shared_ptr<const TextInputProps> textInputProps =
        std::dynamic_pointer_cast<const TextInputProps>(shadowView.props);
    const std::shared_ptr<const facebook::react::ConcreteState<facebook::react::TextInputState>> textInputState =
        std::dynamic_pointer_cast<const facebook::react::ConcreteState<facebook::react::TextInputState>>(
            shadowView.state);

    if (textInputProps == nullptr || textInputState == nullptr) {
        return;
    }

    const uint32_t authoredCaretColorArgb = toArgb(textInputProps->cursorColor, 1.0F);
    const uint32_t authoredSelectionColorArgb = toArgb(textInputProps->selectionColor, 1.0F);
    const uint32_t caretColorArgb = authoredCaretColorArgb != 0 ? authoredCaretColorArgb : kDefaultCaretColorArgb;
    const uint32_t selectionColorArgb =
        authoredSelectionColorArgb != 0 ? authoredSelectionColorArgb : kDefaultSelectionColorArgb;

    node.editor = SceneEditorContent{
        .caretColorArgb = textInputProps->caretHidden ? 0 : caretColorArgb,
        .selectionColorArgb = selectionColorArgb,
        .isMultiline = textInputProps->multiline,
        .isSecure = textInputProps->secureTextEntry,
        .placeholder = std::make_shared<const facebook::react::AttributedString>(placeholderText(*textInputProps))};
    node.text = SceneTextContent{.paragraphAttributes = textInputProps->paragraphAttributes};
    writeEditorText(node, publishedText != nullptr ? *publishedText
                                                   : textInputState->getData().attributedStringBox.getValue());
}

/**
 * Fires `onLoad` once, the first time this source's decode reaches the coordinator upstream builds for every
 * `ImageRequest` — completed already or completed later, `addObserver` handles either order. This is the minimal
 * slice of issue #15 (Image events) that #301's settle proof needs: `onLoadStart`, `onLoadEnd`, `onProgress` and
 * `onError` stay unobserved, because nothing here needs them yet.
 *
 * `didReceiveImage` runs on whatever thread completed the request — the decode worker thread, on this platform —
 * which is why it goes through `ImageEventEmitter::onLoad` rather than touching the scene directly: dispatching an
 * event is the one thing about an `EventEmitter` every other native-originated event in this codebase already
 * calls from off the JavaScript thread (see `ScrollController` and `TextInputController`), and it is upstream's
 * own contract for this method: "All methods must be thread-safe."
 */
class ImageLoadEventObserver final : public facebook::react::ImageResponseObserver {
public:
    ImageLoadEventObserver(std::shared_ptr<const facebook::react::ImageEventEmitter> eventEmitter,
                           facebook::react::ImageSource imageSource)
        : eventEmitter_(std::move(eventEmitter)), imageSource_(std::move(imageSource)) {}

    void didReceiveProgress(float /*progress*/, int64_t /*loaded*/, int64_t /*total*/) const override {}

    void didReceiveImage(const facebook::react::ImageResponse& /*imageResponse*/) const override {
        eventEmitter_->onLoad(imageSource_);
    }

    void didReceiveFailure(const facebook::react::ImageLoadError& /*error*/) const override {}

private:
    std::shared_ptr<const facebook::react::ImageEventEmitter> eventEmitter_;
    facebook::react::ImageSource imageSource_;
};

/**
 * The source an `<Image>` mounts with, read off `ImageState` rather than off `ImageProps.sources`.
 *
 * `ImageShadowNode` is what chooses between several sources and what stamps the laid-out size and scale onto the
 * one it chose, and the source it chose is the source `ImageManager::requestImage` was given and therefore the
 * source the decoder is filling the cache with. Reading the props instead would be a second answer to the same
 * question. The fit and the tint are only on the props, because neither reaches the state.
 *
 * A node whose state still holds the `Invalid` source `ImageShadowNode::initialStateData` seeds — which is every
 * `<Image>` before its first layout — has an empty uri and paints nothing.
 *
 * `defaultSource` and `loadingIndicatorSource` are one slot on this platform: `defaultSource` wins when both are
 * set, because it is the one of the two most apps configure as an always-there placeholder rather than as a
 * loading affordance specifically. Whichever is chosen is resolved and decoded exactly like the real source, and
 * `requestPlaceholderDecode` is what asks for that decode — `ImageState` never carries a placeholder, so nothing
 * upstream of this function ever requests one.
 */
std::string choosePlaceholderSourceUri(const facebook::react::ImageProps& imageProps) {
    if (!imageProps.defaultSource.uri.empty()) {
        return imageProps.defaultSource.uri;
    }

    return imageProps.loadingIndicatorSource.uri;
}

void readImageContent(SceneNode& node, const facebook::react::ShadowView& shadowView,
                      const RetainedScene::DecodedImageProvider& decodedImages,
                      const RetainedScene::ImageDecodeRequester& requestPlaceholderDecode,
                      std::unordered_set<std::string>& pendingPlaceholderDecodeRequests,
                      std::vector<std::function<void()>>& imageLoadSubscriptions) {
#ifdef RNL_ENABLE_WEBGPU
    if (const std::optional<int> contextId = webGPUContextId(shadowView)) {
        std::string uri = webGPUCanvasUri(*contextId);
        if (!node.image || node.image->uri != uri) {
            node.image = SceneImageContent{.uri = std::move(uri)};
        }
        return;
    }
#endif

    const std::optional<SceneImageContent> previousImage = node.image;

    node.image = std::nullopt;

    const std::shared_ptr<const facebook::react::ImageProps> imageProps =
        std::dynamic_pointer_cast<const facebook::react::ImageProps>(shadowView.props);
    const std::shared_ptr<const facebook::react::ConcreteState<facebook::react::ImageState>> imageState =
        std::dynamic_pointer_cast<const facebook::react::ConcreteState<facebook::react::ImageState>>(shadowView.state);

    if (imageProps == nullptr || imageState == nullptr) {
        return;
    }

    const facebook::react::ImageSource imageSource = imageState->getData().getImageSource();

    if (imageSource.uri.empty()) {
        return;
    }

    // An update that did not change the source keeps the animation where it was. `<Image>` props change for all
    // sorts of reasons that have nothing to do with the source, and a GIF that jumped back to its first frame on
    // every re-render is core#46810 in a different disguise.
    const bool isSameSource = previousImage.has_value() && previousImage.value().uri == imageSource.uri;
    const std::shared_ptr<const DecodedImageFrames> frames = decodedImages ? decodedImages(imageSource.uri) : nullptr;

    std::string placeholderUri;
    std::shared_ptr<const DecodedImageFrames> placeholderFrames;

    if (frames == nullptr) {
        placeholderUri = choosePlaceholderSourceUri(*imageProps);

        if (!placeholderUri.empty()) {
            placeholderFrames = decodedImages ? decodedImages(placeholderUri) : nullptr;

            // `insert` both tests and marks in one step: a URI already pending answers false and is left alone,
            // and a URI that was not is inserted and, only then, actually asked for. This is what keeps ten
            // updates before one decode publishes from queuing ten completions instead of one — see
            // `ImageDecodeRequester`'s docblock.
            if (placeholderFrames == nullptr && requestPlaceholderDecode &&
                pendingPlaceholderDecodeRequests.insert(placeholderUri).second) {
                requestPlaceholderDecode(placeholderUri);
            }
        }
    }

    // Attached only on a genuinely new request — the same guard `isSameSource` already computes for the animation
    // schedule — so a re-render that leaves the source unchanged does not fire `onLoad` a second time for a
    // decode that finished commits ago.
    if (!isSameSource) {
        const std::shared_ptr<const facebook::react::ImageEventEmitter> imageEventEmitter =
            std::dynamic_pointer_cast<const facebook::react::ImageEventEmitter>(shadowView.eventEmitter);

        if (imageEventEmitter != nullptr) {
            imageLoadSubscriptions.emplace_back(
                [coordinator = imageState->getData().getImageRequest().getSharedObserverCoordinator(),
                 observer = std::make_shared<const ImageLoadEventObserver>(imageEventEmitter, imageSource)] {
                    coordinator->addObserver(observer);
                });
        }
    }

    node.image =
        SceneImageContent{.uri = imageSource.uri,
                          .frames = frames,
                          .placeholderUri = placeholderUri,
                          .placeholderFrames = placeholderFrames,
                          .elapsedMilliseconds = isSameSource ? previousImage.value().elapsedMilliseconds : 0.0,
                          .resizeMode = toSceneImageResizeMode(imageProps->resizeMode),
                          .tintColorArgb = toArgb(imageProps->tintColor.value_or(facebook::react::SharedColor{}), 1.0F),
                          .blurRadius = imageProps->blurRadius,
                          .capInsets = imageProps->capInsets};
}

/**
 * The switch a `<Switch>` mounts with: its committed value, whether it is disabled, and the three colours it
 * draws with.
 *
 * A node that had no switch before mounts already at the end its value names, so a screen that opens with a
 * switch on shows it on rather than sliding it there. A node that had one keeps the position its thumb has
 * reached, so the commit React makes in response to `onValueChange` starts the travel rather than finishing it.
 *
 * `thumbColor`, `trackColorForFalse` and `trackColorForTrue` are on the same generated props class and are
 * deliberately not read: they are the names `Switch.js` sends on its Android branch, and this platform takes the
 * other branch, which sends `thumbTintColor`, `tintColor` and `onTintColor` for the same three values. Reading
 * both would be a second answer to one question. See *Switch (#261)* in docs/cpp-toolchain.md.
 */
void readSwitchContent(SceneNode& node, const facebook::react::ShadowView& shadowView) {
    const std::optional<SceneSwitchContent> previousSwitch = node.switchControl;

    node.switchControl = std::nullopt;

    const std::shared_ptr<const facebook::react::SwitchProps> switchProps =
        std::dynamic_pointer_cast<const facebook::react::SwitchProps>(shadowView.props);

    if (switchProps == nullptr) {
        return;
    }

    const uint32_t authoredTrackOffColorArgb = toArgb(switchProps->tintColor, 1.0F);
    const uint32_t authoredTrackOnColorArgb = toArgb(switchProps->onTintColor, 1.0F);
    const uint32_t authoredThumbColorArgb = toArgb(switchProps->thumbTintColor, 1.0F);

    node.switchControl = SceneSwitchContent{
        .isOn = switchProps->value,
        .isDisabled = switchProps->disabled,
        .thumbProgress =
            previousSwitch.has_value() ? previousSwitch.value().thumbProgress : (switchProps->value ? 1.0F : 0.0F),
        .trackOffColorArgb =
            authoredTrackOffColorArgb != 0 ? authoredTrackOffColorArgb : kSwitchDefaultTrackOffColorArgb,
        .trackOnColorArgb = authoredTrackOnColorArgb != 0 ? authoredTrackOnColorArgb : kSwitchDefaultTrackOnColorArgb,
        .thumbColorArgb = authoredThumbColorArgb != 0 ? authoredThumbColorArgb : kSwitchDefaultThumbColorArgb};
}

/**
 * The spinner an `<ActivityIndicator>` mounts with. Its elapsed time survives an update for the reason an
 * animated `<Image>`'s does: `<ActivityIndicator>` re-renders for every reason its parent does, and an arc that
 * jumped back to the top of the ring on each of them would be a spinner whose speed depended on React.
 */
void readActivityIndicatorContent(SceneNode& node, const facebook::react::ShadowView& shadowView) {
    const std::optional<SceneActivityIndicatorContent> previousIndicator = node.activityIndicator;

    node.activityIndicator = std::nullopt;

    const std::shared_ptr<const facebook::react::ActivityIndicatorViewProps> indicatorProps =
        std::dynamic_pointer_cast<const facebook::react::ActivityIndicatorViewProps>(shadowView.props);

    if (indicatorProps == nullptr) {
        return;
    }

    const uint32_t authoredColorArgb = toArgb(indicatorProps->color, 1.0F);

    node.activityIndicator = SceneActivityIndicatorContent{
        .isAnimating = indicatorProps->animating,
        .hidesWhenStopped = indicatorProps->hidesWhenStopped,
        .isLarge = indicatorProps->size == facebook::react::ActivityIndicatorViewSize::Large,
        .elapsedMilliseconds = previousIndicator.has_value() ? previousIndicator.value().elapsedMilliseconds : 0.0,
        .colorArgb = authoredColorArgb != 0 ? authoredColorArgb : kActivityIndicatorDefaultColorArgb};
}

/**
 * `maintainVisibleContentPosition`, which upstream parses onto `BaseScrollViewProps` for every platform and no
 * platform then shares an implementation of. Absent when the prop is unset, which is what keeps the child walk in
 * `maintainScrollPositions` off every other ScrollView.
 */
std::optional<MaintainVisibleContentPosition> readMaintaining(const facebook::react::ScrollViewProps& props) {
    if (!props.maintainVisibleContentPosition.has_value()) {
        return std::nullopt;
    }

    const facebook::react::ScrollViewMaintainVisibleContentPosition& parsed =
        props.maintainVisibleContentPosition.value();
    std::optional<double> autoscrollToTopThreshold;

    if (parsed.autoscrollToTopThreshold.has_value()) {
        autoscrollToTopThreshold = static_cast<double>(parsed.autoscrollToTopThreshold.value());
    }

    return MaintainVisibleContentPosition{.minimumIndexForVisible = parsed.minIndexForVisible,
                                          .autoscrollToTopThreshold = autoscrollToTopThreshold};
}

/**
 * One axis of what the adjustment may clamp against. `contentInset` is an `EdgeInsets` and an axis has two ends,
 * so this is where the four named edges become a leading and a trailing one.
 */
ScrollAxisBounds readAxisBounds(const SceneNode& node, const facebook::react::ScrollViewProps& props,
                                facebook::react::Size contentSize, bool isHorizontal) {
    return ScrollAxisBounds{.contentLength = isHorizontal ? contentSize.width : contentSize.height,
                            .viewportLength = isHorizontal ? node.layoutMetrics.frame.size.width
                                                           : node.layoutMetrics.frame.size.height,
                            .leadingInset = isHorizontal ? props.contentInset.left : props.contentInset.top,
                            .trailingInset = isHorizontal ? props.contentInset.right : props.contentInset.bottom};
}

void readMaintainedScroll(SceneNode& node, const facebook::react::ShadowView& shadowView,
                          const facebook::react::ScrollViewState& scrollState) {
    const auto* props = dynamic_cast<const facebook::react::ScrollViewProps*>(shadowView.props.get());
    const std::optional<MaintainVisibleContentPosition> maintaining =
        props == nullptr ? std::nullopt : readMaintaining(*props);

    if (!maintaining.has_value()) {
        node.maintainedScroll = std::nullopt;

        return;
    }

    // Emplaced rather than assigned, so a commit that updates the ScrollView *and* changes its children keeps the
    // children the anchor was last measured in. Rebuilding the whole record here would compare the new children
    // against an empty list and adjust for nothing.
    if (!node.maintainedScroll.has_value()) {
        node.maintainedScroll.emplace();
    }

    const facebook::react::Size contentSize = scrollState.getContentSize();

    node.maintainedScroll.value().maintaining = maintaining.value();
    node.maintainedScroll.value().horizontalBounds = readAxisBounds(node, *props, contentSize, true);
    node.maintainedScroll.value().verticalBounds = readAxisBounds(node, *props, contentSize, false);
}

/**
 * A ScrollView's content size and, when it mounts, its scroll position.
 *
 * Only the mount reads the offset off `ScrollViewState`. Afterwards the scene's own offset is the newer one: nothing
 * but `ScrollController` writes that state, and its write arrives through the JavaScript thread (#1029).
 *
 * A ScrollView clips unconditionally, which is `UIScrollView.clipsToBounds` and does not depend on `overflow`
 * reaching the props. Setting it here rather than in `readPaintProps` is what makes it survive that function's
 * reset, and the two are called in that order.
 */
void readScrollContent(SceneNode& node, const facebook::react::ShadowView& shadowView) {
    node.scrollIndicators = std::nullopt;

    const std::shared_ptr<const facebook::react::ConcreteState<facebook::react::ScrollViewState>> scrollState =
        std::dynamic_pointer_cast<const facebook::react::ConcreteState<facebook::react::ScrollViewState>>(
            shadowView.state);

    if (scrollState == nullptr) {
        node.scrollContentOffset = std::nullopt;
        node.maintainedScroll = std::nullopt;

        return;
    }

    node.scrollContentOffset = facebook::react::roundToPixel<&roundHalfUp>(
        node.scrollContentOffset.value_or(scrollState->getData().contentOffset), node.layoutMetrics.pointScaleFactor);

    node.clipsChildren = true;

    const auto* scrollProps = dynamic_cast<const facebook::react::ScrollViewProps*>(shadowView.props.get());

    node.scrollIndicators = SceneScrollIndicators{
        .content = scrollState->getData().getContentSize(),
        .inset = scrollProps == nullptr ? facebook::react::EdgeInsets{} : scrollProps->contentInset,
        .vertical = scrollProps == nullptr || scrollProps->showsVerticalScrollIndicator,
        .horizontal = scrollProps == nullptr || scrollProps->showsHorizontalScrollIndicator};

    readMaintainedScroll(node, shadowView, scrollState->getData());
}

/**
 * The children the anchor is chosen from, along one axis: the children of the ScrollView's **content view**, which
 * is its last child.
 *
 * React Native's `<ScrollView>` renders its children inside one content-container `<View>` and renders it with
 * `collapsable={false}` — see `Libraries/Components/ScrollView/ScrollView.js` — precisely so that Fabric's view
 * flattening cannot drop a container that carries nothing but layout. So the container is always in the mounting
 * tree, and this is the same node `RCTScrollViewComponentView` keeps as `_contentView` and Android reads through
 * `getContentView()`. A tree that flattened it away is not one `<ScrollView>` produces, and it maintains nothing
 * rather than anchoring on the wrong nodes.
 *
 * A tag the scene no longer holds is skipped rather than guessed at, for the same reason `appendPrimitives` skips
 * one: a `Delete` that arrived without its `Remove` leaves the tag in its parent's child list, and that is the
 * missing-tag case the mounting layer counts rather than a shape this walk should invent a frame for.
 */
std::vector<ScrollChildFrame> contentChildFrames(const SceneNodes& nodes, const SceneNode& scrollView,
                                                 bool isHorizontal) {
    std::vector<ScrollChildFrame> frames;

    if (scrollView.childTags.empty()) {
        return frames;
    }

    const auto contentView = nodes.find(scrollView.childTags.back());

    if (contentView == nodes.end()) {
        return frames;
    }

    for (facebook::react::Tag childTag : contentView->second.childTags) {
        const auto child = nodes.find(childTag);

        if (child == nodes.end()) {
            continue;
        }

        const facebook::react::Rect frame = child->second.layoutMetrics.frame;

        frames.push_back(ScrollChildFrame{.tag = childTag,
                                          .position = isHorizontal ? frame.origin.x : frame.origin.y,
                                          .length = isHorizontal ? frame.size.width : frame.size.height});
    }

    return frames;
}

std::string readComponentName(const facebook::react::ShadowView& shadowView) {
    if (shadowView.componentName == nullptr) {
        return {};
    }

    return shadowView.componentName;
}

/**
 * The absolute origin a node's children are composed from. It is the node's own origin for everything but a
 * `<ScrollView>`, which shifts its children by `-contentOffset` — the whole of scrolling, in one subtraction.
 */
facebook::react::Point contentOrigin(const SceneNode& node, facebook::react::Point origin) {
    if (!node.scrollContentOffset.has_value()) {
        return origin;
    }

    return origin - node.scrollContentOffset.value();
}

/**
 * Whether a node composites as one layer (#105): translucent and not invisible. A leaf as well as a parent, because
 * a leaf paints overlapping operations of its own (background, border, shadow, text, focus ring) that per-primitive
 * alpha would blend into each other where CSS fades the node as a whole. A fully transparent node is dropped
 * primitive by primitive instead, and a node that paints nothing opens no layer at all.
 */
bool opensOpacityLayer(const SceneNode& node) { return node.opacity > 0.0F && node.opacity < 1.0F; }

/** Where a node paints: its absolute frame and the matrix it is drawn with, as both painting and hit testing see it. */
struct SceneNodeGeometry {
    facebook::react::Rect frame;
    SceneMatrix matrix;
};

SceneNodeGeometry nodeGeometry(const SceneNode& node, const ScenePaintState& state) {
    const facebook::react::Rect frame{.origin = state.origin + node.layoutMetrics.frame.origin,
                                      .size = node.layoutMetrics.frame.size};

    return SceneNodeGeometry{
        .frame = frame, .matrix = composeMatrices(state.matrix, matrixAboutCenter(node.transform, frame.getCenter()))};
}

/** What a node's children inherit: its content origin, its matrix, `opacity`, and its clips plus its own. */
ScenePaintState childPaintState(const SceneNode& node, const ScenePaintState& state, const SceneNodeGeometry& geometry,
                                float opacity) {
    ScenePaintState childState{.origin = contentOrigin(node, geometry.frame.origin),
                               .matrix = geometry.matrix,
                               .opacity = opacity,
                               .clips = state.clips};

    if (node.clipsChildren) {
        const SceneRoundedBox borderBox = roundedBorderBox(geometry.frame, node.borderMetrics.borderRadii);
        const SceneRoundedBox clipBox = node.scrollContentOffset.has_value()
                                            ? borderBox
                                            : roundedContentBox(borderBox, node.borderMetrics.borderWidths);

        childState.clips.push_back(
            SceneClip{.frame = clipBox.bounds, .borderRadii = clipBox.radii, .matrix = geometry.matrix});
    }

    return childState;
}

/**
 * `isOpacityLayer` is `opensOpacityLayer`'s answer when the walk paints: the node's own opacity is then applied by
 * the painter's layer, so it is left out of every colour here and out of what its children inherit.
 */
SceneVisit visitNode(const SceneNode& node, const ScenePaintState& state, bool isOpacityLayer = false) {
    const SceneNodeGeometry geometry = nodeGeometry(node, state);
    const facebook::react::Rect& frame = geometry.frame;
    const SceneMatrix& matrix = geometry.matrix;
    const float opacity = state.opacity * (isOpacityLayer ? 1.0F : node.opacity);
    SceneVisit visit{
        .primitive =
            ScenePrimitive{.tag = node.tag,
                           .frame = frame,
                           .matrix = matrix,
                           .clips = state.clips,
                           .borderRadii = node.borderMetrics.borderRadii,
                           .borderWidths = node.borderMetrics.borderWidths,
                           .borderStyles = node.borderMetrics.borderStyles,
                           .borderColorsArgb = toArgbEdges(node.borderMetrics.borderColors, opacity),
                           .shadows = resolveShadowOpacity(node.shadows, opacity),
                           .backdropSigma = opacity > 0 ? node.backdropSigma : 0,
                           .backdropRamp = node.backdropRamp,
                           .backgroundColorArgb =
                               node.backgroundColor.has_value() ? toArgb(node.backgroundColor.value(), opacity) : 0,
                           .backgroundImage = node.backgroundImage,
                           .backgroundImageOpacity = opacity,
                           .text = node.text.has_value()
                                       ? std::optional<SceneTextContent>{resolveText(
                                             node.text.value(), node.layoutMetrics.contentInsets, frame, opacity)}
                                       : std::nullopt,
                           .image = node.image.has_value()
                                        ? std::optional<SceneImageContent>{resolveImage(node.image.value(), opacity)}
                                        : std::nullopt,
                           .editor = node.editor.has_value() ? std::optional<SceneEditorContent>{resolveEditor(
                                                                   node.editor.value(), opacity)}
                                                             : std::nullopt,
                           .switchControl = node.switchControl.has_value()
                                                ? std::optional<SceneSwitchContent>{resolveSwitch(
                                                      node.switchControl.value(), opacity)}
                                                : std::nullopt,
                           .activityIndicator =
                               node.activityIndicator.has_value()
                                   ? std::optional<SceneActivityIndicatorContent>{resolveActivityIndicator(
                                         node.activityIndicator.value(), opacity)}
                                   : std::nullopt},
        .childState = childPaintState(node, state, geometry, opacity)};

    return visit;
}

/**
 * The state a node's own walk starts from: every ancestor between it and its root, composed top down. A node whose
 * parent chain is broken — an insert under a tag that was never created — is measured as if it were a root, which
 * damages a region that nothing paints. That is a superset, and a superset is safe.
 */
ScenePaintState overlayRootState(const SceneNode& overlay) {
    return ScenePaintState{.origin = facebook::react::Point{} - overlay.layoutMetrics.frame.origin};
}

/**
 * An overlay root's walk starts at `overlayRootState` rather than at its parent's state, which is what keeps every
 * ancestor's transform, opacity and clip off an overlay and off everything inside it.
 */
ScenePaintState paintStateOfAncestors(const SceneNodes& nodes, facebook::react::Tag tag) {
    const auto entry = nodes.find(tag);

    if (entry != nodes.end() && entry->second.isOverlayRoot) {
        return overlayRootState(entry->second);
    }

    facebook::react::Tag current = entry == nodes.end() ? 0 : entry->second.parentTag;
    std::vector<const SceneNode*> ancestors;

    while (current != 0) {
        const auto ancestor = nodes.find(current);

        if (ancestor == nodes.end()) {
            break;
        }

        ancestors.push_back(&ancestor->second);
        current = ancestor->second.parentTag;
    }

    std::reverse(ancestors.begin(), ancestors.end());

    ScenePaintState state;

    for (const SceneNode* ancestor : ancestors) {
        state = visitNode(*ancestor, ancestor->isOverlayRoot ? overlayRootState(*ancestor) : state).childState;
    }

    return state;
}

/**
 * The axis-aligned box a transformed rectangle occupies: its four corners mapped through the matrix, bounded.
 */
facebook::react::Rect mappedBounds(const facebook::react::Rect& frame, const SceneMatrix& matrix) {
    const facebook::react::Float right = frame.origin.x + frame.size.width;
    const facebook::react::Float bottom = frame.origin.y + frame.size.height;

    return facebook::react::Rect::boundingRect(
        mapPoint(matrix, frame.origin), mapPoint(matrix, facebook::react::Point{.x = right, .y = frame.origin.y}),
        mapPoint(matrix, facebook::react::Point{.x = right, .y = bottom}),
        mapPoint(matrix, facebook::react::Point{.x = frame.origin.x, .y = bottom}));
}

/**
 * What one primitive can dirty: its transformed frame, cut by every clip it inherited. Borders are inside the
 * frame, so the frame is the whole extent.
 */
facebook::react::Rect primitiveDamageBounds(const ScenePrimitive& primitive) {
    facebook::react::Rect extent = shadowExtent(primitive.frame, primitive.shadows);

    if (!primitive.focusedTextTags.empty()) {
        extent = outsetBy(extent, facebook::react::EdgeInsets{.left = kFocusRingWidth, .right = kFocusRingWidth});
    }

    facebook::react::Rect bounds = mappedBounds(extent, primitive.matrix);

    for (const SceneClip& clip : primitive.clips) {
        bounds = facebook::react::Rect::intersect(bounds, mappedBounds(clip.frame, clip.matrix));
    }

    return bounds;
}

bool hasArea(const facebook::react::Rect& rect) { return rect.size.width * rect.size.height > 0; }

/**
 * What this node alone paints, cut by the clips it inherits, or nothing when the clips leave none of it.
 *
 * A subtree extent is the wrong question for an `<Image>`: it is the union over the node *and its descendants*,
 * so an image an `overflow: hidden` ancestor has cut away entirely still reports an extent when a child of it
 * survives the clip, and the extent it reports covers that child. Asking only for the node's own primitive is
 * what makes "this image is off screen" and "this image needs repainting" the same rectangle.
 */
std::optional<facebook::react::Rect> clippedPrimitiveBounds(const SceneNodes& nodes, facebook::react::Tag tag,
                                                            const SceneNode& node) {
    const facebook::react::Rect bounds =
        primitiveDamageBounds(visitNode(node, paintStateOfAncestors(nodes, tag)).primitive);

    if (!hasArea(bounds)) {
        return std::nullopt;
    }

    return bounds;
}

// Antialiasing spreads a shape over every pixel it touches, so a row that ends just short of a clip still blends
// into the pixel they share.
constexpr facebook::react::Float kExtentSlack = 1;

/** Where an extent the scene cached in its parent's content coordinates lands on the surface. */
facebook::react::Rect surfaceExtent(facebook::react::Rect extent, const ScenePaintState& parentState) {
    extent.origin += parentState.origin;

    const facebook::react::Rect bounds = mappedBounds(extent, parentState.matrix);

    return facebook::react::Rect{
        .origin = {.x = bounds.origin.x - kExtentSlack, .y = bounds.origin.y - kExtentSlack},
        .size = {.width = bounds.size.width + (2 * kExtentSlack), .height = bounds.size.height + (2 * kExtentSlack)}};
}

/** The part of the surface every clip leaves, as a rectangle around it, or nothing when nothing clips. */
std::optional<facebook::react::Rect> clippedRegion(const std::vector<SceneClip>& clips) {
    std::optional<facebook::react::Rect> region;

    for (const SceneClip& clip : clips) {
        const facebook::react::Rect bounds = mappedBounds(clip.frame, clip.matrix);

        region = region.has_value() ? facebook::react::Rect::intersect(region.value(), bounds) : bounds;
    }

    return region;
}

/**
 * Three font sizes: how far a glyph is trusted to reach outside its line box, and how tall a line without a
 * `lineHeight` can be. Nastaliq, the tallest script in common use, needs about two and a half.
 */
constexpr facebook::react::Float kGlyphReachInFontSizes = 3;

/**
 * An upper estimate of what a paragraph laid out in the content box `frame` paints.
 *
 * Glyphs draw outside the measured frame (see *Vertical metrics (#110)* in docs/cpp-toolchain.md) and only
 * SkParagraph knows by how much, so this counts instead: every byte is at most one font size wide, and greedy
 * wrapping leaves at most half of a line empty. A short frame is overhung by those lines and by nothing else. A line
 * is up to one font size taller than its `lineHeight`, because each font in it is centered on its own ascent and
 * descent. Combining marks stacked higher than `kGlyphReachInFontSizes` can still exceed it.
 */
facebook::react::Rect textExtent(const facebook::react::Rect& frame, const SceneTextContent& text) {
    using facebook::react::Float;
    const Float defaultFontSize = facebook::react::TextAttributes::defaultTextAttributes().fontSize;
    Float fontSize = 0;
    Float lineHeight = 0;
    Float advance = 0;
    Float shadowReach = 0;
    Float lines = 1;

    for (const facebook::react::AttributedString::Fragment& fragment : text.attributedString->getFragments()) {
        const facebook::react::TextAttributes& attributes = fragment.textAttributes;
        const Float size = (std::isnan(attributes.fontSize) ? defaultFontSize : attributes.fontSize) *
                           std::fmax(attributes.fontSizeMultiplier, 1.0F);
        const facebook::react::Size attachment = fragment.parentShadowView.layoutMetrics.frame.size;
        const facebook::react::Size shadowOffset = attributes.textShadowOffset.value_or(facebook::react::Size{});

        // The NaN React Native spells "unset" with fails every comparison, and `fmax` answers with the other operand.
        fontSize = std::max(fontSize, size);
        lineHeight = std::max(lineHeight,
                              attributes.lineHeight > 0 ? attributes.lineHeight : size * (kGlyphReachInFontSizes - 1));
        advance += static_cast<Float>(fragment.string.size()) * (size + std::fmax(attributes.letterSpacing, 0.0F));
        shadowReach = std::max(shadowReach, std::max(std::abs(shadowOffset.width), std::abs(shadowOffset.height)) +
                                                (std::fmax(attributes.textShadowRadius, 0.0F) * 3));
        lines += static_cast<Float>(std::ranges::count(fragment.string, '\n'));

        if (fragment.isAttachment()) {
            advance += attachment.width;
            lineHeight = std::max(lineHeight, attachment.height);
        }
    }

    lines += 2 * advance / std::max(frame.size.width, 1.0F);

    if (text.paragraphAttributes.maximumNumberOfLines > 0) {
        lines = std::min(lines, static_cast<Float>(text.paragraphAttributes.maximumNumberOfLines));
    }

    const Float reach = (fontSize * kGlyphReachInFontSizes) + shadowReach;
    const Float sideReach = std::max(advance - frame.size.width, 0.0F) + reach;

    return facebook::react::Rect{
        .origin = {.x = frame.origin.x - sideReach, .y = frame.origin.y - reach},
        .size = {.width = frame.size.width + (2 * sideReach),
                 .height = std::max(frame.size.height, lines * (lineHeight + fontSize)) + (2 * reach)}};
}

// A matrix whose determinant is below this maps every point onto a line or onto a point, so the rectangle it
// paints has no area and nothing can be inside it. `scale: 0` is the transform that produces one.
constexpr float kSingularDeterminant = 1e-6F;

/**
 * The surface point expressed in the untransformed coordinates a node's frame is written in, which is what makes
 * a containment test against that frame mean "inside the shape that was painted".
 */
std::optional<facebook::react::Point> toUntransformedPoint(const SceneMatrix& matrix,
                                                           facebook::react::Point surfacePoint) {
    const float determinant = (matrix.scaleX * matrix.scaleY) - (matrix.skewX * matrix.skewY);

    if (std::abs(determinant) < kSingularDeterminant) {
        return std::nullopt;
    }

    const SceneMatrix inverse{
        .scaleX = matrix.scaleY / determinant,
        .skewX = -matrix.skewX / determinant,
        .translateX = ((matrix.skewX * matrix.translateY) - (matrix.scaleY * matrix.translateX)) / determinant,
        .skewY = -matrix.skewY / determinant,
        .scaleY = matrix.scaleX / determinant,
        .translateY = ((matrix.skewY * matrix.translateX) - (matrix.scaleX * matrix.translateY)) / determinant};

    return mapPoint(inverse, surfacePoint);
}

bool coversSurfacePoint(const SceneRoundedBox& box, const SceneMatrix& matrix, facebook::react::Point surfacePoint) {
    const std::optional<facebook::react::Point> untransformedPoint = toUntransformedPoint(matrix, surfacePoint);

    if (!untransformedPoint.has_value()) {
        return false;
    }

    return roundedBoxContainsPoint(box, untransformedPoint.value());
}

std::vector<ScrollIndicatorGeometry> scrollIndicatorsOf(const SceneNode& node) {
    std::vector<ScrollIndicatorGeometry> geometries;

    if (!node.scrollIndicators.has_value()) {
        return geometries;
    }

    const SceneScrollIndicators& indicators = node.scrollIndicators.value();
    const facebook::react::Size viewport = node.layoutMetrics.frame.size;
    const facebook::react::Point offset = node.scrollContentOffset.value_or(facebook::react::Point{});
    const std::optional<ScrollIndicatorGeometry> vertical =
        indicators.vertical ? verticalScrollIndicator(viewport, indicators.content, offset.y) : std::nullopt;
    const std::optional<ScrollIndicatorGeometry> horizontal =
        indicators.horizontal ? horizontalScrollIndicator(viewport, indicators.content, offset.x) : std::nullopt;

    for (const std::optional<ScrollIndicatorGeometry>& geometry : {vertical, horizontal}) {
        if (geometry.has_value()) {
            geometries.push_back(geometry.value());
        }
    }

    return geometries;
}

ScenePrimitive barPrimitive(const ScenePrimitive& owner, const facebook::react::Rect& bar,
                            const ScenePaintState& state) {
    constexpr uint32_t kIndicatorArgb = 0x99A0A6B0U;
    const facebook::react::Float radius = std::min(bar.size.width, bar.size.height) / 2;
    const facebook::react::CornerRadii corner{.vertical = radius, .horizontal = radius};

    return ScenePrimitive{
        .tag = owner.tag,
        .frame = facebook::react::Rect{.origin = owner.frame.origin + bar.origin, .size = bar.size},
        .matrix = owner.matrix,
        .clips = state.clips,
        .borderRadii = {.topLeft = corner, .topRight = corner, .bottomLeft = corner, .bottomRight = corner},
        .backgroundColorArgb = scaleArgbAlpha(kIndicatorArgb, state.opacity),
        .isScrollIndicator = true};
}

bool coversNode(const SceneNode& node, const SceneNodeGeometry& geometry, const std::vector<SceneClip>& clips,
                facebook::react::Point surfacePoint) {
    for (const SceneClip& clip : clips) {
        if (!coversSurfacePoint(roundedBorderBox(clip.frame, clip.borderRadii), clip.matrix, surfacePoint)) {
            return false;
        }
    }

    return coversSurfacePoint(roundedBorderBox(geometry.frame, node.borderMetrics.borderRadii), geometry.matrix,
                              surfacePoint);
}

bool isPointerTarget(const SceneNode& node) {
    return node.pointerEvents == facebook::react::PointerEventsMode::Auto ||
           node.pointerEvents == facebook::react::PointerEventsMode::BoxOnly;
}

bool arePointerChildrenTargets(const SceneNode& node) {
    return node.pointerEvents == facebook::react::PointerEventsMode::Auto ||
           node.pointerEvents == facebook::react::PointerEventsMode::BoxNone;
}

constexpr size_t kMaxDamageRects = 8;

void addDamageRect(SceneDamage& damage, const facebook::react::Rect& rect) {
    damage.push_back(rect);

    if (damage.size() <= kMaxDamageRects) {
        return;
    }

    facebook::react::Rect bounds = damage.front();

    for (const facebook::react::Rect& merged : damage) {
        bounds.unionInPlace(merged);
    }

    damage.assign(1, bounds);
}

} // namespace

void mergeDamage(SceneDamage& damage, const SceneDamage& additions) {
    for (const facebook::react::Rect& rect : additions) {
        addDamageRect(damage, rect);
    }
}

SceneDamage expandBackdropDamage(const SceneSnapshot& scene, SceneDamage damage) {
    using facebook::react::Rect;
    const auto outset = [](const Rect& rect, float radius) {
        const float left = std::floor(rect.getMinX()) - radius;
        const float top = std::floor(rect.getMinY()) - radius;

        return Rect{{left, top}, {std::ceil(rect.getMaxX()) + radius - left, std::ceil(rect.getMaxY()) + radius - top}};
    };
    SceneDamage pending;

    for (const ScenePrimitive& primitive : scene) {
        if (primitive.backdropSigma <= 0) {
            continue;
        }
        const Rect bounds = primitiveDamageBounds(primitive);
        if (hasArea(bounds)) {
            const SceneMatrix& matrix = primitive.matrix;
            const float scale = std::max(std::abs(matrix.scaleX) + std::abs(matrix.skewX),
                                         std::abs(matrix.skewY) + std::abs(matrix.scaleY));
            // At fractional output scales Skia rounds the kernel out again in device pixels.
            pending.push_back(outset(bounds, std::ceil(3 * primitive.backdropSigma * scale) + 1));
        }
    }

    // Both a new halo and a collapse at the rectangle cap can reach a previously disjoint backdrop.
    const auto includeTouched = [&](const Rect& halo) {
        if (std::ranges::any_of(damage,
                                [&](const Rect& rect) { return hasArea(Rect::intersect(outset(rect, 1), halo)); })) {
            addDamageRect(damage, halo);
            return true;
        }
        return false;
    };
    while (std::erase_if(pending, includeTouched) != 0) {
    }
    return damage;
}

// A blurred shadow paints further than its blur radius. The painter's sigma is half the radius, and Skia's blur
// support is three sigmas — `SkBlurEngine` computes its kernel radius as `ceil(3 * sigma)` — so pixels appear up
// to one and a half radii out, and damage that stopped at the radius would leave the outermost of them stale.
constexpr facebook::react::Float kPaintedBlurRadii = 1.5F;

facebook::react::Rect shadowExtent(const facebook::react::Rect& bounds, const std::vector<SceneShadow>& shadows) {
    facebook::react::Float left = 0;
    facebook::react::Float top = 0;
    facebook::react::Float right = 0;
    facebook::react::Float bottom = 0;

    for (const SceneShadow& shadow : shadows) {
        if (shadow.isInset) {
            continue;
        }

        const facebook::react::Float reach = (shadow.blurRadius * kPaintedBlurRadii) + shadow.spreadDistance;

        left = std::max(left, reach - shadow.offsetX);
        top = std::max(top, reach - shadow.offsetY);
        right = std::max(right, reach + shadow.offsetX);
        bottom = std::max(bottom, reach + shadow.offsetY);
    }

    return facebook::react::Rect{.origin =
                                     facebook::react::Point{.x = bounds.origin.x - left, .y = bounds.origin.y - top},
                                 .size = facebook::react::Size{.width = bounds.size.width + left + right,
                                                               .height = bounds.size.height + top + bottom}};
}

SceneRoundedBox roundedBorderBox(const facebook::react::Rect& frame, const facebook::react::BorderRadii& radii) {
    return SceneRoundedBox{.bounds = frame, .radii = radii};
}

SceneRoundedBox roundedContentBox(const SceneRoundedBox& borderBox, const facebook::react::BorderWidths& widths) {
    const facebook::react::Float left = std::min(widths.left, borderBox.bounds.size.width);
    const facebook::react::Float top = std::min(widths.top, borderBox.bounds.size.height);
    const facebook::react::Float width = std::max(borderBox.bounds.size.width - left - widths.right, 0.0F);
    const facebook::react::Float height = std::max(borderBox.bounds.size.height - top - widths.bottom, 0.0F);

    return SceneRoundedBox{
        .bounds = facebook::react::Rect{.origin = facebook::react::Point{.x = borderBox.bounds.origin.x + left,
                                                                         .y = borderBox.bounds.origin.y + top},
                                        .size = facebook::react::Size{.width = width, .height = height}},
        .radii = facebook::react::BorderRadii{
            .topLeft = contentCorner(borderBox.radii.topLeft, widths.left, widths.top),
            .topRight = contentCorner(borderBox.radii.topRight, widths.right, widths.top),
            .bottomLeft = contentCorner(borderBox.radii.bottomLeft, widths.left, widths.bottom),
            .bottomRight = contentCorner(borderBox.radii.bottomRight, widths.right, widths.bottom)}};
}

bool roundedBoxContainsPoint(const SceneRoundedBox& box, facebook::react::Point point) {
    const facebook::react::Rect& bounds = box.bounds;
    const facebook::react::Float fromLeft = point.x - bounds.origin.x;
    const facebook::react::Float fromTop = point.y - bounds.origin.y;
    const facebook::react::Float fromRight = bounds.size.width - fromLeft;
    const facebook::react::Float fromBottom = bounds.size.height - fromTop;

    // Half-open on the right and the bottom, which `Rect::containsPoint` is not: a box at x = 30 that is 150 wide
    // paints the columns 30 to 179 and leaves 180 to its neighbour, so a press at 180 has to go to the neighbour
    // too. Upstream's hit test closes both intervals and answers with a node that painted nothing at that point,
    // which is issue #35 at the scale of one pixel.
    if (fromLeft < 0 || fromTop < 0 || fromRight <= 0 || fromBottom <= 0) {
        return false;
    }

    return !isOutsideCorner(box.radii.topLeft, fromLeft, fromTop) &&
           !isOutsideCorner(box.radii.topRight, fromRight, fromTop) &&
           !isOutsideCorner(box.radii.bottomRight, fromRight, fromBottom) &&
           !isOutsideCorner(box.radii.bottomLeft, fromLeft, fromBottom);
}

void RetainedScene::createSurfaceRoot(facebook::react::SurfaceId surfaceId, facebook::react::Size size) {
    SceneNode& node = nodes_[surfaceId];

    node.tag = surfaceId;
    node.componentName = facebook::react::RootComponentName;
    node.layoutMetrics.frame.size = size;

    // The root paints nothing, so its subtree extent would be empty on a fresh surface. A new or resized surface
    // is a full repaint regardless: the pixels behind it belong to whatever was there before.
    addDamageRect(damage_, node.layoutMetrics.frame);
}

void RetainedScene::createNode(const facebook::react::ShadowView& shadowView) {
    writeNode(shadowView);
    damageSubtree(shadowView.tag);
}

void RetainedScene::deleteNode(facebook::react::Tag tag) {
    damageSubtree(tag);

    // Unlink from the parent that still lists this tag before the node goes, or a `Delete` that never saw its
    // `Remove` leaves the parent naming a tag that no longer exists. That entry is inert while the tag stays gone,
    // but a later `Create` reusing the tag re-materialises the node under that stale parent *and* as a detached
    // root of its own, so one node is painted and hit-tested twice.
    const auto node = nodes_.find(tag);

    if (node != nodes_.end()) {
        eraseChildTag(nodes_, node->second.parentTag, tag);

        if (node->second.isOverlayRoot) {
            dismissOverlay(tag);
        }
    }

    nodes_.erase(tag);
    animatableTags_.erase(tag);
    editorStates_.erase(tag);

    // Otherwise a later commit that reuses this tag inherits a focus ring it never earned: `focusedTag_` is scene
    // state keyed by tag, exactly like `editorStates_`, and the node it names is gone.
    if (tag == focusedTag_) {
        focusedTag_ = 0;
        isFocusVisible_ = false;
    }
}

void RetainedScene::insertChild(facebook::react::Tag parentTag, const facebook::react::ShadowView& childShadowView,
                                int index) {
    damageSubtree(childShadowView.tag);

    SceneNode& child = writeNode(childShadowView);
    child.parentTag = parentTag;

    const auto parent = nodes_.find(parentTag);

    if (parent != nodes_.end()) {
        std::vector<facebook::react::Tag>& childTags = parent->second.childTags;
        const size_t position = std::min(static_cast<size_t>(std::max(index, 0)), childTags.size());

        childTags.insert(childTags.begin() + static_cast<std::ptrdiff_t>(position), childShadowView.tag);
    }

    if (child.isOverlayRoot) {
        presentOverlay(childShadowView.surfaceId, childShadowView.tag);
    }

    damageSubtree(childShadowView.tag);
}

void RetainedScene::removeChild(facebook::react::Tag parentTag, const facebook::react::ShadowView& childShadowView) {
    damageSubtree(childShadowView.tag);

    const auto child = nodes_.find(childShadowView.tag);
    facebook::react::Tag formerParentTag = parentTag;

    if (child != nodes_.end()) {
        formerParentTag = child->second.parentTag;
        child->second.parentTag = 0;

        if (child->second.isOverlayRoot) {
            dismissOverlay(childShadowView.tag);
        }
    }

    eraseChildTag(nodes_, parentTag, childShadowView.tag);

    if (formerParentTag != parentTag) {
        eraseChildTag(nodes_, formerParentTag, childShadowView.tag);
    }

    damageSubtree(childShadowView.tag);
}

void RetainedScene::updateNode(const facebook::react::ShadowView& shadowView) {
    damageSubtree(shadowView.tag);
    writeNode(shadowView);
    damageSubtree(shadowView.tag);
}

std::vector<MaintainedScrollOffset> RetainedScene::maintainScrollPositions() {
    std::vector<MaintainedScrollOffset> adjustments;

    for (auto& [tag, node] : nodes_) {
        if (!node.maintainedScroll.has_value()) {
            continue;
        }

        SceneMaintainedScroll& maintained = node.maintainedScroll.value();
        std::vector<ScrollChildFrame> horizontalChildren = contentChildFrames(nodes_, node, true);
        std::vector<ScrollChildFrame> verticalChildren = contentChildFrames(nodes_, node, false);
        const facebook::react::Point offset = node.scrollContentOffset.value();
        const facebook::react::Point exact{.x = static_cast<facebook::react::Float>(maintainedScrollOffset(
                                               offset.x, maintained.horizontalChildren, horizontalChildren,
                                               maintained.maintaining, maintained.horizontalBounds)),
                                           .y = static_cast<facebook::react::Float>(maintainedScrollOffset(
                                               offset.y, maintained.verticalChildren, verticalChildren,
                                               maintained.maintaining, maintained.verticalBounds))};
        // The end of a list with a fractional inset is not on a device pixel, so neither is an offset clamped to it.
        const facebook::react::Point adjusted =
            facebook::react::roundToPixel<&roundHalfUp>(exact, node.layoutMetrics.pointScaleFactor);

        maintained.horizontalChildren = std::move(horizontalChildren);
        maintained.verticalChildren = std::move(verticalChildren);

        if (setScrollOffset(tag, adjusted)) {
            adjustments.push_back(MaintainedScrollOffset{.tag = tag, .correction = adjusted - offset});
        }
    }

    return adjustments;
}

std::optional<facebook::react::Point> RetainedScene::scrollOffset(facebook::react::Tag tag) const {
    const auto entry = nodes_.find(tag);

    return entry == nodes_.end() ? std::nullopt : entry->second.scrollContentOffset;
}

bool RetainedScene::setScrollOffset(facebook::react::Tag tag, facebook::react::Point offset) {
    const std::optional<facebook::react::Point> current = scrollOffset(tag);

    if (!current.has_value() || current.value() == offset || !std::isfinite(offset.x) || !std::isfinite(offset.y)) {
        return false;
    }

    // Damaged on both sides of the write, exactly as `updateNode` does it: every child is composed from the
    // frame origin minus this number, so moving it moves the whole subtree.
    damageSubtree(tag);
    nodes_.at(tag).scrollContentOffset = offset;
    damageSubtree(tag);

    return true;
}

bool RetainedScene::hasNode(facebook::react::Tag tag) const { return nodes_.contains(tag); }

std::optional<facebook::react::Rect> RetainedScene::frameInRoot(facebook::react::Tag tag,
                                                                facebook::react::SurfaceId root) const {
    if (!isDescendantOf(tag, root)) {
        return std::nullopt;
    }

    const SceneNodeGeometry geometry = nodeGeometry(nodes_.at(tag), paintStateOfAncestors(nodes_, tag));

    return mappedBounds(geometry.frame, geometry.matrix);
}

void RetainedScene::damageImageSource(const std::string& uri,
                                      const std::shared_ptr<const DecodedImageFrames>& decoded) {
    // Whether this was a placeholder request or not, and whether it succeeded or failed, `uri` is no longer in
    // flight: the pipeline's listener runs exactly once per decode either way. A URI this was never tracking
    // erases nothing, which is what makes this safe to call unconditionally for every decode, not only a
    // placeholder's.
    pendingPlaceholderDecodeRequests_.erase(uri);

    std::vector<facebook::react::Tag> drawingTags;

    for (auto& [tag, node] : nodes_) {
        if (!node.image.has_value()) {
            continue;
        }

        SceneImageContent& image = node.image.value();
        bool isDrawingThisSource = false;

        if (image.uri == uri) {
            image.frames = decoded;
            isDrawingThisSource = true;
        }

        if (image.placeholderUri == uri) {
            image.placeholderFrames = decoded;
            isDrawingThisSource = true;
        }

        if (isDrawingThisSource) {
            drawingTags.push_back(tag);
        }
    }

    for (facebook::react::Tag tag : drawingTags) {
        damageSubtree(tag);
    }
}

bool RetainedScene::advanceImageAnimations(double frameMilliseconds) {
    bool hasAdvanced = false;

    hasRunningImageAnimation_ = false;

    for (facebook::react::Tag tag : animatableTags_) {
        SceneNode& node = nodes_.at(tag);

        if (!node.image.has_value() || node.image.value().frames == nullptr ||
            !isAnimatedImage(*node.image.value().frames) ||
            hasPlayedOut(*node.image.value().frames, node.image.value().elapsedMilliseconds)) {
            continue;
        }

        // An animation nothing can see is an animation that does not run: no elapsed time accumulates while the
        // node is clipped away, so it holds the frame it paused on and resumes from there. This is the image's
        // own box and not its subtree's, so a child that survives the clip does not keep the animation running.
        const std::optional<facebook::react::Rect> bounds = clippedPrimitiveBounds(nodes_, tag, node);

        if (!bounds.has_value()) {
            continue;
        }

        hasRunningImageAnimation_ = true;
        SceneImageContent& image = node.image.value();
        const size_t pausedFrame = animatedImageFrameIndex(*image.frames, image.elapsedMilliseconds);

        image.elapsedMilliseconds += frameMilliseconds;

        if (animatedImageFrameIndex(*image.frames, image.elapsedMilliseconds) != pausedFrame) {
            // The same rectangle the visibility test just asked about: a frame of a looping animation repaints
            // the image and nothing else, whatever it happens to have as children.
            addDamageRect(damage_, bounds.value());
            hasAdvanced = true;
        }
    }

    return hasAdvanced;
}

bool RetainedScene::hasRunningImageAnimation() const noexcept { return hasRunningImageAnimation_; }

bool RetainedScene::advanceControlAnimations(double frameMilliseconds) {
    bool hasAdvanced = false;

    for (facebook::react::Tag tag : animatableTags_) {
        SceneNode& node = nodes_.at(tag);

        if (node.switchControl.has_value()) {
            SceneSwitchContent& switchControl = node.switchControl.value();
            const float advancedProgress =
                advanceSwitchThumbProgress(switchControl.thumbProgress, switchControl.isOn, frameMilliseconds);

            if (advancedProgress != switchControl.thumbProgress) {
                switchControl.thumbProgress = advancedProgress;

                // A switch an ancestor has clipped away still arrives at the end its committed value names; what
                // it must not do is damage a rectangle nothing paints.
                const std::optional<facebook::react::Rect> bounds = clippedPrimitiveBounds(nodes_, tag, node);

                if (bounds.has_value()) {
                    addDamageRect(damage_, bounds.value());
                    hasAdvanced = true;
                }
            }
        }

        if (node.activityIndicator.has_value() && node.activityIndicator.value().isAnimating) {
            // An indicator nobody can see does not accumulate elapsed time either, which is the pause an animated
            // `<Image>` gets and for the same reason: a spinner off screen should schedule no frame.
            const std::optional<facebook::react::Rect> bounds = clippedPrimitiveBounds(nodes_, tag, node);

            if (bounds.has_value()) {
                node.activityIndicator.value().elapsedMilliseconds += frameMilliseconds;
                addDamageRect(damage_, bounds.value());
                hasAdvanced = true;
            }
        }
    }

    return hasAdvanced;
}

void RetainedScene::setDecodedImageProvider(DecodedImageProvider decodedImages) {
    decodedImages_ = std::move(decodedImages);
}

void RetainedScene::setPlaceholderImageDecodeRequester(ImageDecodeRequester requester) {
    requestPlaceholderImageDecode_ = std::move(requester);
}

bool RetainedScene::setFocus(facebook::react::Tag tag, bool isFocusVisible,
                             std::vector<facebook::react::Tag> focusedTextTags) {
    if (tag == focusedTag_ && isFocusVisible == isFocusVisible_ && focusedTextTags == focusedTextTags_) {
        return false;
    }

    // Only a ring that appears or disappears changes a pixel. The focused tag is tracked either way, because it
    // is what the next Tab moves from, so a click that focuses without drawing anything damages nothing.
    if (isFocusVisible_) {
        damageSubtree(focusedTag_);
    }

    focusedTag_ = tag;
    focusedTextTags_ = std::move(focusedTextTags);
    isFocusVisible_ = isFocusVisible;

    if (isFocusVisible) {
        damageSubtree(tag);
    }

    return true;
}

bool RetainedScene::setEditorState(facebook::react::Tag tag, const SceneEditorState& editorState) {
    const auto node = nodes_.find(tag);

    // The field was unmounted after the controller looked at it. A state kept for it would paint the next field that
    // gets its tag.
    if (node == nodes_.end()) {
        return false;
    }

    SceneEditorState& current = editorStates_[tag];

    if (std::tie(current.caretUtf16, current.selectionBeginUtf16, current.selectionEndUtf16,
                 current.compositionBeginUtf16, current.compositionEndUtf16, current.scrollOffsetX,
                 current.scrollOffsetY, current.isCaretVisible) ==
            std::tie(editorState.caretUtf16, editorState.selectionBeginUtf16, editorState.selectionEndUtf16,
                     editorState.compositionBeginUtf16, editorState.compositionEndUtf16, editorState.scrollOffsetX,
                     editorState.scrollOffsetY, editorState.isCaretVisible) &&
        isSameText(current.text, editorState.text)) {
        return false;
    }

    current = editorState;

    if (node->second.editor.has_value() && editorState.text != nullptr) {
        writeEditorText(node->second, *editorState.text);
    }

    // One rectangle, not two: everything a caret, a selection or a composing underline draws is inside the
    // field's own frame, which is also the extent this damages. A blink is therefore one field's repaint.
    damageSubtree(tag);

    return true;
}

std::vector<RejectedAnimatedProp> RetainedScene::applyAnimatedProps(facebook::react::Tag tag,
                                                                    const folly::dynamic& props) {
    std::vector<RejectedAnimatedProp> rejectedProps;
    const auto entry = nodes_.find(tag);

    if (entry == nodes_.end() || !props.isObject()) {
        return rejectedProps;
    }

    SceneNode& node = entry->second;

    if (node.svg) {
        const auto parent = nodes_.find(node.parentTag);
        if (!node.svg->isRoot || (parent != nodes_.end() && parent->second.svg)) {
            for (const auto& key : props.keys()) {
                rejectedProps.push_back(
                    RejectedAnimatedProp{.name = key.asString(), .rejection = AnimatedPropRejection::Unsupported});
            }
            return rejectedProps;
        }
    }

    damageSubtree(tag);

    for (const auto& [key, value] : props.items()) {
        const std::string propName = key.asString();
        const std::optional<AnimatableProp> animatableProp = animatablePropFor(propName);

        if (!animatableProp.has_value()) {
            rejectedProps.push_back(
                RejectedAnimatedProp{.name = propName, .rejection = AnimatedPropRejection::Unsupported});
            continue;
        }

        if (value.isDouble() && !std::isfinite(value.asDouble())) {
            rejectedProps.push_back(
                RejectedAnimatedProp{.name = propName, .rejection = AnimatedPropRejection::NonFinite});
            continue;
        }

        switch (*animatableProp) { // COV_EXCL: every AnimatableProp value has a case, so the implicit no-match branch
                                   // cannot execute
        case AnimatableProp::Opacity:
            node.opacity = std::clamp(static_cast<float>(value.asDouble()), 0.0F, 1.0F);
            break;
        case AnimatableProp::BackgroundColor:
            node.backgroundColor =
                meaningfulColor(facebook::react::SharedColor{static_cast<facebook::react::Color>(value.asInt())});
            break;
        case AnimatableProp::Transform: {
            // The `isDouble` guard above tests the payload, and a transform's payload is the operation array; a
            // `NaN` in one of its numbers is only visible in the matrix they resolve to.
            const SceneMatrix resolved = toSceneMatrix(facebook::react::BaseViewProps::resolveTransform(
                node.layoutMetrics.frame.size, parseAnimatedTransform(value), node.transformOrigin));

            if (!allFinite({resolved.scaleX, resolved.skewX, resolved.translateX, resolved.skewY, resolved.scaleY,
                            resolved.translateY})) {
                rejectedProps.push_back(
                    RejectedAnimatedProp{.name = propName, .rejection = AnimatedPropRejection::NonFinite});
                break;
            }

            node.transform = resolved;
            break;
        }
        }
    }

    damageSubtree(tag);

    return rejectedProps;
}

SceneHit RetainedScene::findNodeAtPoint(facebook::react::Tag rootTag, facebook::react::Point surfacePoint) const {
    const facebook::react::Tag topmostTag = topmostOverlayTag(rootTag);

    if (topmostTag == 0) {
        return hitTestNode(rootTag, surfacePoint, ScenePaintState{});
    }

    const SceneHit hit = hitTestNode(topmostTag, surfacePoint, overlayRootState(nodes_.at(topmostTag)));

    return hit.tag != 0 ? hit : SceneHit{.tag = topmostTag};
}

std::optional<ScenePrimitiveDisplacement> findDisplacedPrimitive(const SceneSnapshot& before,
                                                                 const SceneSnapshot& after) {
    for (const ScenePrimitive& primitive : before) {
        if (primitive.isScrollIndicator) {
            continue;
        }

        const auto painted = std::find_if(after.begin(), after.end(), [&primitive](const ScenePrimitive& candidate) {
            return !candidate.isScrollIndicator && candidate.tag == primitive.tag;
        });

        if (painted == after.end()) {
            return ScenePrimitiveDisplacement{.tag = primitive.tag, .before = primitive.frame, .isMissing = true};
        }

        if (painted->frame.size != primitive.frame.size || painted->frame == primitive.frame) {
            continue;
        }

        return ScenePrimitiveDisplacement{.tag = primitive.tag, .before = primitive.frame, .after = painted->frame};
    }

    return std::nullopt;
}

SceneSnapshot RetainedScene::snapshot(SceneWalk walk) const {
    SceneSnapshot primitives;
    const ScenePaintState rootState{};

    // One primitive per node at most, so the walk below never regrows the list: a frame's snapshot is one
    // allocation whatever the tree's size, rather than the log2(nodes) doublings that made appending one view to a
    // 2,000-view tree cost twice what it costs under 20 (#126).
    primitives.reserve(nodes_.size());

    for (facebook::react::Tag tag : sortedRootTags()) {
        appendPrimitives(primitives, tag, rootState, false, walk);

        const auto overlays = overlayTags_.find(tag);

        if (overlays == overlayTags_.end()) {
            continue;
        }

        for (facebook::react::Tag overlayTag : overlays->second) {
            appendPrimitives(primitives, overlayTag, overlayRootState(nodes_.at(overlayTag)), /*isOverlayWalk=*/true,
                             walk);
        }
    }

    return primitives;
}

bool RetainedScene::hasOverlays() const {
    return std::any_of(overlayTags_.begin(), overlayTags_.end(),
                       [](const auto& surfaceOverlays) { return !surfaceOverlays.second.empty(); });
}

facebook::react::Tag RetainedScene::topmostOverlayTag(facebook::react::SurfaceId surfaceId) const {
    const auto overlays = overlayTags_.find(surfaceId);

    return overlays == overlayTags_.end() || overlays->second.empty() ? 0 : overlays->second.back();
}

bool RetainedScene::hasDamage() const noexcept { return !damage_.empty(); }

SceneDamage RetainedScene::takeDamage() { return std::exchange(damage_, SceneDamage{}); }

std::string RetainedScene::dump() const {
    std::string output;

    for (facebook::react::Tag tag : sortedRootTags()) {
        appendNode(output, tag, 0);
    }

    return output;
}

SceneNode& RetainedScene::writeNode(const facebook::react::ShadowView& shadowView) {
    SceneNode& node = nodes_[shadowView.tag];

    node.tag = shadowView.tag;
    node.componentName = readComponentName(shadowView);
    node.layoutMetrics = shadowView.layoutMetrics;
    node.isOverlayRoot = node.componentName == facebook::react::ModalHostViewComponentName;
    node.svgTree.reset();
    node.svg = readSvgNode(shadowView);
    readPaintProps(node, shadowView);
    readTextContent(node, shadowView);
    const auto editorState = editorStates_.find(shadowView.tag);
    readEditorContent(node, shadowView, editorState == editorStates_.end() ? nullptr : editorState->second.text.get());
    readImageContent(node, shadowView, decodedImages_, requestPlaceholderImageDecode_,
                     pendingPlaceholderDecodeRequests_, imageLoadSubscriptions_);
    readSwitchContent(node, shadowView);
    readActivityIndicatorContent(node, shadowView);
    readScrollContent(node, shadowView);
    rejectNonFiniteValues(node, rejectedNonFiniteProps_);

    if (node.image.has_value() || node.switchControl.has_value() || node.activityIndicator.has_value()) {
        animatableTags_.insert(node.tag);
    } else {
        animatableTags_.erase(node.tag);
    }

    return node;
}

std::vector<RejectedNonFiniteProp> RetainedScene::takeRejectedNonFiniteProps() {
    return std::exchange(rejectedNonFiniteProps_, {});
}

std::vector<std::function<void()>> RetainedScene::takeImageLoadSubscriptions() {
    return std::exchange(imageLoadSubscriptions_, {});
}

std::vector<facebook::react::Tag> RetainedScene::sortedRootTags() const {
    std::vector<facebook::react::Tag> rootTags;

    for (const auto& [tag, node] : nodes_) {
        if (node.parentTag == 0) {
            rootTags.push_back(tag);
        }
    }

    std::sort(rootTags.begin(), rootTags.end());

    return rootTags;
}

std::shared_ptr<const SvgNode> RetainedScene::svgSubtree(const SceneNode& node) const {
    if (node.childTags.empty()) {
        return node.svg;
    }

    if (!node.svgTree) {
        auto tree = std::make_shared<SvgNode>(*node.svg);
        tree->children.reserve(node.childTags.size());

        for (const auto tag : node.childTags) {
            const auto child = nodes_.find(tag);

            if (child != nodes_.end() && child->second.svg) {
                tree->children.push_back(svgSubtree(child->second));
            }
        }

        node.svgTree = std::move(tree);
    }

    return node.svgTree;
}

void RetainedScene::appendPrimitives(SceneSnapshot& primitives, facebook::react::Tag tag, const ScenePaintState& state,
                                     bool isOverlayWalk, SceneWalk walk) const {
    const auto entry = nodes_.find(tag);

    if (entry == nodes_.end() || (entry->second.isOverlayRoot && !isOverlayWalk)) {
        return;
    }

    const SceneNode& node = entry->second;
    const bool isOpacityLayer = opensOpacityLayer(node);
    const size_t firstPrimitive = primitives.size();
    SceneVisit visit = visitNode(node, state, isOpacityLayer);

    visit.primitive.focusRing = isFocusVisible_ && tag == focusedTag_;
    visit.primitive.focusedTextTags =
        visit.primitive.focusRing ? focusedTextTags_ : std::vector<facebook::react::Tag>{};

    if (visit.primitive.editor.has_value()) {
        const auto editorState = editorStates_.find(tag);

        if (editorState != editorStates_.end()) {
            visit.primitive.editor.value().state = editorState->second;
            visit.primitive.editor.value().state.text = nullptr;
        }
    }

    // #49: the indicators go above the content, so they are appended after the children they overlay.
    std::vector<ScenePrimitive> indicatorBars;

    for (const ScrollIndicatorGeometry& indicator : scrollIndicatorsOf(node)) {
        indicatorBars.push_back(barPrimitive(visit.primitive, indicator.thumb, visit.childState));
    }

    if (node.svg) {
        if (node.svg->isRoot && visit.childState.opacity > 0) {
            visit.primitive.svg = walk == SceneWalk::Damage ? node.svg : svgSubtree(node);
            primitives.push_back(std::move(visit.primitive));
        }
    } else {
        if (isPrimitiveVisible(visit.primitive)) {
            primitives.push_back(std::move(visit.primitive));
        }

        const std::optional<facebook::react::Rect> region =
            walk == SceneWalk::Full ? std::nullopt : clippedRegion(visit.childState.clips);

        for (size_t position = 0; position < node.childTags.size(); ++position) {
            if (region.has_value() &&
                !hasArea(facebook::react::Rect::intersect(
                    region.value(), surfaceExtent(childExtents(node)[position], visit.childState)))) {
                continue;
            }

            appendPrimitives(primitives, node.childTags[position], visit.childState, false, walk);
        }
    }

    primitives.insert(primitives.end(), indicatorBars.begin(), indicatorBars.end());

    // Inner layers were attached while the children were appended, so this one goes in front: outermost first.
    if (isOpacityLayer && primitives.size() > firstPrimitive) {
        ScenePrimitive& opener = primitives[firstPrimitive];
        const facebook::react::Rect extent = surfaceExtent(extentInParent(node), state);

        opener.opensLayers.insert(
            opener.opensLayers.begin(),
            {.opacity = node.opacity,
             .bounds = facebook::react::Rect::intersect(extent, clippedRegion(state.clips).value_or(extent))});
        if (std::ranges::any_of(primitives.begin() + static_cast<std::ptrdiff_t>(firstPrimitive), primitives.end(),
                                [](const ScenePrimitive& primitive) { return primitive.backdropSigma > 0; })) {
            opener.backdropLayers += 1;
        }
        primitives.back().closesLayers += 1;
    }
}

SceneHit RetainedScene::hitTestNode(facebook::react::Tag tag, facebook::react::Point surfacePoint,
                                    const ScenePaintState& state) const {
    const auto entry = nodes_.find(tag);

    if (entry == nodes_.end()) {
        return SceneHit{};
    }

    const SceneNode& node = entry->second;

    const SceneNodeGeometry geometry = nodeGeometry(node, state);
    SceneHit nodeHit{.tag = tag,
                     .origin = mapPoint(geometry.matrix, geometry.frame.origin),
                     .matrix = geometry.matrix,
                     .frameOrigin = geometry.frame.origin};

    if (node.scrollIndicators.has_value() && isPointerTarget(node) &&
        coversNode(node, geometry, state.clips, surfacePoint)) {
        for (const ScrollIndicatorGeometry& indicator : scrollIndicatorsOf(node)) {
            const facebook::react::Rect track{.origin = geometry.frame.origin + indicator.track.origin,
                                              .size = indicator.track.size};

            if (coversSurfacePoint(roundedBorderBox(track, {}), geometry.matrix, surfacePoint)) {
                return nodeHit;
            }
        }
    }

    if (!node.svg && arePointerChildrenTargets(node) && !node.childTags.empty()) {
        const ScenePaintState childState = childPaintState(node, state, geometry, state.opacity * node.opacity);

        // Backwards, because child order is paint order and the last sibling painted is the one on top.
        for (size_t position = node.childTags.size(); position > 0; --position) {
            if (!surfaceExtent(childExtents(node)[position - 1], childState).containsPoint(surfacePoint)) {
                continue;
            }

            const SceneHit hit = hitTestNode(node.childTags[position - 1], surfacePoint, childState);

            if (hit.tag != 0) {
                return hit;
            }
        }
    }

    if (!isPointerTarget(node) || !coversNode(node, geometry, state.clips, surfacePoint)) {
        return SceneHit{};
    }

    if (node.text.has_value() && !node.editor.has_value() && arePointerChildrenTargets(node)) {
        nodeHit.text = resolveText(node.text.value(), node.layoutMetrics.contentInsets, geometry.frame, 1.0F);
    }

    return nodeHit;
}

const std::vector<facebook::react::Rect>& RetainedScene::childExtents(const SceneNode& node) const {
    if (node.childExtents.size() != node.childTags.size()) {
        node.childExtents.clear();
        node.childExtents.reserve(node.childTags.size());

        for (facebook::react::Tag childTag : node.childTags) {
            const auto child = nodes_.find(childTag);

            node.childExtents.push_back(child == nodes_.end() ? facebook::react::Rect{}
                                                              : extentInParent(child->second));
        }
    }

    return node.childExtents;
}

facebook::react::Rect RetainedScene::extentInParent(const SceneNode& node) const {
    const facebook::react::Rect& frame = node.layoutMetrics.frame;
    facebook::react::Rect extent = shadowExtent(frame, node.shadows);

    // A field clips its text to its own box, so only a paragraph's glyphs can leave the frame.
    if (node.text.has_value() && !node.editor.has_value()) {
        extent.unionInPlace(textExtent(contentBox(frame, node.layoutMetrics.contentInsets), node.text.value()));
    }

    if (!node.clipsChildren) {
        const facebook::react::Point origin = contentOrigin(node, frame.origin);

        for (facebook::react::Rect childExtent : childExtents(node)) {
            childExtent.origin += origin;
            extent.unionInPlace(childExtent);
        }
    }

    return mappedBounds(extent, matrixAboutCenter(node.transform, frame.getCenter()));
}

std::optional<facebook::react::Rect> RetainedScene::subtreeExtent(facebook::react::Tag tag) const {
    SceneSnapshot primitives;

    appendPrimitives(primitives, tag, paintStateOfAncestors(nodes_, tag), /*isOverlayWalk=*/true, SceneWalk::Damage);

    std::optional<facebook::react::Rect> extent;

    for (const ScenePrimitive& primitive : primitives) {
        const facebook::react::Rect bounds = primitiveDamageBounds(primitive);

        if (!hasArea(bounds)) {
            continue;
        }

        if (extent.has_value()) {
            extent.value().unionInPlace(bounds);
        } else {
            extent = bounds;
        }
    }

    return extent;
}

void RetainedScene::damageSubtree(facebook::react::Tag tag) {
    // The node's own `childExtents` stay: they are relative to its content origin, which is what makes a scroll
    // step free of them.
    for (auto entry = nodes_.find(tag); entry != nodes_.end();) {
        entry = nodes_.find(entry->second.parentTag);

        if (entry != nodes_.end()) {
            entry->second.childExtents.clear();
        }
    }

    for (auto entry = nodes_.find(tag); entry != nodes_.end(); entry = nodes_.find(entry->second.parentTag)) {
        SceneNode& node = entry->second;

        if (!node.svg) {
            break;
        }

        node.svgTree.reset();

        if (node.svg->isRoot) {
            tag = node.tag;
        }
    }

    const std::optional<facebook::react::Rect> extent = subtreeExtent(tag);

    if (extent.has_value()) {
        addDamageRect(damage_, extent.value());
    }
}

void RetainedScene::presentOverlay(facebook::react::SurfaceId surfaceId, facebook::react::Tag tag) {
    std::vector<facebook::react::Tag>& overlays = overlayTags_[surfaceId];

    // Fabric inserts a new subtree's children before the subtree itself, so a `Modal` declared inside another
    // arrives first and the outer one has to go beneath it.
    const auto firstNested = std::find_if(overlays.begin(), overlays.end(), [this, tag](facebook::react::Tag overlay) {
        return isDescendantOf(overlay, tag);
    });

    overlays.insert(firstNested, tag);
}

void RetainedScene::dismissOverlay(facebook::react::Tag tag) {
    for (auto& [surfaceId, overlays] : overlayTags_) {
        std::erase(overlays, tag);
    }
}

bool RetainedScene::isDescendantOf(facebook::react::Tag tag, facebook::react::Tag ancestorTag) const {
    for (auto entry = nodes_.find(tag); entry != nodes_.end(); entry = nodes_.find(entry->second.parentTag)) {
        if (entry->second.parentTag == ancestorTag) {
            return true;
        }
    }

    return false;
}

void RetainedScene::appendNode(std::string& output, facebook::react::Tag tag, size_t depth) const {
    const auto entry = nodes_.find(tag);

    if (entry == nodes_.end()) {
        return;
    }

    const SceneNode& node = entry->second;

    output.append(depth * kIndentWidth, ' ');
    output += node.componentName;
    output += " #";
    output += std::to_string(node.tag);
    output += " frame=";
    output += formatFrame(node.layoutMetrics.frame);

    if (node.backgroundColor.has_value()) {
        output += " backgroundColor=";
        output += node.backgroundColor.value().toString();
    }

    if (node.text.has_value()) {
        output += " text=\"";
        output += node.text.value().attributedString->getString();
        output += '"';
    }

    if (node.image.has_value()) {
        output += " image=\"";
        output += node.image.value().uri;
        output += '"';
    }

    if (node.scrollContentOffset.has_value()) {
        output += " contentOffset=";
        output += formatPoint(node.scrollContentOffset.value());
    }

    output += '\n';

    for (facebook::react::Tag childTag : node.childTags) {
        appendNode(output, childTag, depth + 1);
    }
}

} // namespace react_native_linux
