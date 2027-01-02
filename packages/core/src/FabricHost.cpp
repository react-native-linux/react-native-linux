#include "FabricHost.h"

#include "ApplicationKey.h"
#include "AutolinkedComponents.h"
#include "ExpoBlur.h"
#include "FrameWake.h"
#include "ModalHostComponent.h"
#include "ReactHost.h"
#include "ReanimatedModule.h"
#include "ScreenChrome.h"
#include "SerializedSchedulerDelegate.h"
#include "SwitchComponent.h"
#include "TextInputComponent.h"

#ifdef RNL_ENABLE_IMAGES
#include "ImageDecoder.h"
#include "ImagePipeline.h"
#endif

#include <chrono>
#include <cstddef>
#include <folly/dynamic.h>
#include <iostream>
#include <jsi/jsi.h>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#include <react/debug/react_native_assert.h>
#include <react/renderer/componentregistry/ComponentDescriptorProviderRegistry.h>
#include <react/renderer/componentregistry/native/NativeComponentRegistryBinding.h>
#include <react/renderer/components/FBReactNativeSpec/ComponentDescriptors.h>
#include <react/renderer/components/image/ImageComponentDescriptor.h>
#include <react/renderer/components/root/RootComponentDescriptor.h>
#include <react/renderer/components/scrollview/ScrollViewComponentDescriptor.h>
#include <react/renderer/components/text/ParagraphComponentDescriptor.h>
#include <react/renderer/components/text/RawTextComponentDescriptor.h>
#include <react/renderer/components/text/TextComponentDescriptor.h>
#include <react/renderer/components/view/ViewComponentDescriptor.h>
#include <react/renderer/core/EventBeat.h>
#include <react/renderer/core/LayoutConstraints.h>
#include <react/renderer/core/LayoutPrimitives.h>
#include <react/renderer/mounting/ShadowView.h>
#include <react/renderer/runtimescheduler/RuntimeScheduler.h>
#include <react/renderer/scheduler/SchedulerToolbox.h>
#include <react/renderer/uimanager/AppRegistryBinding.h>

