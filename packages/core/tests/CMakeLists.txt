#The GoogleTest binary for @react - native - linux / core.
#
#This directory is reached only from RNL_BUILD_TESTS, which is also what keeps Hermes out of
#the configure : Hermes' bundled llvh defines the `gtest` and `gtest_main` target names
#unconditionally, so upstream googletest has nowhere to go in the default build.See
#docs / cpp - toolchain.md.
#
#The sources under test are compiled into the test executable rather than linked from
#rnl_react_core, because rnl_react_core is a Hermes - linked target and because the coverage
#instrumentation below then applies to exactly the files the coverage gate scores.

#Pinned by commit rather than by tag : a tag is a mutable ref, and this is the only dependency
#in the build that is fetched purely to run tests.
set(RNL_GOOGLETEST_VERSION 1.18.0)
set(RNL_GOOGLETEST_COMMIT 063de7e9578f82b369302001269680b4b1553359)

set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)

message(STATUS "googletest: FetchContent ${RNL_GOOGLETEST_VERSION}")

FetchContent_Declare(googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG ${RNL_GOOGLETEST_COMMIT})
FetchContent_MakeAvailable(googletest)

include(GoogleTest)

# #132 : upstream's own react/renderer/animated tests, run unmodified as a drift oracle. The tree
#is already inside the packages / react - native / ReactCommon sparse path scripts / vendor.lock.json
#lists, so no sparse - path change was needed to reach it.See docs / cpp - toolchain.md, "Upstream
#animated tests(#132) ".
set(RNL_UPSTREAM_ANIMATED_TESTS_DIR ${REACT_COMMON_DIR}/react/renderer/animated/tests)

