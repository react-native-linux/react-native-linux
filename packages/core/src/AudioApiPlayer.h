#pragma once

#include "SerialWorker.h"

#include <audioapi/core/AudioContext.h>
#include <audioapi/core/AudioPlayer.h>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace react_native_linux {

class AudioOutputListener {
public:
    virtual ~AudioOutputListener() = default;

    /** Fills `frames` interleaved frames that sound `delaySeconds` from now. */
    virtual void render(float* samples, std::uint32_t frames, double delaySeconds) noexcept = 0;
    virtual void outputChanged() = 0;
    virtual void timerExpired() = 0;
};

/**
 * One connection to the sound server with one stream, and the thread that serves it. Threading contract: it is its own
 * recursive lock, which every other method needs held and which its thread holds for `outputChanged` and
 * `timerExpired`. `render` comes from the realtime thread, without the lock. Destroying it joins its thread, so never
 * do that while holding the lock or from a listener call.
 */
class AudioOutput {
public:
    virtual ~AudioOutput() = default;

    virtual void lock() = 0;
    virtual void unlock() = 0;
    /** True at once while the connection still stands. */
    virtual bool connect() = 0;
    virtual void disconnect() = 0;
    virtual void setActive(bool active) = 0;
    [[nodiscard]] virtual bool isStreaming() const = 0;
    /** Zero disarms. */
    virtual void setTimer(int seconds) = 0;
};

struct AudioOutputFormat {
    int channelCount;
    int sampleRate;
    int framesPerCallback;
};

using AudioOutputFactory = std::function<std::unique_ptr<AudioOutput>(AudioOutputListener&, AudioOutputFormat)>;

std::unique_ptr<AudioOutput> makePipeWireOutput(AudioOutputListener& listener, AudioOutputFormat format);

/** PipeWire, unless a test has replaced it. */
AudioOutputFactory& audioOutputFactory();

class AudioApiPlayer;

/**
 * What one runtime's players share: a strong reference to every context that should sound, and the worker that
 * settles them. Without that reference a node, which locks its context while it renders, could drop the last one
 * inside the callback of the very stream that then has to go.
 *
 * Threading contract: any thread may call it. Locks are taken in the order driver mutex, output, `mutex_`, and
 * `shutdown` needs the caller to hold none of them.
 */
class AudioPlayers final {
public:
    explicit AudioPlayers(AudioOutputFactory outputFactory);

    /** The package creates a player without saying for which runtime, but always on that runtime's thread. */
    static void setCurrent(const std::shared_ptr<AudioPlayers>& players) noexcept;
    static std::shared_ptr<AudioPlayers> current() noexcept;

    std::unique_ptr<AudioOutput> createOutput(AudioOutputListener& listener, AudioOutputFormat format) const;
    /** False once shut down. */
    bool hold(AudioApiPlayer& player, std::shared_ptr<audioapi::AudioContext> context);
    void requestSettle(AudioApiPlayer& player) noexcept;
    void shutdown() noexcept;

private:
    void settle(AudioApiPlayer* player);

    AudioOutputFactory outputFactory_;
    std::mutex mutex_;
    std::unordered_map<AudioApiPlayer*, std::shared_ptr<audioapi::AudioContext>> held_;
    std::unique_ptr<SerialWorker> worker_;
};

/**
 * Plays one `AudioContext`. A started context wants to sound until it is suspended, closed or shut down. While it
 * does and its output does not stream, an outage, it asks for a new connection again and again.
 *
 * Threading contract: the package holds the context's driver mutex around every control method, and `settle` needs
 * it too; the getters are for any thread. `isRunning_` says who owns the context's graph: the realtime thread while it
 * is set, otherwise whichever thread changes the graph. The realtime thread raises `currentRenders_` before it reads
 * the flag and whoever clears the flag then waits for that counter, both sequentially consistent, so one of them always
 * sees the other. The output's lock guards `wanted_`, `timerArmed_` and `failedReopens_`.
 */
class AudioApiPlayer final : public audioapi::AudioPlayer, private AudioOutputListener {
public:
    AudioApiPlayer(std::shared_ptr<AudioPlayers> players,
                   const std::function<void(audioapi::DSPAudioBuffer*, int)>& renderAudio, float sampleRate,
                   int channelCount, std::atomic<std::uint32_t>& currentRenders,
                   std::weak_ptr<audioapi::AudioContext> context, std::mutex* driverMutex,
                   audioapi::AudioContextLatencyHint latencyHint);

    bool start() override;
    void stop() override;
    bool resume() override;
    void suspend() override;
    void cleanup() override;
    [[nodiscard]] double getBaseLatency() const override;
    [[nodiscard]] double getOutputLatency() const override;
    [[nodiscard]] bool isRunning() const override;

    /** Hands the graph over if streaming started or stopped. False once the context need not be held. */
    bool settle();
    std::mutex& driverMutex() const noexcept;

private:
    void render(float* samples, std::uint32_t frames, double delaySeconds) noexcept override;
    void outputChanged() override;
    void timerExpired() override;

    void takeGraphFromRealtimeThread();
    void armReopenTimer();

    std::shared_ptr<AudioPlayers> players_;
    std::unique_ptr<AudioOutput> output_;

    bool wanted_{false};
    bool timerArmed_{false};
    std::size_t failedReopens_{0};

    int playedFrames_{0};
    std::atomic<double> baseLatency_{0};
    std::atomic<double> outputLatency_{0};
};

} // namespace react_native_linux
