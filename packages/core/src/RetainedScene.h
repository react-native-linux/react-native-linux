#pragma once

#include "AnimatedPropAllowlist.h"
#include "BackdropProps.h"
#include "ScrollPhysics.h"

#include <cstddef>
#include <cstdint>
#include <folly/dynamic.h>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <react/renderer/attributedstring/AttributedString.h>
#include <react/renderer/attributedstring/ParagraphAttributes.h>
#include <react/renderer/components/view/AccessibilityPrimitives.h>
#include <react/renderer/components/view/primitives.h>
#include <react/renderer/core/LayoutMetrics.h>
#include <react/renderer/core/ReactPrimitives.h>
#include <react/renderer/graphics/BackgroundImage.h>
#include <react/renderer/graphics/Color.h>
#include <react/renderer/graphics/Point.h>
#include <react/renderer/graphics/Rect.h>
#include <react/renderer/graphics/RectangleEdges.h>
#include <react/renderer/graphics/Size.h>
#include <react/renderer/graphics/Transform.h>
#include <react/renderer/mounting/ShadowView.h>

namespace react_native_linux {

struct SvgNode;

/**
 * A 2D affine transform in surface coordinates: `x' = scaleX * x + skewX * y + translateX` and
 * `y' = skewY * x + scaleY * y + translateY`.
 *
 * The member order is Skia's `SkMatrix::MakeAll` order, so the painter builds one without arithmetic of its own.
 * React Native hands Fabric a 4x4 matrix; the reduction to these six values happens in the scene, where it is
 * covered, and drops the third row and column. See *View props fidelity* in docs/cpp-toolchain.md.
 */
struct SceneMatrix {
    float scaleX{1.0F};
    float skewX{0.0F};
    float translateX{0.0F};
    float skewY{0.0F};
    float scaleY{1.0F};
    float translateY{0.0F};
};

/** Where `matrix` moves `point`: the affine the painter hands to `SkMatrix`, applied to one point. */
facebook::react::Point mapPoint(const SceneMatrix& matrix, facebook::react::Point point);

/**
 * One rounded box, in the untransformed coordinates the frame it came from is written in.
 *
 * This is the single geometry issue #99 requires every consumer of a node's shape to derive from: the background
 * fill, the outer edge of the border ring, the `overflow: hidden` clip, the content clip an `<Image>` or a
 * gradient layer is cut by, and the region a press has to land in. Five consumers that each computed their own
 * rounded rect is what every upstream rounded-corner bug is made of; there is one here, and both the painter and
 * the hit test read it.
 *
 * It carries no Skia type, because the hit test is one of those consumers and this translation unit links no
 * Skia. `ScenePainter` turns it into an `SkRRect` where it draws.
 */
struct SceneRoundedBox {
    facebook::react::Rect bounds;
    facebook::react::BorderRadii radii;
};

/**
 * The rounded border box of a frame: the box itself and the radii `BaseViewProps::resolveBorderMetrics` already
 * cascaded, resolved against the frame and clamped so adjacent corners cannot overlap.
 */
SceneRoundedBox roundedBorderBox(const facebook::react::Rect& frame, const facebook::react::BorderRadii& radii);

/**
 * The box inside a ring of `widths`. React Native draws borders inside the frame, so the inner edge is the border
 * box inset by the per-side widths with every corner reduced by the two widths that meet at it, which is the CSS
 * inner-radius rule. Widths larger than the box collapse it to nothing rather than inverting it.
 */
SceneRoundedBox roundedContentBox(const SceneRoundedBox& borderBox, const facebook::react::BorderWidths& widths);

/**
 * Whether the point is inside the rounded box: inside its bounds and inside each of the four corner ellipses.
 *
 * The corner test is the ellipse equation multiplied through by `(horizontal * vertical)^2`, so it needs no
 * division and therefore no zero-radius case: a square corner has an overshoot of zero on both axes and can never
 * be outside. This is what makes a press miss a rounded card exactly where the card's corner was not painted.
 */
bool roundedBoxContainsPoint(const SceneRoundedBox& box, facebook::react::Point point);

/**
 * One clipping ancestor's rounded box and transform. An `overflow: hidden` view uses its padding box and a
 * ScrollView uses its border box. The ancestor may carry a transform its descendants do not.
 */
struct SceneClip {
    facebook::react::Rect frame;
    facebook::react::BorderRadii borderRadii;
    SceneMatrix matrix;
};

/**
 * Everything a `<Paragraph>` needs to be laid out and drawn: the fragment list React built out of the nested
 * `<Text>` and `<RawText>` children, and the paragraph-level attributes.
 *
 * These are the two values `ParagraphState` carries to the mounting layer, kept as the upstream types rather than
 * copied into a parallel model on purpose: `TextLayoutManager::measure` was given exactly these during layout, so
 * the paragraph the painter builds from them is the paragraph Yoga measured. A second description of the same
 * text is a second chance for the drawn line breaks to disagree with the measured ones.
 *
 * Fragment colours arrive here with the inherited opacity already multiplied into their alpha channel, exactly
 * like every other colour in a snapshot; nothing else about them is resolved, because resolving a font needs
 * Skia and the scene does not link it.
 */
struct SceneTextContent {
    /**
     * Shared rather than copied: a committed string never changes, so every snapshot hands its primitive the node's
     * own, and snapshotting a text-heavy tree copies no text (#126). Only an opacity below 1 makes a copy, because
     * that rewrites the colours.
     */
    std::shared_ptr<const facebook::react::AttributedString> attributedString;
    facebook::react::ParagraphAttributes paragraphAttributes;

