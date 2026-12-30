#include "DocumentScanner.h"

#include "HermesJSRuntimeFactory.h"

#include <gtest/gtest.h>
#include <jsi/jsi.h>
#include <memory>

namespace react_native_linux {
namespace {

TEST(DocumentScannerTest, RejectsAnUnavailableScanWithoutReportingCancellation) {
    namespace jsi = facebook::jsi;
    const auto host = HermesJSRuntimeFactory{}.createJSRuntime(nullptr);
    auto& runtime = host->getRuntime();
    const auto scanner = std::make_shared<facebook::react::DocumentScanner>(nullptr);
    runtime.global().setProperty(runtime, "scan",
                                 scanner->get(runtime, jsi::PropNameID::forAscii(runtime, "scanDocument")));
    runtime.evaluateJavaScript(
        std::make_shared<jsi::StringBuffer>(
            "scan({maxNumDocuments:1}).catch(error => {globalThis.failure = error.code + ': ' + error.message;});"),
        "scan.js");
    runtime.drainMicrotasks();
    EXPECT_EQ(runtime.global().getProperty(runtime, "failure").getString(runtime).utf8(runtime),
              "ERR_UNAVAILABLE: DocumentScanner.scanDocument is not available on Linux");
}

} // namespace
} // namespace react_native_linux