namespace react_native_linux {

std::vector<facebook::react::ComponentDescriptorProvider>& autolinkedComponentDescriptorProviders() {
    static std::vector<facebook::react::ComponentDescriptorProvider> providers;

    return providers;
}

namespace {

constexpr facebook::react::SurfaceId kSurfaceId = 1;

// #56: an unregistered component's warning names the file that should have registered it, which is the
// `rnl_autolinking.cpp` scripts/autolink.ts generates for a build configured with RNL_AUTOLINKING_CMAKE.
#ifdef RNL_AUTOLINKING_SOURCE
constexpr char kUnregisteredComponentRemedy[] =
    "its registration belongs in " RNL_AUTOLINKING_SOURCE ", which scripts/autolink.ts generates from every "
    "library that autolinks for linux, so declare it in a *NativeComponent spec of one";
#else
constexpr char kUnregisteredComponentRemedy[] =
    "this build was configured without autolinking (RNL_AUTOLINKING_CMAKE is empty), so no rnl_autolinking.cpp "
    "registers any component; run scripts/autolink.ts and configure with the rnl_autolinking.cmake it writes";
#endif

// ComponentDescriptorRegistry keeps a reference to the provider registry that created it, so the provider
// registry has to outlive the Scheduler rather than the factory call.
//
// The set is StubComponentRegistryFactory's, minus the components that have no renderer behind them yet.
// `Text` and `RawText` are registered even though neither ever reaches the mounting layer — they are not
// view-forming, and `ParagraphShadowNode` flattens them into the `AttributedString` its state carries — because
// the reconciler cannot create a node whose component has no descriptor. `Paragraph`'s descriptor is what
// constructs the `TextLayoutManager`, so registering it is also what wires SkParagraph into Yoga measurement.
//
// `Image`'s descriptor resolves its `ImageManager` through `getManagerByName`, which constructs one when the
// context container carries no `"ImageManager"` entry — and this host inserts none, because the implementation
// behind that class is already ours. See src/ImageManager.cpp.
//
// `ScrollView` needs nothing beyond its descriptor: upstream owns the shadow node, the state and the event
// emitter, and the platform's whole contribution is moving `contentOffset`. See src/ScrollController.cpp.
//
// `TextInput` is the one component whose descriptor is ours rather than upstream's. Upstream ships the shared
// half — `BaseTextInputProps`, `BaseTextInputShadowNode`, `TextInputState` and `TextInputEventEmitter` — with no
// `platform/cxx` directory beside them, and its own CMakeLists globs `platform/android` unconditionally, so
// there is nothing to swap a source into. `src/TextInputComponent.h` therefore declares the descriptor, the
// shadow node and the props on top of those base classes; see *TextInput* in docs/cpp-toolchain.md.
facebook::react::ComponentRegistryFactory createComponentRegistryFactory(
    const std::shared_ptr<facebook::react::ComponentDescriptorProviderRegistry>& providerRegistry,
    std::unordered_set<std::string>& registeredNames) {
    const auto add = [&providerRegistry,
                      &registeredNames](const facebook::react::ComponentDescriptorProvider& provider) {
        if (!registeredNames.emplace(provider.name).second) {
            throw std::logic_error(std::string("an autolinked library registers the component '") + provider.name +
                                   "', which is already registered");
        }

        providerRegistry->add(provider);
    };

    add(facebook::react::concreteComponentDescriptorProvider<facebook::react::RootComponentDescriptor>());
    add(facebook::react::concreteComponentDescriptorProvider<facebook::react::ViewComponentDescriptor>());
    add(facebook::react::concreteComponentDescriptorProvider<facebook::react::ImageComponentDescriptor>());
    add(facebook::react::concreteComponentDescriptorProvider<facebook::react::ScrollViewComponentDescriptor>());
    add(facebook::react::concreteComponentDescriptorProvider<facebook::react::ParagraphComponentDescriptor>());
    add(facebook::react::concreteComponentDescriptorProvider<facebook::react::TextComponentDescriptor>());
    add(facebook::react::concreteComponentDescriptorProvider<facebook::react::RawTextComponentDescriptor>());
    add(facebook::react::concreteComponentDescriptorProvider<TextInputComponentDescriptor>());

    // `ActivityIndicatorView` is upstream's own generated descriptor, unchanged: its spec is not `interfaceOnly`,
    // so codegen produced the props, the shadow node and the descriptor and there is nothing platform-specific
    // about any of them. `Switch` is `interfaceOnly` and stops at the props and the emitter, which is why
    // `src/SwitchComponent.h` supplies the rest.
    add(facebook::react::concreteComponentDescriptorProvider<
        facebook::react::ActivityIndicatorViewComponentDescriptor>());
    add(facebook::react::concreteComponentDescriptorProvider<SwitchComponentDescriptor>());
    add(facebook::react::concreteComponentDescriptorProvider<ModalHostComponentDescriptor>());
    add(facebook::react::concreteComponentDescriptorProvider<facebook::react::ExpoBlurComponentDescriptor>());
    add(facebook::react::concreteComponentDescriptorProvider<facebook::react::ScreenChromeComponentDescriptor>());

    for (const facebook::react::ComponentDescriptorProvider& provider : autolinkedComponentDescriptorProviders()) {
        add(provider);
    }

    // Upstream's `useFabricInterop` default turns a name with no descriptor into an empty legacy-interop view, so
    // a component that was never registered mounts as nothing and says nothing: react-native-windows#7566. This
    // platform has no legacy view managers for interop to find, so the request is the one place the mistake is
    // visible, and it is asked once per name.
    providerRegistry->setComponentDescriptorProviderRequest([](facebook::react::ComponentName componentName) {
        std::cerr << "[component] '" << componentName
                  << "' has no native component registered on react-native-linux and mounts as an empty view; "
                  << kUnregisteredComponentRemedy << "\n"
                  << std::flush;
    });

    return [providerRegistry](const facebook::react::EventDispatcher::Weak& eventDispatcher,
                              const std::shared_ptr<const facebook::react::ContextContainer>& contextContainer) {
        return providerRegistry->createComponentDescriptorRegistry(facebook::react::ComponentDescriptorParameters{
            .eventDispatcher = eventDispatcher, .contextContainer = contextContainer, .flavor = nullptr});
    };
}

std::vector<std::string> readRegisteredApplicationKeys(facebook::jsi::Runtime& runtime) {
    const facebook::jsi::Value registry = runtime.global().getProperty(runtime, "RN$AppRegistry");

    if (!registry.isObject()) {
        return {};
    }

    const facebook::jsi::Array keys = registry.asObject(runtime)
                                          .getPropertyAsFunction(runtime, "getAppKeys")
                                          .call(runtime)
                                          .asObject(runtime)
                                          .asArray(runtime);
    std::vector<std::string> registeredKeys;

    for (size_t index = 0; index < keys.size(runtime); ++index) {
        registeredKeys.push_back(keys.getValueAtIndex(runtime, index).asString(runtime).utf8(runtime));
    }

    return registeredKeys;
}

/**
 * What Android's `DeviceEventManagerModule.emitHardwareBackPressed` sends: `hardwareBackPress` with no payload, the
 * event `BackHandler.android.js` listens for. The emitter is absent until the bundle's `InitializeCore` has run.
 */
void emitHardwareBackPress(facebook::jsi::Runtime& runtime) {
    const facebook::jsi::Value emitter = runtime.global().getProperty(runtime, "__rctDeviceEventEmitter");

    if (!emitter.isObject()) {
        return;
    }

    const facebook::jsi::Object emitterObject = emitter.getObject(runtime);

    emitterObject.getPropertyAsFunction(runtime, "emit").callWithThis(runtime, emitterObject, "hardwareBackPress");
}

// AppRegistryBinding::stopSurface throws when RN$stopSurface is absent, and SurfaceHandler::stop goes through it
// even for a surface that was started empty. React Native's JavaScript surface registry is not part of this host.
void installStopSurfaceBinding(facebook::jsi::Runtime& runtime) {
    facebook::jsi::Function stopSurface = facebook::jsi::Function::createFromHostFunction(
        runtime, facebook::jsi::PropNameID::forAscii(runtime, "RN$stopSurface"), 1,
        [](facebook::jsi::Runtime& /*hostRuntime*/, const facebook::jsi::Value& /*thisValue*/,
           const facebook::jsi::Value* /*arguments*/,
           size_t /*argumentCount*/) { return facebook::jsi::Value::undefined(); });

    runtime.global().setProperty(runtime, "RN$stopSurface", stopSurface);
}

/**
 * The platform `EventBeat`, which upstream requires every host to subclass because only the host knows when a
 * frame's events are complete.
 *
 * `EventBeat::induce` is protected and does nothing until an `EventQueue` has asked for a beat, so a subclass that
 * widens it is the entire platform contribution: the queue requests, the frame thread induces, and the base class
 * hands the flush to `RuntimeScheduler::scheduleWork`, which is what puts the beat callback on the JavaScript
 * thread. `ReactCxxPlatform`'s `RunLoopObserverManager` produces the same behaviour through a `RunLoopObserver`
 * whose `startObserving` and `stopObserving` are empty; there is no run loop to observe here either, and its
 * `induce` is declared but never defined, so the observer indirection would buy an unresolved symbol.
 */
class FrameEventBeat final : public facebook::react::EventBeat {
public:
    using facebook::react::EventBeat::EventBeat;

