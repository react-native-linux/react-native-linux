# @react-native-linux/core native build.
#
# Target list and third-party layout are modelled on Meta's own C++ host,
# private/react-native-fantom/tester/CMakeLists.txt, with the Android branches removed
# and the NDK-downloaded dependencies replaced by system packages where a distribution
# ships a usable version. See docs/cpp-toolchain.md.

cmake_minimum_required(VERSION 3.28)

set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# Hermes' bundled llvh defines `gtest` and `gtest_main` unconditionally, so upstream googletest
# and Hermes cannot coexist in one CMake configure. This option selects the Hermes-free half:
# the ReactCommon closure plus the GoogleTest binary, and none of the runtime targets. The
# `test` preset is the only thing that turns it on. See docs/cpp-toolchain.md.
option(RNL_BUILD_TESTS "Configure the Hermes-free GoogleTest build instead of the runtime targets" OFF)

include(FetchContent)

set(RNL_VENDOR_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/react-native/packages/react-native)

if(NOT EXISTS ${RNL_VENDOR_DIR}/ReactCommon)
    message(FATAL_ERROR "React Native sources are not vendored. Run: node scripts/vendor-react-native.ts")
endif()

set(REACT_COMMON_DIR ${RNL_VENDOR_DIR}/ReactCommon)
# ReactCommon's jsinspector CMakeLists include SoMerging-utils.cmake from here; the function
# it defines is a no-op off Android, but the include itself is unconditional.
set(REACT_ANDROID_DIR ${RNL_VENDOR_DIR}/ReactAndroid)
# ReactCxxPlatform subdirectory CMakeLists resolve their own include root through this variable.
set(REACT_CXX_PLATFORM_DIR ${RNL_VENDOR_DIR}/ReactCxxPlatform)

# ADR-0007: Linux's HostPlatformViewProps.h shadows the platform/cxx one for every target here and below. One
# object compiled against the other layout would be an ODR violation, so every configuration's own build directory is
# checked, with whatever targets it has.
include_directories(BEFORE ${CMAKE_CURRENT_SOURCE_DIR}/src/platform)
if(CMAKE_GENERATOR STREQUAL "Ninja")
    add_test(NAME view_props_header
        COMMAND ${CMAKE_COMMAND} -DRNL_BUILD=${CMAKE_BINARY_DIR} -DRNL_NINJA=${CMAKE_MAKE_PROGRAM}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/view-props-header.cmake)
endif()

include(${REACT_COMMON_DIR}/cmake-utils/react-native-flags.cmake)
include(${REACT_COMMON_DIR}/cmake-utils/internal/react-native-platform-selector.cmake)

find_program(RNL_CCACHE ccache)

if(RNL_CCACHE)
    set(CMAKE_C_COMPILER_LAUNCHER ${RNL_CCACHE})
    set(CMAKE_CXX_COMPILER_LAUNCHER ${RNL_CCACHE})
endif()

# ---------------------------------------------------------------------------
# Third-party dependencies
#
# Versions that must match React Native's pins live in
# packages/react-native/gradle/libs.versions.toml upstream. folly is compiled from
# source because ReactCommon compiles every translation unit with -DFOLLY_NO_CONFIG=1,
# which is ABI-incompatible with a distribution folly built against folly-config.h.
# ---------------------------------------------------------------------------

set(RNL_FOLLY_VERSION 2024.11.18.00)
set(RNL_FAST_FLOAT_VERSION 8.0.0)
set(RNL_BOOST_VERSION 1.83.0)
set(RNL_GLOG_VERSION 0.7.1)

# Everything fetched here is static; Hermes re-enables shared libraries for jsi in its own
# scope. Declaring it up front also stops glog's own option() from writing BUILD_SHARED_LIBS
# into the cache.
set(BUILD_SHARED_LIBS OFF)

find_package(double-conversion CONFIG REQUIRED)
find_package(fmt CONFIG REQUIRED)
find_package(Threads REQUIRED)
# #79: libcurl is the HTTP client behind upstream's NetworkingModule; see src/CurlHttpClient.h.
find_package(CURL REQUIRED)
# #23: SQLite is the store behind AsyncStorage (src/AsyncStorage.h) and #638's expo-sqlite (src/ExpoSQLite.h).
find_package(SQLite3 REQUIRED)
# #276: libcrypto computes expo-crypto's digests and random bytes (src/ExpoCrypto.h); libcurl already loads it.
find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto SSL)
# #83: Intl is built on the system ICU, the one Hermes' platform_unicode already links; see src/Intl.h.
find_package(ICU 74 REQUIRED COMPONENTS uc i18n)

add_library(double-conversion INTERFACE)
target_link_libraries(double-conversion INTERFACE double-conversion::double-conversion)

add_library(fmt INTERFACE)
target_link_libraries(fmt INTERFACE fmt::fmt)

# Boost is used headers-only. React Native's own boost target is an INTERFACE library with
# nothing but an include directory, and its Gradle task extracts only boost/**/*.hpp, so the
# whole of ReactCommon and the folly subset build without a single compiled Boost library.
find_package(Boost ${RNL_BOOST_VERSION} CONFIG QUIET)

if(TARGET Boost::headers)
    message(STATUS "Boost: system ${Boost_VERSION}")
    add_library(boost INTERFACE)
    target_link_libraries(boost INTERFACE Boost::headers)