# #211 : upstream 's own Fabric conformance suites, compiled unmodified from their upstream paths — link, don' t
#copy — so a version bump re - runs them at the new SHA and a test we can no longer satisfy fails the bump.
#Per - module inclusion list, reviewed : css first(18 files, no platform deps), then the rest of the six - module
#tranche as each compiles.Excluded modules get a stated reason.
file(GLOB RNL_UPSTREAM_CSS_TESTS
    ${REACT_COMMON_DIR}/react/renderer/css/tests/*Test.cpp)
file(GLOB RNL_UPSTREAM_GRAPHICS_TESTS
    ${REACT_COMMON_DIR}/react/renderer/graphics/tests/*Test.cpp)
# featureflags EXCLUDED: its DynamicProviderTest asserts a fresh global flag-access state, and our platform's
# ReactNativeFeatureFlagsOverridesLinux plus our own FeatureFlagsTest legitimately mutate that state earlier in
# the binary. Upstream has no isolation hook between suites; revisit if upstream adds one.
file(GLOB RNL_UPSTREAM_TIMELINE_TESTS
    ${REACT_COMMON_DIR}/react/performance/timeline/tests/*Test.cpp)
# core and mounting need react/renderer/element (ComponentBuilder); see the target_sources block below,
# which links react_renderer_element for the whole upstream tranche.

# Shared by rnl_core_tests and rnl_core_allocation_cost_tests below: the platform sources the scene and
# mounting fixtures exercise, compiled directly into each test binary rather than linked from
# rnl_react_core (a Hermes-linked target).
set(RNL_CORE_SCENE_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/Activation.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ApplicationKey.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/AppState.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ActivityIndicatorContent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/AnimationFrameQueue.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/Appearance.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/AutomationProtocol.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/AutomationServer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/Clipboard.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ClipboardTransfers.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ColorStops.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/DefaultFontFamily.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/DimensionsSource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/EditorModel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/EllipsizeSearch.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/FocusModel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/FontSizeScaling.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/FrameClock.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/FrameJournal.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/FrameTiming.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/FrameWake.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/GpuResourceInvalidation.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/HostTimerRegistry.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ImageContent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/InputDispatcher.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/InputPipeline.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/LineBoxMetrics.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/LinuxAnimationChoreographer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/LinuxMountingManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ModalHostComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/MountTreeText.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/OutputScale.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PinnedFontFamilies.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PlatformColor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/RendererLadder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ParagraphAttributesSignature.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/TextDirection.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ParagraphLayoutCache.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ResourceResolver.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/StartupActivationToken.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/RetainedScene.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/RetriedCommitRelayout.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ScrollIndicator.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ScrollController.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ScrollEventCadence.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ScrollPhysics.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/SeededTestScheduler.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/StubMessageQueue.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/SingleInstanceActivation.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/SurfaceCommitGate.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/SurfacePresentationPolicy.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/SvgAdapter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/SvgContent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/SwitchComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/SwitchContent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/TextInputComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/TextInputController.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/TextInputSession.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/TextInputV3State.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/TextTransform.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ThermalSampler.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ToplevelState.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/VulkanResultPolicy.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/WaylandDispatchDiagnostics.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/WaylandSerialLedger.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/WindowControlSequence.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/WindowDecorations.cpp)

find_program(RNL_NODE node REQUIRED)
set(RNL_TEST_AUTOLINKING ${CMAKE_CURRENT_BINARY_DIR}/autolinking)
execute_process(
    COMMAND ${RNL_NODE} ${CMAKE_SOURCE_DIR}/scripts/autolink-harness.ts ${RNL_TEST_AUTOLINKING}
    COMMAND_ERROR_IS_FATAL ANY)
set(RNL_SVG_CODEGEN ${RNL_TEST_AUTOLINKING}/codegen/rnsvg)

add_executable(rnl_core_tests
    ${RNL_SVG_CODEGEN}/react/renderer/components/rnsvg/Props.cpp
    ActivationTest.cpp
    ApplicationKeyTest.cpp
    AppStateTest.cpp
    ActivityIndicatorTest.cpp
    AutomationProtocolTest.cpp
    AnimatedHitTestTest.cpp
    AnimationFrameQueueTest.cpp
    AnimatedPropAllowlistTest.cpp
    AnimatedConformanceTest.cpp
    AnimatedPropsTest.cpp
    AnimationChoreographerTest.cpp
    AnimationCommitTest.cpp
    AppearanceTest.cpp
    BorderGeometryTest.cpp
    ClipboardTransfersTest.cpp
    ColorStopTest.cpp
    DefaultFontFamilyTest.cpp
    DimensionsTest.cpp
    SceneNodeResetTest.cpp
    SceneCullingTest.cpp
    SceneReuseTest.cpp
    ShadowTest.cpp
    EditorTest.cpp
    EllipsizeSearchTest.cpp
    FeatureFlagsTest.cpp
    FocusTest.cpp
    FrameClockTest.cpp
    FrameJournalTest.cpp
    FrameWakeTest.cpp
    FrameTimingTest.cpp
    IdleWakeTest.cpp
    HitTestDifferentialTest.cpp
    ParagraphAttributesSignatureTest.cpp
    ParagraphLayoutCacheTest.cpp
    ResourceResolverTest.cpp
    StartupActivationTokenTest.cpp
    ImageCacheTest.cpp
    ImageTest.cpp
    ImeTest.cpp
    HoverChainTest.cpp
    InputDispatcherTest.cpp
    InputEventDispatchConformanceTest.cpp
    InputTest.cpp
    KeyboardScrollTest.cpp
    LayoutConformanceTest.cpp
    LayoutWidthRoundTripTest.cpp
    LineBoxMetricsTest.cpp
    LinuxMountingManagerAccessibilityChangesTest.cpp
    LinuxMountingManagerDiagnosticsTest.cpp
    LinuxMountingManagerMaintainPositionTest.cpp
    LinuxMountingManagerPendingDamageTest.cpp
    ModalFocusTest.cpp
    ModalOverlayTest.cpp
    MountOrderTest.cpp
    MountingRegistryConformanceTest.cpp
    MountTreeTextTest.cpp
    NestedTextFragmentTest.cpp
    NonFiniteValueTest.cpp
    OnLayoutEmissionTest.cpp
    PinnedFontFamiliesTest.cpp
    PixelAndFontScaleTest.cpp
    RendererLadderTest.cpp
    ResizeRelayoutTest.cpp
    SafeAreaProviderInsetsTest.cpp
    SceneTest.cpp
    SeededInterleavingTest.cpp
    SeededTestSchedulerTest.cpp
    ScrollIndicatorTest.cpp
    ScrollTest.cpp
    SvgContentTest.cpp
    SvgSceneTest.cpp
    SwitchTest.cpp
    ShadowTreeCommitTest.cpp
    SingleInstanceActivationTest.cpp
    TextLayoutManagerStubTest.cpp
    ThermalSamplerTest.cpp
    TextRasterizationPolicyTest.cpp
    TextDirectionTest.cpp
    TextTransformTest.cpp
    ThreadingConformanceTest.cpp
    TextInputControllerTest.cpp
    TextInputSessionTest.cpp
    ToplevelStateTest.cpp
    TransformOriginTest.cpp
    UpstreamTestDriftOracleTest.cpp
    GpuResourceInvalidationTest.cpp
    OutputScaleTest.cpp
    SurfaceCommitGateTest.cpp
    StubMessageQueueTest.cpp
    SurfacePresentationPolicyTest.cpp
    VulkanResultPolicyTest.cpp
    WaylandDispatchDiagnosticsTest.cpp
    WaylandSerialLedgerTest.cpp
    WebGPUReadbackTest.cpp
    WebPropAliasTest.cpp
    WindowControlSequenceTest.cpp
    WindowDecorationsTest.cpp
    ${RNL_UPSTREAM_ANIMATED_TESTS_DIR}/AnimatedNodeTests.cpp
    ${RNL_UPSTREAM_ANIMATED_TESTS_DIR}/AnimationDriverTests.cpp
    ${RNL_UPSTREAM_ANIMATED_TESTS_DIR}/DecayAnimationDriverTest.cpp
    ${RNL_UPSTREAM_ANIMATED_TESTS_DIR}/EventAnimationDriverTests.cpp
    ${RNL_UPSTREAM_ANIMATED_TESTS_DIR}/ManagedPropsMountingOverrideTests.cpp
    ${RNL_CORE_SCENE_SOURCES}
    ${RNL_UPSTREAM_CSS_TESTS}
    ${RNL_UPSTREAM_GRAPHICS_TESTS}
    ${RNL_UPSTREAM_TIMELINE_TESTS})
target_compile_definitions(rnl_core_tests PRIVATE RNL_HAS_SVG)
target_include_directories(rnl_core_tests PRIVATE ${RNL_SVG_CODEGEN})

# core and mounting: the suites that need react/renderer/element's ComponentBuilder compile separately from the
# standalone ones so the element-linked half of the tranche is explicit.
# The Hermes-free target cannot take the core tests that construct a real Runtime for a fixture and so include
# hermes/hermes.h (EventQueueProcessor, EventTarget, RawProps, RawValue); those four are linked in
# rnl_core_hermes_tests instead (#228, packages/core/tests/hermes/CMakeLists.txt). ConcreteShadowNode,
# FindNodeAtPoint, LayoutableShadowNode and ShadowNodeFamily include only react/renderer/element/testUtils.h
# and compile here (#227).
file(GLOB RNL_UPSTREAM_CORE_TESTS_STANDALONE
    ${REACT_COMMON_DIR}/react/renderer/core/tests/*Test.cpp
    ${REACT_COMMON_DIR}/react/renderer/core/tests/*Tests.cpp)
list(REMOVE_ITEM RNL_UPSTREAM_CORE_TESTS_STANDALONE
    ${REACT_COMMON_DIR}/react/renderer/core/tests/EventQueueProcessorTest.cpp
    ${REACT_COMMON_DIR}/react/renderer/core/tests/EventTargetTests.cpp
    ${REACT_COMMON_DIR}/react/renderer/core/tests/RawPropsTest.cpp
    ${REACT_COMMON_DIR}/react/renderer/core/tests/RawValueTest.cpp)
# mounting: StateReconciliationTest instantiates ModalHostView components, and rrc_modal is linked
# (RNL_REACT_COMMON_TARGETS), so the whole mounting suite is standalone (#227).
file(GLOB RNL_UPSTREAM_MOUNTING_TESTS
    ${REACT_COMMON_DIR}/react/renderer/mounting/tests/*Test.cpp)
file(GLOB RNL_UPSTREAM_VIEW_TESTS
    ${REACT_COMMON_DIR}/react/renderer/components/view/tests/*Test.cpp)

# #227: the rest of the "no new code" tranche section B's first table names — every dependency is already in
# RNL_REACT_COMMON_TARGETS or RNL_REACT_CXX_PLATFORM_SUBDIRS, so each is a source-list addition and nothing
# else. runtimescheduler takes only SchedulerPriorityTest.cpp: RuntimeSchedulerTest.cpp in that same directory
# includes hermes/hermes.h and is linked in rnl_core_hermes_tests instead (#228).
file(GLOB RNL_UPSTREAM_SCROLLVIEW_TESTS
    ${REACT_COMMON_DIR}/react/renderer/components/scrollview/tests/*Test.cpp)
file(GLOB RNL_UPSTREAM_ROOT_TESTS
    ${REACT_COMMON_DIR}/react/renderer/components/root/tests/*Test.cpp)
file(GLOB RNL_UPSTREAM_TEXT_TESTS
    ${REACT_COMMON_DIR}/react/renderer/components/text/tests/*Test.cpp)
file(GLOB RNL_UPSTREAM_IMAGE_COMPONENT_TESTS
    ${REACT_COMMON_DIR}/react/renderer/components/image/tests/*Test.cpp)
file(GLOB RNL_UPSTREAM_ATTRIBUTEDSTRING_TESTS
    ${REACT_COMMON_DIR}/react/renderer/attributedstring/tests/*Test.cpp)
file(GLOB RNL_UPSTREAM_TEXTLAYOUTMANAGER_TESTS
    ${REACT_COMMON_DIR}/react/renderer/textlayoutmanager/tests/*Test.cpp)
file(GLOB RNL_UPSTREAM_IMAGEMANAGER_TESTS
    ${REACT_COMMON_DIR}/react/renderer/imagemanager/tests/*Test.cpp)
file(GLOB RNL_UPSTREAM_UIMANAGER_TESTS
    ${REACT_COMMON_DIR}/react/renderer/uimanager/tests/*Test.cpp)
# PointerEventsProcessorTest.cpp EXCLUDED: it compiles and links, but every case aborts at runtime on
# std::__shared_ptr_deref<ContextContainer>'s null-pointer assertion — its fixture's UIManager is built
# without the ContextContainer a Runtime-backed host would supply. FabricUIManagerTest and
# FindShadowNodeByTagTest in the same directory pass and stay.
list(REMOVE_ITEM RNL_UPSTREAM_UIMANAGER_TESTS
    ${REACT_COMMON_DIR}/react/renderer/uimanager/tests/PointerEventsProcessorTest.cpp)
file(GLOB RNL_UPSTREAM_UIMANAGER_CONSISTENCY_TESTS
    ${REACT_COMMON_DIR}/react/renderer/uimanager/consistency/tests/*Test.cpp)
set(RNL_UPSTREAM_SCHEDULER_PRIORITY_TEST
    ${REACT_COMMON_DIR}/react/renderer/runtimescheduler/tests/SchedulerPriorityTest.cpp)
file(GLOB RNL_UPSTREAM_TELEMETRY_TESTS
    ${REACT_COMMON_DIR}/react/renderer/telemetry/tests/*Test.cpp)
file(GLOB RNL_UPSTREAM_ELEMENT_TESTS
    ${REACT_COMMON_DIR}/react/renderer/element/tests/*Test.cpp)
file(GLOB RNL_UPSTREAM_MAPBUFFER_TESTS
    ${REACT_COMMON_DIR}/react/renderer/mapbuffer/tests/*Test.cpp)
file(GLOB RNL_UPSTREAM_RENDERER_DEBUG_TESTS
    ${REACT_COMMON_DIR}/react/renderer/debug/tests/*Test.cpp)
file(GLOB RNL_UPSTREAM_UTILS_TESTS
    ${REACT_COMMON_DIR}/react/utils/tests/*Test.cpp
    ${REACT_COMMON_DIR}/react/utils/tests/*Tests.cpp)
# UuidTest.cpp EXCLUDED: it includes gmock/gmock.h, and BUILD_GMOCK is OFF above; the system gmock at
# /usr/include predates the pinned googletest 1.18.0 and fails outright (StringLike renamed, MutexBase
# retrenched). It has no other file in the directory forcing the same fate.
list(REMOVE_ITEM RNL_UPSTREAM_UTILS_TESTS
    ${REACT_COMMON_DIR}/react/utils/tests/UuidTest.cpp)
file(GLOB RNL_UPSTREAM_TIMING_TESTS
    ${REACT_COMMON_DIR}/react/timing/tests/*Test.cpp)
file(GLOB RNL_UPSTREAM_CXXREACT_TESTS
    ${REACT_COMMON_DIR}/cxxreact/tests/*.cpp)
file(GLOB RNL_UPSTREAM_JSERRORHANDLER_TESTS
    ${REACT_COMMON_DIR}/jserrorhandler/tests/*Test.cpp)
# jsinspector-modern/tracing/tests EXCLUDED: all three files (ProfileTreeNode, RuntimeSamplingProfileTrace-
# EventSerializer, TimeWindowedBuffer) include gmock/gmock.h unconditionally, and BUILD_GMOCK is OFF above.
set(RNL_UPSTREAM_TASK_DISPATCH_THREAD_TESTS
    ${REACT_CXX_PLATFORM_DIR}/react/threading/tests/TaskDispatchThreadTests.cpp)

target_sources(rnl_core_tests PRIVATE
    ${RNL_UPSTREAM_CORE_TESTS_STANDALONE}
    ${RNL_UPSTREAM_MOUNTING_TESTS}
    ${RNL_UPSTREAM_VIEW_TESTS}
    ${RNL_UPSTREAM_SCROLLVIEW_TESTS}
    ${RNL_UPSTREAM_ROOT_TESTS}
    ${RNL_UPSTREAM_TEXT_TESTS}
    ${RNL_UPSTREAM_IMAGE_COMPONENT_TESTS}
    ${RNL_UPSTREAM_ATTRIBUTEDSTRING_TESTS}
    ${RNL_UPSTREAM_TEXTLAYOUTMANAGER_TESTS}
    ${RNL_UPSTREAM_IMAGEMANAGER_TESTS}
    ${RNL_UPSTREAM_UIMANAGER_TESTS}
    ${RNL_UPSTREAM_UIMANAGER_CONSISTENCY_TESTS}
    ${RNL_UPSTREAM_SCHEDULER_PRIORITY_TEST}
    ${RNL_UPSTREAM_TELEMETRY_TESTS}
    ${RNL_UPSTREAM_ELEMENT_TESTS}
    ${RNL_UPSTREAM_MAPBUFFER_TESTS}
    ${RNL_UPSTREAM_RENDERER_DEBUG_TESTS}
    ${RNL_UPSTREAM_UTILS_TESTS}
    ${RNL_UPSTREAM_TIMING_TESTS}
    ${RNL_UPSTREAM_CXXREACT_TESTS}
    ${RNL_UPSTREAM_JSERRORHANDLER_TESTS}
    ${RNL_UPSTREAM_TASK_DISPATCH_THREAD_TESTS})
target_link_libraries(rnl_core_tests PRIVATE react_renderer_element)

# #79: the libcurl HTTP client, against a loopback server inside the test. Only this binary compiles it, because
# only this one is scored for coverage.
target_sources(rnl_core_tests PRIVATE CurlHttpClientTest.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../src/CurlHttpClient.cpp)
# #156: expo-asset's downloads, over that client, against the same loopback server.
target_sources(rnl_core_tests PRIVATE ExpoAssetTest.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../src/ExpoAsset.cpp)
# #673: expo/fetch's request and response state machine, over that client, against the same loopback server.
target_sources(rnl_core_tests PRIVATE ExpoFetchTest.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../src/ExpoFetch.cpp)
target_include_directories(rnl_core_tests PRIVATE ${REACT_CXX_PLATFORM_DIR})
target_link_libraries(rnl_core_tests PRIVATE CURL::libcurl)

# #79: the Boost.Beast WebSocket client, against a WebSocket server on loopback inside the test.
target_sources(rnl_core_tests PRIVATE BeastWebSocketClientTest.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../src/BeastWebSocketClient.cpp)
target_link_libraries(rnl_core_tests PRIVATE OpenSSL::SSL)

# #487: a real xkb_state under a US and a French keymap, the one input proof a pure function cannot give. The unit
# tier links libxkbcommon for it rather than moving the case to the window job, because the case needs no
# compositor, only the library and the xkeyboard-config data it reads.
find_package(PkgConfig REQUIRED)
pkg_check_modules(RNL_TEST_XKBCOMMON REQUIRED IMPORTED_TARGET xkbcommon)
pkg_check_modules(RNL_WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
pkg_check_modules(RNL_WAYLAND_SERVER REQUIRED IMPORTED_TARGET wayland-server)
pkg_get_variable(RNL_WAYLAND_SCANNER wayland-scanner wayland_scanner)
pkg_get_variable(RNL_WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
set(RNL_TEXT_INPUT_XML ${RNL_WAYLAND_PROTOCOLS_DIR}/unstable/text-input/text-input-unstable-v3.xml)
rnl_add_text_input_protocol()
target_sources(rnl_core_tests PRIVATE WaylandSeatTest.cpp ../src/WaylandSeat.cpp ../src/TextInputClient.cpp)
target_link_libraries(rnl_core_tests PRIVATE rnl_text_input PkgConfig::RNL_WAYLAND_SERVER)
target_sources(rnl_core_tests PRIVATE KeymapLayoutTest.cpp)
target_link_libraries(rnl_core_tests PRIVATE PkgConfig::RNL_TEST_XKBCOMMON)

# #1005: the real window's wait, against a fake compositor on a socket pair.
set(RNL_WINDOW_PROTOCOL_DIR ${CMAKE_CURRENT_BINARY_DIR}/wayland-protocols)
file(MAKE_DIRECTORY ${RNL_WINDOW_PROTOCOL_DIR})
add_library(rnl_window_protocols STATIC)

foreach(xml
        stable/xdg-shell/xdg-shell
        stable/presentation-time/presentation-time
        stable/viewporter/viewporter
        staging/fractional-scale/fractional-scale-v1
        staging/xdg-activation/xdg-activation-v1
        unstable/xdg-decoration/xdg-decoration-unstable-v1)
    get_filename_component(name ${xml} NAME)
    set(protocol ${RNL_WINDOW_PROTOCOL_DIR}/${name})
    set(source ${RNL_WAYLAND_PROTOCOLS_DIR}/${xml}.xml)
    add_custom_command(
        OUTPUT ${protocol}-client-protocol.h ${protocol}-server-protocol.h ${protocol}-protocol.c
        COMMAND ${RNL_WAYLAND_SCANNER} client-header ${source} ${protocol}-client-protocol.h
        COMMAND ${RNL_WAYLAND_SCANNER} server-header ${source} ${protocol}-server-protocol.h
        COMMAND ${RNL_WAYLAND_SCANNER} private-code ${source} ${protocol}-protocol.c
        DEPENDS ${source}
        VERBATIM)
    target_sources(rnl_window_protocols
        PRIVATE ${protocol}-protocol.c ${protocol}-client-protocol.h ${protocol}-server-protocol.h)
endforeach()

target_include_directories(rnl_window_protocols PUBLIC ${RNL_WINDOW_PROTOCOL_DIR})
target_link_libraries(rnl_window_protocols PUBLIC PkgConfig::RNL_WAYLAND_CLIENT)
target_link_libraries(rnl_core_tests PRIVATE rnl_window_protocols)
target_sources(rnl_core_tests PRIVATE WaylandWindowWaitTest.cpp ../src/WaylandWindow.cpp ../src/WaylandClipboard.cpp)

# #23: the SQLite store behind AsyncStorage, against files in the test's temporary directory; #72's I18nManager
# choices persist in it. #638: expo-sqlite's connections and their worker thread.
target_sources(rnl_core_tests
    PRIVATE
        AsyncStorageTest.cpp
        ExpoSQLiteTest.cpp
        I18nTest.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/AsyncStorage.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/ExpoSQLite.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/I18n.cpp)
target_link_libraries(rnl_core_tests PRIVATE SQLite::SQLite3)

# #83: Intl's ICU half; the JSI half is proved from JavaScript in rnl_core_hermes_tests.
target_sources(rnl_core_tests PRIVATE IntlTest.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../src/Intl.cpp)
target_link_libraries(rnl_core_tests PRIVATE ICU::uc ICU::i18n)

# #274: expo-notifications' delivery, handler and response logic against a scripted daemon, and its D-Bus client
# against FakeNotificationDaemon on a socket pair. Every test configure therefore needs libsystemd-dev.
pkg_check_modules(RNL_TEST_SYSTEMD REQUIRED IMPORTED_TARGET libsystemd)
target_sources(rnl_core_tests
    PRIVATE
        NotificationCenterTest.cpp
        FreedesktopNotificationsTest.cpp
        FakeNotificationDaemon.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/NotificationCenter.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/FreedesktopNotifications.cpp)
target_link_libraries(rnl_core_tests PRIVATE PkgConfig::RNL_TEST_SYSTEMD)

# #640: the DPoP keys of the T3NativeControls fixture, an application's own Expo module whose Linux code lives in its
# linux/ directory, over the system libcrypto. Every test configure therefore needs libssl-dev.
set(RNL_T3_NATIVE_CONTROLS_DIR ${CMAKE_SOURCE_DIR}/packages/test-harness/modules/t3-native-controls/linux)
find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto)
target_sources(rnl_core_tests PRIVATE DpopKeysTest.cpp ${RNL_T3_NATIVE_CONTROLS_DIR}/DpopKeys.cpp)
target_include_directories(rnl_core_tests PRIVATE ${RNL_T3_NATIVE_CONTROLS_DIR})
target_link_libraries(rnl_core_tests PRIVATE OpenSSL::Crypto)
# #276: expo-crypto's digests, random bytes and UUIDs over the same libcrypto, against RFC 1321 and FIPS 180-2.
target_sources(rnl_core_tests PRIVATE ExpoCryptoTest.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../src/ExpoCrypto.cpp)
# #270: expo-secure-store's encrypted-file fallback over the same libcrypto, and its keyring, the Secret Service over
# sd-bus, against a fake service on a socket pair. Every test configure therefore needs libsystemd-dev.
pkg_check_modules(RNL_TEST_SYSTEMD REQUIRED IMPORTED_TARGET libsystemd)
target_sources(rnl_core_tests
    PRIVATE
        ExpoSecureStoreTest.cpp
        SecretServiceTest.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/ExpoSecureStore.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/SecretService.cpp)
target_link_libraries(rnl_core_tests PRIVATE PkgConfig::RNL_TEST_SYSTEMD)
# #744: expo-sharing's OpenURI portal over the same sd-bus, against a fake portal on a socket pair.
target_sources(rnl_core_tests PRIVATE OpenUriPortalTest.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../src/OpenUriPortal.cpp)
# #650: expo-document-picker's copies, and its FileChooser portal against a fake chooser on a socket pair.
target_sources(rnl_core_tests
    PRIVATE
        DocumentPickerTest.cpp
        FileChooserPortalTest.cpp
        FakeFileChooser.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/DocumentPicker.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/FileChooserPortal.cpp)
# #139: Reanimated's platform contract on Linux, against the vendored header it fills.
target_sources(rnl_core_tests PRIVATE ReanimatedPlatformTest.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../src/ReanimatedPlatform.cpp)
# #819: the Fantom render output of a view that names no component.
target_sources(rnl_core_tests PRIVATE FantomRenderOutputTest.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../src/FantomRenderOutput.cpp)
target_include_directories(rnl_core_tests
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../reanimated/upstream/packages/react-native-reanimated/Common/cpp)

# #663: expo-file-system's file operations, against the test's temporary directory, and the worker thread it shares
# with expo-sqlite.
target_sources(rnl_core_tests
    PRIVATE
        ExpoFileSystemTest.cpp
        SerialWorkerTest.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/ExpoFileSystem.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/SerialWorker.cpp)

set(RNL_TEST_PACKAGES "${CMAKE_SOURCE_DIR}/packages/test-harness/node_modules")
rnl_add_nitro("${RNL_TEST_PACKAGES}/react-native-nitro-modules/cpp")
set(RNL_UNISTYLES_SHARED "${RNL_TEST_PACKAGES}/react-native-unistyles/nitrogen/generated/shared/c++")
target_sources(rnl_core_tests PRIVATE NitroTest.cpp ../src/NitroPlatform.cpp ../src/LinuxUIScheduler.cpp
    ${RNL_WORKLETS_DIR}/Common/cpp/worklets/Tools/UIScheduler.cpp
    UnistylesTest.cpp "${RNL_UNISTYLES_SHARED}/HybridNativePlatformSpec.cpp")
target_include_directories(rnl_core_tests PRIVATE ${RNL_WORKLETS_DIR}/Common/cpp "${RNL_UNISTYLES_SHARED}")
target_link_libraries(rnl_core_tests PRIVATE NitroModules)

target_compile_options(rnl_core_tests PRIVATE -Wall -Wextra -fexceptions -frtti)
target_include_directories(rnl_core_tests
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src ${RNL_UPSTREAM_ANIMATED_TESTS_DIR})
target_compile_definitions(rnl_core_tests
    PRIVATE "RNL_ANIMATED_TESTS_DIR=\"${RNL_UPSTREAM_ANIMATED_TESTS_DIR}\""
    PRIVATE "RNL_UPSTREAM_REACT_COMMON_DIR=\"${REACT_COMMON_DIR}\"")
target_link_libraries(rnl_core_tests
    PRIVATE
        GTest::gtest_main
        jsi
        rnl_jsidynamic
        folly_runtime
        rnl_textinput
        ${RNL_REACT_COMMON_TARGETS}
        atomic)
set_target_properties(rnl_core_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# LLVM source-based coverage, scoped to this target so the profile carries the files the gate
# scores and nothing else. scripts/cpp-coverage.ts reads what comes out of it. The counters are atomic
# because some cases run scored code on several threads at once, and plain counters lose increments
# under that race: StubMessageQueueTest's cross-thread case read a branch count of minus one.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(rnl_core_tests PRIVATE -fprofile-instr-generate -fcoverage-mapping -fprofile-update=atomic)
    target_link_options(rnl_core_tests PRIVATE -fprofile-instr-generate)
endif()

# Two upstream cases are not discovered under a sanitizer, and only there; both run in dev, in test and
# locally. Each is a filter on one named case rather than a suppression file, of which this repository has
# none. Delete each when the React Native pin moves past a version that has fixed it.
#
#   #412 FindShadowNodeByTagTest.ConcurrentFindAndCommitStress: yoga's `Node` derives from the empty tag
#        `struct YGNode` that forms the opaque `YGNodeRef` of its C API, so `YGNodeGetOwner` upcasts whatever
#        owner pointer it is handed (yoga/yoga/YGNode.cpp:282, `return resolveRef(node)->getOwner();`).
#        `YogaLayoutableShadowNode::updateYogaChildrenOwnersIfNeeded` stores
#        `reinterpret_cast<yoga::Node*>(0xBADC0FFEE0DDF00DULL)` into a child's owner to mark it detached, then
#        reads it back through that C API to compare it — never to dereference it. The sentinel is odd, so
#        -fsanitize=alignment rejects the derived-to-base conversion before the comparison it exists for; and
#        under TSan the same unsynchronised read-write of the owner field across the test's find and commit
#        threads is a reported data race, for the same reason: the sentinel write and the read it races are
#        both in vendored lines, and the upstream one-word fix — reading the owner through yoga's C++
#        `childYogaNode->getOwner()`, which is already how the next line writes it — is what resolves both.
#        Both files are vendored and neither is ours to patch.
#   #414 TaskDispatchThreadTest.MultipleDelayedTasksOrder: vendored, unmodified upstream
#        (ReactCxxPlatform/react/threading/tests) trusts a sleep_for to happen-after a background push_back
#        rather than a real synchronization primitive; TSan does not credit a sleep as one. The ordering
#        contract it meant to prove is pinned deterministically in ThreadingConformanceTest.cpp instead.
#
# The #411 and #413 filters this branch used to carry are gone: both were fixed rather than excluded — the
# recorder/dispatcher cycle in SceneTest.cpp's fixture, and HostTimerRegistry's member destruction order.
set(RNL_CORE_TESTS_FILTER "")

if(CMAKE_CXX_FLAGS MATCHES "-fsanitize=[^ ]*undefined")
    set(RNL_CORE_TESTS_FILTER "-FindShadowNodeByTagTest.ConcurrentFindAndCommitStress")
endif()

if(CMAKE_CXX_FLAGS MATCHES "-fsanitize=thread")
    set(RNL_CORE_TESTS_FILTER
        "-FindShadowNodeByTagTest.ConcurrentFindAndCommitStress:TaskDispatchThreadTest.MultipleDelayedTasksOrder")
endif()

if(RNL_CORE_TESTS_FILTER STREQUAL "")
    gtest_discover_tests(rnl_core_tests)
else()
    gtest_discover_tests(rnl_core_tests TEST_FILTER "${RNL_CORE_TESTS_FILTER}")
endif()

# #407: AllocationCostTest.cpp replaces the process's global operator new/delete (AllocationProbe.h) to
# count allocations, and those replacement definitions collide with libclang_rt.{asan,tsan}_cxx's own
# allocator interposition at link time. It therefore lives in its own binary rather than in rnl_core_tests,
# and that binary is not configured at all under a sanitizer build; every other source it measures
# (LinuxAnimationChoreographer, LinuxMountingManager, RetainedScene) is still compiled into rnl_core_tests
# and so still runs under asan and tsan.
if(NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize")
    add_executable(rnl_core_allocation_cost_tests
        AllocationCostTest.cpp
        ${RNL_CORE_SCENE_SOURCES})
    target_link_libraries(rnl_core_allocation_cost_tests PRIVATE react_renderer_element)
    target_compile_options(rnl_core_allocation_cost_tests PRIVATE -Wall -Wextra -fexceptions -frtti)
    target_include_directories(rnl_core_allocation_cost_tests
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
    target_link_libraries(rnl_core_allocation_cost_tests
        PRIVATE
            GTest::gtest_main
            jsi
            rnl_jsidynamic
            folly_runtime
            rnl_textinput
            ${RNL_REACT_COMMON_TARGETS}
            atomic)
    set_target_properties(rnl_core_allocation_cost_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    gtest_discover_tests(rnl_core_allocation_cost_tests)
endif()