    void request() const override {
        EventBeat::request();
        FrameWake::shared().signal();
    }

    void induceFromFrameThread() const { induce(); }
};

} // namespace

FabricHost::FabricHost(ReactHost& reactHost, facebook::react::Size surfaceSize, const std::string& moduleName)
    : runtimeExecutor_(reactHost.reactInstance().getBufferedRuntimeExecutor()),
      contextContainer_(std::make_shared<const facebook::react::ContextContainer>()),
      componentDescriptorProviderRegistry_(std::make_shared<facebook::react::ComponentDescriptorProviderRegistry>()),
      mountingManager_(std::make_shared<LinuxMountingManager>()),
      animationChoreographer_(std::make_shared<LinuxAnimationChoreographer>()) {
    facebook::react::ReactInstance& reactInstance = reactHost.reactInstance();
    const std::shared_ptr<facebook::react::RuntimeScheduler> runtimeScheduler = reactInstance.getRuntimeScheduler();
    contextContainer_->insert(facebook::react::RuntimeSchedulerKey,
                              std::weak_ptr<facebook::react::RuntimeScheduler>(runtimeScheduler));
    // react-native-screens' header-config and tabs-host descriptors read "RCTImageLoader" in `adopt` on every
    // platform but Android, and `ContextContainer::at` throws for a missing key. They only store it as a weak_ptr
    // that their iOS views lock, so an empty one is what this platform has to give:
    // https://github.com/software-mansion/react-native-screens/blob/4.30.1/common/cpp/react/renderer/components/rnscreens/RNSScreenStackHeaderConfigComponentDescriptor.h#L54-L58
    contextContainer_->insert("RCTImageLoader", std::shared_ptr<void>());
    contextContainer_->insert(kMountingManagerContextKey,
                              std::shared_ptr<facebook::react::IMountingManager>(mountingManager_));
    contextContainer_->insert(kDimensionsSourceContextKey,
                              std::shared_ptr<const DimensionsSource>(reactHost.dimensions()));
    mountingManager_->setDimensionsSource(reactHost.dimensions());

    facebook::react::SchedulerToolbox schedulerToolbox;
    schedulerToolbox.contextContainer = contextContainer_;
    schedulerToolbox.runtimeExecutor = runtimeExecutor_;
    schedulerToolbox.bridgelessBindingsExecutor = reactInstance.getUnbufferedRuntimeExecutor();
    const auto registeredComponentNames = std::make_shared<std::unordered_set<std::string>>();
    schedulerToolbox.componentRegistryFactory =
        createComponentRegistryFactory(componentDescriptorProviderRegistry_, *registeredComponentNames);
    // `Scheduler`'s constructor reads `useSharedAnimatedBackend()` — true since #128 — and, when it is set, builds
    // an `AnimationBackend` over this choreographer and calls `setAnimationBackend` on it without a null check, so
    // a host that turns the flag on must supply one before the Scheduler exists. See *Animation choreographer* in
    // docs/cpp-toolchain.md.
    schedulerToolbox.animationChoreographer = animationChoreographer_;
    // Scheduler calls this factory exactly once, synchronously, from the constructor below, and does not retain the
    // toolbox; the beat it produces lives inside the EventDispatcher for as long as the Scheduler does.
    schedulerToolbox.eventBeatFactory = [runtimeScheduler,
                                         this](std::shared_ptr<facebook::react::EventBeat::OwnerBox> ownerBox) {
        std::unique_ptr<FrameEventBeat> eventBeat =
            std::make_unique<FrameEventBeat>(std::move(ownerBox), *runtimeScheduler);

        eventBeatInducer_ = [beat = eventBeat.get()]() { beat->induceFromFrameThread(); };

        return eventBeat;
    };

    schedulerDelegate_ =
        std::make_unique<SerializedSchedulerDelegate>(mountingManager_, [this](facebook::react::SurfaceId surfaceId) {
            mountingManager_->finishMount([this, surfaceId] { scheduler_->reportMount(surfaceId); });
        });
    scheduler_ = std::make_unique<facebook::react::Scheduler>(schedulerToolbox, nullptr, schedulerDelegate_.get());
    schedulerDelegate_->setUIManager(scheduler_->getUIManager());
    scheduler_->getUIManager()->registerCommitHook(retriedCommitRelayout_);
    additionalSurfaces_ = std::make_unique<facebook::react::SurfaceManager>(*scheduler_);
    // The `AnimationBackend` the Scheduler built over the choreographer above. It is held weakly for the same
    // reason `AnimationChoreographer` holds it weakly: the UIManager owns it, and this host outlives neither.
    animationBackend_ = scheduler_->getUIManager()->unstable_getAnimationBackend();
    inputDispatcher_ = std::make_unique<InputDispatcher>(
        scheduler_->getUIManager(), mountingManager_, kSurfaceId,
        [runtimeExecutor = runtimeExecutor_]() { runtimeExecutor(emitHardwareBackPress); });
    scrollController_ = std::make_unique<ScrollController>(
        scheduler_->getUIManager(), mountingManager_, kSurfaceId,
        [this](facebook::react::Tag tag) { return inputDispatcher_->canFieldScroll(tag); });

    // `UIManager.hasViewManagerConfig` answers through this global, and a `dev=true` bundle asks it about
    // `DebuggingOverlay` while it mounts the app (#79); upstream's cxx host binds it the same way.
    reactInstance.getUnbufferedRuntimeExecutor()(
        [registeredComponentNames = std::shared_ptr<const std::unordered_set<std::string>>(registeredComponentNames)](
            facebook::jsi::Runtime& runtime) {
            installStopSurfaceBinding(runtime);
            facebook::react::bindHasComponentProvider(runtime, [registeredComponentNames](const std::string& name) {
                return registeredComponentNames->contains(name);
            });
        });

#ifdef RNL_ENABLE_IMAGES
    // A finished decode changes the picture with no Fabric mutation behind it, so this is the only path that can
    // damage the frame for one. The listener runs on the decode thread and takes the mounting manager's mutex; the
    // pipeline holds no lock of its own while it calls back.
    mountingManager_->setDecodedImageProvider(&decodedImage);
    // `defaultSource`/`loadingIndicatorSource` never go through `ImageManager::requestImage` — `ImageState` only
    // ever carries the source `ImageShadowNode` chose from `source` — so `readImageContent` asks here instead,
    // through the one function on this side of the Skia boundary that can queue a decode. The completion is a
    // no-op: the pixels reach the scene through the listener below, exactly like every other decode.
    mountingManager_->setPlaceholderImageDecodeRequester([](const std::string& uri) {
        requestImageDecode(uri, [](const std::shared_ptr<const DecodedImageFrames>& /*decoded*/) {});
    });
    setImageDecodeListener([mountingManager = mountingManager_](
                               const std::string& uri, const std::shared_ptr<const DecodedImageFrames>& decoded) {
        mountingManager->damageImageSource(uri, decoded);
    });
#endif

    mountingManager_->startSurface(kSurfaceId, surfaceSize);

    surfaceHandler_ = std::make_unique<facebook::react::SurfaceHandler>(moduleName, kSurfaceId);
    scheduler_->registerSurface(*surfaceHandler_);
    setSurfaceSize(surfaceSize, 1.0F);
    surfaceHandler_->start();
}

void FabricHost::runApplication(std::optional<std::string> requestedKey) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    runtimeExecutor_([requestedKey = std::move(requestedKey)](facebook::jsi::Runtime& runtime) {
        const std::optional<std::string> key =
            selectApplicationKey(requestedKey, readRegisteredApplicationKeys(runtime));

        if (key.has_value()) {
            facebook::react::AppRegistryBinding::startSurface(
                runtime, kSurfaceId, key.value(), folly::dynamic::object(), facebook::react::DisplayMode::Visible);
        }
    });
}