    /**
     * The absolute content box the paragraph is laid out and drawn in: the node's frame inset by its borders and
     * padding, which is the box `ParagraphShadowNode` measured against and therefore the box the same text has to
     * be re-laid-out in to break the same way.
     *
     * Only a snapshot fills this in, because only a snapshot knows the absolute frame; on a retained `SceneNode`
     * the whole struct is the unresolved half and this member is empty.
     */
    facebook::react::Rect frame;
};

/**
 * Where a `<TextInput>`'s caret, selection and composing run are, as UTF-16 indices into the string the scene is
 * about to draw, plus how far a single-line field has scrolled to keep the caret visible.
 *
 * UTF-16 rather than bytes because that is the index space SkParagraph's `getRectsForRange` speaks, and the
 * conversion is arithmetic the editor has already done — see `EditorModel.h`. The painter therefore hands these
 * numbers straight to Skia and computes nothing.
 *
 * This half of a field's state does not arrive as a mounting transaction, because none of it is React's: a
 * blinking caret would be a commit per half-second and a drag-selection a commit per frame. It comes through
 * `setEditorState` instead, which is the same side channel `setFocus` uses and damages the field for the same
 * reason.
 */
struct SceneEditorState {
    size_t caretUtf16{0};
    size_t selectionBeginUtf16{0};
    size_t selectionEndUtf16{0};
    size_t compositionBeginUtf16{0};
    size_t compositionEndUtf16{0};
    float scrollOffsetX{0.0F};
    float scrollOffsetY{0.0F};
    bool isCaretVisible{false};

    /**
     * The string those indices point into: what the field displays, already masked for a `secureTextEntry` one. It
     * travels with them so that one update carries one revision of the `EditorModel`, and it replaces the text of
     * `TextInputState`, whose commit reaches the scene later (#1006). Null until the field was published once.
     */
    std::shared_ptr<const facebook::react::AttributedString> text;
};

/**
 * Everything a `<TextInput>` draws that its text does not: the caret, the selection highlight, the composing
 * run's underline, and whether the string in `SceneTextContent` is the value or the placeholder.
 *
 * The value is drawn from elsewhere. It travels as ordinary text, in `SceneTextContent`, because a field's text is
 * laid out and painted by exactly the same code a `<Text>` is — and because it is the **masked** string when
 * `secureTextEntry` is set, so the buffer never reaches a paragraph at all. See *TextInput* in
 * docs/cpp-toolchain.md.
 */
struct SceneEditorContent {
    SceneEditorState state;
    uint32_t caretColorArgb{};
    uint32_t selectionColorArgb{};
    bool isPlaceholder{false};
    bool isMultiline{false};
    bool isSecure{false};
    /** What an empty value draws instead. Only the retained node has it. */
    std::shared_ptr<const facebook::react::AttributedString> placeholder;
};

/**
 * Everything a `<Switch>` draws: which end it is at, which end it is heading for, and the three colours the app
 * chose or the platform defaulted.
 *
 * `thumbProgress` is the whole of the animation — zero at the off end, one at the on end, and a value between
 * them for a switch that is still travelling. It is state the retained node holds across commits rather than
 * something the props carry, because React commits a boolean and a control that jumped between the two would be
 * a toggle with no motion at all.
 *
 * The control is deliberately not stateful in any other way: `isOn` is `props.value` and nothing else, so a press
 * emits `onChange` and changes no pixel until React commits the new value back. That is upstream's own rule on
 * both platforms that implement this component in Fabric — iOS de-dupes against `props.value` and
 * react-native-windows makes its `setValue` command an explicit no-op — and it is what makes a `<Switch>` whose
 * `onValueChange` ignores the press stay where it was.
 *
 * On a retained `SceneNode` the colours are as authored. Only a snapshot resolves them, folding the inherited
 * opacity into each alpha channel exactly like every other colour a primitive carries.
 */
struct SceneSwitchContent {
    bool isOn{false};
    bool isDisabled{false};
    float thumbProgress{0.0F};
    uint32_t trackOffColorArgb{};
    uint32_t trackOnColorArgb{};
    uint32_t thumbColorArgb{};
};

/**
 * Everything an `<ActivityIndicator>` draws: whether it is spinning, how far into its revolution it is, which of
 * the two sizes picks its stroke width, and the colour of the arc.
 *
 * `elapsedMilliseconds` advances only while the indicator is animating and only while it is on screen, which is
 * the same rule an animated `<Image>` follows and for the same reason: a spinner nobody can see should not be
 * asking for a frame. A stopped indicator keeps its elapsed time, so `animating` going false and true again
 * resumes the arc where it stopped rather than snapping it back to the top.
 */
struct SceneActivityIndicatorContent {
    bool isAnimating{true};
    bool hidesWhenStopped{true};
    bool isLarge{false};
    double elapsedMilliseconds{0.0};
    uint32_t colorArgb{};
};

/**
 * How a decoded image is fitted into the node's frame. These are React Native's own `resizeMode` values, minus
 * `none`, which maps onto `Center` because both draw the image at its natural size.
 */
enum class SceneImageResizeMode : uint8_t { Cover, Contain, Stretch, Center, Repeat };

/**
 * One decoded source: its frames in order, and how long each of them is shown.
 *
 * Every frame is type-erased to `std::shared_ptr<void>` exactly as upstream's own `ImageResponse` erases its
 * bitmap, because the scene links no Skia; the painter casts one back to `SkImage`. A still image is one frame
 * and no durations. An animated one carries a duration per frame, in the milliseconds the codec read out of the
 * file, and `repetitionCount` as `SkCodec::getRepetitionCount` reports it: how many times to play *after* the
 * first play-through, with `kAnimatedImageRepeatsForever` for a loop that never ends.
 *
 * The whole animation is one cache entry and one shared pointer, so a node drawing an animated source owns every
 * frame of it for exactly as long as it draws it — the lifetime rule of issue #108 applied to N bitmaps instead
 * of one.
 */
struct DecodedImageFrames {
    std::vector<std::shared_ptr<void>> frames;
    std::vector<int32_t> frameDurationsMilliseconds;
    int32_t repetitionCount{0};
};

constexpr int32_t kAnimatedImageRepeatsForever = -1;

/** The focus ring's width, which the painter strokes and the damage of a focused link has to include. */
constexpr float kFocusRingWidth = 2.0F;

/**
 * Everything a `<Image>` needs to be drawn that does not need Skia: which source to draw, how to fit it into the
 * frame, and the colours it is drawn with.
 *
 * `frames` is the decoded source, held by the node rather than looked up by `uri` at paint time so that a decoded
 * bitmap lives exactly as long as the nodes drawing it and the cache holding it — issue #108. A node that has it
 * cannot be blanked by an eviction (react-native-macos#921), and the last node dropping it is what makes the
 * pixels reclaimable. `elapsedMilliseconds` is how far into the animation this node is; it advances only while
 * the node is on screen, which is what pauses a clipped-out animation without losing its place.
 *
 * On a retained `SceneNode` the tint is the colour as authored and `opacity` and `pixels` are unused. Only a
 * snapshot resolves them: `pixels` is the one frame this snapshot draws, the tint alpha carries the inherited
 * opacity exactly like every other colour a primitive emits, and `opacity` carries the same value for the
 * untinted case, where there is no colour to fold it into.
 *
 * `blurRadius` is the CSS convention every other blur in this renderer uses — the painter halves it into the
 * Gaussian sigma `SkImageFilters::Blur` wants, the same conversion *Shadows (#67)* documents for `SceneShadow`.
 * It is applied to the decoded pixels and clipped to the node's own border box, so it never changes what a node
 * damages: zero is the plain image, unchanged from before this field existed.
 *
 * `capInsets` is React Native's nine-slice: `left`/`top`/`right`/`bottom` cut from the decoded image and never
 * scaled, the region between them stretched to whatever the frame does not fill. All-zero — the default — means
 * no nine-slice at all, and the painter draws the plain placed image exactly as it did before this field existed.
 *
 * `placeholderUri` and `placeholderFrames` are `defaultSource` and `loadingIndicatorSource` collapsed onto one
 * slot: whichever of the two is set, resolved and decoded the same way `uri`/`frames` are, and drawn in their
 * place for exactly as long as `frames` is null. `uri`/`frames` keep naming the *real* source throughout, which
 * is what lets `damageImageSource` keep matching a node by the source it is ultimately loading rather than by
 * whichever one is on screen this frame.
 */
struct SceneImageContent {
    std::string uri;
    std::shared_ptr<const DecodedImageFrames> frames;
    std::string placeholderUri;
    std::shared_ptr<const DecodedImageFrames> placeholderFrames;
    std::shared_ptr<void> pixels;
    double elapsedMilliseconds{0.0};
    SceneImageResizeMode resizeMode{SceneImageResizeMode::Stretch};
    uint32_t tintColorArgb{};
    float opacity{1.0F};
    float blurRadius{0.0F};
    facebook::react::EdgeInsets capInsets{};
};

/**
 * One painted node in surface coordinates: the frame origin is absolute, composed from every ancestor frame,
 * because a renderer that walks a flat list per frame must not repeat the tree walk.
 *
 * `frame` is the untransformed border box; `matrix` carries this node's transform composed with every ancestor
 * transform. Colours are packed ARGB with the cumulative opacity of this node and all its ancestors already
 * multiplied into the alpha channel, so the painter never composes anything.
 */
/**
 * One shadow a node casts, in the CSS `box-shadow` vocabulary React Native 0.76 adopted: an offset, a blur radius,
 * a spread distance, a colour, and whether it is cast inside the box or outside it. The legacy iOS quartet
 * (`shadowColor`, `shadowOffset`, `shadowOpacity`, `shadowRadius`) resolves onto the same shape, so a
 * cross-platform app casts one drawing whichever props it wrote.
 *
 * `blurRadius` is the CSS one — the full width of the blur — and the painter converts it to the Gaussian sigma
 * Skia wants; iOS' `shadowRadius` *is* the sigma, which is why the quartet maps with a factor of two.
 */
struct SceneShadow {
    float offsetX{0.0F};
    float offsetY{0.0F};
    float blurRadius{0.0F};
    float spreadDistance{0.0F};
    uint32_t colorArgb{};
    bool isInset{false};
};

/**
 * The rectangle a node's outset shadows can reach: `bounds` grown on each side by the furthest any shadow
 * extends past it — offset plus spread plus one and a half blur radii, which is where the painter's Gaussian
 * stops putting pixels — or `bounds` unchanged when every shadow is inset or there is none. This is what a
 * shadowed node damages, and it is arithmetic so the gate can hold it.
 */
facebook::react::Rect shadowExtent(const facebook::react::Rect& bounds, const std::vector<SceneShadow>& shadows);

/** One translucent node's group opacity layer (#105): the alpha, and the surface rectangle its subtree paints in. */
struct SceneOpacityLayer {
    float opacity{1.0F};
    facebook::react::Rect bounds;
};

struct ScenePrimitive {
    /**
     * The node this was painted for. The rest of a primitive is geometry and colour, deliberately: the painter
     * needs no identity. This is here because a proof does — the hit-versus-paint agreement of issue #35 has to
     * say which node painted the pixel it is looking at, and the hit test answers in tags.
     */
    facebook::react::Tag tag{};
    facebook::react::Rect frame;
    SceneMatrix matrix;
    std::vector<SceneClip> clips;
    facebook::react::BorderRadii borderRadii;
    facebook::react::BorderWidths borderWidths;
    facebook::react::BorderStyles borderStyles;
    facebook::react::RectangleEdges<uint32_t> borderColorsArgb;
    std::vector<SceneShadow> shadows;
    float backdropSigma{};
    std::optional<BackdropRamp> backdropRamp;
    uint32_t backgroundColorArgb{};

