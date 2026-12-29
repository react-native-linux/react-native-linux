#include "OnJavaScriptThread.h"
#include "WindowDecorations.h"

#include <cxxreact/JSBigString.h>
#include <gtest/gtest.h>
#include <memory>

namespace react_native_linux {
namespace {

TEST(SafeAreaContextTest, InitialWindowMetricsExcludeClientDecorationsBeforeTheFirstMount) {
    const auto content = contentExtentOf(DecorationMode::Client, false, {}, 973, 673);
    ReactHost host;
    host.dimensions()->configure(content.width, content.height, 1.5);
    host.loadScript(std::make_unique<facebook::react::JSBigStdString>(R"JAVASCRIPT(
const metrics = globalThis.nativeModuleProxy.RNCSafeAreaContext?.getConstants().initialWindowMetrics;
const edges = value => [value.top, value.right, value.bottom, value.left];
globalThis.result = metrics ? JSON.stringify([
  metrics.frame.x, metrics.frame.y, metrics.frame.width, metrics.frame.height,
  edges(metrics.insets), edges(metrics.verticalCornerAdaptedInsets), edges(metrics.horizontalCornerAdaptedInsets),
]) : 'no initial metrics';
)JAVASCRIPT"),
                    "SafeAreaContextTest.js");

    EXPECT_EQ(awaitGlobalString(host, "result"), "[0,0,973,641,[0,0,0,0],[0,0,0,0],[0,0,0,0]]");
}

} // namespace
} // namespace react_native_linux