FabricHost::~FabricHost() noexcept {
    react_native_assert(std::this_thread::get_id() == owningThread_);

#ifdef RNL_ENABLE_IMAGES
    setImageDecodeListener({});
#endif
    stopSurface();
    scheduler_->unregisterSurface(*surfaceHandler_);
    scheduler_->getUIManager()->unregisterCommitHook(retriedCommitRelayout_);
}

void FabricHost::setSurfaceSize(facebook::react::Size surfaceSize, facebook::react::Float pointScaleFactor) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    surfaceHandler_->constraintLayout(
        {.minimumSize = surfaceSize, .maximumSize = surfaceSize, .layoutDirection = layoutDirection_.layoutDirection},
        {.pointScaleFactor = pointScaleFactor,
         .swapLeftAndRightInRTL = layoutDirection_.swapLeftAndRightInRightToLeft});

    if (!mountingManager_->hasOverlays()) {
        return;
    }

    std::shared_ptr<const facebook::react::ShadowNode> rootShadowNode;

    scheduler_->getUIManager()->getShadowTreeRegistry().visit(
        kSurfaceId, [&rootShadowNode](const facebook::react::ShadowTree& shadowTree) {
            rootShadowNode = shadowTree.getCurrentRevision().rootShadowNode;
        });

    // Outside `visit`: the immediate state update commits through the same registry, whose lock is not reentrant.
    if (rootShadowNode != nullptr) {
        resizePresentedModals(*rootShadowNode, surfaceSize);
    }
}

