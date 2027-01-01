#pragma once

#include "RetainedScene.h"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <react/renderer/graphics/Rect.h>
#include <react/renderer/graphics/RectangleEdges.h>
#include <react/renderer/graphics/Size.h>

namespace react_native_linux {

/**
 * What a source URI turned out to be. `Unsupported` covers everything this platform declines to open: any scheme
 * but `file`, `data` and the two `isRemoteImageSource` names, and a malformed `data:` URI — a decode that was never
 * attempted, not one that failed.
 */
enum class ImageSourceKind : uint8_t { File, Data, Unsupported };

/**
 * A source URI reduced to the one thing a decoder can open: a filesystem path, or the bytes a `data:` URI carried.
 * Exactly one of the two members is filled, chosen by `kind`.
 */
struct ResolvedImageSource {
    ImageSourceKind kind{ImageSourceKind::Unsupported};
    std::string filePath;
    std::vector<uint8_t> bytes;
};

/**
 * Resolves one `<Image>` source URI without touching the filesystem, so the whole of source resolution is testable
 * as arithmetic on strings.
 *
 * `file://` and an absolute path are the same thing with and without the scheme. A relative path is resolved
 * against `assetDirectory`, because there is no asset packaging yet and a bundle cannot know where it was
 * installed; see *Image* in docs/cpp-toolchain.md. A `data:` URI must be base64, which is the only form React
 * Native's own tooling emits.
 */
ResolvedImageSource resolveImageSource(const std::string& uri, const std::string& assetDirectory);

/**
 * Whether `uri` is `http` or `https`, which the pipeline downloads and then decodes as bytes rather than resolving.
 * Only a prefix test, because it runs under the pipeline's mutex on the committing thread.
 */
bool isRemoteImageSource(const std::string& uri);

/**
 * Where a decoded image of `imageSize` is drawn inside `frame` under one `resizeMode`.
 *
 * `stretch` fills the frame, `contain` and `cover` scale uniformly to the smaller and the larger of the two
 * ratios, and `center` and `repeat` keep the natural size. Everything but `repeat` is centred in the frame;
 * `repeat` anchors at the frame's top-left corner because the returned rectangle is its first tile. An image with
 * no area produces an empty rectangle rather than a division by zero.
 *
 * Nothing here clips: `cover` deliberately returns a rectangle larger than the frame, and the painter's rounded
 * clip is what cuts it.
 */
facebook::react::Rect imagePlacement(SceneImageResizeMode resizeMode, const facebook::react::Rect& frame,
                                     facebook::react::Size imageSize);

/**
 * Whether `capInsets` engages nine-slice drawing at all. All-zero is React Native's default and this platform's
 * "not set", so an `<Image>` nobody gave `capInsets` to draws exactly as it did before this prop existed.
 */
bool hasCapInsets(const facebook::react::EdgeInsets& capInsets);

/**
 * The centre region `SkCanvas::drawImageNine` stretches, in the decoded image's own pixel space: `capInsets` cut
 * from each edge of `imageSize`.
 *
 * This is the whole of nine-slice geometry and it is arithmetic on two structs, deliberately kept out of
 * `ScenePainter.cpp` so it stays inside the coverage gate — `drawImageNine` itself does the actual stretching,
 * once the painter has this rectangle and the frame to stretch it into.
 *
 * Each pair of opposing insets is clamped so it cannot cross the other: `left` and `right` never claim more than
 * `imageSize.width` between them, nor `top` and `bottom` more than `imageSize.height`, so the centre region this
 * returns never has a negative dimension no matter what a caller passes. A negative inset clamps to zero the same
 * way, because a nine-slice inset that pulls the centre *outside* the image is not a smaller inset — it is not a
 * nine-slice at all.
 */
facebook::react::Rect capInsetsCenter(facebook::react::Size imageSize, const facebook::react::EdgeInsets& capInsets);

/**
 * Which frame of `decoded` is on screen `elapsedMilliseconds` after its first frame appeared.
 *
 * This is the whole animation schedule, and it is arithmetic on the durations the codec read out of the file — not
 * a counter of display refreshes. A 120 Hz display asks twice as often as a 60 Hz one and gets the same answer at
 * the same instant, which is react-native#33039: a GIF whose frames were paced by vsync instead of by its own
 * durations plays at twice the speed on a 120 Hz device.
 *
 * A source with fewer than two frames, with no durations, or whose durations sum to nothing, is a still image and
 * is always frame zero. `repetitionCount` is `SkCodec::getRepetitionCount`: the number of plays *after* the first,
 * so a count of one plays the whole animation twice and then holds the last frame forever, and
 * `kAnimatedImageRepeatsForever` never holds.
 */
size_t animatedImageFrameIndex(const DecodedImageFrames& decoded, double elapsedMilliseconds);

/**
 * Whether `decoded` is something `animatedImageFrameIndex` can move: more than one frame, a duration for each of
 * them, and a total duration greater than zero.
 */
bool isAnimatedImage(const DecodedImageFrames& decoded);

/** Whether an animated `decoded` has shown its last repetition, after which it holds its last frame. */
bool hasPlayedOut(const DecodedImageFrames& decoded, double elapsedMilliseconds);

/**
 * A bounded least-recently-used cache of decoded images, keyed by source URI.
 *
 * The bound is bytes rather than entries, because the cost of a decoded image is its pixels and two sources can
 * differ by three orders of magnitude in area. Inserting past the capacity evicts from the least recently used end
 * until the total fits; an entry that alone exceeds the capacity is not cached at all, so one oversized image
 * cannot flush everything else out on its way to being evicted itself.
 *
 * The value is a `DecodedImageFrames`, whose own frames are `std::shared_ptr<void>`, so this translation unit
 * links no Skia and stays inside the coverage gate. The decoder puts `SkImage`s in and the painter casts one back
 * out, which is the same type erasure upstream's own `ImageResponse` uses for exactly this reason. One entry is
 * one source, still or animated: every frame of a GIF is evicted together, because they are drawn together.
 *
 * Threading contract: this type is not synchronised. Its owner serialises access.
 */
class ImageCache final {
public:
    explicit ImageCache(size_t byteCapacity);