    /**
     * The `experimental_backgroundImage` gradient layers, in the order React Native parsed them, which is CSS
     * paint order: the first entry is nearest the viewer and the last is behind all the others.
     *
     * These are React Native's own parsed types rather than resolved ramps, for the reason `SceneTextContent`
     * keeps an `AttributedString`: turning a gradient into stop positions needs the box it fills and the CSS
     * gradient-line length, which is Skia geometry rather than scene state. See *Gradients* in
     * docs/cpp-toolchain.md.
     */
    std::vector<facebook::react::BackgroundImage> backgroundImage;

    /**
     * The cumulative opacity the gradient layers are painted with. It is not folded into the colour stops the
     * way every other colour in a snapshot carries it, because a gradient has an unbounded number of colours and
     * one paint alpha covers all of them.
     */
    float backgroundImageOpacity{1.0F};
    std::optional<SceneTextContent> text;
    std::optional<SceneImageContent> image;
    std::shared_ptr<const SvgNode> svg;
    std::optional<SceneEditorContent> editor;
    std::optional<SceneSwitchContent> switchControl;
    std::optional<SceneActivityIndicatorContent> activityIndicator;

    /**
     * Whether this node draws the focus ring, which is the focused node and only while focus arrived from the
     * keyboard. A primitive that paints nothing else is still emitted when this is set — a `<Pressable>` with no
     * background is still focusable — and the ring is drawn inside the border box, so the frame that damages the
     * node also damages its ring.
     */
    bool focusRing{false};

