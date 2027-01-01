#include "OnJavaScriptThread.h"
#include "ReactHost.h"

#include <cxxreact/JSBigString.h>
#include <gtest/gtest.h>
#include <hermes/hermes.h>
#include <jsi/jsi.h>
#include <memory>
#include <string>

namespace react_native_linux {
namespace {

// packages/core/assets/rnl-test-alpha.webp
constexpr char kPrelude[] = R"JS(
globalThis.nativeModuleProxy.WebGPUModule.install();
const picture = Uint8Array.from([
  0x52, 0x49, 0x46, 0x46, 0x40, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50,
  0x56, 0x50, 0x38, 0x4c, 0x34, 0x00, 0x00, 0x00, 0x2f, 0x03, 0x40, 0x00,
  0x10, 0x05, 0x41, 0xb6, 0xcd, 0x20, 0x86, 0x78, 0x88, 0xdb, 0x4f, 0x83,
  0x4c, 0xc0, 0x62, 0xeb, 0x2a, 0x89, 0xd0, 0x5e, 0x64, 0x02, 0x16, 0xdb,
  0xab, 0x7f, 0x10, 0x49, 0x54, 0x42, 0x90, 0x6d, 0xb3, 0x9b, 0x1d, 0x6d,
  0xe6, 0x0b, 0x4e, 0xa9, 0xf0, 0xbf, 0xc5, 0xa5, 0x65, 0x06, 0x03, 0x00
]);
const decode = (bytes, options) => RNWebGPU.createImageBitmap(bytes, options);
)JS";

void load(ReactHost& host, const std::string& body) {
    host.loadScript(std::make_unique<facebook::react::JSBigStdString>(kPrelude + body), "WebGPUImageBitmapTest.js");
}

std::string settle(const std::string& promise) {
    ReactHost host;

    load(host, promise + R"JS(.then(
  (bitmap) => { globalThis.outcome = bitmap.width + "x" + bitmap.height; },
  (error) => { globalThis.outcome = String(error.message); },
);)JS");

    return awaitGlobalString(host, "outcome");
}

TEST(WebGPUImageBitmapTest, ATypedArrayAndItsBufferDecode) {
    EXPECT_EQ(settle("decode(picture)"), "4x2");
    EXPECT_EQ(settle("decode(picture.buffer, { premultiplyAlpha: 'none' })"), "4x2");
}

TEST(WebGPUImageBitmapTest, ABrokenFileRejects) {
    const std::string message = "[webgpu] createImageBitmap could not decode the bytes as PNG, JPEG, GIF or WebP";

    EXPECT_EQ(settle("decode(picture.slice(0, 50))"), message);
    EXPECT_EQ(settle("decode(new Uint8Array(0))"), message);
}

TEST(WebGPUImageBitmapTest, TheHostCanGoWhilePicturesDecode) {
    ReactHost host;

    // One colour at 4096x4096, a lossless WebP of 28 bytes, so the host goes long before the last one is decoded.
    load(host, R"JS(
const large = Uint8Array.from([
  0x52, 0x49, 0x46, 0x46, 20, 0, 0, 0, 0x57, 0x45, 0x42, 0x50, 0x56, 0x50, 0x38, 0x4c, 8, 0, 0, 0,
  0x2f, 0xff, 0xcf, 0xff, 0x03, 0x88, 0x88, 0x08,
]);
globalThis.decoded = 0;
globalThis.rejected = 0;
for (let index = 0; index < 8; index += 1) {
  decode(large).then(() => { globalThis.decoded += 1; }, () => { globalThis.rejected += 1; });
}
globalThis.started = "yes";
)JS");

    EXPECT_EQ(awaitGlobalString(host, "started"), "yes");
    const auto count = [&host](const char* name) {
        return onJavaScriptThread<double>(host, [name](facebook::jsi::Runtime& runtime) {
            return runtime.global().getProperty(runtime, name).asNumber();
        });
    };

    EXPECT_LT(count("decoded"), 8);
    EXPECT_EQ(count("rejected"), 0);
}

TEST(WebGPUImageBitmapTest, AnotherRuntimeIsRefusedBeforeAPromiseIsMade) {
    ReactHost host;

    load(host, "globalThis.started = 'yes'; globalThis.boxed = __webgpuWorkletHelpers.box(RNWebGPU);");
    ASSERT_EQ(awaitGlobalString(host, "started"), "yes");

    const auto boxed =
        onJavaScriptThread<std::shared_ptr<facebook::jsi::HostObject>>(host, [](facebook::jsi::Runtime& runtime) {
            return runtime.global().getPropertyAsObject(runtime, "boxed").getHostObject(runtime);
        });
    const std::unique_ptr<facebook::jsi::Runtime> worklet = facebook::hermes::makeHermesRuntime();

    worklet->global().setProperty(*worklet, "boxed", facebook::jsi::Object::createFromHostObject(*worklet, boxed));

    const facebook::jsi::Value outcome = worklet->evaluateJavaScript(std::make_shared<facebook::jsi::StringBuffer>(R"JS(
try {
  boxed.unbox().createImageBitmap(new Uint8Array(8));
  "a promise";
} catch (error) {
  error.message;
}
)JS"),
                                                                     "worklet.js");

    EXPECT_EQ(outcome.asString(*worklet).utf8(*worklet), "[webgpu] createImageBitmap works on the main runtime only");
}

} // namespace
} // namespace react_native_linux