    std::shared_ptr<const DecodedImageFrames> find(const std::string& uri);
    void insert(const std::string& uri, std::shared_ptr<const DecodedImageFrames> image, size_t byteCount);
    size_t byteCount() const;
    size_t entryCount() const;

private:
    struct Entry {
        std::shared_ptr<const DecodedImageFrames> image;
        size_t byteCount{};
        std::list<std::string>::iterator order;
    };

    void eraseEntry(const std::string& uri);

    size_t byteCapacity_;
    size_t byteCount_{};
    std::list<std::string> order_;
    std::unordered_map<std::string, Entry> entries_;
};

/**
 * How many decodes the pipeline still owes, and the wait a headless run takes on that reaching zero.
 *
 * A decode stops being pending only once its pixels have been handed to everything that draws them — the
 * per-request completions and the decode listener that damages the scene — and not when the codec returned. The
 * distinction is the whole of issue #296: a golden rasterised in the window between "the codec is done" and "the
 * scene has the pixels" paints a blank tile, and how wide that window is depends on machine load, which is why
 * the same fixture regenerated to two different PNG files.
 *
 * A decode counts from the moment it is requested rather than from the moment the worker picks it up, so one
 * requested by a later commit than the run waited for still holds the settle open.
 *
 * `registrationMutex` is the caller's own lock, the one a request registers under: `waitUntilSettled` passes
 * through it and releases it before it blocks. Registering a decode and counting it are two writes, and without
 * that pass-through a wait could look at the count in between them and see a zero that the registration had
 * already invalidated. Passing through orders the whole registration before the wait instead, and releasing it
 * first is what keeps the worker — which needs that same lock to publish — able to run.
 *
 * Threading contract: every function is safe to call from any thread. `noteRequested` runs on whichever thread
 * commits, `notePublished` on the decode worker, and `waitUntilSettled` on the thread driving a headless run.
 * `mutex_` is never held while a codec, a completion or the listener runs, because those happen between the two
 * notes rather than inside either.
 *
 * On the paths that take both locks, `mutex_` always comes after `registrationMutex` and never before it. Those
 * paths are two shapes, not one: `noteRequested` is called by a caller already holding its registration lock, so
 * there the two are nested, and `waitUntilSettled` releases the registration lock before it takes `mutex_`, so
 * there they are sequential. Same order either way, which is what a caller adding a third path has to keep.
 */
class PendingImageDecodes final {
public:
    void noteRequested();
    void notePublished();
    bool waitUntilSettled(std::mutex& registrationMutex, std::chrono::milliseconds budget);

private:
    std::mutex mutex_;
    std::condition_variable settled_;
    size_t pendingCount_{};
};

/**
 * The bound on `settleImageDecodesAndJavaScript`'s loop, so a `drainJavaScript` that never quiets down is a
 * reported give-up rather than a hang. Every golden runner today converges in at most two.
 */
constexpr int kMaximumJavaScriptSettleIterations = 8;

/**
 * What every golden runner needs after `waitForPendingImageDecodes` and before it reads the scene: a decode
 * publish can wake JavaScript, and a handler it wakes — an `onLoad` that changes a prop — can commit. A settle
 * that only waits on the decode queue can still return before that commit lands (issue #301), because publishing
 * and running the handler are two different threads' work.
 *
 * `settleImageDecodes` is `waitForPendingImageDecodes` on every real caller; `drainJavaScript` drains the
 * JavaScript thread and its timers and reports whether doing so produced a new commit. This calls the first, then
 * keeps calling the second — settling again before each retry, since the commit it found could itself have
 * requested a decode — until a drain reports none, which is "no queued task and no pending commit" reached only
 * once the decode queue is quiet. Bounded by `kMaximumJavaScriptSettleIterations`; the return value is whether a
 * fixed point was reached inside that bound.
 *
 * The two callables are what makes this testable without Hermes or Skia: a fake `drainJavaScript` stands in for a
 * commit an `onLoad` handler makes, and this function is the whole of the contract a real `ReactHost` and
 * `FabricHost` have to satisfy.
 */
bool settleImageDecodesAndJavaScript(const std::function<void()>& settleImageDecodes,
                                     const std::function<bool()>& drainJavaScript);

} // namespace react_native_linux