    /**
     * For a focused link in this paragraph's text, the link's own `<Text>` and everything nested in it: the ring is
     * then drawn around their lines instead of the border box, and reaches `kFocusRingWidth` past them on the left and
     * right.
     */
    std::vector<facebook::react::Tag> focusedTextTags;
    bool isScrollIndicator{false};

    /**
     * Group opacity (#105). The layers of the translucent ancestors whose subtree this primitive is the first to
     * paint, outermost first: the painter opens one layer per entry before painting it. Those ancestors' opacity is
     * not folded into the colours of anything they contain; the layer applies it once, to the composited subtree,
     * so overlapping descendants do not blend against each other the way per-primitive alpha makes them.
     */
    std::vector<SceneOpacityLayer> opensLayers;

    /**
     * How many of the outermost of those layers hold a backdrop. Such a layer starts as a copy of what is under
     * it, so the blur inside can read that, and covers the whole clip, because the blur reads past `bounds`.
     */
    uint32_t backdropLayers{0};

    /** How many of those layers end after this primitive, the last one their subtrees paint. */
    uint32_t closesLayers{0};
};

using SceneSnapshot = std::vector<ScenePrimitive>;

/**
 * A node one snapshot painted and another does not paint in the same place: which node, where it was, and where
 * it is now. `isMissing` means the second snapshot does not paint it at all, and `after` is then meaningless.
 */
struct ScenePrimitiveDisplacement {
    facebook::react::Tag tag{};
    facebook::react::Rect before;
    facebook::react::Rect after;
    bool isMissing{false};
};

/**
 * The first node of `before` that `after` does not paint in the same place, or nothing when every one of them is
 * exactly where it was.
 *
 * Nodes are matched **by tag rather than by index**, so a snapshot that gained nodes in front of the ones it
 * already had is still compared node for node — which is the question
 * `maintainVisibleContentPosition` asks after a prepend, and the only way to ask it.
 *
 * Two rules make the answer meaningful:
 *
 * - **A node the second snapshot does not paint at all is a displacement**, not something to skip. Content that
 *   was on screen and is not any more has not stayed put, and a comparison that ignored it would pass a snapshot
 *   that replaced everything it was supposed to preserve.
 * - **A node whose size changed is skipped**, because it is not the same box any more. A `<ScrollView>`'s content
 *   container grows by exactly what is prepended into it, so it is the node that is *supposed* to move, and
 *   naming it here would be a rule about one fixture rather than about the scene.
 *
 * What is compared is the absolute frame the node was painted at. The matrix and the clips are deliberately not:
 * see `--first-frame-golden`, whose question is a different one.
 */
std::optional<ScenePrimitiveDisplacement> findDisplacedPrimitive(const SceneSnapshot& before,
                                                                 const SceneSnapshot& after);

/**
 * What a hit test found: the deepest node under the point, the absolute origin it paints at, and the composed
 * transform and frame origin a pointer event's target-local offset is measured against.
 *
 * `matrix` and `frameOrigin` travel with the tag for the same reason `origin` does: `hitTestNode`'s own walk is
 * the one place that has them for the node it just matched, whether or not that node painted anything at all — a
 * fully transparent, rotated `opacity: 0` target composes a matrix nothing else can hand back, because
 * `RetainedScene::snapshot` drops it before a caller could read it off a primitive. Reading the transform
 * anywhere else risks pairing a hit from one scene revision with a snapshot from the next; this struct is
 * produced by one tree walk under one lock, so the two can never disagree. `origin` remains for the callers that
 * only need the absolute position — `mapPoint(matrix, frameOrigin)`, kept rather than derived, because #97's
 * tests already pin it as its own value. `text` is a hit paragraph's content, from which the nested `<Text>` under
 * the point is found (#984), and is empty when its `pointerEvents` keep nested ones from being targets. A `tag` of zero
 * means nothing under the point can be a pointer target, and every other field is then meaningless.
 */
struct SceneHit {
    facebook::react::Tag tag{};
    facebook::react::Point origin{};
    SceneMatrix matrix{};
    facebook::react::Point frameOrigin{};
    std::optional<SceneTextContent> text{};
};

/**
 * The region that has to be repainted, as axis-aligned rectangles in absolute surface coordinates.
 *
 * The list is bounded: past a small cap it collapses into its own bounding rectangle, so a large mutation batch
 * costs one oversized repaint rather than an unbounded rectangle list. Rectangles may overlap; nothing here merges
 * them pairwise, because the intersection costs a repaint and a merge heuristic costs code.
 */
using SceneDamage = std::vector<facebook::react::Rect>;

/**
 * Appends every rectangle of `additions` to `damage` under the same bounded-merge policy the scene applies.
 */
void mergeDamage(SceneDamage& damage, const SceneDamage& additions);

/** Rebuild the entire sampling area of each affected blur before reading the backbuffer. */
SceneDamage expandBackdropDamage(const SceneSnapshot& scene, SceneDamage damage);

/**
 * The accessibility props the automation channel's `DumpAccessibilityTree` projects (#216). They are kept next to
 * `accessibilityLabel` and for the same reason: nothing paints them, and the projection is the only reader of the
 * scene that has to answer what a screen reader would be told rather than what the renderer drew.
 *
 * They are upstream's `AccessibilityProps` fields verbatim — no platform rename, which is exactly the mistake
 * react-native-macos had to reconcile in rn-macos#266. `nativeId` lives here because the only use the projection
 * has for it is resolving `accessibilityLabelledBy`, which names nodes by their `nativeID`.
 */
struct SceneAccessibility {
    bool accessible{false};
    bool elementsHidden{false};
    facebook::react::ImportantForAccessibility importantForAccessibility{
        facebook::react::ImportantForAccessibility::Auto};
    facebook::react::Role role{facebook::react::Role::None};
    std::string accessibilityRole;
    std::string hint;
    std::string nativeId;
    std::vector<std::string> labelledBy;
    std::optional<facebook::react::AccessibilityState> state;
    facebook::react::AccessibilityValue value;
};

/**
 * What a `<ScrollView>`'s overlay indicators are drawn from (#49): its content size and which axes may show one. The
 * inset is only for `LinuxMountingManager::takeMountedScroll`.
 */
struct SceneScrollIndicators {
    facebook::react::Size content;
    facebook::react::EdgeInsets inset;
    bool vertical{true};
    bool horizontal{true};
};

/**
 * A `<ScrollView>`'s `maintainVisibleContentPosition` as the scene holds it: what the prop asks for, what the
 * offset is clamped against on each axis, and the children the anchor was last measured in.
 *
 * The children are the ones `anchorChildTags` picks: React Native renders a `<ScrollView>`'s children inside one
 * content-container `<View>` — `_contentView` on iOS, `getContentView()` on Android — but that container carries
 * nothing except layout, so Fabric view-flattens it and the rows arrive as the ScrollView's own children.
 */
struct SceneMaintainedScroll {
    MaintainVisibleContentPosition maintaining;
    ScrollAxisBounds horizontalBounds;
    ScrollAxisBounds verticalBounds;
    std::vector<ScrollChildFrame> horizontalChildren;
    std::vector<ScrollChildFrame> verticalChildren;
};

struct SceneNode {
    facebook::react::Tag tag{};
    facebook::react::Tag parentTag{};
    std::string componentName;

