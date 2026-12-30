#pragma once

#include <ReactCommon/TurboModule.h>
#include <jsi/jsi.h>
#include <memory>
#include <utility>

namespace facebook::react {

/** #922. Reject on the JavaScript thread without opening a device or reporting a user cancellation. */
class DocumentScanner final : public TurboModule {
public:
    static constexpr const char* kModuleName = "DocumentScanner";

    explicit DocumentScanner(std::shared_ptr<CallInvoker> jsInvoker) : TurboModule(kModuleName, std::move(jsInvoker)) {
        methodMap_["scanDocument"] = {1, &scanDocument};
    }

private:
    static jsi::Value scanDocument(jsi::Runtime& runtime, TurboModule&, const jsi::Value*, size_t) {
        auto error =
            jsi::JSError(runtime, "DocumentScanner.scanDocument is not available on Linux").value().asObject(runtime);
        error.setProperty(runtime, "code", "ERR_UNAVAILABLE");
        const auto promise = runtime.global().getPropertyAsObject(runtime, "Promise");
        return promise.getPropertyAsFunction(runtime, "reject").callWithThis(runtime, promise, error);
    }
};

} // namespace facebook::react
