#include "ExpoDocumentPickerModule.h"

#include "ExpoFileSystem.h"

#include <ReactCommon/CallInvoker.h>
#include <ReactCommon/TurboModule.h>
#include <algorithm>
#include <cstddef>
#include <exception>
#include <jsi/jsi.h>
#include <utility>

#include <react/bridging/Bridging.h>
#include <react/bridging/Dynamic.h>
#include <react/bridging/Promise.h>

namespace react_native_linux {
namespace {

using facebook::jsi::Runtime;
using facebook::jsi::Value;
using facebook::react::TurboModule;

folly::dynamic assetOf(const PickedDocument& document) {
    folly::dynamic asset = folly::dynamic::object("uri", document.uri)("name", document.name)(
        "size", static_cast<std::int64_t>(document.size))("lastModified", document.lastModified);

    if (document.mimeType.has_value()) {
        asset["mimeType"] = document.mimeType.value();
    }

    return asset;
}

folly::dynamic pickResult(const DocumentPicking& picking, const FileChooserRequest& request,
                          const std::optional<std::filesystem::path>& copyInto) {
    const std::optional<std::vector<std::string>> uris = picking.choose(request, picking.stopping);

    if (!uris.has_value()) {
        return folly::dynamic::object("canceled", true)("assets", nullptr);
    }

    folly::dynamic assets = folly::dynamic::array;

    try {
        for (const std::string& uri : uris.value()) {
            assets.push_back(assetOf(pickedDocument(uri, copyInto, picking.mimeGlobs, picking.stopping)));
        }
    } catch (...) {
        if (copyInto.has_value()) {
            for (const folly::dynamic& asset : assets) {
                std::filesystem::remove(pathFromFileUri(asset["uri"].getString()));
            }
        }

        throw;
    }

    return folly::dynamic::object("canceled", false)("assets", std::move(assets));
}

/** A rejection with the `code` upstream's native modules give their errors. */
Value rejected(Runtime& runtime, const char* message, const char* code) {
    const facebook::jsi::Object error = facebook::jsi::JSError(runtime, message).value().asObject(runtime);
    const facebook::jsi::Object promise = runtime.global().getPropertyAsObject(runtime, "Promise");

    error.setProperty(runtime, "code", code);

    return promise.getPropertyAsFunction(runtime, "reject").callWithThis(runtime, promise, error);
}

/**
 * Threading contract: options are read on the JavaScript thread; the chooser and the copies run on
 * `DocumentPicking`'s worker, which settles the `AsyncPromise` back through the call invoker.
 */
class ExpoDocumentPickerModule final : public TurboModule {
public:
    ExpoDocumentPickerModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker, DocumentPicking& picking)
        : TurboModule("ExpoDocumentPicker", std::move(jsInvoker)), picking_(picking) {
        methodMap_["getDocumentAsync"] = {
            1, [](Runtime& runtime, TurboModule& turboModule, const Value* arguments, std::size_t count) {
                auto& module = static_cast<ExpoDocumentPickerModule&>(turboModule);

                return module.getDocument(runtime, count == 0 ? Value::undefined() : Value(runtime, arguments[0]));
            }};
    }

private:
    Value getDocument(Runtime& runtime, const Value& argument) {
        const facebook::jsi::Object options = argument.asObject(runtime);
        FileChooserRequest request{.multiple = options.getProperty(runtime, "multiple").asBool(),
                                   .mimeTypes = facebook::react::bridging::fromJs<std::vector<std::string>>(
                                       runtime, options.getProperty(runtime, "type"), jsInvoker_)};
        if (request.mimeTypes.empty()) {
            return rejected(runtime, "The 'type' argument must be a non-empty array.",
                            "ERR_DOCUMENT_PICKER_OPTIONS_EMPTY_LIST");
        }

        // Upstream's JavaScript sends `type` as a list, `*/*` by default, which filters nothing.
        if (std::ranges::find(request.mimeTypes, "*/*") != request.mimeTypes.end()) {
            request.mimeTypes.clear();
        }

        std::optional<std::filesystem::path> copyInto;

        if (options.getProperty(runtime, "copyToCacheDirectory").asBool()) {
            if (!picking_.cacheDirectory.has_value()) {
                return rejected(runtime, "This host has no cache directory to copy documents into.", "ERR_UNAVAILABLE");
            }

            copyInto = picking_.cacheDirectory.value() / "DocumentPicker";
        }

        if (picking_.isPicking.exchange(true)) {
            return rejected(runtime, "Different document picking in progress. Await other document picking first.",
                            "ERR_PICKING_IN_PROGRESS");
        }

        facebook::react::AsyncPromise<folly::dynamic> promise(runtime, jsInvoker_);
        Value promiseObject = promise.get(runtime);

        picking_.worker.post([promise = std::move(promise), request = std::move(request),
                              copyInto = std::move(copyInto), &picking = picking_]() mutable {
            try {
                folly::dynamic result = pickResult(picking, request, copyInto);

                picking.isPicking.store(false);
                promise.resolve(std::move(result));
            } catch (const std::exception& error) {
                picking.isPicking.store(false);
                promise.reject(facebook::react::Error(std::string("Failed to pick a document: ") + error.what()));
            }
        });

        return promiseObject;
    }

    DocumentPicking& picking_;
};

} // namespace

std::shared_ptr<TurboModule> makeExpoDocumentPickerModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker,
                                                          DocumentPicking& picking) {
    return std::make_shared<ExpoDocumentPickerModule>(std::move(jsInvoker), picking);
}

} // namespace react_native_linux