    /**
     * The two identity props a react-native-windows tree snapshot asserts on, kept because the automation
     * channel's `DumpVisualTree` is the only reader of the scene that has to name a node the way the bundle
     * named it rather than the way Fabric numbered it. Nothing paints them. See *The automation channel* in
     * docs/cpp-toolchain.md.
     */
    std::string testId;
    std::string accessibilityLabel;
    SceneAccessibility accessibility;
    std::vector<facebook::react::Tag> childTags;

    /**
     * What each child's subtree can paint or be pressed in, relative to this node's content origin and before this
     * node's own transform. Empty until a walk asks for it. See *Skipping what a clip hides* in
     * docs/cpp-toolchain.md.
     */
    mutable std::vector<facebook::react::Rect> childExtents;
    facebook::react::LayoutMetrics layoutMetrics{};
    std::optional<facebook::react::SharedColor> backgroundColor;
    float backdropSigma{};
    std::optional<BackdropRamp> backdropRamp;
    std::vector<facebook::react::BackgroundImage> backgroundImage;
    std::vector<SceneShadow> shadows;
    facebook::react::BorderMetrics borderMetrics{};
    SceneMatrix transform{};

    /**
     * The origin the node's transform is resolved about, as authored. It is kept unresolved, next to the resolved
     * matrix, because `applyAnimatedProps` re-resolves a transform that arrives without one and a percentage
     * origin is only meaningful against the node's frame.
     */
    facebook::react::TransformOrigin transformOrigin{};
    float opacity{1.0F};

    /**
     * Whether this node and its children can be pointer targets, as authored. It is the only prop the scene keeps
     * that paints nothing: `findNodeAtPoint` answers with the painted geometry, so it also has to answer with the
     * same `pointerEvents` rule `ConcreteViewShadowNode::canBeTouchTarget` applies to the shadow tree.
     */
    facebook::react::PointerEventsMode pointerEvents{facebook::react::PointerEventsMode::Auto};
    bool clipsChildren{false};
    std::optional<SceneTextContent> text;
    std::optional<SceneImageContent> image;
    mutable std::shared_ptr<const SvgNode> svgTree;
    std::shared_ptr<const SvgNode> svg;
    std::optional<SceneEditorContent> editor;

    /**
     * The two controls' state as authored, plus the animation position each of them holds across commits. A
     * snapshot resolves the colours and copies the position; nothing else on this node survives a mutation the
     * way these two do.
     */
    std::optional<SceneSwitchContent> switchControl;
    std::optional<SceneActivityIndicatorContent> activityIndicator;

    /**
     * Where a `<ScrollView>` is scrolled to on screen, and the marker that this node is one at all. `ScrollViewState`
     * seeds it at the mount; then only `setScrollOffset` and `maintainScrollPositions` change it, because an offset in
     * a later commit can only be an older copy of this one.
     *
     * Fabric lays a ScrollView's children out relative to the ScrollView itself and never moves them, so scrolling
     * is entirely this number: children are composed from the frame origin minus it. That is the same
     * `-contentOffset` translation `ScrollViewShadowNode::getContentOriginOffset` applies, but with an offset that can
     * be newer than the shadow tree's, so only the scene's own hit test always agrees with the picture.
     */
    std::optional<facebook::react::Point> scrollContentOffset;

    /** A `<ScrollView>`'s indicators, read with its offset; absent on every other node. */
    std::optional<SceneScrollIndicators> scrollIndicators;

    /**
     * What a `<ScrollView>` asking for `maintainVisibleContentPosition` needs to hold the child the user is
     * looking at still, and the marker that it is asking at all. Absent on every other node, and dropped the
     * moment the prop is taken off: measuring the first re-enabled commit against a layout from before the prop
     * was turned off would adjust the offset by everything that happened in between.
     */
    std::optional<SceneMaintainedScroll> maintainedScroll;

