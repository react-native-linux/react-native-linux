#include "AudioApiPlayer.h"

#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <utility>

namespace react_native_linux {
namespace {

using audioapi::RENDER_QUANTUM_SIZE;

constexpr std::array kReopenGapSeconds{1, 2, 4, 5};

thread_local std::weak_ptr<AudioPlayers> currentPlayers;

int framesPerCallback(audioapi::AudioContextLatencyHint hint) {
    using enum audioapi::AudioContextLatencyHint;
    return hint == INTERACTIVE ? 256 : hint == BALANCED ? 1024 : 2048;
}

} // namespace

AudioOutputFactory& audioOutputFactory() {
    static AudioOutputFactory factory = makePipeWireOutput;
    return factory;
}

AudioPlayers::AudioPlayers(AudioOutputFactory outputFactory)
    : outputFactory_(std::move(outputFactory)),
      worker_(std::make_unique<SerialWorker>(SerialWorker::OnDestroy::discardQueued)) {}

void AudioPlayers::setCurrent(const std::shared_ptr<AudioPlayers>& players) noexcept { currentPlayers = players; }

std::shared_ptr<AudioPlayers> AudioPlayers::current() noexcept { return currentPlayers.lock(); }

std::unique_ptr<AudioOutput> AudioPlayers::createOutput(AudioOutputListener& listener, AudioOutputFormat format) const {
    return outputFactory_(listener, format);
}

bool AudioPlayers::hold(AudioApiPlayer& player, std::shared_ptr<audioapi::AudioContext> context) {
    const std::lock_guard lock(mutex_);

    if (worker_ == nullptr) {
        return false;
    }

    held_.insert_or_assign(&player, std::move(context));
    return true;
}

void AudioPlayers::requestSettle(AudioApiPlayer& player) noexcept {
    const std::lock_guard lock(mutex_);

    if (worker_ != nullptr) {
        worker_->post([this, key = &player] { settle(key); });
    }
}

void AudioPlayers::settle(AudioApiPlayer* player) {
    std::shared_ptr<audioapi::AudioContext> context;
    {
        const std::lock_guard lock(mutex_);
        const auto held = held_.find(player);

        if (held == held_.end()) {
            return;
        }
        context = held->second;
    }

    const std::lock_guard driver(player->driverMutex());

    if (!player->settle()) {
        const std::lock_guard lock(mutex_);
        held_.erase(player);
    }
}

void AudioPlayers::shutdown() noexcept {
    std::unique_ptr<SerialWorker> worker;
    decltype(held_) held;
    {
        const std::lock_guard lock(mutex_);
        worker.swap(worker_);
        held.swap(held_);
    }
    worker.reset();

    for (const auto& [player, context] : held) {
        const std::lock_guard driver(player->driverMutex());
        player->stop();
        player->cleanup();
    }
}

AudioApiPlayer::AudioApiPlayer(std::shared_ptr<AudioPlayers> players,
                               const std::function<void(audioapi::DSPAudioBuffer*, int)>& renderAudio, float sampleRate,
                               int channelCount, std::atomic<std::uint32_t>& currentRenders,
                               std::weak_ptr<audioapi::AudioContext> context, std::mutex* driverMutex,
                               audioapi::AudioContextLatencyHint latencyHint)
    : AudioPlayer(renderAudio, sampleRate, channelCount, currentRenders, std::move(context), driverMutex, latencyHint),
      players_(std::move(players)) {}

bool AudioApiPlayer::start() {
    const std::shared_ptr<audioapi::AudioContext> context = context_.lock();

    if (output_ == nullptr) {
        output_ = players_->createOutput(*this, {.channelCount = channelCount_,
                                                 .sampleRate = static_cast<int>(sampleRate_),
                                                 .framesPerCallback = framesPerCallback(latencyHint_)});
    }
    {
        const std::lock_guard output(*output_);

        if (!wanted_) {
            if (!output_->connect()) {
                if (failedReopens_++ == 0) {
                    std::cerr << "[audio-api] no PipeWire server to play through\n";
                }
                return false;
            }
            if (!players_->hold(*this, context)) {
                return false;
            }
            wanted_ = true;
            failedReopens_ = 0;
            output_->setActive(true);
            armReopenTimer();
        }
    }
    // The package just handed the graph to the realtime thread, which takes it in `settle`, once the output streams.
    context->getGraph()->enableProducerSelfDrain();
    players_->requestSettle(*this);
    return true;
}

bool AudioApiPlayer::resume() { return start(); }

void AudioApiPlayer::suspend() {
    if (output_ == nullptr) {
        return;
    }

    takeGraphFromRealtimeThread();
    {
        const std::lock_guard output(*output_);
        wanted_ = false;
        timerArmed_ = false;
        output_->setTimer(0);
        output_->setActive(false);
    }
    players_->requestSettle(*this);
}

void AudioApiPlayer::stop() { suspend(); }

void AudioApiPlayer::cleanup() { output_.reset(); }

double AudioApiPlayer::getBaseLatency() const { return isRunning_ ? baseLatency_.load() : 0; }

double AudioApiPlayer::getOutputLatency() const { return isRunning_ ? outputLatency_.load() : 0; }

bool AudioApiPlayer::isRunning() const { return isRunning_; }

std::mutex& AudioApiPlayer::driverMutex() const noexcept { return *driverMutex_; }

bool AudioApiPlayer::settle() {
    if (output_ == nullptr) {
        return false;
    }

    const std::lock_guard output(*output_);
    const bool sounds = wanted_ && output_->isStreaming();

    if (sounds && !isRunning_) {
        if (failedReopens_ > 0) {
            std::cerr << "[audio-api] the sound output is back\n";
        }
        failedReopens_ = 0;
        timerArmed_ = false;
        output_->setTimer(0);
        context_.lock()->getGraph()->disableProducerSelfDrain();
        playedFrames_ = RENDER_QUANTUM_SIZE;
        isRunning_ = true;
    } else if (!sounds && isRunning_) {
        takeGraphFromRealtimeThread();
    }

    return wanted_;
}

void AudioApiPlayer::takeGraphFromRealtimeThread() {
    isRunning_ = false;

    while (currentRenders_ != 0) {
        std::this_thread::yield();
    }

    if (const auto context = context_.lock()) {
        context->getGraph()->enableProducerSelfDrain();
    }
}

void AudioApiPlayer::render(float* samples, std::uint32_t frames, double delaySeconds) noexcept {
    ++currentRenders_;

    if (isRunning_) {
        baseLatency_ = frames / static_cast<double>(sampleRate_);
        outputLatency_ = delaySeconds;

        for (std::uint32_t frame = 0; frame < frames; ++frame, ++playedFrames_) {
            if (playedFrames_ == RENDER_QUANTUM_SIZE) {
                renderNormalizedQuantum(RENDER_QUANTUM_SIZE);
                playedFrames_ = 0;
            }
            for (int channel = 0; channel < channelCount_; ++channel) {
                *samples++ = (*renderBuffer_->getChannel(channel))[playedFrames_];
            }
        }
    } else {
        std::fill_n(samples, static_cast<std::size_t>(frames) * channelCount_, 0.0F);
    }

    --currentRenders_;
}

void AudioApiPlayer::outputChanged() {
    if (!wanted_) {
        return;
    }

    if (!output_->isStreaming()) {
        armReopenTimer();
    }
    players_->requestSettle(*this);
}

void AudioApiPlayer::timerExpired() {
    timerArmed_ = false;

    if (!wanted_ || output_->isStreaming()) {
        return;
    }

    if (failedReopens_++ == 0) {
        std::cerr << "[audio-api] waiting for a sound output\n";
    }
    output_->disconnect();
    output_->connect();
    armReopenTimer();
    players_->requestSettle(*this);
}

void AudioApiPlayer::armReopenTimer() {
    if (!timerArmed_) {
        timerArmed_ = true;
        output_->setTimer(kReopenGapSeconds.at(std::min(failedReopens_, kReopenGapSeconds.size() - 1)));
    }
}

} // namespace react_native_linux

namespace audioapi {

std::shared_ptr<AudioPlayer> createPlatformAudioPlayer(const std::function<void(DSPAudioBuffer*, int)>& renderAudio,
                                                       float sampleRate, int channelCount,
                                                       std::atomic<uint32_t>& currentRenders,
                                                       std::weak_ptr<AudioContext> context, std::mutex* driverMutex,
                                                       AudioContextLatencyHint latencyHint, AndroidOutputProfile) {
    return std::make_shared<react_native_linux::AudioApiPlayer>(react_native_linux::AudioPlayers::current(),
                                                                renderAudio, sampleRate, channelCount, currentRenders,
                                                                std::move(context), driverMutex, latencyHint);
}

} // namespace audioapi