void FabricHost::setLayoutDirection(LayoutDirectionRequest request) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    layoutDirection_ = request;
    setSurfaceSize(surfaceHandler_->getLayoutConstraints().maximumSize,
                   surfaceHandler_->getLayoutContext().pointScaleFactor);
}

void FabricHost::stopSurface() {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    if (surfaceHandler_->getStatus() == facebook::react::SurfaceHandler::Status::Running) {
        surfaceHandler_->stop();
    }

    additionalSurfaces_->stopAllSurfaces();
}

void FabricHost::startAdditionalSurface(facebook::react::SurfaceId surfaceId, facebook::react::Size surfaceSize,
                                        facebook::react::Float pointScaleFactor,
                                        facebook::react::Point viewportOffset) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    mountingManager_->startSurface(surfaceId, surfaceSize);
    additionalSurfaces_->startSurface(surfaceId, {}, folly::dynamic::object(),
                                      {.minimumSize = surfaceSize,
                                       .maximumSize = surfaceSize,
                                       .layoutDirection = facebook::react::LayoutDirection::LeftToRight},
                                      {.pointScaleFactor = pointScaleFactor, .viewportOffset = viewportOffset});
}

void FabricHost::stopAdditionalSurface(facebook::react::SurfaceId surfaceId) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    // Upstream's `SurfaceManager::stopSurface` erases the end iterator for an id it does not hold.
    if (additionalSurfaces_->isSurfaceRunning(surfaceId)) {
        additionalSurfaces_->stopSurface(surfaceId);
    }
}