    /**
     * A `ModalHostView` (ADR-0005): its parent keeps it as a child, but it paints and hit-tests only as an overlay
     * of its surface, from the surface origin, whatever its ancestors' transform, opacity, clip and `zIndex`.
     */
    bool isOverlayRoot{false};
};

/**
 * A numeric a mounting transaction carried into the scene that was not a finite number.
 *
 * Issue #73's boundary rule for the mount path, the counterpart of `RejectedAnimatedProp` for the animation one:
 * `NaN` and `+/-Inf` are refused where they arrive and the field keeps its default, because every consumer
 * downstream compares them with `<` and `<=`. A `NaN` frame therefore paints an unspecified `SkRect`, damages
 * nothing — `hasArea` is false — and makes `roundedBoxContainsPoint` answer *true* everywhere, so an invisible
 * node swallows every press on the surface. That is
 * [core#57780](https://github.com/facebook/react-native/issues/57780) exactly.
 *
 * `propName` is a string literal owned by `RetainedScene.cpp`, so this holds a view of it rather than a copy.
 */
struct RejectedNonFiniteProp {
    facebook::react::Tag tag{};
    std::string_view propName;
};

using SceneNodes = std::unordered_map<facebook::react::Tag, SceneNode>;

/**
 * How far a mounting transaction moved a maintaining `<ScrollView>`'s content, for whoever owns the scroll position.
 * It is a difference, because the content can have been scrolled on by the time the owner reads it.
 *
 * The scene applies the adjustment to itself, so the picture the mount produces is already correct; this is how
 * the platform's own copy of the offset is told about it, and it is drained the way a command queue is.
 */
struct MaintainedScrollOffset {
    facebook::react::Tag tag{};
    facebook::react::Point correction{};
};

/** The sizes a mounted `<ScrollView>` scrolls within, and the corrections its mounts made for them. */
struct MountedScroll {
    facebook::react::Size viewportSize;
    facebook::react::Size contentSize;
    facebook::react::EdgeInsets contentInset;
    facebook::react::Point correction{};
};

struct ScenePaintState;

/**
 * What a walk of the tree is for. `Full` visits every node, which automation and the goldens read. `Visible` and
 * `Damage` skip the subtrees an inherited clip hides, and `Damage` also leaves an SVG's children out.
 */
enum class SceneWalk : uint8_t { Full, Visible, Damage };

#ifdef RNL_ENABLE_WEBGPU
/** Nothing for a view other than `WebGPUView`. */
std::optional<int> webGPUContextId(const facebook::react::ShadowView& shadowView);
std::string webGPUCanvasUri(int contextId);
#endif

/**
 * The retained render tree mounting transactions are applied to.
 *
 * The tree survives across commits: Fabric computes the diff and hands us the five mutation operations, so the
 * scene is mutated in place and never rebuilt. Node identity is the Fabric tag, and child order is mount order —
 * which is already `zIndex` order, because Fabric stable-sorts siblings by `ShadowNode::getOrderIndex` before it
 * diffs them.
 *
 * Frames are stored exactly as Fabric computed them, relative to the parent, and are composed into absolute
 * coordinates by `snapshot` rather than by whoever draws them. Opacity, transforms and `overflow: hidden` clips
 * are composed down the tree in the same walk, for the same reason.
 *
 * Every mutation also accumulates damage: the region a renderer has to repaint for the picture to match the scene
 * again. The rule is uniform — a mutation damages the extent of the affected subtree as it was before the mutation
 * and as it is after it, so a create damages only its new extent, a delete only its old one, and a move both. A
 * subtree extent is the union of the absolute frames of the primitives it paints, each mapped through its own
 * transform and cut by its inherited clips, which is why a change to a parent's transform, opacity or clip damages
 * everything below it without any per-descendant analysis. Borders need no term of their own: React Native draws
 * them inside the frame. See *Damage tracking* in docs/cpp-toolchain.md.
 *
 * A `ModalHostView` is an overlay (ADR-0005). `insertChild` appends it to its surface's overlay list, which is mount
 * order, ahead of any overlay already nested inside it; `removeChild` and `deleteNode` take it out in the same
 * transaction. `snapshot` paints each surface's tree and then its overlays in list order, and `findNodeAtPoint`
 * answers from the topmost overlay alone: a point that misses its children lands on the overlay itself.
 *
 * Threading contract: this type is not synchronised. Its owner serialises access, to the const members too:
 * `snapshot` and `findNodeAtPoint` fill `SceneNode::childExtents` while they walk. `LinuxMountingManager` holds its
 * scene mutex around every one of them.
 */
class RetainedScene final {
public:
    void createSurfaceRoot(facebook::react::SurfaceId surfaceId, facebook::react::Size size);
    void createNode(const facebook::react::ShadowView& shadowView);
    void deleteNode(facebook::react::Tag tag);
    void insertChild(facebook::react::Tag parentTag, const facebook::react::ShadowView& childShadowView, int index);
    void removeChild(facebook::react::Tag parentTag, const facebook::react::ShadowView& childShadowView);
    void updateNode(const facebook::react::ShadowView& shadowView);

    /**
     * Whether `tag` names a node the scene holds. A mutation that updates, removes or deletes a tag this returns
     * false for is describing a node the scene never mounted or has already dropped, which is the missing-tag
     * case its owner counts instead of applying blind. See *Commit termination and mounting atomicity* in
     * docs/cpp-toolchain.md.
     */
    bool hasNode(facebook::react::Tag tag) const;
    std::optional<facebook::react::Rect> frameInRoot(facebook::react::Tag tag, facebook::react::SurfaceId root) const;

    /**
     * Attaches `decoded` to every node drawing `uri` and damages them, which is what turns a decode that
     * finished after the last frame into a repaint. Nothing else can: a decode changes no shadow node, so Fabric
     * emits no mutation for it.
     *
     * The frames are passed in rather than fetched from the provider, because the cache is allowed to refuse
     * them: an animation whose frames exceed the whole capacity is never admitted, and asking the provider for it
     * would answer null and paint a blank box. A source the cache refused is then owned by the nodes drawing it
     * and by nothing else, which is the lifetime rule of #108 with the cache's share of it left out.
     *
     * `uri` is matched against a node's own source and against its placeholder independently, because the two
     * decode on their own schedules: a `defaultSource` that finishes before the real source updates only
     * `placeholderFrames`, and the real source finishing later replaces `frames` and stops the placeholder being
     * drawn without either decode having to know about the other.
     *
     * Also clears `uri` from `pendingPlaceholderDecodeRequests_` unconditionally, because this is the one call
     * every decode this listener hears about reaches, success or failure alike — see `ImageDecodeRequester`.
     */
    void damageImageSource(const std::string& uri, const std::shared_ptr<const DecodedImageFrames>& decoded);

    /**
     * Advances every animated `<Image>` by one frame of `frameMilliseconds`, damages the ones that changed frame,
     * and reports whether any of them did.
     *
     * The schedule is `animatedImageFrameIndex`: which frame is on screen is a function of the wall-clock time
     * elapsed since the animation started and of the durations the codec read out of the file, never of how many
     * times this has been called. A 120 Hz display therefore shows the same frame at the same instant a 60 Hz one
     * does, which is react-native#33039 — a GIF that runs at twice the speed on a 120 Hz device — made
     * impossible by construction rather than by a correction.
     *
     * A node the `overflow: hidden` of an ancestor has clipped away entirely does not advance at all: no elapsed
     * time accumulates for it, so it schedules no frame and damages nothing while it is off screen, and the first
     * advance after it is visible again resumes from the frame it paused on.
     *
     * Damage is the node's own extent, which for an `<Image>` is its box cut by the clips it inherits: a looping
     * animation repaints its own rectangle per frame and nothing else. See *Damage tracking* in
     * docs/cpp-toolchain.md.
     */
    bool advanceImageAnimations(double frameMilliseconds);

