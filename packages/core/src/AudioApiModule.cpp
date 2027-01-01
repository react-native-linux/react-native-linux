#include "AudioApiModule.h"

#include "AudioApiPlayer.h"

#include <audioapi/AudioAPIModuleInstaller.h>
#include <audioapi/core/inputs/AudioRecorder.h>
#include <audioapi/events/AudioEventHandlerRegistry.h>
#include <folly/dynamic.h>
#include <stdexcept>
#include <string>
#include <utility>

#include <react/bridging/Bridging.h>
#include <react/bridging/Dynamic.h>
#include <react/bridging/Promise.h>

namespace react_native_linux {
namespace {

using facebook::jsi::Runtime;
using facebook::jsi::Value;
using facebook::react::TurboModule;
using folly::dynamic;

constexpr double kDefaultSampleRate = 48000;

Value nothing(Runtime&, TurboModule&, const Value*, size_t) { return Value::undefined(); }

} // namespace

template <auto answer> Value AudioApiModule::resolved(Runtime& runtime, TurboModule& module, const Value*, size_t) {
    facebook::react::AsyncPromise<dynamic> promise(runtime, static_cast<AudioApiModule&>(module).jsInvoker_);
    promise.resolve(answer());
    return promise.get(runtime);
}

Value AudioApiModule::unsupported(Runtime& runtime, TurboModule& module, const Value*, size_t) {
    facebook::react::AsyncPromise<dynamic> promise(runtime, static_cast<AudioApiModule&>(module).jsInvoker_);
    promise.reject(facebook::react::Error("[audio-api] this method is unsupported on react-native-linux"));
    return promise.get(runtime);
}

AudioApiModule::AudioApiModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker)
    : TurboModule("AudioAPIModule", std::move(jsInvoker)) {
    methodMap_["install"] = {0, [](Runtime& runtime, TurboModule& module, const Value*, size_t) {
                                 static_cast<AudioApiModule&>(module).install(runtime);
                                 return Value(true);
                             }};
    methodMap_["getDevicePreferredSampleRate"] = {
        0, [](Runtime&, TurboModule&, const Value*, size_t) { return Value(kDefaultSampleRate); }};
    methodMap_["isFfmpegEnabled"] = {0, [](Runtime&, TurboModule&, const Value*, size_t) { return Value(false); }};
    methodMap_["getSystemVolume"] = {0, [](Runtime&, TurboModule&, const Value*, size_t) { return Value(1); }};

    methodMap_["setSystemOptions"] = {2, nothing};
    methodMap_["disableSessionManagement"] = {0, nothing};
    methodMap_["observeAudioInterruptions"] = {2, nothing};
    methodMap_["activelyReclaimSession"] = {1, nothing};
    methodMap_["observeVolumeChanges"] = {1, nothing};

    constexpr auto null = [] { return dynamic(nullptr); };
    methodMap_["setAudioSessionActivity"] = {1, resolved<null>};
    methodMap_["setCommunicationDevice"] = {1, resolved<null>};
    methodMap_["getCommunicationDevice"] = {0, resolved<null>};
    methodMap_["isNotificationActive"] = {1, resolved<[] { return dynamic(false); }>};
    methodMap_["getDevicesInfo"] = {0, resolved<[] -> dynamic {
                                        return dynamic::object("availableInputs", dynamic::array())("availableOutputs",
                                                                                                    dynamic::array())(
                                            "currentInputs", dynamic::array())("currentOutputs", dynamic::array());
                                    }>};

    for (const char* permission : {"requestRecordingPermissions", "checkRecordingPermissions",
                                   "requestNotificationPermissions", "checkNotificationPermissions"}) {
        methodMap_[permission] = {0, resolved<[] { return dynamic("Denied"); }>};
    }

    constexpr auto noNotification = []() -> dynamic {
        return dynamic::object("success", false)("error", "react-native-linux shows no playback notification");
    };
    methodMap_["showNotification"] = {3, resolved<noNotification>};
    methodMap_["hideNotification"] = {1, resolved<noNotification>};

    methodMap_["setInputDevice"] = {1, unsupported};
    methodMap_["readAndroidReleaseAssetBytesAsBase64"] = {1, unsupported};
}

void AudioApiModule::install(Runtime& runtime) {
    if (events_ != nullptr) {
        return;
    }

    players_ = std::make_shared<AudioPlayers>(audioOutputFactory());
    AudioPlayers::setCurrent(players_);
    events_ = std::make_shared<audioapi::AudioEventHandlerRegistry>(&runtime, jsInvoker_);
    audioapi::AudioAPIModuleInstaller::injectJSIBindings(&runtime, jsInvoker_, events_);

    constexpr const char* factoryName = "createOfflineAudioContext";
    auto create = runtime.global().getPropertyAsFunction(runtime, factoryName).getHostFunction(runtime);
    runtime.global().setProperty(
        runtime, factoryName,
        facebook::jsi::Function::createFromHostFunction(
            runtime, facebook::jsi::PropNameID::forAscii(runtime, factoryName), 3,
            [create = std::move(create), contexts = offlineContexts_](Runtime& runtime, const Value& thisValue,
                                                                      const Value* arguments, size_t count) {
                Value context = create(runtime, thisValue, arguments, count);
                std::erase_if(*contexts, [](const auto& known) { return known.expired(); });
                contexts->push_back(std::static_pointer_cast<audioapi::OfflineAudioContext>(
                    context.getObject(runtime)
                        .getHostObject<audioapi::OfflineAudioContextHostObject>(runtime)
                        ->getContext()));
                return context;
            }));
}

void AudioApiModule::invalidate() noexcept {
    if (players_ != nullptr) {
        players_->shutdown();
    }
    for (const auto& known : *offlineContexts_) {
        if (const auto context = known.lock()) {
            context->shutdown();
        }
    }
    events_.reset();
}

} // namespace react_native_linux

namespace audioapi {

std::shared_ptr<AudioRecorder> createPlatformAudioRecorder(const std::shared_ptr<IAudioEventHandlerRegistry>&,
                                                           const AudioRecorderOptions&) {
    throw std::runtime_error("[audio-api] recording is unsupported on react-native-linux");
}

} // namespace audioapi