else()
    message(STATUS "Boost: FetchContent ${RNL_BOOST_VERSION}")
    # The boostorg/boost release archives are the modular CMake superproject: they carry no
    # merged boost/ include tree, so using them would mean naming every Boost module folly
    # and ReactCommon reach through. The classic source archive is the same artifact React
    # Native downloads, and needs no configure step at all.
    string(REPLACE "." "_" RNL_BOOST_ARCHIVE_VERSION ${RNL_BOOST_VERSION})
    FetchContent_Declare(boost
        URL https://archives.boost.io/release/${RNL_BOOST_VERSION}/source/boost_${RNL_BOOST_ARCHIVE_VERSION}.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR rnl-do-not-configure)
    FetchContent_MakeAvailable(boost)

    add_library(boost INTERFACE)
    target_include_directories(boost INTERFACE ${boost_SOURCE_DIR})
endif()

target_compile_options(boost INTERFACE -fexceptions -frtti)

# React Native pins glog 0.3.5, which has no usable standalone CMake build: Gradle generates
# its config.h and substitutes tokens into the .h.in headers. The fallback therefore builds
# 0.7.1, whose own CMake defines the target name ReactCommon links, `glog`.
find_package(glog ${RNL_GLOG_VERSION} CONFIG QUIET)

if(TARGET glog::glog)
    message(STATUS "glog: system ${glog_VERSION}")
    add_library(glog INTERFACE)
    target_link_libraries(glog INTERFACE glog::glog)
else()
    message(STATUS "glog: FetchContent ${RNL_GLOG_VERSION}")
    set(BUILD_TESTING OFF)
    set(WITH_GFLAGS OFF CACHE BOOL "" FORCE)
    set(WITH_GTEST OFF CACHE BOOL "" FORCE)
    set(WITH_PKGCONFIG OFF CACHE BOOL "" FORCE)
    set(WITH_UNWIND none CACHE STRING "" FORCE)
    FetchContent_Declare(glog
        GIT_REPOSITORY https://github.com/google/glog.git
        GIT_TAG v${RNL_GLOG_VERSION}
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(glog)
endif()

# fbgloginit is an Android-only shim; ReactCommon links the target unconditionally.
add_library(glog_init INTERFACE)

FetchContent_Declare(fast_float
    URL https://github.com/fastfloat/fast_float/archive/refs/tags/v${RNL_FAST_FLOAT_VERSION}.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR rnl-do-not-configure)
FetchContent_Declare(folly
    URL https://github.com/facebook/folly/archive/refs/tags/v${RNL_FOLLY_VERSION}.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    PATCH_COMMAND sed -i "s|__has_include(<demangle.h>)|0|g" folly/Demangle.cpp
    SOURCE_SUBDIR rnl-do-not-configure)
FetchContent_MakeAvailable(fast_float folly)

add_library(fast_float INTERFACE)
target_include_directories(fast_float INTERFACE ${fast_float_SOURCE_DIR}/include)

# The source list mirrors the folly subset React Native compiles in
# packages/react-native/ReactAndroid/src/main/jni/third-party/folly/CMakeLists.txt.
set(RNL_FOLLY_SOURCES
    folly/Conv.cpp
    folly/Demangle.cpp
    folly/FileUtil.cpp
    folly/Format.cpp
    folly/ScopeGuard.cpp
    folly/SharedMutex.cpp
    folly/String.cpp
    folly/Unicode.cpp
    folly/Uri.cpp
    folly/concurrency/CacheLocality.cpp
    folly/container/detail/F14Table.cpp
    folly/detail/base64_detail/Base64Api.cpp
    folly/detail/base64_detail/Base64SWAR.cpp
    folly/detail/base64_detail/Base64_SSE4_2.cpp
    folly/detail/FileUtilDetail.cpp
    folly/detail/Futex.cpp
    folly/detail/SplitStringSimd.cpp
    folly/detail/UniqueInstance.cpp
    folly/hash/SpookyHashV2.cpp
    folly/io/IOBuf.cpp
    folly/json/dynamic.cpp
    folly/json/json_pointer.cpp
    folly/json/json.cpp
    folly/lang/CString.cpp
    folly/lang/Exception.cpp
    folly/lang/SafeAssert.cpp
    folly/lang/ToAscii.cpp
    folly/memory/SanitizeAddress.cpp
    folly/memory/SanitizeLeak.cpp
    folly/memory/detail/MallocImpl.cpp
    folly/net/NetOps.cpp
    folly/portability/SysUio.cpp
    folly/synchronization/SanitizeThread.cpp
    folly/synchronization/ParkingLot.cpp
    folly/system/AtFork.cpp
    folly/system/ThreadId.cpp
    folly/system/ThreadName.cpp)
list(TRANSFORM RNL_FOLLY_SOURCES PREPEND ${folly_SOURCE_DIR}/)

add_library(folly_runtime STATIC ${RNL_FOLLY_SOURCES})
target_include_directories(folly_runtime PUBLIC ${folly_SOURCE_DIR})
# FOLLY_USE_LIBCPP and FOLLY_HAVE_XSI_STRERROR_R, which the Android and fantom builds set,
# are deliberately absent: this build is glibc + libstdc++, where both are wrong.
target_compile_definitions(folly_runtime PUBLIC
    FOLLY_NO_CONFIG=1
    FOLLY_MOBILE=0
    FOLLY_CFG_NO_COROUTINES=1
    FOLLY_HAVE_CLOCK_GETTIME=1
    FOLLY_HAVE_PTHREAD=1
    FOLLY_HAVE_RECVMMSG=1)
target_compile_options(folly_runtime PRIVATE -fexceptions -frtti -fno-omit-frame-pointer -w)
target_link_libraries(folly_runtime
    PUBLIC
        boost
        double-conversion
        fast_float
        fmt
        glog
        Threads::Threads
        ${CMAKE_DL_LIBS})
set_target_properties(folly_runtime PROPERTIES CXX_STANDARD 20)

# ---------------------------------------------------------------------------
# Hermes, or the jsi target on its own
#
# There is no prebuilt Hermes runtime for Linux, so the VM is built from source at the
# version React Native pins in sdks/hermes-engine/version.properties. Four hazards are
# handled here:
#   1. HERMES_ENABLE_TOOLS must stay ON even though we ship no CLI: Hermes precompiles
#      InternalBytecode with its own hermesc and Ninja fails with a missing rule otherwise.
#   2. Hermes' CDP and llvh sources rely on standard headers arriving transitively, which
#      stopped being true with libstdc++ 13. The force-includes below are scoped to the
#      Hermes add_subdirectory and restored afterwards.
#   3. external/llvh/CMakeLists.txt adds utils/unittest unconditionally, which defines the
#      `gtest` and `gtest_main` target names. HERMES_ENABLE_TEST_SUITE=OFF does not prevent
#      that, so an upstream googletest cannot exist in a configure that contains Hermes.
#      RNL_BUILD_TESTS drops Hermes and adds ReactCommon's jsi directly instead; it is the
#      same directory Hermes would have added through JSI_DIR, so jsi is one target either
#      way. See docs/cpp-toolchain.md.
#   4. A Debug configure would build the VM at -O0 with HERMES_SLOW_DEBUG, which runs a
#      development bundle about 30 times slower (#814). Its C and C++ sources are always
#      built at -O2, as Hermes' own CI builds them, and without those checks; this
#      repository's own sources keep the configure's build type.
# ---------------------------------------------------------------------------

if(RNL_BUILD_TESTS)
    add_subdirectory(${REACT_COMMON_DIR}/jsi/jsi ReactCommon/jsi)
else()
    file(READ ${RNL_VENDOR_DIR}/sdks/hermes-engine/version.properties RNL_HERMES_VERSION_PROPERTIES)
    string(REGEX MATCH "HERMES_VERSION_NAME=([0-9A-Za-z.]+)" RNL_HERMES_VERSION_MATCH
        "${RNL_HERMES_VERSION_PROPERTIES}")

    if(NOT RNL_HERMES_VERSION_MATCH)
        message(FATAL_ERROR "Could not read HERMES_VERSION_NAME from sdks/hermes-engine/version.properties")
    endif()

    set(RNL_HERMES_VERSION ${CMAKE_MATCH_1})
    message(STATUS "Hermes pinned by React Native: ${RNL_HERMES_VERSION}")

    # JSI_DIR makes Hermes build its jsi target from React Native's own copy, so ReactCommon
    # and Hermes share one jsi rather than defining the target name twice.
    set(JSI_DIR ${REACT_COMMON_DIR}/jsi CACHE PATH "" FORCE)
    set(HERMES_BUILD_APPLE_FRAMEWORK OFF CACHE BOOL "" FORCE)
    set(HERMES_BUILD_SHARED_JSI ON CACHE BOOL "" FORCE)
    # TextDecoder, which T3 Code's bundle needs at startup (#641), is one of Hermes' contrib extensions.
    set(HERMES_ENABLE_CONTRIB_EXTENSIONS ON CACHE BOOL "" FORCE)
    set(HERMES_ENABLE_DEBUGGER OFF CACHE BOOL "" FORCE)
    set(HERMES_ENABLE_RTTI ON CACHE BOOL "" FORCE)
    set(HERMES_ENABLE_INTL OFF CACHE BOOL "" FORCE)
    set(HERMES_ENABLE_TEST_SUITE OFF CACHE BOOL "" FORCE)
    set(HERMES_ENABLE_TOOLS ON CACHE BOOL "" FORCE)
    set(HERMES_SLOW_DEBUG OFF CACHE BOOL "" FORCE)

    FetchContent_Declare(hermes
        GIT_REPOSITORY https://github.com/facebook/hermes.git
        GIT_TAG hermes-v${RNL_HERMES_VERSION}
        GIT_SHALLOW TRUE
        GIT_PROGRESS TRUE)

    set(RNL_SAVED_C_FLAGS "${CMAKE_C_FLAGS}")
    set(RNL_SAVED_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -O2")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O2")

    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        set(CMAKE_CXX_FLAGS
            "${CMAKE_CXX_FLAGS} -include cstdint -include cstring -include cstddef -include string -include memory -include vector")
    endif()

    FetchContent_MakeAvailable(hermes)

    set(CMAKE_C_FLAGS "${RNL_SAVED_C_FLAGS}")
    set(CMAKE_CXX_FLAGS "${RNL_SAVED_CXX_FLAGS}")

    if(NOT TARGET hermesvm)
        message(FATAL_ERROR "Hermes did not define the hermesvm target; check the pinned Hermes version")
    endif()
endif()

target_link_libraries(jsi PUBLIC folly_runtime glog)
set_target_properties(jsi PROPERTIES CXX_STANDARD 20)

# ReactCommon's jsi CMakeLists compiles jsi.cpp only, and under Hermes it builds libjsi.so with
# -fvisibility=hidden, which strips the unannotated JSIDynamic/jsilib symbols. ReactCommon
# additionally needs the folly<->jsi bridge and the POSIX jsilib, so they get their own static
# library with default visibility instead of being appended to the jsi target.

add_library(rnl_jsidynamic STATIC
    ${REACT_COMMON_DIR}/jsi/jsi/JSIDynamic.cpp
    ${REACT_COMMON_DIR}/jsi/jsi/jsilib-posix.cpp)
target_include_directories(rnl_jsidynamic PUBLIC ${REACT_COMMON_DIR}/jsi)
target_compile_options(rnl_jsidynamic PRIVATE -fexceptions -frtti)
target_link_libraries(rnl_jsidynamic PUBLIC jsi folly_runtime glog)
set_target_properties(rnl_jsidynamic PROPERTIES CXX_STANDARD 20)

# ---------------------------------------------------------------------------
# Skia
#
# Skia has three consumers: rnl_window draws the retained scene into a swapchain-backed SkSurface,
# hello_react --golden draws the same scene into an offscreen raster SkSurface, and the Linux TextLayoutManager
# lays text out with SkParagraph so Yoga can measure it. The detection therefore runs before ReactCommon is
# added, because whether Skia is available is what decides whether the vendored TextLayoutManager stub is
# replaced; see *The Linux TextLayoutManager* below.
#
# Skia is a prebuilt static archive pinned by scripts/skia.lock.json; see docs/cpp-toolchain.md for the
# acquisition decision and the accepted risk. Configure with -DRNL_ENABLE_SKIA=OFF to skip it and everything
# that draws or shapes text.
#
# The test configure never takes this path: RNL_BUILD_TESTS is the Hermes-free GoogleTest build, and keeping it
# Skia-free is what keeps the unit CI job free of the 93 MB archive and the freetype/fontconfig prerequisites.
# ---------------------------------------------------------------------------

option(RNL_ENABLE_SKIA "Build the Skia-dependent targets: text layout, the scene painter, rnl_window, and hello_react --golden" ON)

if(RNL_ENABLE_SKIA AND NOT RNL_BUILD_TESTS)
    set(RNL_SKIA_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/skia)
    set(RNL_SKIA_LIBRARY ${RNL_SKIA_DIR}/lib/libskia.a)
    set(RNL_SKIA_MISSING "")

    find_package(PkgConfig QUIET)

    if(PkgConfig_FOUND)
        pkg_check_modules(RNL_FREETYPE QUIET IMPORTED_TARGET freetype2)
        pkg_check_modules(RNL_FONTCONFIG QUIET IMPORTED_TARGET fontconfig)
        pkg_check_modules(RNL_WEBP QUIET IMPORTED_TARGET libwebp)
    else()
        list(APPEND RNL_SKIA_MISSING "pkg-config")
    endif()

    if(NOT RNL_FREETYPE_FOUND)
        list(APPEND RNL_SKIA_MISSING "freetype2")
    endif()

    if(NOT RNL_FONTCONFIG_FOUND)
        list(APPEND RNL_SKIA_MISSING "fontconfig")
    endif()

    if(NOT RNL_WEBP_FOUND)
        list(APPEND RNL_SKIA_MISSING "libwebp")
    endif()

    if(NOT EXISTS "${RNL_SKIA_LIBRARY}")
        list(APPEND RNL_SKIA_MISSING "third_party/skia (run: node scripts/vendor-skia.ts)")
    endif()
endif()

if(RNL_ENABLE_SKIA AND NOT RNL_BUILD_TESTS AND RNL_SKIA_MISSING)
    string(REPLACE ";" ", " RNL_SKIA_MISSING_TEXT "${RNL_SKIA_MISSING}")
    message(WARNING "Skia is unavailable, missing: ${RNL_SKIA_MISSING_TEXT}; text layout, rnl_window and hello_react --golden are disabled")
elseif(RNL_ENABLE_SKIA AND NOT RNL_BUILD_TESTS)
    # SK_RELEASE is not an optimisation switch here: the pinned archive is a release build, and
    # Skia's public headers change class layout when SK_DEBUG is defined, so a Debug preset would
    # otherwise compile against a different ABI than the one in libskia.a.
    #
    # The rust-skia `textlayout` variant ships SkParagraph, SkShaper and SkUnicode as four archives beside
    # libskia.a, and each of them is self-contained: HarfBuzz is compiled into libskshaper.a and ICU 78,
    # including its data, into libskunicode_icu.a, so neither adds a system dependency. They reference libskia
    # and libskia references none of them, so `rnl_skia` is an interface library that names them in that one
    # valid order rather than four things every consumer has to remember to list.
    foreach(rnl_skia_module skia skparagraph skshaper skunicode_icu skunicode_core)
        add_library(rnl_skia_${rnl_skia_module} STATIC IMPORTED GLOBAL)
        set_target_properties(rnl_skia_${rnl_skia_module} PROPERTIES
            IMPORTED_LOCATION ${RNL_SKIA_DIR}/lib/lib${rnl_skia_module}.a)
    endforeach()

    add_library(rnl_skia INTERFACE)
    target_include_directories(rnl_skia INTERFACE ${RNL_SKIA_DIR})
    target_compile_definitions(rnl_skia INTERFACE SK_GANESH SK_VULKAN SK_RELEASE)
    target_link_libraries(rnl_skia
        INTERFACE
            rnl_skia_skparagraph
            rnl_skia_skshaper
            rnl_skia_skunicode_icu
            rnl_skia_skunicode_core
            rnl_skia_skia)
endif()

# ---------------------------------------------------------------------------
# ReactCommon
#
# This is the transitive closure of react_renderer_core, yoga and the bridgeless
# ReactInstance. Four subdirectories were added for the ReactInstance bring-up, each because a
# target already in the graph names it:
#   cxxreact    -> react_cxxreact: JSBigString/JSBigFileString bundle loading and
#                  MessageQueueThread, named by jsitooling and jsireact.
#   jsitooling  -> jsitooling: JSRuntime/JSRuntimeFactory/JSIRuntimeHolder and
#                  bindNativeLogger/bindNativePerformanceNow, named by bridgeless.
#   jsiexecutor -> jsireact: named by bridgeless. Nothing here calls JSIExecutor, but the
#                  target name has to resolve or the bridgeless link line breaks.
#   react/runtime -> bridgeless: ReactInstance, TimerManager, BufferedRuntimeExecutor.
# None of them adds a system dependency: react/runtime/hermes (bridgelesshermes) is the one
# that would, through hermes_executor_common and hermes_inspector_modern, and it is not used.
#
# The Fabric bootstrap adds the transitive closure of react_renderer_scheduler. Every entry
# below is named by a target already in that closure, none of them introduces a system
# dependency, and the two text subdirectories arrive because react_renderer_uimanager links
# react_renderer_dom, which links rrc_text. The C++ platform selector resolves rrc_text and
# react_renderer_textlayoutmanager to their platform/cxx sources; rrc_text keeps those, and
# react_renderer_textlayoutmanager has its one stub source replaced below.
#
# ReactCxxPlatform's react/renderer/{uimanager,scheduler} carry IMountingManager and
# SchedulerDelegateImpl. They are the only two subdirectories of that tree used here besides
# react/threading; ReactCxxPlatform's ReactHost is not, because it pulls bridgelesshermes, the
# HTTP and WebSocket clients, and the whole nativemodule tree.
#
# react/renderer/animated is the C++ Animated native driver (#128): NativeAnimatedNodesManager,
# the sixteen node types, the animation and event drivers, and the AnimatedModule TurboModule
# src/TurboModuleRegistry.cpp registers. Its own CMakeLists names react_codegen_rncore and seven
# ReactCommon targets, every one of which was already in the closure of
# react_renderer_animationbackend, which has been built here since the Fabric bootstrap. Only the
# spec header it consumes needed anything new; see react_codegen_rncore above.
# ---------------------------------------------------------------------------

# Scoped to C++ so it does not leak into wayland-scanner's generated C, which cannot include <cstdint>.
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include cstdint>")

add_subdirectory(${REACT_COMMON_DIR}/yoga ReactCommon/yoga)
add_library(yoga ALIAS yogacore)

# ---------------------------------------------------------------------------
# react_codegen_rncore
#
# The core codegen artifacts, produced by `bun run codegen` and checked in under packages/core/generated. The
# library upstream generates is called FBReactNativeSpec; the CMake target keeps the older `rncore` name because
# GenerateModuleJniH.js does that rename, and every ReactCommon and ReactCxxPlatform CMakeLists in this graph
# links the old name. One include root carries both spellings the sources expect:
#   <FBReactNativeSpec/FBReactNativeSpecJSI.h>              header-only C++ TurboModule specs, for TurboModuleRegistry
#   <react/renderer/components/FBReactNativeSpec/Props.h>   the Fabric component artifacts, compiled here
# ReactCommon's own react/renderer/components/rncore headers are deprecation shims that include the second
# spelling, so they resolve through this directory too.
#
# OBJECT, like every generated codegen target upstream and every ReactCommon target here: a STATIC archive would
# absorb the object libraries it links and duplicate them into every consumer. The link items below are resolved
# at generate time, so naming targets the subdirectory loop has not created yet is fine.
#
# react_nativemodule_core is in that list for the include directory rather than for symbols: the JSI spec header
# this target publishes includes <ReactCommon/TurboModule.h>, and every subdirectory that consumes the spec —
# react/renderer/animated as of #128 — links only react_codegen_rncore for it, exactly as upstream's generated
# codegen target does.
# See docs/cpp-toolchain.md.
# ---------------------------------------------------------------------------

set(RNL_CODEGEN_DIR ${CMAKE_CURRENT_SOURCE_DIR}/generated)

if(NOT EXISTS ${RNL_CODEGEN_DIR}/FBReactNativeSpec/FBReactNativeSpecJSI.h)
    message(FATAL_ERROR "Core codegen artifacts are missing. Run: bun run codegen")
endif()

file(GLOB RNL_CODEGEN_SOURCES CONFIGURE_DEPENDS
    ${RNL_CODEGEN_DIR}/react/renderer/components/FBReactNativeSpec/*.cpp)

add_library(react_codegen_rncore OBJECT ${RNL_CODEGEN_SOURCES})
target_include_directories(react_codegen_rncore PUBLIC ${RNL_CODEGEN_DIR})
target_compile_options(react_codegen_rncore PRIVATE -fexceptions -frtti -Wno-error)
target_link_libraries(react_codegen_rncore
    folly_runtime
    jsi
    react_debug
    react_nativemodule_core
    react_renderer_componentregistry
    react_renderer_core
    react_renderer_debug
    react_renderer_graphics
    rrc_view)

set(RNL_REACT_COMMON_SUBDIRS
    callinvoker
    cxxreact
    jserrorhandler
    jsiexecutor
    jsinspector-modern
    jsinspector-modern/cdp
    jsinspector-modern/network
    jsinspector-modern/tracing
    jsitooling
    logger
    oscompat
    react/bridging
    react/cxxstableapi
    react/debug
    react/featureflags
    react/nativemodule/core
    react/performance/cdpmetrics
    react/performance/timeline
    react/renderer/animated
    react/renderer/animationbackend
    react/renderer/attributedstring
    react/renderer/bridging
    react/renderer/componentregistry
    react/renderer/components/image
    react/renderer/components/legacyviewmanagerinterop
    react/renderer/components/modal
    react/renderer/components/root
    react/renderer/components/scrollview
    react/renderer/components/text
    react/renderer/components/view
    react/renderer/consistency
    react/renderer/core
    react/renderer/css
    react/renderer/debug
    react/renderer/dom
    react/renderer/graphics
    react/renderer/imagemanager
    react/renderer/leakchecker
    react/renderer/mapbuffer
    react/renderer/mounting
    react/renderer/observers/events
    react/renderer/runtimescheduler
    react/renderer/scheduler
    react/renderer/telemetry
    react/renderer/textlayoutmanager
    react/renderer/uimanager
    react/renderer/uimanager/consistency
    react/renderer/viewtransition
    react/runtime
    react/timing
    react/utils
    reactperflogger
    runtimeexecutor)

# react/nativemodule/core calls react_native_android_selector but includes only react-native-flags.cmake, so the
# function has to exist before that subdirectory is added rather than by the accident of an earlier one having
# included the selector. block() keeps the selector file's CMAKE_VERBOSE_MAKEFILE out of this scope; the function
# it defines is global either way.
block()
    include(${REACT_COMMON_DIR}/cmake-utils/internal/react-native-platform-selector.cmake)
endblock()

# react/renderer/element is not a dependency of anything we link, but the upstream core/mounting test suites
# (#211) build through react/renderer/element's ComponentBuilder and react/test_utils, so the subdirectory
# joins here for the test target alone. It is an object library upstream and links nothing of ours.
add_subdirectory(${REACT_COMMON_DIR}/react/renderer/element ReactCommon/element)

foreach(rnl_subdir IN LISTS RNL_REACT_COMMON_SUBDIRS)
    add_subdirectory(${REACT_COMMON_DIR}/${rnl_subdir} ReactCommon/${rnl_subdir})
endforeach()

set(RNL_REACT_CXX_PLATFORM_SUBDIRS
    react/renderer/scheduler
    react/renderer/uimanager
    react/threading)

foreach(rnl_subdir IN LISTS RNL_REACT_CXX_PLATFORM_SUBDIRS)
    add_subdirectory(${REACT_CXX_PLATFORM_DIR}/${rnl_subdir} ReactCxxPlatform/${rnl_subdir})
endforeach()

set(RNL_REACT_COMMON_TARGETS
    bridgeless
    callinvoker
    jserrorhandler
    jsinspector
    jsinspector_cdp
    jsinspector_network
    jsinspector_tracing
    jsireact
    jsitooling
    logger
    oscompat
    react_bridging
    react_cxx_platform_react_renderer_scheduler
    react_cxx_platform_react_renderer_uimanager
    react_cxx_platform_react_threading
    react_cxxreact
    react_debug
    react_featureflags
    react_nativemodule_core
    react_performance_cdpmetrics
    react_performance_timeline
    react_renderer_animated
    react_renderer_animationbackend
    react_renderer_attributedstring
    react_renderer_bridging
    react_renderer_componentregistry
    react_renderer_consistency
    react_renderer_core
    react_renderer_css
    react_renderer_debug
    react_renderer_dom
    react_renderer_element
    react_renderer_graphics
    react_renderer_imagemanager
    react_renderer_leakchecker
    react_renderer_mapbuffer
    react_renderer_mounting
    react_renderer_observers_events
    react_renderer_runtimescheduler
    react_renderer_scheduler
    react_renderer_telemetry
    react_renderer_textlayoutmanager
    react_renderer_uimanager
    react_renderer_uimanager_consistency
    react_renderer_viewtransition
    react_timing
    react_utils
    reactperflogger
    rrc_image
    rrc_modal
    rrc_legacyviewmanagerinterop
    rrc_root
    rrc_scrollview
    rrc_text
    rrc_view
    runtimeexecutor
    yogacore)

# bridgeless includes react/renderer and react/timing headers that its own CMakeLists does not
# name, and consumes the RuntimeScheduler. Those usage requirements are added here rather than
# by patching the vendored file.
target_link_libraries(bridgeless
    react_renderer_consistency
    react_renderer_core
    react_renderer_runtimescheduler
    react_timing)

# ReactCommon compiles with -Werror against the compilers Meta ships. Downgrade it rather
# than carry a patch for every distribution compiler that adds a new warning.
foreach(rnl_target IN LISTS RNL_REACT_COMMON_TARGETS)
    get_target_property(rnl_target_type ${rnl_target} TYPE)

    if(rnl_target_type STREQUAL "INTERFACE_LIBRARY")
        target_compile_options(${rnl_target} INTERFACE -Wno-error)
    else()
        target_compile_options(${rnl_target} PRIVATE -Wno-error)
    endif()
endforeach()

# ---------------------------------------------------------------------------
# The late-revision guard
#
# MountingCoordinator accepts a revision older than the one it last mounted (#843). Upstream rejects it since
# https://github.com/facebook/react-native/pull/59468, which no release up to 0.89 carries. The guard is inserted
# into a copy in the build directory, which replaces the vendored source in the target. Remove this block when the
# React Native pin contains that change; configuring fails then.
# ---------------------------------------------------------------------------

set(RNL_COORDINATOR_SOURCE ${REACT_COMMON_DIR}/react/renderer/mounting/MountingCoordinator.cpp)
set(RNL_COORDINATOR_COPY ${CMAKE_CURRENT_BINARY_DIR}/MountingCoordinator.cpp)
set(RNL_COORDINATOR_ANCHOR "    react_native_assert(\n        !lastRevision_.has_value() ||")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${RNL_COORDINATOR_SOURCE})
file(READ ${RNL_COORDINATOR_SOURCE} RNL_COORDINATOR)
string(REPLACE "${RNL_COORDINATOR_ANCHOR}"
    "    if (revision.number < baseRevision_.number) {\n      return;\n    }\n\n${RNL_COORDINATOR_ANCHOR}"
    RNL_GUARDED_COORDINATOR "${RNL_COORDINATOR}")
get_target_property(RNL_MOUNTING_SOURCES react_renderer_mounting SOURCES)
list(TRANSFORM RNL_MOUNTING_SOURCES REPLACE "^.*/MountingCoordinator\\.cpp$" "${RNL_COORDINATOR_COPY}")

if(RNL_GUARDED_COORDINATOR STREQUAL RNL_COORDINATOR
    OR RNL_COORDINATOR MATCHES "revision\\.number < baseRevision_\\.number"
    OR NOT RNL_COORDINATOR_COPY IN_LIST RNL_MOUNTING_SOURCES)
    message(FATAL_ERROR
        "MountingCoordinator.cpp changed upstream: remove the late-revision guard in packages/core/CMakeLists.txt if this React Native pin rejects late revisions, or update it")
endif()

file(CONFIGURE OUTPUT ${RNL_COORDINATOR_COPY} CONTENT "${RNL_GUARDED_COORDINATOR}" @ONLY)
set_property(TARGET react_renderer_mounting PROPERTY SOURCES ${RNL_MOUNTING_SOURCES})

# ---------------------------------------------------------------------------
# The Linux TextLayoutManager
#
# react/renderer/textlayoutmanager's own CMakeLists globs platform/cxx, whose TextLayoutManager::measure returns
# layoutConstraints.minimumSize and shapes nothing. Replacing it is replacing one translation unit, and the least
# invasive place to do that is here, at our own add_subdirectory call site: drop the stub from the object
# library's source list and add ours in its place. The vendored tree is never edited, and the vendored header is
# still the declaration everything compiles against, which is what keeps measureLines and prepareLayout absent
# and the C++20 concepts in TextLayoutManagerExtended reporting them unsupported.
#
# Our two sources join that object library rather than rnl_scene_painter because the references to
# TextLayoutManager::measure live in the same library, and a static archive only resolves backwards.
#
# With Skia off the stub stays, so the sanitizer presets and the Hermes-free test configure are unchanged and
# neither has to link libskia.a. Text then measures as zero and draws as nothing, which is the pre-existing
# behaviour rather than a new failure mode.
# ---------------------------------------------------------------------------

if(TARGET rnl_skia)
    set(RNL_TEXT_LAYOUT_MANAGER_STUB
        ${REACT_COMMON_DIR}/react/renderer/textlayoutmanager/platform/cxx/react/renderer/textlayoutmanager/TextLayoutManager.cpp)
    cmake_path(SET RNL_TEXT_LAYOUT_MANAGER_STUB NORMALIZE "${RNL_TEXT_LAYOUT_MANAGER_STUB}")
    get_target_property(RNL_TEXT_LAYOUT_MANAGER_RAW_SOURCES react_renderer_textlayoutmanager SOURCES)
    set(RNL_TEXT_LAYOUT_MANAGER_SOURCES "")

    foreach(rnl_source IN LISTS RNL_TEXT_LAYOUT_MANAGER_RAW_SOURCES)
        cmake_path(SET rnl_normalized_source NORMALIZE "${rnl_source}")
        list(APPEND RNL_TEXT_LAYOUT_MANAGER_SOURCES "${rnl_normalized_source}")
    endforeach()

    if(NOT "${RNL_TEXT_LAYOUT_MANAGER_STUB}" IN_LIST RNL_TEXT_LAYOUT_MANAGER_SOURCES)
        message(FATAL_ERROR
            "The upstream TextLayoutManager stub is no longer at ${RNL_TEXT_LAYOUT_MANAGER_STUB}; the source swap in packages/core/CMakeLists.txt needs updating for this React Native pin")
    endif()

    list(REMOVE_ITEM RNL_TEXT_LAYOUT_MANAGER_SOURCES ${RNL_TEXT_LAYOUT_MANAGER_STUB})
    list(APPEND RNL_TEXT_LAYOUT_MANAGER_SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/src/DefaultFontFamily.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/EllipsizeSearch.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/FontSizeScaling.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/LineBoxMetrics.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/ParagraphAttributesSignature.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/TextDirection.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/ParagraphLayoutCache.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/PinnedFontFamilies.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/TextLayoutManager.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/ResourceResolver.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/TextPipeline.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/TextTransform.cpp)
    set_property(TARGET react_renderer_textlayoutmanager PROPERTY SOURCES ${RNL_TEXT_LAYOUT_MANAGER_SOURCES})

    # The vendored CMakeLists calls target_link_libraries without keywords, and the two signatures cannot be
    # mixed on one target, so this addition drops the keyword too. freetype and fontconfig follow the Skia
    # archives rather than travelling as usage requirements of them, for the reason rnl_window already documents;
    # fontconfig is also where SkFontMgr_fontconfig.h's own include of <fontconfig/fontconfig.h> resolves.
    target_link_libraries(react_renderer_textlayoutmanager
        rnl_skia
        PkgConfig::RNL_FONTCONFIG
        PkgConfig::RNL_FREETYPE)
    # An absolute source path, because there is no asset packaging yet: fonts are vendored beside the sources and
    # read from there. Packaging them into an installable bundle belongs with the CLI work in M3.
    target_compile_definitions(react_renderer_textlayoutmanager
        PRIVATE "RNL_BUNDLED_FONT_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/fonts\"")
endif()

# ---------------------------------------------------------------------------
# The Linux ImageManager
#
# The same source swap, for the same reason: react/renderer/imagemanager globs platform/cxx, whose
# ImageManager::requestImage is marked "Not implemented" and returns a request nothing ever completes. Dropping
# that one translation unit and adding ours in its place is what gives every ImageComponentDescriptor a working
# manager, because getManagerByName constructs an ImageManager when the context container carries no
# "ImageManager" entry — so there is no registration step and no second implementation to disagree with.
#
# Two sources join that object library rather than rnl_scene_painter: the reference to
# ImageManager::requestImage lives in rrc_image. ImageContent.cpp is not one of them — it links no Skia and
# RetainedScene.cpp calls its animation schedule unconditionally, so it is compiled into rnl_react_core beside
# the scene in every configure, Skia or not. Putting it here instead was a link error waiting for the first
# sanitizer build: those presets configure with Skia off, compile RetainedScene.cpp all the same, and had
# nothing to resolve isAnimatedImage against.
#
# With Skia off the stub stays, so the sanitizer presets and the Hermes-free test configure are unchanged and an
# <Image> simply never paints, which is the pre-existing behaviour rather than a new failure mode.
# ---------------------------------------------------------------------------

if(TARGET rnl_skia)
    set(RNL_IMAGE_MANAGER_STUB
        ${REACT_COMMON_DIR}/react/renderer/imagemanager/platform/cxx/react/renderer/imagemanager/ImageManager.cpp)
    cmake_path(SET RNL_IMAGE_MANAGER_STUB NORMALIZE "${RNL_IMAGE_MANAGER_STUB}")
    get_target_property(RNL_IMAGE_MANAGER_RAW_SOURCES react_renderer_imagemanager SOURCES)
    set(RNL_IMAGE_MANAGER_SOURCES "")

    foreach(rnl_source IN LISTS RNL_IMAGE_MANAGER_RAW_SOURCES)
        cmake_path(SET rnl_normalized_source NORMALIZE "${rnl_source}")
        list(APPEND RNL_IMAGE_MANAGER_SOURCES "${rnl_normalized_source}")
    endforeach()

    if(NOT "${RNL_IMAGE_MANAGER_STUB}" IN_LIST RNL_IMAGE_MANAGER_SOURCES)
        message(FATAL_ERROR
            "The upstream ImageManager stub is no longer at ${RNL_IMAGE_MANAGER_STUB}; the source swap in packages/core/CMakeLists.txt needs updating for this React Native pin")
    endif()

    list(REMOVE_ITEM RNL_IMAGE_MANAGER_SOURCES ${RNL_IMAGE_MANAGER_STUB})
    list(APPEND RNL_IMAGE_MANAGER_SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/src/ImageManager.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/ImagePipeline.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/ImagePixels.cpp)
    set_property(TARGET react_renderer_imagemanager PROPERTY SOURCES ${RNL_IMAGE_MANAGER_SOURCES})
    # ReactCxxPlatform for react/http/IHttpClient.h: a remote source downloads through src/CurlHttpClient.h (#79).
    target_include_directories(react_renderer_imagemanager PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
                               ${REACT_CXX_PLATFORM_DIR})

    # Keyword-less, because the vendored CMakeLists calls target_link_libraries without keywords and the two
    # signatures cannot be mixed on one target. The archive carries libpng, zlib and libjpeg-turbo but no WebP codec,
    # so WebP is the system's libwebp.
    target_link_libraries(react_renderer_imagemanager rnl_skia PkgConfig::RNL_WEBP)
    # An absolute path for the same reason RNL_BUNDLED_FONT_DIR is one: there is no asset packaging yet, so a
    # relative <Image> source resolves against the assets vendored beside the sources. That belongs with M3.
    target_compile_definitions(react_renderer_imagemanager
        PRIVATE "RNL_BUNDLED_ASSET_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/assets\"")
endif()

# ---------------------------------------------------------------------------
# The Linux <TextInput>
#
# react/renderer/components/textinput ships the shared half of the component — BaseTextInputProps,
# BaseTextInputShadowNode, TextInputState and TextInputEventEmitter — and no platform/cxx directory beside them.
# Its own CMakeLists globs platform/android/**/*.cpp unconditionally and puts platform/android/ on the public
# include path, with no react_native_android_selector anywhere in it, so unlike rrc_view and
# react_renderer_textlayoutmanager there is no platform slot to swap a source into and nothing to swap in.
#
# This is therefore the other half of the same pattern: rather than replacing a source inside a vendored target,
# we add our own target over the two vendored sources we do want. No vendored file is edited, the Android props,
# shadow node and MapBuffer state are never compiled, and the descriptor, shadow node and props for this platform
# live in src/TextInputComponent.h on top of the base classes. See *TextInput* in docs/cpp-toolchain.md.
# ---------------------------------------------------------------------------

set(RNL_TEXT_INPUT_DIR ${REACT_COMMON_DIR}/react/renderer/components/textinput)
set(RNL_TEXT_INPUT_SHARED_SOURCES
    ${RNL_TEXT_INPUT_DIR}/BaseTextInputProps.cpp
    ${RNL_TEXT_INPUT_DIR}/TextInputEventEmitter.cpp)

foreach(rnl_text_input_source IN LISTS RNL_TEXT_INPUT_SHARED_SOURCES)
    if(NOT EXISTS "${rnl_text_input_source}")
        message(FATAL_ERROR
            "The upstream shared <TextInput> sources are no longer at ${RNL_TEXT_INPUT_DIR}; the target in packages/core/CMakeLists.txt needs updating for this React Native pin")
    endif()
endforeach()

add_library(rnl_textinput OBJECT ${RNL_TEXT_INPUT_SHARED_SOURCES})
target_include_directories(rnl_textinput PUBLIC ${REACT_COMMON_DIR} ${RNL_TEXT_INPUT_DIR})
target_compile_reactnative_options(rnl_textinput PRIVATE)
target_compile_options(rnl_textinput PRIVATE -Wno-error)
target_link_libraries(rnl_textinput
    PUBLIC
        folly_runtime
        glog
        glog_init
        jsi
        react_debug
        react_renderer_attributedstring
        react_renderer_core
        react_renderer_graphics
        react_renderer_imagemanager
        react_renderer_mounting
        react_renderer_textlayoutmanager
        react_utils
        rrc_image
        rrc_text
        rrc_view
        yoga)

set(RNL_WORKLETS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../node_modules/react-native-worklets)
set(RNL_NITRO_INCLUDE "${CMAKE_CURRENT_BINARY_DIR}/nitro/include")

function(rnl_add_nitro cpp)
    file(GLOB headers CONFIGURE_DEPENDS "${cpp}/core/*/*.hpp" "${cpp}/threading/*.hpp")
    file(MAKE_DIRECTORY "${RNL_NITRO_INCLUDE}/NitroModules")
    foreach(header IN LISTS headers)
        get_filename_component(name "${header}" NAME)
        file(CREATE_LINK "${header}" "${RNL_NITRO_INCLUDE}/NitroModules/${name}" SYMBOLIC)
    endforeach()
    file(GLOB RNL_NITRO_SOURCES CONFIGURE_DEPENDS "${cpp}/core/*/*.cpp")
    if(NOT RNL_NITRO_SOURCES)
        message(FATAL_ERROR "No Nitro core sources found in ${cpp}. Use react-native-nitro-modules 0.37.2 "
            "or opt out with platforms.linux = null in react-native.config.js.")
    endif()
    add_library(NitroModules OBJECT ${RNL_NITRO_SOURCES})
    # https://unpkg.com/react-native-nitro-modules@0.37.2/cpp/core/utils/NitroTypeInfo.cpp omits <unordered_map>.
    set_source_files_properties("${cpp}/core/utils/NitroTypeInfo.cpp" PROPERTIES
        COMPILE_OPTIONS "-include;unordered_map")
    target_include_directories(NitroModules PUBLIC "${RNL_NITRO_INCLUDE}" PRIVATE "${RNL_NITRO_INCLUDE}/NitroModules")
    target_compile_definitions(NitroModules PUBLIC $<$<CONFIG:Debug>:NITRO_DEBUG>)
    target_compile_options(NitroModules PUBLIC -fexceptions -frtti)
    target_link_libraries(NitroModules PUBLIC jsi callinvoker)
endfunction()

function(rnl_add_text_input_protocol)
    set(RNL_PROTOCOL_DIR ${CMAKE_CURRENT_BINARY_DIR}/wayland-protocols)
    file(MAKE_DIRECTORY ${RNL_PROTOCOL_DIR})
    set(protocol ${RNL_PROTOCOL_DIR}/text-input-unstable-v3)
    add_custom_command(
        OUTPUT ${protocol}-client-protocol.h ${protocol}-protocol.c
        COMMAND ${RNL_WAYLAND_SCANNER} client-header ${RNL_TEXT_INPUT_XML} ${protocol}-client-protocol.h
        COMMAND ${RNL_WAYLAND_SCANNER} private-code ${RNL_TEXT_INPUT_XML} ${protocol}-protocol.c
        DEPENDS ${RNL_TEXT_INPUT_XML}
        VERBATIM)
    add_library(rnl_text_input STATIC ${protocol}-protocol.c ${protocol}-client-protocol.h)
    target_include_directories(rnl_text_input PUBLIC ${RNL_PROTOCOL_DIR})
    target_link_libraries(rnl_text_input PUBLIC PkgConfig::RNL_WAYLAND_CLIENT)
endfunction()

# The test configure stops here: everything below links hermesvm, and the reason this build
# exists at all is that Hermes cannot share a configure with googletest.
if(RNL_BUILD_TESTS)
    add_subdirectory(tests)

    return()
endif()

# #22: upstream's default C++ TurboModules — feature flags, microtasks, idle callbacks, DOM, the observers, web
# performance — which React Native's own JavaScript asks for as soon as InitializeCore runs. They exist only in the
# runtime configure; the Hermes-free test build never links a TurboModule.
set(RNL_REACT_COMMON_NATIVEMODULE_SUBDIRS
    react/renderer/observers/intersection
    react/renderer/observers/mutation
    react/renderer/observers/resize
    devtoolsruntimesettings
    react/nativemodule/cputime
    react/nativemodule/defaults
    react/nativemodule/devtoolsruntimesettings
    react/nativemodule/dom
    react/nativemodule/featureflags
    react/nativemodule/idlecallbacks
    react/nativemodule/intersectionobserver
    react/nativemodule/microtasks
    react/nativemodule/mutationobserver
    react/nativemodule/resizeobserver
    react/nativemodule/viewtransition
    react/nativemodule/webperformance)

foreach(rnl_subdir IN LISTS RNL_REACT_COMMON_NATIVEMODULE_SUBDIRS)
    add_subdirectory(${REACT_COMMON_DIR}/${rnl_subdir} ReactCommon/${rnl_subdir})
endforeach()

# Every one named, because an OBJECT library's objects reach a link only through a direct link, never through
# another OBJECT library's — the same reason RNL_REACT_COMMON_TARGETS lists its closure.
set(RNL_REACT_COMMON_NATIVEMODULE_TARGETS
    devtoolsruntimesettings
    react_nativemodule_cpu
    react_nativemodule_defaults
    react_nativemodule_devtoolsruntimesettings
    react_nativemodule_dom
    react_nativemodule_featureflags
    react_nativemodule_idlecallbacks
    react_nativemodule_intersectionobserver
    react_nativemodule_microtasks
    react_nativemodule_mutationobserver
    react_nativemodule_resizeobserver
    react_nativemodule_viewtransition
    react_nativemodule_webperformance
    react_renderer_observers_intersection
    react_renderer_observers_mutation
    react_renderer_observers_resize)

# ---------------------------------------------------------------------------
# rnl_react_core
#
# The engine and Fabric half of the platform: the bridgeless ReactInstance, the Fabric host and the retained
# scene. Both executables link it, so the ReactCommon closure and the atomic hazard from the fix ledger are named
# once instead of being duplicated onto each target. Nothing in src/ here draws; rnl_scene_painter is the only
# translation unit that turns a scene into pixels. Skia still reaches this target transitively when it is
# enabled, because the TextLayoutManager swapped into react_renderer_textlayoutmanager needs SkParagraph to
# answer Yoga.
# ---------------------------------------------------------------------------

add_library(rnl_react_core STATIC
    src/Activation.cpp
    src/ApplicationKey.cpp
    src/AppState.cpp
    src/ActivityIndicatorContent.cpp
    src/AnimationFrameQueue.cpp
    src/Appearance.cpp
    src/AsyncStorage.cpp
    src/AutomationProtocol.cpp
    src/BeastWebSocketClient.cpp
    src/Clipboard.cpp
    src/ClipboardModules.cpp
    src/ConsoleBinding.cpp
    src/CurlHttpClient.cpp
    src/DimensionsSource.cpp
    src/EditorModel.cpp
    src/ExpoApplicationModule.cpp
    src/ExpoAsset.cpp
    src/ExpoAssetModule.cpp
    src/ExpoCrypto.cpp
    src/DocumentPicker.cpp
    src/ExpoCryptoModule.cpp
    src/ExpoDeviceModule.cpp
    src/ExpoDocumentPickerModule.cpp
    src/ExpoFetch.cpp
    src/ExpoFetchModule.cpp
    src/ExpoFileSystem.cpp
    src/ExpoFileSystemModule.cpp
    src/ExpoLinkingModule.cpp
    src/ExpoLocalizationModule.cpp
    src/ExpoNetworkModule.cpp
    src/ExpoNotificationsModule.cpp
    src/ExpoSQLite.cpp
    src/ExpoSQLiteModule.cpp
    src/ExpoSecureStore.cpp
    src/ExpoSecureStoreModule.cpp
    src/ExpoSharingModule.cpp
    src/ExpoSharedObject.cpp
    src/FabricHost.cpp
    src/FantomRenderOutput.cpp
    src/FocusModel.cpp
    src/FrameWake.cpp
    src/GtReactNativeModule.cpp
    src/HermesJSRuntimeFactory.cpp
    src/HostTimerRegistry.cpp
    src/I18n.cpp
    src/ImageContent.cpp
    src/Intl.cpp
    src/IntlBinding.cpp
    src/InputDispatcher.cpp
    src/InputPipeline.cpp
    src/JsErrorReporter.cpp
    src/LinuxAnimationChoreographer.cpp
    src/LinuxMountingManager.cpp
    src/ModalHostComponent.cpp
    src/NotificationCenter.cpp
    src/PlatformColor.cpp
    src/ReactHost.cpp
    src/RetainedScene.cpp
    src/RetriedCommitRelayout.cpp
    src/ScrollIndicator.cpp
    src/ScrollController.cpp
    src/ScrollEventCadence.cpp
    src/ScrollPhysics.cpp
    src/SerialWorker.cpp
    src/StubMessageQueue.cpp
    src/SvgAdapter.cpp
    src/SvgContent.cpp
    src/SwitchComponent.cpp
    src/SwitchContent.cpp
    src/TextInputComponent.cpp
    src/TextInputController.cpp
    src/TurboModuleRegistry.cpp
    # #79: upstream's C++ Networking TurboModule and the factory keys it is built from, compiled here rather than
    # through react/io and react/http, whose globs also pull in the WebSocket, image-loader and resource modules.
    ${REACT_CXX_PLATFORM_DIR}/react/http/IHttpClient.cpp
    ${REACT_CXX_PLATFORM_DIR}/react/io/NetworkingModule.cpp
    # #79: upstream's C++ WebSocket TurboModule; src/BeastWebSocketClient.cpp is the client it is built from.
    ${REACT_CXX_PLATFORM_DIR}/react/io/WebSocketModule.cpp
    # #79: the `hasComponent` global `UIManager.hasViewManagerConfig` answers through, bound by FabricHost.
    ${REACT_COMMON_DIR}/react/renderer/componentregistry/native/NativeComponentRegistryBinding.cpp
    # #79: `SourceCode`, which a `dev=true` bundle reads its dev-server URL from, and `ImageLoader`, which it
    # requires at startup.
    ${REACT_CXX_PLATFORM_DIR}/react/devsupport/SourceCodeModule.cpp
    ${REACT_CXX_PLATFORM_DIR}/react/io/ImageLoaderModule.cpp
    # #22: upstream's C++ ExceptionsManager, compiled on its own rather than through react/logging's glob.
    ${REACT_CXX_PLATFORM_DIR}/react/logging/NativeExceptionsManager.cpp)
target_compile_options(rnl_react_core PRIVATE -Wall -Wextra)
target_compile_options(rnl_react_core PUBLIC -fexceptions -frtti)
target_include_directories(rnl_react_core PUBLIC src ${REACT_CXX_PLATFORM_DIR})
target_link_libraries(rnl_react_core
    PUBLIC
        CURL::libcurl
        SQLite::SQLite3
        OpenSSL::Crypto
        OpenSSL::SSL
        ICU::uc
        ICU::i18n
        hermesvm
        jsi
        rnl_jsidynamic
        folly_runtime
        rnl_textinput
        react_codegen_rncore
        ${RNL_REACT_COMMON_NATIVEMODULE_TARGETS}
        ${RNL_REACT_COMMON_TARGETS}
        atomic)

# The decode-completion listener the Fabric host installs only exists when the ImageManager swap above happened.
# Without Skia there is no decoder, so there is nothing to listen to.
#
# RNL_ENABLE_TEXT_GEOMETRY is the same conditional for the same reason: caret rectangles, selection rectangles
# and the point-to-offset hit test are SkParagraph calls declared in src/TextGeometry.h and defined beside
# layoutParagraph in src/TextPipeline.cpp, which is only compiled when the TextLayoutManager swap happened.
# Without it a paragraph already measures as zero, so a field has no geometry to ask about; the caret still moves
# by grapheme, because that half is arithmetic.
# `ExpoFontLoader` registers into that same text pipeline, so it exists only there too.
if(TARGET rnl_skia)
    target_compile_definitions(rnl_react_core PRIVATE RNL_ENABLE_IMAGES RNL_ENABLE_TEXT_GEOMETRY)
    target_sources(rnl_react_core PRIVATE src/ExpoFontLoaderModule.cpp)
endif()

# ---------------------------------------------------------------------------
# The one place the scene is painted
#
# rnl_window draws the retained scene into a swapchain-backed SkSurface and hello_react --golden draws the same
# scene into an offscreen raster SkSurface, both through this one implementation. A golden that came from a
# second painter would prove nothing.
#
# Text is the exception to "nothing outside this target draws": the paragraph the painter draws is built by
# layoutParagraph, which lives with the TextLayoutManager because measurement has to build the same one.
#
# GradientShader.cpp is the second source rather than more anonymous helpers inside ScenePainter.cpp: the CSS
# gradient-line, colour-stop fix-up and radial-sizing formulas are a self-contained body of geometry with one
# entry point, and they are the only Skia code here that is not a draw call.
# ---------------------------------------------------------------------------

if(TARGET rnl_skia)
    add_library(rnl_scene_painter STATIC src/ColorStops.cpp src/GradientShader.cpp src/ProgressiveBlur.cpp src/ScenePainter.cpp
                src/SvgPainter.cpp)
    target_compile_options(rnl_scene_painter PRIVATE -Wall -Wextra)
    target_include_directories(rnl_scene_painter PUBLIC src)
    target_link_libraries(rnl_scene_painter PUBLIC rnl_react_core rnl_skia)
endif()

# ---------------------------------------------------------------------------
# hello_react
#
# The headless runner. With Skia available it also carries --golden, which renders a bundle's final scene into an
# offscreen raster surface and writes a PNG: no GPU, no Vulkan driver, no Wayland compositor. libskia.a is a
# static archive, so only the raster and PNG objects are pulled in; nothing here names GrDirectContext or any
# Vulkan entry point. libpng and zlib are inside the archive, so the only new link inputs are freetype and
# fontconfig, which Skia's font ports reference, and libwebp, which decodes WebP. rnl_window already required all three.
# ---------------------------------------------------------------------------

add_executable(hello_react
    src/BundleRunner.cpp
    src/main.cpp)
target_compile_options(hello_react PRIVATE -Wall -Wextra)
target_link_libraries(hello_react PRIVATE rnl_react_core)
set_target_properties(hello_react PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# RNL_ENABLE_IMAGES as well as RNL_ENABLE_GOLDEN: BundleRunner.cpp settles the decode queue before it reads a
# scene, and the function that waits is defined only where Skia is, which is the same condition as this block.
if(TARGET rnl_scene_painter)
    target_sources(hello_react PRIVATE src/GoldenRenderer.cpp)
    target_compile_definitions(hello_react PRIVATE RNL_ENABLE_GOLDEN RNL_ENABLE_IMAGES)
    target_link_libraries(hello_react
        PRIVATE
            rnl_scene_painter
            PkgConfig::RNL_FREETYPE
            PkgConfig::RNL_FONTCONFIG
            Threads::Threads
            ${CMAKE_DL_LIBS})
endif()

# ---------------------------------------------------------------------------
# rnl_window
#
# The Wayland/Vulkan/Skia host from issue #8, drawing the retained scene from issue #32. It shares
# the engine and Fabric half with hello_react through rnl_react_core, the paint code path through
# rnl_scene_painter, and adds only the drawing and windowing sources. It is skipped rather than fatal when its
# dependencies are absent, so a machine with neither Skia nor a Wayland development environment still builds the
# headless target. Configure with -DRNL_ENABLE_WINDOW=OFF to skip it deliberately.
# ---------------------------------------------------------------------------

option(RNL_ENABLE_WINDOW "Build rnl_window, the Wayland/Vulkan/Skia host" ON)

if(RNL_ENABLE_WINDOW)
    set(RNL_WINDOW_MISSING "")

    find_package(Vulkan QUIET)

    if(PkgConfig_FOUND)
        pkg_check_modules(RNL_WAYLAND_CLIENT QUIET IMPORTED_TARGET wayland-client)
        pkg_check_modules(RNL_XKBCOMMON QUIET IMPORTED_TARGET xkbcommon)
        pkg_get_variable(RNL_WAYLAND_SCANNER wayland-scanner wayland_scanner)
        pkg_get_variable(RNL_WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
    endif()

    set(RNL_XDG_SHELL_XML ${RNL_WAYLAND_PROTOCOLS_DIR}/stable/xdg-shell/xdg-shell.xml)
    # zwp_text_input_v3 is still an unstable protocol, so it lives under unstable/ rather than stable/ and the
    # file keeps the version in its name. See *IME* in docs/cpp-toolchain.md.
    set(RNL_TEXT_INPUT_XML ${RNL_WAYLAND_PROTOCOLS_DIR}/unstable/text-input/text-input-unstable-v3.xml)
    # wp_presentation is stable and measures rather than paces: ADR-0001 decision 3. See *Frame timing* in
    # docs/cpp-toolchain.md.
    set(RNL_PRESENTATION_TIME_XML ${RNL_WAYLAND_PROTOCOLS_DIR}/stable/presentation-time/presentation-time.xml)
    # xdg-decoration is unstable for the same reason text-input is — it has never been promoted — and GNOME
    # implements none of it, which is what makes the drawn title bar mandatory rather than a fallback. See
    # *Decorations and app_id (#329)* in docs/cpp-toolchain.md.
    set(RNL_XDG_DECORATION_XML
        ${RNL_WAYLAND_PROTOCOLS_DIR}/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml)
    # xdg-activation is still staging (see *Activation tokens (#336)* in docs/cpp-toolchain.md): the launcher's
    # token completes the shell's startup notification, and Linking.openURL hands one to the handler it opens.
    set(RNL_XDG_ACTIVATION_XML ${RNL_WAYLAND_PROTOCOLS_DIR}/staging/xdg-activation/xdg-activation-v1.xml)
    # The output scale of #51: fractional-scale tells the window its preferred scale and viewporter maps the
    # buffer rendered at that scale back onto the logical surface size. See *Scale* in docs/cpp-toolchain.md.
    set(RNL_FRACTIONAL_SCALE_XML ${RNL_WAYLAND_PROTOCOLS_DIR}/staging/fractional-scale/fractional-scale-v1.xml)
    set(RNL_VIEWPORTER_XML ${RNL_WAYLAND_PROTOCOLS_DIR}/stable/viewporter/viewporter.xml)

    if(NOT PkgConfig_FOUND)
        list(APPEND RNL_WINDOW_MISSING "pkg-config")
    endif()

    if(NOT RNL_WAYLAND_CLIENT_FOUND)
        list(APPEND RNL_WINDOW_MISSING "wayland-client")
    endif()

    # wl_seat carries no keysym translation of its own: the compositor sends a keymap and every client compiles it
    # with libxkbcommon. See *Input* in docs/cpp-toolchain.md.
    if(NOT RNL_XKBCOMMON_FOUND)
        list(APPEND RNL_WINDOW_MISSING "xkbcommon")
    endif()

    if(NOT RNL_WAYLAND_SCANNER OR NOT EXISTS "${RNL_WAYLAND_SCANNER}")
        list(APPEND RNL_WINDOW_MISSING "wayland-scanner")
    endif()

    if(NOT RNL_WAYLAND_PROTOCOLS_DIR OR NOT EXISTS "${RNL_XDG_SHELL_XML}")
        list(APPEND RNL_WINDOW_MISSING "wayland-protocols (stable/xdg-shell)")
    endif()

    if(NOT RNL_WAYLAND_PROTOCOLS_DIR OR NOT EXISTS "${RNL_TEXT_INPUT_XML}")
        list(APPEND RNL_WINDOW_MISSING "wayland-protocols (unstable/text-input)")
    endif()

    if(NOT RNL_WAYLAND_PROTOCOLS_DIR OR NOT EXISTS "${RNL_PRESENTATION_TIME_XML}")
        list(APPEND RNL_WINDOW_MISSING "wayland-protocols (stable/presentation-time)")
    endif()

    if(NOT RNL_WAYLAND_PROTOCOLS_DIR OR NOT EXISTS "${RNL_XDG_DECORATION_XML}")
        list(APPEND RNL_WINDOW_MISSING "wayland-protocols (unstable/xdg-decoration)")
    endif()

    if(NOT RNL_WAYLAND_PROTOCOLS_DIR OR NOT EXISTS "${RNL_XDG_ACTIVATION_XML}")
        list(APPEND RNL_WINDOW_MISSING "wayland-protocols (staging/xdg-activation)")
    endif()

    if(NOT RNL_WAYLAND_PROTOCOLS_DIR OR NOT EXISTS "${RNL_FRACTIONAL_SCALE_XML}")
        list(APPEND RNL_WINDOW_MISSING "wayland-protocols (staging/fractional-scale)")
    endif()

    if(NOT RNL_WAYLAND_PROTOCOLS_DIR OR NOT EXISTS "${RNL_VIEWPORTER_XML}")
        list(APPEND RNL_WINDOW_MISSING "wayland-protocols (stable/viewporter)")
    endif()

    if(NOT Vulkan_FOUND)
        list(APPEND RNL_WINDOW_MISSING "Vulkan loader and headers")
    endif()

    if(NOT TARGET rnl_scene_painter)
        list(APPEND RNL_WINDOW_MISSING "Skia (see the warning above)")
    endif()
endif()

if(RNL_ENABLE_WINDOW AND RNL_WINDOW_MISSING)
    string(REPLACE ";" ", " RNL_WINDOW_MISSING_TEXT "${RNL_WINDOW_MISSING}")
    message(WARNING "rnl_window is disabled, missing: ${RNL_WINDOW_MISSING_TEXT}")
elseif(RNL_ENABLE_WINDOW)
    set(RNL_PROTOCOL_DIR ${CMAKE_CURRENT_BINARY_DIR}/wayland-protocols)
    file(MAKE_DIRECTORY ${RNL_PROTOCOL_DIR})

    add_custom_command(
        OUTPUT ${RNL_PROTOCOL_DIR}/xdg-shell-client-protocol.h
        COMMAND ${RNL_WAYLAND_SCANNER} client-header ${RNL_XDG_SHELL_XML}
                ${RNL_PROTOCOL_DIR}/xdg-shell-client-protocol.h
        DEPENDS ${RNL_XDG_SHELL_XML}
        COMMENT "wayland-scanner client-header xdg-shell"
        VERBATIM)

    add_custom_command(
        OUTPUT ${RNL_PROTOCOL_DIR}/xdg-shell-protocol.c
        COMMAND ${RNL_WAYLAND_SCANNER} private-code ${RNL_XDG_SHELL_XML}
                ${RNL_PROTOCOL_DIR}/xdg-shell-protocol.c
        DEPENDS ${RNL_XDG_SHELL_XML}
        COMMENT "wayland-scanner private-code xdg-shell"
        VERBATIM)

    add_library(rnl_xdg_shell STATIC
        ${RNL_PROTOCOL_DIR}/xdg-shell-protocol.c
        ${RNL_PROTOCOL_DIR}/xdg-shell-client-protocol.h)
    target_include_directories(rnl_xdg_shell PUBLIC ${RNL_PROTOCOL_DIR})
    target_link_libraries(rnl_xdg_shell PUBLIC PkgConfig::RNL_WAYLAND_CLIENT)

    rnl_add_text_input_protocol()

    add_custom_command(
        OUTPUT ${RNL_PROTOCOL_DIR}/presentation-time-client-protocol.h
        COMMAND ${RNL_WAYLAND_SCANNER} client-header ${RNL_PRESENTATION_TIME_XML}
                ${RNL_PROTOCOL_DIR}/presentation-time-client-protocol.h
        DEPENDS ${RNL_PRESENTATION_TIME_XML}
        COMMENT "wayland-scanner client-header presentation-time"
        VERBATIM)

    add_custom_command(
        OUTPUT ${RNL_PROTOCOL_DIR}/presentation-time-protocol.c
        COMMAND ${RNL_WAYLAND_SCANNER} private-code ${RNL_PRESENTATION_TIME_XML}
                ${RNL_PROTOCOL_DIR}/presentation-time-protocol.c
        DEPENDS ${RNL_PRESENTATION_TIME_XML}
        COMMENT "wayland-scanner private-code presentation-time"
        VERBATIM)

    add_library(rnl_presentation_time STATIC
        ${RNL_PROTOCOL_DIR}/presentation-time-protocol.c
        ${RNL_PROTOCOL_DIR}/presentation-time-client-protocol.h)
    target_include_directories(rnl_presentation_time PUBLIC ${RNL_PROTOCOL_DIR})
    target_link_libraries(rnl_presentation_time PUBLIC PkgConfig::RNL_WAYLAND_CLIENT)

    add_custom_command(
        OUTPUT ${RNL_PROTOCOL_DIR}/xdg-decoration-unstable-v1-client-protocol.h
        COMMAND ${RNL_WAYLAND_SCANNER} client-header ${RNL_XDG_DECORATION_XML}
                ${RNL_PROTOCOL_DIR}/xdg-decoration-unstable-v1-client-protocol.h
        DEPENDS ${RNL_XDG_DECORATION_XML}
        COMMENT "wayland-scanner client-header xdg-decoration-unstable-v1"
        VERBATIM)

    add_custom_command(
        OUTPUT ${RNL_PROTOCOL_DIR}/xdg-decoration-unstable-v1-protocol.c
        COMMAND ${RNL_WAYLAND_SCANNER} private-code ${RNL_XDG_DECORATION_XML}
                ${RNL_PROTOCOL_DIR}/xdg-decoration-unstable-v1-protocol.c
        DEPENDS ${RNL_XDG_DECORATION_XML}
        COMMENT "wayland-scanner private-code xdg-decoration-unstable-v1"
        VERBATIM)

    add_library(rnl_xdg_decoration STATIC
        ${RNL_PROTOCOL_DIR}/xdg-decoration-unstable-v1-protocol.c
        ${RNL_PROTOCOL_DIR}/xdg-decoration-unstable-v1-client-protocol.h)
    target_include_directories(rnl_xdg_decoration PUBLIC ${RNL_PROTOCOL_DIR})
    target_link_libraries(rnl_xdg_decoration PUBLIC PkgConfig::RNL_WAYLAND_CLIENT rnl_xdg_shell)

    add_custom_command(
        OUTPUT ${RNL_PROTOCOL_DIR}/xdg-activation-v1-client-protocol.h
        COMMAND ${RNL_WAYLAND_SCANNER} client-header ${RNL_XDG_ACTIVATION_XML}
                ${RNL_PROTOCOL_DIR}/xdg-activation-v1-client-protocol.h
        DEPENDS ${RNL_XDG_ACTIVATION_XML}
        COMMENT "wayland-scanner client-header xdg-activation-v1"
        VERBATIM)

    add_custom_command(
        OUTPUT ${RNL_PROTOCOL_DIR}/xdg-activation-v1-protocol.c
        COMMAND ${RNL_WAYLAND_SCANNER} private-code ${RNL_XDG_ACTIVATION_XML}
                ${RNL_PROTOCOL_DIR}/xdg-activation-v1-protocol.c
        DEPENDS ${RNL_XDG_ACTIVATION_XML}
        COMMENT "wayland-scanner private-code xdg-activation-v1"
        VERBATIM)

    add_library(rnl_xdg_activation STATIC
        ${RNL_PROTOCOL_DIR}/xdg-activation-v1-protocol.c
        ${RNL_PROTOCOL_DIR}/xdg-activation-v1-client-protocol.h)
    target_include_directories(rnl_xdg_activation PUBLIC ${RNL_PROTOCOL_DIR})
    target_link_libraries(rnl_xdg_activation PUBLIC PkgConfig::RNL_WAYLAND_CLIENT)

    add_custom_command(
        OUTPUT ${RNL_PROTOCOL_DIR}/fractional-scale-v1-client-protocol.h
        COMMAND ${RNL_WAYLAND_SCANNER} client-header ${RNL_FRACTIONAL_SCALE_XML}
                ${RNL_PROTOCOL_DIR}/fractional-scale-v1-client-protocol.h
        DEPENDS ${RNL_FRACTIONAL_SCALE_XML}
        COMMENT "wayland-scanner client-header fractional-scale-v1"
        VERBATIM)

    add_custom_command(
        OUTPUT ${RNL_PROTOCOL_DIR}/fractional-scale-v1-protocol.c
        COMMAND ${RNL_WAYLAND_SCANNER} private-code ${RNL_FRACTIONAL_SCALE_XML}
                ${RNL_PROTOCOL_DIR}/fractional-scale-v1-protocol.c
        DEPENDS ${RNL_FRACTIONAL_SCALE_XML}
        COMMENT "wayland-scanner private-code fractional-scale-v1"
        VERBATIM)

    add_library(rnl_fractional_scale STATIC
        ${RNL_PROTOCOL_DIR}/fractional-scale-v1-protocol.c
        ${RNL_PROTOCOL_DIR}/fractional-scale-v1-client-protocol.h)
    target_include_directories(rnl_fractional_scale PUBLIC ${RNL_PROTOCOL_DIR})
    target_link_libraries(rnl_fractional_scale PUBLIC PkgConfig::RNL_WAYLAND_CLIENT)

    add_custom_command(
        OUTPUT ${RNL_PROTOCOL_DIR}/viewporter-client-protocol.h
        COMMAND ${RNL_WAYLAND_SCANNER} client-header ${RNL_VIEWPORTER_XML}
                ${RNL_PROTOCOL_DIR}/viewporter-client-protocol.h
        DEPENDS ${RNL_VIEWPORTER_XML}
        COMMENT "wayland-scanner client-header viewporter"
        VERBATIM)

    add_custom_command(
        OUTPUT ${RNL_PROTOCOL_DIR}/viewporter-protocol.c
        COMMAND ${RNL_WAYLAND_SCANNER} private-code ${RNL_VIEWPORTER_XML}
                ${RNL_PROTOCOL_DIR}/viewporter-protocol.c
        DEPENDS ${RNL_VIEWPORTER_XML}
        COMMENT "wayland-scanner private-code viewporter"
        VERBATIM)

    add_library(rnl_viewporter STATIC
        ${RNL_PROTOCOL_DIR}/viewporter-protocol.c
        ${RNL_PROTOCOL_DIR}/viewporter-client-protocol.h)
    target_include_directories(rnl_viewporter PUBLIC ${RNL_PROTOCOL_DIR})
    target_link_libraries(rnl_viewporter PUBLIC PkgConfig::RNL_WAYLAND_CLIENT)

    add_executable(rnl_window
        src/AutomationServer.cpp
        src/ClipboardTransfers.cpp
        src/GpuResourceInvalidation.cpp
        src/OutputScale.cpp
        src/RendererLadder.cpp
        src/SharedMemoryRasterRenderer.cpp
        src/SkiaVulkanRenderer.cpp
        src/SurfaceCommitGate.cpp
        src/SurfacePresentationPolicy.cpp
        src/TextInputClient.cpp
        src/TextInputSession.cpp
        src/TextInputV3State.cpp
        src/TitleBarPainter.cpp
        src/ToplevelState.cpp
        src/VulkanResultPolicy.cpp
        src/WaylandClipboard.cpp
        src/WaylandDispatchDiagnostics.cpp
        src/WaylandSeat.cpp
        src/WaylandSerialLedger.cpp
        src/WaylandWindow.cpp
        src/WindowControlSequence.cpp
        src/WindowDecorations.cpp
        src/WindowMain.cpp
        src/FrameClock.cpp
        src/ThermalSampler.cpp
        src/FrameJournal.cpp
        src/FrameTiming.cpp
        src/ResourceResolver.cpp
        src/StartupActivationToken.cpp
    src/WindowSession.cpp)

    # The XDG desktop portal colour-scheme source of #52. sd-bus rather than libdbus, GDBus or sdbus-c++: it is
    # the only client of the four whose loop can be pumped from an existing frame thread instead of owning one,
    # and it is one pkg-config module on every systemd host. Absent it, `Appearance` still answers — with
    # `kFallbackColorScheme` and `setColorScheme` overrides — which is the documented no-portal fallback.
    if(PkgConfig_FOUND)
        pkg_check_modules(RNL_SYSTEMD QUIET IMPORTED_TARGET libsystemd)
    endif()

    if(RNL_SYSTEMD_FOUND)
        target_sources(rnl_window PRIVATE src/AppearancePortal.cpp)
        target_compile_definitions(rnl_window PRIVATE RNL_ENABLE_APPEARANCE_PORTAL)
        target_link_libraries(rnl_window PRIVATE PkgConfig::RNL_SYSTEMD)

        # Single-instance activation (#363) shares the same sd-bus dependency, on the same libsystemd-or-nothing
        # terms: no session bus means no arbitration, and every launch is the primary instance. See
        # `SingleInstanceCoordinator`.
        target_sources(rnl_window PRIVATE src/SingleInstanceActivation.cpp src/SingleInstanceCoordinator.cpp)
        target_compile_definitions(rnl_window PRIVATE RNL_ENABLE_SINGLE_INSTANCE_ACTIVATION)

        # expo-secure-store's keyring (#270), the Secret Service on the same session bus. Without it every value
        # goes to the encrypted-file fallback `SecureStore` uses when the session has no Secret Service.
        target_sources(rnl_window PRIVATE src/SecretService.cpp)
        target_compile_definitions(rnl_window PRIVATE RNL_ENABLE_SECRET_SERVICE)

        # expo-notifications' local notifications (#274), through the daemon on the same session bus. Without it they
        # are delivered to the app and never shown, and permissions stay undetermined. rnl_fake_notifications is the
        # daemon the expo-notifications e2e runs on its private bus.
        target_sources(rnl_window PRIVATE src/FreedesktopNotifications.cpp)
        target_compile_definitions(rnl_window PRIVATE RNL_ENABLE_DESKTOP_NOTIFICATIONS)
        add_executable(rnl_fake_notifications tests/FakeNotificationDaemon.cpp tests/FakeNotificationDaemonMain.cpp)
        target_compile_options(rnl_fake_notifications PRIVATE -Wall -Wextra)
        target_link_libraries(rnl_fake_notifications PRIVATE PkgConfig::RNL_SYSTEMD)
        set_target_properties(rnl_fake_notifications PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

        # expo-sharing's portal (#744): OpenURI's chooser on the same session bus. Without it `isAvailableAsync`
        # answers false and `shareAsync` rejects.
        target_sources(rnl_window PRIVATE src/OpenUriPortal.cpp)
        target_compile_definitions(rnl_window PRIVATE RNL_ENABLE_OPEN_URI_PORTAL)

        # expo-document-picker's chooser (#650), FileChooser on the same session bus. Without it `getDocumentAsync`
        # rejects. rnl_fake_portal is the chooser its e2e runs on its private bus.
        target_sources(rnl_window PRIVATE src/FileChooserPortal.cpp)
        target_compile_definitions(rnl_window PRIVATE RNL_ENABLE_FILE_CHOOSER_PORTAL)
        add_executable(rnl_fake_portal tests/FakeFileChooser.cpp tests/FakeFileChooserMain.cpp)
        target_compile_options(rnl_fake_portal PRIVATE -Wall -Wextra)
        target_link_libraries(rnl_fake_portal PRIVATE PkgConfig::RNL_SYSTEMD)
        set_target_properties(rnl_fake_portal PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    else()
        message(WARNING
            "libsystemd is unavailable; the appearance portal, single-instance activation, the keyring, notifications, sharing and the document picker are disabled")
    endif()
    target_compile_options(rnl_window PRIVATE -Wall -Wextra)
    target_include_directories(rnl_window PRIVATE src)

    # The Tracy profiler (#20, owner-approved): off by default, so a normal build fetches and links nothing and
    # FrameProfiling.h compiles every zone away. On, rnl_window names its frame phases and marks each frame for a
    # Tracy viewer to capture. Pinned to v0.14.1 by commit, like every other fetched dependency.
    option(RNL_ENABLE_TRACY "Link the Tracy profiler client into rnl_window" OFF)

    if(RNL_ENABLE_TRACY)
        FetchContent_Declare(tracy
            GIT_REPOSITORY https://github.com/wolfpld/tracy.git
            GIT_TAG 30997d5ca6bb632cc10807a1da8a6d3de0aeeb3c)
        # TracyClient compiles as a no-op unless its own TRACY_ENABLE is on, and it came up off in this configure.
        set(TRACY_ENABLE ON CACHE BOOL "Compile the Tracy client in rather than as no-ops" FORCE)
        FetchContent_MakeAvailable(tracy)
        target_link_libraries(rnl_window PRIVATE Tracy::TracyClient)
    endif()
    # libskia.a is a single static archive built against system freetype and fontconfig, so those two
    # have to follow it on the link line rather than travel as usage requirements of the archive.
    target_link_libraries(rnl_window
        PRIVATE
            rnl_react_core
            rnl_scene_painter
            rnl_xdg_shell
            rnl_xdg_activation
            rnl_xdg_decoration
            rnl_text_input
            rnl_presentation_time
            rnl_fractional_scale
            rnl_viewporter
            rnl_skia
            Vulkan::Vulkan
            PkgConfig::RNL_XKBCOMMON
            PkgConfig::RNL_FREETYPE
            PkgConfig::RNL_FONTCONFIG
            Threads::Threads
            ${CMAKE_DL_LIBS})
    # The drawn title bar's text resolves from the same pinned family the scene's text does, so the bar in a
    # golden is the same face on every machine. An absolute path for the reason the text pipeline's copy of this
    # definition is one: there is no asset packaging yet.
    target_compile_definitions(rnl_window
        PRIVATE "RNL_BUNDLED_FONT_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/fonts\"")
    # `$ORIGIN` first, so a packed copy finds the Hermes and JSI shared objects shipped beside it (#626); CMake
    # appends the build tree's own directories after it.
    set_target_properties(rnl_window PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin
                                                BUILD_RPATH "\$ORIGIN")

    # Neither virtual-input protocol is part of wayland-protocols, and Ubuntu ships no wlr-protocols package, so
    # both XML files are vendored under protocols/ from wlroots 0.17.4 — the wlroots the CI compositor (cage)
    # links against. See *E2E driver (#7)* in docs/cpp-toolchain.md.
    set(RNL_VIRTUAL_POINTER_XML ${CMAKE_CURRENT_SOURCE_DIR}/protocols/wlr-virtual-pointer-unstable-v1.xml)
    set(RNL_VIRTUAL_KEYBOARD_XML ${CMAKE_CURRENT_SOURCE_DIR}/protocols/virtual-keyboard-unstable-v1.xml)

    add_custom_command(
        OUTPUT ${RNL_PROTOCOL_DIR}/wlr-virtual-pointer-unstable-v1-client-protocol.h
        COMMAND ${RNL_WAYLAND_SCANNER} client-header ${RNL_VIRTUAL_POINTER_XML}
                ${RNL_PROTOCOL_DIR}/wlr-virtual-pointer-unstable-v1-client-protocol.h
        DEPENDS ${RNL_VIRTUAL_POINTER_XML}
        COMMENT "wayland-scanner client-header wlr-virtual-pointer-unstable-v1"
        VERBATIM)

    add_custom_command(
        OUTPUT ${RNL_PROTOCOL_DIR}/wlr-virtual-pointer-unstable-v1-protocol.c
        COMMAND ${RNL_WAYLAND_SCANNER} private-code ${RNL_VIRTUAL_POINTER_XML}
                ${RNL_PROTOCOL_DIR}/wlr-virtual-pointer-unstable-v1-protocol.c
        DEPENDS ${RNL_VIRTUAL_POINTER_XML}
        COMMENT "wayland-scanner private-code wlr-virtual-pointer-unstable-v1"
        VERBATIM)

    add_custom_command(
        OUTPUT ${RNL_PROTOCOL_DIR}/virtual-keyboard-unstable-v1-client-protocol.h
        COMMAND ${RNL_WAYLAND_SCANNER} client-header ${RNL_VIRTUAL_KEYBOARD_XML}
                ${RNL_PROTOCOL_DIR}/virtual-keyboard-unstable-v1-client-protocol.h
        DEPENDS ${RNL_VIRTUAL_KEYBOARD_XML}
        COMMENT "wayland-scanner client-header virtual-keyboard-unstable-v1"
        VERBATIM)

    add_custom_command(
        OUTPUT ${RNL_PROTOCOL_DIR}/virtual-keyboard-unstable-v1-protocol.c
        COMMAND ${RNL_WAYLAND_SCANNER} private-code ${RNL_VIRTUAL_KEYBOARD_XML}
                ${RNL_PROTOCOL_DIR}/virtual-keyboard-unstable-v1-protocol.c
        DEPENDS ${RNL_VIRTUAL_KEYBOARD_XML}
        COMMENT "wayland-scanner private-code virtual-keyboard-unstable-v1"
        VERBATIM)

    add_library(rnl_virtual_input STATIC
        ${RNL_PROTOCOL_DIR}/wlr-virtual-pointer-unstable-v1-protocol.c
        ${RNL_PROTOCOL_DIR}/wlr-virtual-pointer-unstable-v1-client-protocol.h
        ${RNL_PROTOCOL_DIR}/virtual-keyboard-unstable-v1-protocol.c
        ${RNL_PROTOCOL_DIR}/virtual-keyboard-unstable-v1-client-protocol.h)
    target_include_directories(rnl_virtual_input PUBLIC ${RNL_PROTOCOL_DIR})
    target_link_libraries(rnl_virtual_input PUBLIC PkgConfig::RNL_WAYLAND_CLIENT)

    # The e2e driver's input half: a Wayland client that owns no window, so it needs neither Vulkan nor Skia.
    add_executable(rnl_inject src/InputInjector.cpp)
    target_compile_options(rnl_inject PRIVATE -Wall -Wextra)
    target_link_libraries(rnl_inject PRIVATE rnl_virtual_input PkgConfig::RNL_XKBCOMMON)
    set_target_properties(rnl_inject PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
endif()

# ---------------------------------------------------------------------------
# rnl_worklets (#134)
#
# react-native-worklets' shared C++, compiled from the installed package rather than a vendored copy: the version
# is pinned by the workspace catalog, exactly as scripts/vendor.lock.json pins React Native, and Reanimated 4.7
# requires worklets 0.13.x. Common/cpp needs one platform file, the PlatformLogger in src/. The version and the
# static feature flags are read from the package's own package.json and src/featureFlags/staticFlags.json, the
# same two files its podspec reads, so a bump cannot leave a stale define behind. Its networking compiles but is
# installed only in Bundle Mode, which is off on Linux, so the host gives it no NetworkingBackend.
# ---------------------------------------------------------------------------

if(NOT EXISTS ${RNL_WORKLETS_DIR}/Common/cpp/worklets)
    message(FATAL_ERROR "react-native-worklets is not installed. Run: bun install")
endif()

file(READ ${RNL_WORKLETS_DIR}/package.json RNL_WORKLETS_PACKAGE_JSON)
string(JSON RNL_WORKLETS_VERSION GET ${RNL_WORKLETS_PACKAGE_JSON} version)
# Software Mansion's static feature flags, as their build scripts serialize staticFlags.json: "[NAME:true]…".
function(rnl_static_feature_flags static_flags_file output_variable)
    file(READ ${static_flags_file} static_flags)
    string(JSON flag_count LENGTH ${static_flags})
    math(EXPR last_flag "${flag_count} - 1")
    set(feature_flags "")

    foreach(flag_index RANGE ${last_flag})
        string(JSON flag_name MEMBER ${static_flags} ${flag_index})
        string(JSON flag_value GET ${static_flags} ${flag_name})

        if(flag_value)
            string(APPEND feature_flags "[${flag_name}:true]")
        else()
            string(APPEND feature_flags "[${flag_name}:false]")
        endif()
    endforeach()

    set(${output_variable} "${feature_flags}" PARENT_SCOPE)
endfunction()

rnl_static_feature_flags(${RNL_WORKLETS_DIR}/src/featureFlags/staticFlags.json RNL_WORKLETS_FEATURE_FLAGS)

file(GLOB_RECURSE RNL_WORKLETS_SOURCES CONFIGURE_DEPENDS ${RNL_WORKLETS_DIR}/Common/cpp/worklets/*.cpp)
add_library(rnl_worklets OBJECT ${RNL_WORKLETS_SOURCES} src/LinuxUIScheduler.cpp src/WorkletsModule.cpp
    src/WorkletsPlatformLogger.cpp)
target_include_directories(rnl_worklets PUBLIC ${RNL_WORKLETS_DIR}/Common/cpp)
target_precompile_headers(rnl_worklets PRIVATE src/WorkletsLinuxPrefix.h)
target_compile_definitions(rnl_worklets
    PRIVATE WORKLETS_VERSION=${RNL_WORKLETS_VERSION}
    PUBLIC "WORKLETS_FEATURE_FLAGS=${RNL_WORKLETS_FEATURE_FLAGS}")
target_compile_reactnative_options(rnl_worklets PRIVATE)
target_link_libraries(rnl_worklets PUBLIC hermesvm jsi folly_runtime ${RNL_REACT_COMMON_TARGETS})
# #136: the WorkletsModule host is registered by TurboModuleRegistry, so the core library carries worklets.
target_link_libraries(rnl_react_core PUBLIC rnl_worklets)

# ---------------------------------------------------------------------------
# rnl_reanimated (#139)
#
# react-native-reanimated's shared C++, compiled from the vendored packages/reanimated/upstream with its patch queue
# applied, plus our PlatformDepMethodsHolder and ReanimatedModule host. Linux defines neither ANDROID nor __APPLE__,
# so building this target on every PR is the compile-only guard of #139: an upstream bump that adds a two-way
# platform #ifdef fails here.
# The version and the static feature flags come from the vendored package.json and staticFlags.json, and the React
# Native version from scripts/vendor.lock.json, because Common/cpp gates the animation backend on it.
# ---------------------------------------------------------------------------

set(RNL_REANIMATED_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../reanimated/upstream/packages/react-native-reanimated)
file(READ ${RNL_REANIMATED_DIR}/package.json RNL_REANIMATED_PACKAGE_JSON)
string(JSON RNL_REANIMATED_VERSION GET ${RNL_REANIMATED_PACKAGE_JSON} version)
rnl_static_feature_flags(${RNL_REANIMATED_DIR}/src/featureFlags/staticFlags.json RNL_REANIMATED_FEATURE_FLAGS)
# #140: Reanimated rides React Native's shared animation backend. An app opts in through its package.json upstream;
# on Linux it is the platform's choice, and ReanimatedModule.cpp static_asserts it.
string(REPLACE "[USE_ANIMATION_BACKEND:false]" "[USE_ANIMATION_BACKEND:true]" RNL_REANIMATED_FEATURE_FLAGS
    "${RNL_REANIMATED_FEATURE_FLAGS}")
file(READ ${CMAKE_SOURCE_DIR}/scripts/vendor.lock.json RNL_REANIMATED_VENDOR_LOCK)
string(JSON RNL_REANIMATED_REACT_NATIVE_TAG GET "${RNL_REANIMATED_VENDOR_LOCK}" tag)
string(REGEX MATCH "^v0\\.([0-9]+)\\.([0-9]+)" rnl_react_native_version_match ${RNL_REANIMATED_REACT_NATIVE_TAG})

# Layout animations include the shared-transition boundary's codegen props, generated from the vendored spec.
set(RNL_REANIMATED_CODEGEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/reanimated-codegen)
set(RNL_REANIMATED_PROPS_DIR ${RNL_REANIMATED_CODEGEN_DIR}/react/renderer/components/rnreanimated)
set(RNL_REANIMATED_BOUNDARY_SPEC ${RNL_REANIMATED_DIR}/src/specs/SharedTransitionBoundaryNativeComponent.ts)
find_program(RNL_NODE node REQUIRED)
add_custom_command(
    OUTPUT ${RNL_REANIMATED_PROPS_DIR}/Props.h ${RNL_REANIMATED_PROPS_DIR}/Props.cpp
    COMMAND ${RNL_NODE} ${CMAKE_SOURCE_DIR}/scripts/codegen-spec.ts
        ${RNL_REANIMATED_BOUNDARY_SPEC} rnreanimated ${RNL_REANIMATED_CODEGEN_DIR} componentsIOS
    DEPENDS ${CMAKE_SOURCE_DIR}/scripts/codegen-spec.ts ${RNL_REANIMATED_BOUNDARY_SPEC}
    COMMENT "Generating Reanimated's rnreanimated component props"
    VERBATIM)

file(GLOB_RECURSE RNL_REANIMATED_SOURCES CONFIGURE_DEPENDS ${RNL_REANIMATED_DIR}/Common/cpp/reanimated/*.cpp)
add_library(rnl_reanimated OBJECT ${RNL_REANIMATED_SOURCES} ${RNL_REANIMATED_PROPS_DIR}/Props.h
    ${RNL_REANIMATED_PROPS_DIR}/Props.cpp src/ReanimatedModule.cpp src/ReanimatedPlatform.cpp)
target_include_directories(rnl_reanimated PUBLIC ${RNL_REANIMATED_DIR}/Common/cpp ${RNL_REANIMATED_CODEGEN_DIR})
target_precompile_headers(rnl_reanimated PRIVATE src/WorkletsLinuxPrefix.h)
target_compile_definitions(rnl_reanimated
    PRIVATE REANIMATED_VERSION=${RNL_REANIMATED_VERSION}
    PUBLIC "REANIMATED_FEATURE_FLAGS=${RNL_REANIMATED_FEATURE_FLAGS}"
        REACT_NATIVE_VERSION_MINOR=${CMAKE_MATCH_1} REACT_NATIVE_VERSION_PATCH=${CMAKE_MATCH_2})
target_compile_reactnative_options(rnl_reanimated PRIVATE)
target_link_libraries(rnl_reanimated PUBLIC rnl_worklets)
# #140: the ReanimatedModule host is registered by TurboModuleRegistry, so the core library carries Reanimated.
target_link_libraries(rnl_react_core PUBLIC rnl_reanimated)

# ---------------------------------------------------------------------------
# Autolinking (#147)
#
# RNL_AUTOLINKING_CMAKE names the file scripts/autolink.ts generates from the autolinking verdicts of #146. It adds
# each linked library's own CMakeLists unchanged, so the three target names a `cpp-library` already links have to
# exist first: jsi, react_codegen_<Name>Spec (defined by the generated file) and `reactnative`, which is this
# platform's React Native umbrella. The generated registration source is compiled into each host executable.
# ---------------------------------------------------------------------------

set(RNL_AUTOLINKING_CMAKE "" CACHE FILEPATH "The rnl_autolinking.cmake scripts/autolink.ts generated, or empty")

if(RNL_AUTOLINKING_CMAKE)
    add_library(reactnative INTERFACE)
    target_link_libraries(reactnative INTERFACE rnl_react_core)
    include(${RNL_AUTOLINKING_CMAKE})
    if(TARGET react_codegen_RNShareSpec)
        set_property(SOURCE src/TurboModuleRegistry.cpp APPEND PROPERTY COMPILE_DEFINITIONS RNL_HAS_SHARE)
    endif()
    if(TARGET react_codegen_rnsvg)
        target_compile_definitions(rnl_react_core PRIVATE RNL_HAS_SVG)
        target_link_libraries(rnl_react_core PRIVATE react_codegen_rnsvg)
    endif()

    # The file an unregistered component's warning names (#56).
    target_compile_definitions(rnl_react_core PRIVATE "RNL_AUTOLINKING_SOURCE=\"${RNL_AUTOLINKING_SOURCES}\"")

    foreach(host hello_react rnl_window)
        if(TARGET ${host})
            target_sources(${host} PRIVATE ${RNL_AUTOLINKING_SOURCES})
            target_link_libraries(${host} PRIVATE ${RNL_AUTOLINKED_TARGETS})
        endif()
    endforeach()
endif()

if(RNL_NITRO_ROOT)
    rnl_add_nitro("${RNL_NITRO_ROOT}/cpp")
    target_sources(rnl_react_core PRIVATE src/NitroPlatform.cpp)
    target_compile_definitions(rnl_react_core PRIVATE RNL_ENABLE_NITRO)
    target_link_libraries(rnl_react_core PRIVATE NitroModules)
endif()

if(RNL_UNISTYLES_ROOT)
    set(RNL_UNISTYLES_CXX "${RNL_UNISTYLES_ROOT}/cxx")
    set(RNL_UNISTYLES_SHARED "${RNL_UNISTYLES_ROOT}/nitrogen/generated/shared/c++")
    file(GLOB RNL_UNISTYLES_SOURCES CONFIGURE_DEPENDS "${RNL_UNISTYLES_CXX}/*/*.cpp" "${RNL_UNISTYLES_SHARED}/*.cpp")
    add_library(rnl_unistyles OBJECT ${RNL_UNISTYLES_SOURCES} src/unistyles/Unistyles.cpp)
    target_include_directories(rnl_unistyles PRIVATE src/unistyles src "${RNL_UNISTYLES_SHARED}"
        "${RNL_UNISTYLES_CXX}/common" "${RNL_UNISTYLES_CXX}/converters" "${RNL_UNISTYLES_CXX}/core"
        "${RNL_UNISTYLES_CXX}/hybridObjects" "${RNL_UNISTYLES_CXX}/parser" "${RNL_UNISTYLES_CXX}/shadowTree")
    target_link_libraries(rnl_unistyles PRIVATE NitroModules rnl_jsidynamic ${RNL_REACT_COMMON_TARGETS})
    target_compile_definitions(rnl_react_core PRIVATE RNL_ENABLE_UNISTYLES)
    target_link_libraries(rnl_react_core PRIVATE rnl_unistyles)
endif()

if(RNL_OP_SQLITE_ROOT)
    set(RNL_OP_SQLITE_CPP "${RNL_OP_SQLITE_ROOT}/cpp")
    set(RNL_OP_SQLITE_SOURCES
        src/OpSQLiteModule.cpp
        "${RNL_OP_SQLITE_CPP}/OPBridge.cpp"
        "${RNL_OP_SQLITE_CPP}/OPDatabase.cpp"
        "${RNL_OP_SQLITE_CPP}/OPDumbHostObject.cpp"
        "${RNL_OP_SQLITE_CPP}/OPPreparedStatementHostObject.cpp"
        "${RNL_OP_SQLITE_CPP}/OPSmartHostObject.cpp"
        "${RNL_OP_SQLITE_CPP}/OPSqlite.cpp"
        "${RNL_OP_SQLITE_CPP}/OPThreadPool.cpp"
        "${RNL_OP_SQLITE_CPP}/OPUtils.cpp")
    # Keep upstream's amalgamation header out of angle-bracket SQLite includes.
    set(RNL_OP_SQLITE_COMPILE_OPTIONS
        "-iquote${RNL_OP_SQLITE_CPP}" -include "${CMAKE_CURRENT_SOURCE_DIR}/src/OpSQLiteCompat.h")
    set_source_files_properties(${RNL_OP_SQLITE_SOURCES} PROPERTIES
        COMPILE_OPTIONS "${RNL_OP_SQLITE_COMPILE_OPTIONS}")
    target_sources(rnl_react_core PRIVATE ${RNL_OP_SQLITE_SOURCES})
    set_source_files_properties("${RNL_OP_SQLITE_CPP}/OPBridge.cpp" PROPERTIES
        COMPILE_DEFINITIONS OP_SQLITE_USE_PHONE_VERSION)
    target_compile_definitions(rnl_react_core PRIVATE RNL_ENABLE_OP_SQLITE)
endif()

if(RNL_AUDIO_API_ROOT)
    set(RNL_AUDIO_API_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/patches/react-native-audio-api.patch")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${RNL_AUDIO_API_ROOT}/package.json" "${RNL_AUDIO_API_PATCH}")
    file(READ "${RNL_AUDIO_API_ROOT}/package.json" RNL_AUDIO_API_PACKAGE_JSON)
    string(JSON RNL_AUDIO_API_VERSION GET "${RNL_AUDIO_API_PACKAGE_JSON}" version)
    if(NOT RNL_AUDIO_API_VERSION STREQUAL "1.0.1")
        message(FATAL_ERROR "Linux requires react-native-audio-api 1.0.1, found ${RNL_AUDIO_API_VERSION}")
    endif()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(RNL_PIPEWIRE REQUIRED IMPORTED_TARGET libpipewire-0.3>=0.3.50)
    pkg_check_modules(RNL_FDK_AAC IMPORTED_TARGET fdk-aac>=2.0.0)
    if(NOT RNL_FDK_AAC_FOUND)
        message(FATAL_ERROR "react-native-audio-api needs fdk-aac 2.0 or newer: libfdk-aac-dev on Debian and Ubuntu, "
            "libfdk-aac on Arch, fdk-aac-free-devel on Fedora")
    endif()
    # The package's miniaudio 0.11.21 keeps an MP3 encoder's padding in the sound.
    file(DOWNLOAD https://raw.githubusercontent.com/mackron/miniaudio/0.11.26/miniaudio.h
        "${CMAKE_CURRENT_BINARY_DIR}/miniaudio/miniaudio.h"
        EXPECTED_HASH SHA256=6b376c7fbb1352ba1e0e432ab66069b335ea9405e45cb6c30b97ef0f3c9c3e0e)

    set(RNL_AUDIO_API_CPP "${CMAKE_CURRENT_BINARY_DIR}/react-native-audio-api/cpp")
    file(REMOVE_RECURSE "${RNL_AUDIO_API_CPP}")
    file(COPY "${RNL_AUDIO_API_ROOT}/common/cpp/" DESTINATION "${RNL_AUDIO_API_CPP}")
    execute_process(COMMAND patch --batch --forward --fuzz=0 -p1 -i "${RNL_AUDIO_API_PATCH}"
        WORKING_DIRECTORY "${RNL_AUDIO_API_CPP}" COMMAND_ERROR_IS_FATAL ANY)
    file(COPY "${CMAKE_CURRENT_BINARY_DIR}/miniaudio/miniaudio.h" DESTINATION "${RNL_AUDIO_API_CPP}/audioapi/libs/miniaudio")

    # FFmpeg, Opus and Vorbis are binaries the package downloads for phones. AudioThreadGuard replaces the global
    # operator new, which only its own test may do. React Native's targets pass C++ flags on, so the C FFT stands alone.
    file(GLOB_RECURSE RNL_AUDIO_API_SOURCES "${RNL_AUDIO_API_CPP}/audioapi/*.cpp")
    list(FILTER RNL_AUDIO_API_SOURCES EXCLUDE REGEX "/(FfmpegDecoder|AudioThreadGuard)\\.cpp$")
    add_library(rnl_audio_fft OBJECT
        "${RNL_AUDIO_API_CPP}/audioapi/libs/pffft/pffft.c" "${RNL_AUDIO_API_CPP}/audioapi/dsp/r8brain/fft/pffft_double.c")
    target_include_directories(rnl_audio_fft SYSTEM PUBLIC "${RNL_AUDIO_API_CPP}")
    target_compile_options(rnl_audio_fft PRIVATE -w)
    add_library(rnl_audio_api OBJECT ${RNL_AUDIO_API_SOURCES})
    target_compile_definitions(rnl_audio_api PUBLIC RN_AUDIO_API_STATIC_EXTERNAL_LIBS_DISABLED=1
        PRIVATE MA_NO_LIBOPUS=1 MA_NO_LIBVORBIS=1 $<$<STREQUAL:${CMAKE_SYSTEM_PROCESSOR},x86_64>:HAVE_X86_SSE2=1>)
    target_compile_options(rnl_audio_api PRIVATE -w -fexceptions -frtti)
    target_include_directories(rnl_audio_api PRIVATE src)
    target_link_libraries(rnl_audio_api PUBLIC callinvoker jsi rnl_audio_fft)

    target_sources(rnl_react_core PRIVATE src/AudioApiDecoder.cpp src/AudioApiModule.cpp src/AudioApiMp4.cpp
        src/AudioApiPipeWire.cpp src/AudioApiPlayer.cpp src/AudioApiResampler.cpp)
    target_compile_definitions(rnl_react_core PRIVATE RNL_ENABLE_AUDIO_API)
    target_link_libraries(rnl_react_core PRIVATE rnl_audio_api rnl_audio_fft PkgConfig::RNL_FDK_AAC
        PkgConfig::RNL_PIPEWIRE)
endif()

if(RNL_WEBGPU_ROOT)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64" OR NOT TARGET rnl_skia)
        message(FATAL_ERROR "react-native-webgpu requires Linux x86_64 with Skia")
    endif()
    if(NOT TARGET react_codegen_RNWgpuViewSpec)
        message(FATAL_ERROR "react-native-webgpu needs codegen for RNWgpuViewSpec. Run scripts/autolink.ts again.")
    endif()

    set(RNL_WEBGPU_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/patches/react-native-webgpu.patch")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${RNL_WEBGPU_ROOT}/package.json" "${RNL_WEBGPU_PATCH}")
    file(READ "${RNL_WEBGPU_ROOT}/package.json" RNL_WEBGPU_PACKAGE_JSON)
    string(JSON RNL_WEBGPU_VERSION GET "${RNL_WEBGPU_PACKAGE_JSON}" version)
    if(NOT RNL_WEBGPU_VERSION STREQUAL "0.23.0")
        message(FATAL_ERROR "Linux requires react-native-webgpu 0.23.0, found ${RNL_WEBGPU_VERSION}")
    endif()

    set(RNL_WEBGPU_CPP "${CMAKE_CURRENT_BINARY_DIR}/react-native-webgpu/cpp")
    file(REMOVE_RECURSE "${RNL_WEBGPU_CPP}")
    file(COPY "${RNL_WEBGPU_ROOT}/cpp/" DESTINATION "${RNL_WEBGPU_CPP}")
    execute_process(COMMAND patch --batch --forward --fuzz=0 -p1 -i "${RNL_WEBGPU_PATCH}"
        WORKING_DIRECTORY "${RNL_WEBGPU_CPP}" COMMAND_ERROR_IS_FATAL ANY)

    FetchContent_Declare(dawn
        URL https://github.com/google/dawn/releases/download/v20261023.194543/Dawn-1716e88cc9e58398fab5d4473f7f2e858667b677-ubuntu-latest-Release.tar.gz
        URL_HASH SHA256=bef250fdfbd078ffc22ffc9a756b66b190e2b04121c0f6df216e7905395bc45b)
    FetchContent_MakeAvailable(dawn)

    file(GLOB_RECURSE RNL_WEBGPU_SOURCES "${RNL_WEBGPU_CPP}/jsi/*.cpp" "${RNL_WEBGPU_CPP}/rnwgpu/*.cpp")
    target_sources(rnl_react_core PRIVATE ${RNL_WEBGPU_SOURCES} src/WebGPUReadback.cpp src/WebGPUModule.cpp)
    target_compile_definitions(rnl_react_core PRIVATE RNL_ENABLE_WEBGPU)
    if(TARGET rnl_window)
        target_compile_definitions(rnl_react_core PRIVATE RNL_ENABLE_WEBGPU_SHARING)
        target_compile_definitions(rnl_window PRIVATE RNL_ENABLE_WEBGPU_SHARING)
        target_sources(rnl_react_core PRIVATE src/WebGPUSharedImage.cpp)
        target_link_libraries(rnl_react_core PRIVATE Vulkan::Vulkan)
    endif()
    target_include_directories(rnl_react_core SYSTEM PRIVATE
        "${RNL_WEBGPU_CPP}" "${RNL_WEBGPU_CPP}/jsi" "${RNL_WEBGPU_CPP}/rnwgpu"
        "${RNL_WEBGPU_CPP}/rnwgpu/api" "${RNL_WEBGPU_CPP}/rnwgpu/api/descriptors" "${dawn_SOURCE_DIR}/include")
    target_link_libraries(rnl_react_core PRIVATE rnl_skia react_codegen_RNWgpuViewSpec
        "${dawn_SOURCE_DIR}/lib64/libwebgpu_dawn.a" ${CMAKE_DL_LIBS} Threads::Threads rt)
endif()

# The upstream suites that construct a real Hermes runtime live in their own binary in this configure, because
# they cannot live in the Hermes-free one. See packages/core/tests/hermes/CMakeLists.txt and
# docs/cpp-toolchain.md.
add_subdirectory(tests/hermes)