    /** Whether the last `advanceImageAnimations` found an animated image on screen, even one between two frames. */
    bool hasRunningImageAnimation() const noexcept;

    /** Whether any rectangle is waiting to be repainted. */
    bool hasDamage() const noexcept;

    /**
     * Advances every `<Switch>` thumb that is not yet at the end its `value` names and every `<ActivityIndicator>`
     * that is animating by one frame of `frameMilliseconds`, damages the ones that moved, and reports whether any
     * of them did.
     *
     * One call for both controls rather than two, because they are one question — what does a frame of wall-clock
     * time do to the scene's own animations — asked once per frame at one call site. Neither is an `Animated`
     * driver: React commits a boolean and a `bool animating`, and the motion between those commits is the
     * platform's, exactly as a caret blink and a GIF's frame schedule are.
     *
     * A control the `overflow: hidden` of an ancestor has clipped away entirely damages nothing. An indicator
     * does not accumulate elapsed time either, so a spinner scrolled out of a list stops asking for frames and
     * resumes at the angle it paused on; a switch keeps travelling, because its target is a committed prop and a
     * thumb that had to catch up on the frame it was revealed would jump.
     *
     * Damage is the control's own extent cut by the clips it inherits — one rectangle per moving control, not its
     * subtree's. See *Damage tracking* in docs/cpp-toolchain.md.
     */
    bool advanceControlAnimations(double frameMilliseconds);

    /**
     * Where decoded frames come from: the image pipeline's cache, asked by source URI. Set once by the host, and
     * unset in every test that does not decode anything, in which case an `<Image>` node mounts with no pixels
     * and paints nothing until a decode reports one.
     *
     * The provider is asked at mount and at `damageImageSource`, never at paint time, so the pixels a frame draws
     * are the ones its nodes were holding when it was snapshotted — an eviction between the two cannot blank a
     * node that had them. See *Image* in docs/cpp-toolchain.md.
     *
     * Threading contract: called on whichever thread is writing the scene, under its owner's mutex.
     */
    using DecodedImageProvider = std::function<std::shared_ptr<const DecodedImageFrames>(const std::string& uri)>;

    void setDecodedImageProvider(DecodedImageProvider decodedImages);

    /**
     * Queues a decode for a `defaultSource`/`loadingIndicatorSource` placeholder, the same way `ImageManager`
     * queues one for the real source — except a placeholder has no `ImageManager` request behind it, because
     * `ImageState` only ever carries the source `ImageShadowNode` chose from `source`. `readImageContent` calls
     * this instead, the first time a mount or update finds the real source undecoded and a placeholder configured
     * for a URI nothing has already asked for.
     *
     * `pendingPlaceholderDecodeRequests_` is what makes "the first time" true rather than aspirational: the
     * pipeline's own `requestedUris` guard (see `ImagePipeline.h`) suppresses a second *decode* of a URI already
     * in flight, but it does not suppress a second *completion* — `FabricHost`'s requester builds a fresh one on
     * every call and `requestImageDecode` appends it to `completionsByUri[uri]` regardless, so ten updates before
     * one decode publishes would queue ten no-op completions rather than one. Tracking the URI here instead means
     * `readImageContent` never calls this a second time while the first call is still outstanding, and
     * `damageImageSource` erases the URI on the decode that follows — success or failure alike, since the pipeline
     * calls its listener either way — so a source that fails to decode can still be asked for again later.
     *
     * Set once by the host beside `setDecodedImageProvider`, and unset in every test that does not decode
     * anything, in which case a placeholder is never requested and an `<Image>` mounts with no pixels at all
     * until its real source decodes — the pre-existing behaviour.
     *
     * Threading contract: called on whichever thread is writing the scene, under its owner's mutex, exactly like
     * `DecodedImageProvider`.
     */
    using ImageDecodeRequester = std::function<void(const std::string& uri)>;

    void setPlaceholderImageDecodeRequester(ImageDecodeRequester requester);

    /**
     * Marks which node draws the focus ring, and damages the node that stops drawing it and the node that starts.
     * The old node is damaged before the mark moves, because a node whose only reason to be painted was the ring
     * has no extent once the mark has left it.
     *
     * `tag` of zero is "nothing is focused", and `isFocusVisible` is false for a focus that came from a click:
     * the platform still knows where focus is — it is what the next Tab moves from — and the ring is what a
     * pointer does not draw, so an invisible focus damages nothing. Returns whether the mark changed.
     */
    bool setFocus(facebook::react::Tag tag, bool isFocusVisible,
                  std::vector<facebook::react::Tag> focusedTextTags = {});

    /**
     * Replaces the text, caret, selection and composing run of a `<TextInput>`, and damages the field when any
     * of them changed. An unchanged state damages nothing, which is what keeps a caret that is not blinking and a
     * field nobody is typing in from repainting every frame. Returns whether it damaged the field.
     */
    bool setEditorState(facebook::react::Tag tag, const SceneEditorState& editorState);

    /**
     * Applies the non-layout props an animation frame changed, as `animationbackend::packAnimatedProps` packs
     * them: `opacity` as a double, `backgroundColor` as a packed int32 colour, `transform` as the raw operation
     * array. Each one is written where `readPaintProps` writes it, through the same conversions, so a node the
     * fast path moved and a node a commit moved carry the same matrix and the same colours.
     *
     * The subtree is damaged before and after, exactly as `updateNode` does it, because a node that moves stops
     * being correct where it was as well as where it now is. This is the fourth thing besides a mutation, a decode
     * and a focus change that decides what the next frame paints, and the only one React never commits.
     *
     * Nested `Svg` views, groups and shapes paint from the outer SVG's immutable content. They reject every
     * key before damage.
     * For views, `kAnimatableProps` determines which keys the animation driver can write.
     *
     * Returns the props it dropped, in arrival order, each with why — unsupported, or carrying a value that
     * is not finite — for its caller to count and name. A prop the driver is allowed to send and this does not
     * apply is a silently wrong picture, which is the failure the whole missing-tag policy exists to remove. An
     * unknown tag and a payload that is not an object are both no-ops.
     */
    std::vector<RejectedAnimatedProp> applyAnimatedProps(facebook::react::Tag tag, const folly::dynamic& props);

