#include "AudioApiPlayer.h"

#include <algorithm>
#include <array>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <string>

namespace react_native_linux {
namespace {

template <auto destroy> struct Destroy {
    void operator()(auto* object) const { destroy(object); }
};

class PipeWireOutput final : public AudioOutput {
public:
    PipeWireOutput(AudioOutputListener& listener, AudioOutputFormat format) : listener_(listener), format_(format) {
        pw_init(nullptr, nullptr);
        loop_.reset(pw_thread_loop_new("rnl-audio", nullptr));
        pw_loop* const loop = pw_thread_loop_get_loop(loop_.get());
        context_.reset(pw_context_new(loop, nullptr, 0));
        timer_ = pw_loop_add_timer(
            loop, [](void* self, std::uint64_t) { static_cast<PipeWireOutput*>(self)->listener_.timerExpired(); },
            this);
        pw_thread_loop_start(loop_.get());
    }

    PipeWireOutput(const PipeWireOutput&) = delete;
    PipeWireOutput(PipeWireOutput&&) = delete;
    PipeWireOutput& operator=(const PipeWireOutput&) = delete;
    PipeWireOutput& operator=(PipeWireOutput&&) = delete;

    ~PipeWireOutput() override {
        pw_thread_loop_stop(loop_.get());
        disconnect();
    }

    void lock() override { pw_thread_loop_lock(loop_.get()); }

    void unlock() override { pw_thread_loop_unlock(loop_.get()); }

    bool connect() override {
        if (stream_ != nullptr && !connectionLost_) {
            return true;
        }

        disconnect();
        core_.reset(pw_context_connect(context_.get(), nullptr, 0));
        if (core_ == nullptr) {
            return false;
        }
        connectionLost_ = false;
        static constexpr pw_core_events kCoreEvents{.version = PW_VERSION_CORE_EVENTS,
                                                    .error = [](void* self, std::uint32_t id, int, int, const char*) {
                                                        static_cast<PipeWireOutput*>(self)->handleCoreError(id);
                                                    }};
        pw_core_add_listener(core_.get(), &coreHook_, &kCoreEvents, this);

        const std::string latency =
            std::to_string(format_.framesPerCallback) + "/" + std::to_string(format_.sampleRate);
        stream_.reset(pw_stream_new(core_.get(), "react-native-audio-api",
                                    pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Playback",
                                                      PW_KEY_NODE_LATENCY, latency.c_str(), nullptr)));
        static constexpr pw_stream_events kStreamEvents{
            .version = PW_VERSION_STREAM_EVENTS,
            .state_changed = [](void* self, pw_stream_state, pw_stream_state,
                                const char*) { static_cast<PipeWireOutput*>(self)->listener_.outputChanged(); },
            .process = [](void* self) { static_cast<PipeWireOutput*>(self)->process(); }};
        pw_stream_add_listener(stream_.get(), &streamHook_, &kStreamEvents, this);

        spa_audio_info_raw info{};
        info.format = SPA_AUDIO_FORMAT_F32;
        info.rate = format_.sampleRate;
        info.channels = format_.channelCount;
        info.position[0] = SPA_AUDIO_CHANNEL_FL;
        info.position[1] = SPA_AUDIO_CHANNEL_FR;

        std::array<std::uint8_t, 1024> storage;
        spa_pod_builder builder;
        spa_pod_builder_init(&builder, storage.data(), storage.size());
        const spa_pod* parameters = spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &info);
        constexpr auto flags = static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS |
                                                            PW_STREAM_FLAG_RT_PROCESS);
        pw_stream_connect(stream_.get(), PW_DIRECTION_OUTPUT, PW_ID_ANY, flags, &parameters, 1);
        return true;
    }

    void disconnect() override {
        if (core_ == nullptr) {
            return;
        }

        // The realtime thread reads `stream_` until the stream is disconnected, and `reset` clears it first.
        pw_stream_disconnect(stream_.get());
        stream_.reset();
        spa_hook_remove(&coreHook_);
        core_.reset();
    }

    void setActive(bool active) override {
        if (stream_ != nullptr) {
            pw_stream_set_active(stream_.get(), active);
        }
    }

    [[nodiscard]] bool isStreaming() const override {
        return stream_ != nullptr && !connectionLost_ &&
               pw_stream_get_state(stream_.get(), nullptr) == PW_STREAM_STATE_STREAMING;
    }

    void setTimer(int seconds) override {
        timespec delay{.tv_sec = seconds, .tv_nsec = 0};
        pw_loop_update_timer(pw_thread_loop_get_loop(loop_.get()), timer_, &delay, nullptr, false);
    }

private:
    void process() {
        pw_buffer* const buffer = pw_stream_dequeue_buffer(stream_.get());
        if (buffer == nullptr) {
            return;
        }

        spa_data& data = buffer->buffer->datas[0];
        const std::uint32_t stride = format_.channelCount * sizeof(float);
        std::uint64_t frames = data.maxsize / stride;
        if (buffer->requested != 0) {
            frames = std::min(frames, buffer->requested);
        }

        pw_time time{};
        pw_stream_get_time_n(stream_.get(), &time, sizeof(time));
        const double graphDelay =
            time.rate.denom == 0 ? 0 : static_cast<double>(time.delay) * time.rate.num / time.rate.denom;
        listener_.render(static_cast<float*>(data.data), frames,
                         graphDelay + static_cast<double>(time.buffered) / format_.sampleRate);

        data.chunk->offset = 0;
        data.chunk->stride = stride;
        data.chunk->size = frames * stride;
        pw_stream_queue_buffer(stream_.get(), buffer);
    }

    void handleCoreError(std::uint32_t id) {
        if (id == PW_ID_CORE) {
            connectionLost_ = true;
            listener_.outputChanged();
        }
    }

    AudioOutputListener& listener_;
    AudioOutputFormat format_;
    std::unique_ptr<pw_thread_loop, Destroy<pw_thread_loop_destroy>> loop_;
    std::unique_ptr<pw_context, Destroy<pw_context_destroy>> context_;
    std::unique_ptr<pw_core, Destroy<pw_core_disconnect>> core_;
    std::unique_ptr<pw_stream, Destroy<pw_stream_destroy>> stream_;
    spa_source* timer_{nullptr};
    spa_hook coreHook_{};
    spa_hook streamHook_{};
    bool connectionLost_{false};
};

} // namespace

std::unique_ptr<AudioOutput> makePipeWireOutput(AudioOutputListener& listener, AudioOutputFormat format) {
    return std::make_unique<PipeWireOutput>(listener, format);
}

} // namespace react_native_linux