void FabricHost::setTextInputFocusSink(TextInputFocusSink* textInputFocusSink) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    inputDispatcher_->setTextInputFocusSink(textInputFocusSink);
}

void FabricHost::dispatchInput(const std::vector<InputEvent>& events) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    // Both see the whole frame: the scroll controller because a scroll is its event, the input dispatcher because
    // a scroll also ends any press it started under, and each ignores what the other owns.
    scrollController_->dispatch(events);
    inputDispatcher_->dispatch(events);
}

void FabricHost::deliverEarlyInput(const std::vector<InputEvent>& events) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    dispatchInput(events);
    inputDispatcher_->publishPendingChange();
    induceEventBeat();
}

void FabricHost::injectFocusCommand(facebook::react::Tag tag) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    facebook::react::ShadowView syntheticFocusTarget;

    syntheticFocusTarget.tag = tag;
    mountingManager_->dispatchCommand(syntheticFocusTarget, "focus", folly::dynamic::object("focusVisible", true));
}

bool FabricHost::advanceScroll(double frameMilliseconds, std::optional<double> elapsedMilliseconds) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    // The frame's commands first, so a `scrollTo` committed since the last frame is applied by this one rather
    // than by the one after it. Draining here rather than beside `takeFrame` is what keeps a programmatic scroll
    // one frame long: the queue is filled on the JavaScript thread under the mounting mutex and read here on the
    // frame thread, which is the same pair every mounting transaction goes through. See *ScrollView* in
    // docs/cpp-toolchain.md.
    //
    // The queue is handed to both consumers, exactly as a frame's input events are split between the scroll and
    // pointer routers: a `focus` command is the input dispatcher's and a `scrollTo` or `scrollToEnd` is the
    // scroll controller's, and each ignores what is not its own.
    const std::vector<SceneCommand> commands = mountingManager_->takeCommands();

    scrollController_->dispatchCommands(commands);
    inputDispatcher_->dispatchCommands(commands);

    // A `focus` command whose target is inside a `<ScrollView>` enqueues its own `scrollTo` — issue #248's
    // scroll-into-view — as a side effect of the drain just above, after `scrollController_` already took its
    // turn at the queue this frame. Draining once more, immediately, is what keeps that `scrollTo` inside the
    // frame the `focus` command arrived in rather than the one after it: a headless run that reads the scene the
    // moment this call returns would otherwise see the target still offscreen, having driven no frame in which
    // `ScrollController` had the chance to see the command at all.
    const std::vector<SceneCommand> followUpCommands = mountingManager_->takeCommands();

    scrollController_->dispatchCommands(followUpCommands);
    inputDispatcher_->dispatchCommands(followUpCommands);
    inputDispatcher_->finishInputFrame();

    // The offsets the mounting transactions since the last frame already applied to the scene. Adopting them
    // before the physics run is what makes this frame's `onScroll` the one the commit earned, and taking them
    // from the mount rather than computing them here is what keeps a displaced frame from existing at all. See
    // *Holding the visible content still* in docs/cpp-toolchain.md.
    scrollController_->applyMaintainedScrollOffsets(mountingManager_->takeMaintainedScrollOffsets());

    const bool isScrolling = scrollController_->advance(frameMilliseconds, elapsedMilliseconds);

    // After the offsets are written and the frame's `onScroll` is dispatched, and before the beat releases either
    // onto the JavaScript thread: an event-driven animated value is therefore current in the scene this frame
    // paints. See *Event-driven Animated* in docs/cpp-toolchain.md.
    if (scrollController_->hasDispatchedScrollEvent()) {
        const std::shared_ptr<facebook::react::UIManagerAnimationBackend> animationBackend = animationBackend_.lock();

        if (animationBackend != nullptr) {
            animationBackend->trigger();
        }
    }

    return isScrolling;
}