    /**
     * The deepest node painted under `surfacePoint`, searched from `rootTag` down, and the absolute origin it was
     * painted at.
     *
     * This is the hit test, and it reads the same state the painter reads for the reason issue #97 exists: an
     * animation frame writes the retained scene and commits nothing, so the shadow tree's `LayoutMetrics` describe
     * where a moving node started rather than where it is. Children are visited last-first, which is the reverse
     * of paint order and therefore front-to-back, and each node's frame is tested by mapping the point through the
     * inverse of the composed matrix `snapshot` would paint it with — so one composition answers both questions.
     *
     * A node paints inside every `overflow: hidden` ancestor it inherited, so the clip stack is part of the test.
     * The node and every clip are tested as `roundedBorderBox` — the same `SceneRoundedBox` the painter fills,
     * rings and clips to — so a press outside a rounded corner's arc misses, which is issue #99. A node that
     * paints nothing is still a target, exactly as an empty `<View>` is on every other platform, and so is a node
     * animated to `opacity: 0` — see *Hit-testing under animation* in docs/cpp-toolchain.md.
     */
    SceneHit findNodeAtPoint(facebook::react::Tag rootTag, facebook::react::Point surfacePoint) const;
    SceneSnapshot snapshot(SceneWalk walk = SceneWalk::Full) const;

    /** Whether any surface has a `ModalHostView` presented, which is when a resize has a modal to size. */
    bool hasOverlays() const;

    /** The tag of the overlay `findNodeAtPoint` answers from on `surfaceId`, or zero when none is presented. */
    facebook::react::Tag topmostOverlayTag(facebook::react::SurfaceId surfaceId) const;

    /**
     * Holds every maintaining `<ScrollView>`'s visible child still across the mutations just applied, and answers
     * with the ScrollViews whose offset that moved.
     *
     * It runs once per mounting transaction, after the last mutation of it, because that is the first moment the
     * children are the ones the commit produced: a prepend inserts into the content view and need not touch the
     * ScrollView node at all, so no point inside the loop sees both the children as they were and as they are.
     * Adjusting here rather than on the frame that follows is what keeps a displaced frame from existing to be
     * painted — [core#58186](https://github.com/facebook/react-native/issues/58186) is that frame on Android. See
     * *Holding the visible content still* in docs/cpp-toolchain.md.
     */
    std::vector<MaintainedScrollOffset> maintainScrollPositions();

    /** Where a mounted `<ScrollView>` is scrolled to on screen, or nothing for any other tag. */
    std::optional<facebook::react::Point> scrollOffset(facebook::react::Tag tag) const;

    /**
     * Moves a mounted `<ScrollView>`'s content and damages it. Returns whether that changed anything, which an offset
     * that is not finite never does.
     */
    bool setScrollOffset(facebook::react::Tag tag, facebook::react::Point offset);

    /**
     * The non-finite values the mutations just applied carried, in arrival order, for its caller to count and
     * name; the scene has already replaced each one with its default. Draining rather than returning per-mutation
     * is what keeps `createNode`, `insertChild` and `updateNode` void, and one transaction is the same batch the
     * `MaintainedScrollOffset` drain above uses.
     */
    std::vector<RejectedNonFiniteProp> takeRejectedNonFiniteProps();

    /**
     * The `onLoad` observers of the images the mutations just applied gave a new source, each as the call that
     * attaches it. An image already decoded fires `onLoad` from inside that call, so the owner makes it without its
     * mutex held (#969).
     */
    std::vector<std::function<void()>> takeImageLoadSubscriptions();
    SceneDamage takeDamage();
    std::string dump() const;

    /** Every mounted node, for `describeVisualTree`. Its owner serialises access, as with everything here. */
    const SceneNodes& nodes() const noexcept { return nodes_; }

private:
    SceneNode& writeNode(const facebook::react::ShadowView& shadowView);
    std::vector<facebook::react::Tag> sortedRootTags() const;
    std::shared_ptr<const SvgNode> svgSubtree(const SceneNode& node) const;
    void appendPrimitives(SceneSnapshot& primitives, facebook::react::Tag tag, const ScenePaintState& state,
                          bool isOverlayWalk, SceneWalk walk) const;
    SceneHit hitTestNode(facebook::react::Tag tag, facebook::react::Point surfacePoint,
                         const ScenePaintState& state) const;
    void appendNode(std::string& output, facebook::react::Tag tag, size_t depth) const;
    const std::vector<facebook::react::Rect>& childExtents(const SceneNode& node) const;
    facebook::react::Rect extentInParent(const SceneNode& node) const;
    std::optional<facebook::react::Rect> subtreeExtent(facebook::react::Tag tag) const;
    void damageSubtree(facebook::react::Tag tag);
    void presentOverlay(facebook::react::SurfaceId surfaceId, facebook::react::Tag tag);
    void dismissOverlay(facebook::react::Tag tag);
    bool isDescendantOf(facebook::react::Tag tag, facebook::react::Tag ancestorTag) const;

    SceneNodes nodes_;

    // The nodes with an image, a switch or a spinner, which are the ones a frame of time can move.
    std::unordered_set<facebook::react::Tag> animatableTags_;
    std::unordered_map<facebook::react::SurfaceId, std::vector<facebook::react::Tag>> overlayTags_;
    std::vector<RejectedNonFiniteProp> rejectedNonFiniteProps_;
    std::vector<std::function<void()>> imageLoadSubscriptions_;
    SceneDamage damage_;
    bool hasRunningImageAnimation_{false};
    std::unordered_map<facebook::react::Tag, SceneEditorState> editorStates_;
    facebook::react::Tag focusedTag_{0};
    std::vector<facebook::react::Tag> focusedTextTags_;
    bool isFocusVisible_{false};
    DecodedImageProvider decodedImages_;
    ImageDecodeRequester requestPlaceholderImageDecode_;

    // The placeholder URIs `requestPlaceholderImageDecode_` has been asked for and has not yet answered, either
    // way. See `ImageDecodeRequester`'s docblock for why this exists instead of trusting the pipeline's own
    // in-flight guard.
    std::unordered_set<std::string> pendingPlaceholderDecodeRequests_;
};

} // namespace react_native_linux
