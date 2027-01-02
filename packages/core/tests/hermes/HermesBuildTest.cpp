#include "HermesJSRuntimeFactory.h"

#include <chrono>
#include <future>
#include <gtest/gtest.h>
#include <jsi/instrumentation.h>
#include <jsi/jsi.h>
#include <memory>
#include <string>
#include <vector>

namespace react_native_linux {
namespace {

/**
 * #814: a Hermes built with `HERMES_SLOW_DEBUG` verifies its heap on every collection and ran T3 Code's development
 * bundle about 30 times slower, slow enough that its first screen mounted a minute after its first commit. The build
 * keeps those checks off in every configure; Hermes reports which ones it was compiled with.
 */
TEST(HermesBuildTest, ThePlatformRuntimeIsNotASlowDebugBuild) {
    const std::unique_ptr<facebook::react::JSRuntime> jsRuntime = HermesJSRuntimeFactory{}.createJSRuntime(nullptr);
    facebook::jsi::Runtime& runtime = jsRuntime->getRuntime();
    const std::string build = runtime
                                  .evaluateJavaScript(std::make_shared<facebook::jsi::StringBuffer>(
                                                          "HermesInternal.getRuntimeProperties().Build"),
                                                      "hermes-build-test.js")
                                  .getString(runtime)
                                  .utf8(runtime);

    EXPECT_NE(build, "SlowDebug");
}

/**
 * #1099: JSI lets any thread release a reference, as Hermes' finalizer thread does for the functions a host object
 * keeps. Without `patches/hermes.patch`, a release while the collector visits that reference aborts a Debug build.
 */
template <typename MakeReference> void collectWhileReleasing(MakeReference makeReference) {
    const std::unique_ptr<facebook::react::JSRuntime> jsRuntime = HermesJSRuntimeFactory{}.createJSRuntime(nullptr);
    facebook::jsi::Runtime& runtime = jsRuntime->getRuntime();

    for (int round = 0; round < 100; ++round) {
        std::vector<decltype(makeReference(runtime))> references;
        for (int index = 0; index < 1000; ++index) {
            references.push_back(makeReference(runtime));
        }
        const std::future<void> released = std::async(std::launch::async, [&references] { references.clear(); });
        do {
            runtime.instrumentation().collectGarbage("test");
        } while (released.wait_for(std::chrono::seconds(0)) != std::future_status::ready);
    }
}

TEST(HermesBuildTest, CollectsWhileAnotherThreadReleasesObjects) {
    collectWhileReleasing([](facebook::jsi::Runtime& runtime) { return facebook::jsi::Object(runtime); });
}

TEST(HermesBuildTest, CollectsWhileAnotherThreadReleasesWeakObjects) {
    collectWhileReleasing(
        [](facebook::jsi::Runtime& runtime) { return facebook::jsi::WeakObject(runtime, runtime.global()); });
}

} // namespace
} // namespace react_native_linux