bool FabricHost::advanceCaretBlink(double frameMilliseconds, bool isWindowActive) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return inputDispatcher_->advanceCaretBlink(frameMilliseconds, isWindowActive);
}

std::optional<double> FabricHost::millisecondsUntilCaretBlink() const {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return inputDispatcher_->millisecondsUntilCaretBlink();
}

bool FabricHost::advanceImageAnimations(double frameMilliseconds) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return mountingManager_->advanceImageAnimations(frameMilliseconds);
}

bool FabricHost::advanceControlAnimations(double frameMilliseconds) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return mountingManager_->advanceControlAnimations(frameMilliseconds);
}

void FabricHost::induceEventBeat() {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    eventBeatInducer_();
}

void FabricHost::tickAnimations(std::chrono::steady_clock::time_point now) {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    animationChoreographer_->tick(now);
}

bool FabricHost::hasPendingWork() const {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return mountingManager_->hasPendingDamage() || scrollController_->isScrollActive() ||
           animationChoreographer_->isActive();
}

bool FabricHost::hasSceneDamage() const { return mountingManager_->hasSceneDamage(); }

bool FabricHost::needsEveryFrame() const {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return mountingManager_->hasRunningImageAnimation() || scrollController_->hasUnreportedScroll();
}

SceneFrame FabricHost::takeFrame() {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return mountingManager_->takeFrame();
}

void FabricHost::emitShownOverlays() {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    for (const std::shared_ptr<const facebook::react::ModalHostViewEventEmitter>& overlay :
         mountingManager_->takeShownOverlays()) {
        overlay->onShow({});
    }
}

SceneSnapshot FabricHost::snapshotScene() const {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return mountingManager_->snapshotScene();
}

SceneHit FabricHost::findNodeAtPoint(facebook::react::Point surfacePoint) const {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return mountingManager_->findNodeAtPoint(kSurfaceId, surfacePoint);
}

std::string FabricHost::dumpScene() const {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return mountingManager_->dumpScene();
}

SceneNodes FabricHost::visualTreeNodes() const {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return mountingManager_->visualTreeNodes();
}

std::vector<AccessibilityChange> FabricHost::takeAccessibilityChanges() {
    react_native_assert(std::this_thread::get_id() == owningThread_);

    return mountingManager_->takeAccessibilityChanges();
}

} // namespace react_native_linux
