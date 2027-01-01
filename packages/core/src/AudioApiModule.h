#pragma once

#include <ReactCommon/TurboModule.h>
#include <memory>
#include <vector>

namespace audioapi {
class IAudioEventHandlerRegistry;
class OfflineAudioContext;
} // namespace audioapi

namespace react_native_linux {

class AudioPlayers;

/**
 * The native half of react-native-audio-api: `install` puts the package's own Web Audio objects on the runtime, and
 * the other methods answer its `AudioManager`, which on Linux has no audio session, permissions or route to manage.
 *
 * Methods run on the JavaScript thread. The host invalidates after that thread stops and before destroying the
 * runtime, because a context that still renders holds promises and listeners of that runtime.
 */
class AudioApiModule final : public facebook::react::TurboModule {
public:
    explicit AudioApiModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker);

    void invalidate() noexcept;

private:
    using OfflineContexts = std::vector<std::weak_ptr<audioapi::OfflineAudioContext>>;

    void install(facebook::jsi::Runtime& runtime);

    template <auto answer>
    static facebook::jsi::Value resolved(facebook::jsi::Runtime& runtime, TurboModule& module,
                                         const facebook::jsi::Value* arguments, size_t count);
    static facebook::jsi::Value unsupported(facebook::jsi::Runtime& runtime, TurboModule& module,
                                            const facebook::jsi::Value* arguments, size_t count);

    std::shared_ptr<AudioPlayers> players_;
    std::shared_ptr<audioapi::IAudioEventHandlerRegistry> events_;
    std::shared_ptr<OfflineContexts> offlineContexts_ = std::make_shared<OfflineContexts>();
};

} // namespace react_native_linux
