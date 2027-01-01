#include "AudioApiPlayer.h"

#include "AudioApiProbe.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <gtest/gtest.h>
#include <jsi/instrumentation.h>
#include <memory>
#include <mutex>
#include <new>
#include <numeric>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define RNL_SANITIZED
#endif
#endif

#ifndef RNL_SANITIZED
namespace {
thread_local bool countsAllocations = false;
thread_local int allocations = 0;
} // namespace

void* operator new(std::size_t size) {
    allocations += countsAllocations ? 1 : 0;
    void* const memory = std::malloc(size);
    return memory != nullptr ? memory : throw std::bad_alloc();
}

void operator delete(void* memory) noexcept { std::free(memory); }

void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
#endif

namespace react_native_linux {
namespace {

using namespace std::chrono_literals;

/** What every `FakeOutput` of a test plays to. */
struct FakeServer {
    std::atomic<bool> running{true};
    std::atomic<bool> hasSink{true};
    std::atomic<std::chrono::milliseconds> connectDelay{0ms};
    std::atomic<int> connections{0};
    std::atomic<int> outputs{0};
};

/**
 * The test stands in for the output's own thread through `change` and `expireTimer` and for the realtime one through
 * `pull`, or has the output run both itself; like the real one it then joins them when it goes.
 */
class FakeOutput final : public AudioOutput {
public:
    FakeOutput(FakeServer& server, AudioOutputListener& listener, AudioOutputFormat format)
        : format(format), server_(server), listener_(listener) {
        ++server_.outputs;
    }

    ~FakeOutput() override {
        stopped_ = true;
        for (std::thread& thread : threads_) {
            thread.join();
        }
        --server_.outputs;
    }

    void lock() override { mutex_.lock(); }

    void unlock() override { mutex_.unlock(); }

    bool connect() override {
        if (!connected_) {
            std::this_thread::sleep_for(server_.connectDelay.load());
            connected_ = server_.running;
            server_.connections += connected_;
        }
        return connected_;
    }

    void disconnect() override { connected_ = false; }

    void setActive(bool active) override {
        active_ = active;
        listener_.outputChanged();
    }

    [[nodiscard]] bool isStreaming() const override { return connected_ && active_ && server_.hasSink; }

    void setTimer(int seconds) override { timer_ = seconds; }

    int timer() {
        const std::lock_guard guard(*this);
        return timer_;
    }

    void change(const std::function<void()>& happen) {
        const std::lock_guard guard(*this);
        happen();
        connected_ = connected_ && server_.running;
        listener_.outputChanged();
    }

    void expireTimer() {
        const std::lock_guard guard(*this);
        timer_ = 0;
        listener_.timerExpired();
    }

    /** The left channel. */
    std::vector<float> pull(std::uint32_t frames) {
        std::vector<float> both(static_cast<std::size_t>(frames) * format.channelCount);
        renderInto(both);
        std::vector<float> left;
        for (std::size_t sample = 0; sample < both.size(); sample += format.channelCount) {
            left.push_back(both[sample]);
        }
        return left;
    }

    void renderInto(std::vector<float>& both) {
        listener_.render(both.data(), both.size() / format.channelCount, 0.02);
        sounding += std::ranges::any_of(both, [](float sample) { return sample != 0; });
    }

    void renderInBackground() {
        threads_.emplace_back([this] {
            while (!stopped_) {
                pull(256);
            }
        });
    }

    void loseAndFindTheSinkInBackground() {
        threads_.emplace_back([this] {
            while (!stopped_) {
                change([this] { server_.hasSink = !server_.hasSink; });
                std::this_thread::sleep_for(1ms);
            }
        });
    }

    void expireTimerInBackground() {
        threads_.emplace_back([this] { expireTimer(); });
    }

    const AudioOutputFormat format;
    std::atomic<int> sounding{0};

private:
    FakeServer& server_;
    AudioOutputListener& listener_;
    std::recursive_mutex mutex_;
    bool connected_{false};
    bool active_{false};
    int timer_{0};
    std::atomic<bool> stopped_{false};
    std::vector<std::thread> threads_;
};

bool becomes(const std::function<bool()>& condition) {
    const auto deadline = std::chrono::steady_clock::now() + 10s;

    while (!condition()) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        std::this_thread::sleep_for(1ms);
    }
    return true;
}

bool isSilent(const std::vector<float>& samples) {
    return std::ranges::all_of(samples, [](float sample) { return sample == 0; });
}

class AudioApiPlayerTest : public ::testing::Test {
protected:
    void SetUp() override {
        audioOutputFactory() = [this](AudioOutputListener& listener, AudioOutputFormat format) {
            auto output = std::make_unique<FakeOutput>(server_, listener, format);
            output_ = output.get();
            return output;
        };
        host_ = std::make_unique<ReactHost>();
    }

    void TearDown() override {
        host_.reset();
        EXPECT_EQ(server_.outputs, 0);
        audioOutputFactory() = previous_;
    }

    void load(const std::string& source) {
        loadAudioProbe(*host_, "module.install();\nglobalThis.context = createAudioContext(48000);\n" + source);
    }

    FakeOutput& output() { return *output_.load(); }

    std::string trace() { return awaitGlobalString(*host_, "trace"); }

    std::string run(const std::string& source) {
        load(source);
        return trace();
    }

    std::string evaluate(const std::string& source) {
        onJavaScriptThread<bool>(*host_, [&source](facebook::jsi::Runtime& runtime) {
            runtime.evaluateJavaScript(
                std::make_shared<facebook::jsi::StringBuffer>("globalThis.trace = undefined;" + source), "evaluate.js");
            return true;
        });
        return trace();
    }

    void forgetContext() {
        onJavaScriptThread<bool>(*host_, [](facebook::jsi::Runtime& runtime) {
            runtime.global().setProperty(runtime, "context", facebook::jsi::Value::undefined());
            return true;
        });
        collectGarbage();
    }

    void collectGarbage() {
        onJavaScriptThread<bool>(*host_, [](facebook::jsi::Runtime& runtime) {
            runtime.instrumentation().collectGarbage("test");
            return true;
        });
    }

    /** A settle clears the timer and hands the graph over under the output's lock. */
    bool plays() {
        return becomes([this] {
            const std::lock_guard guard(output());
            return output().isStreaming() && output().timer() == 0;
        });
    }

    bool fallsSilent() {
        return becomes([this] { return isSilent(output().pull(64)); });
    }

    FakeServer server_;
    std::atomic<FakeOutput*> output_{nullptr};
    std::unique_ptr<ReactHost> host_;

private:
    AudioOutputFactory previous_ = audioOutputFactory();
};

constexpr const char* kResume = "report(async () => settled(context.resume()).then(() => 'resumed'));";

TEST_F(AudioApiPlayerTest, KeepsTheRestOfARenderQuantumForTheNextCallback) {
    load(std::string("play(context, samples(Array.from({ length: 1024 }, (_, index) => index / 1024)));") + kResume);
    ASSERT_EQ(trace(), "\"resumed\"");
    ASSERT_TRUE(plays());

    std::vector<float> heard;
    for (const std::uint32_t frames : {100, 30, 170}) {
        std::ranges::copy(output().pull(frames), std::back_inserter(heard));
    }
    std::vector<float> expected(300);
    for (std::size_t index = 0; index < expected.size(); ++index) {
        expected[index] = static_cast<float>(index) / 1024;
    }
    EXPECT_EQ(heard, expected);

    ASSERT_EQ(evaluate("context.suspend().then(() => context.resume()).then(() => { trace = 'again'; });"), "again");
    ASSERT_TRUE(plays());
    EXPECT_EQ(output().pull(1).front(), 384.0F / 1024) << "the 84 frames left over must be dropped";
}

TEST_F(AudioApiPlayerTest, AsksForTheBufferItsLatencyHintNames) {
    EXPECT_EQ(run(R"JAVASCRIPT(report(async () => {
  await createAudioContext(44100, 'playback').resume();
  return true;
});)JAVASCRIPT"),
              "true");
    const AudioOutputFormat format = output().format;
    EXPECT_EQ(format.channelCount, 2);
    EXPECT_EQ(format.sampleRate, 44100);
    EXPECT_EQ(format.framesPerCallback, 2048);
}

TEST_F(AudioApiPlayerTest, ReportsLatencyOnlyWhileItPlays) {
    ASSERT_EQ(run(kResume), "\"resumed\"");
    ASSERT_TRUE(plays());
    output().pull(480);
    constexpr const char* latencies = "trace = `${context.baseLatency} ${context.outputLatency}`;";
    EXPECT_EQ(evaluate(latencies), "0.01 0.02");
    ASSERT_EQ(evaluate("context.suspend().then(() => { trace = 'suspended'; });"), "suspended");
    EXPECT_EQ(evaluate(latencies), "0 0");
}

TEST_F(AudioApiPlayerTest, NeverBlocksJavaScriptDuringAnOutageAndLosesNoStop) {
    ASSERT_EQ(run(std::string("globalThis.source = constant(context, 0.5);") + kResume), "\"resumed\"");
    ASSERT_TRUE(plays());
    EXPECT_FALSE(isSilent(output().pull(64)));

    output().change([this] { server_.hasSink = false; });
    EXPECT_EQ(evaluate(R"JAVASCRIPT(
for (let index = 0; index < 3000; index += 1) {
  const gain = context.createGain({});
  gain.gain.value = 0.5;
  source.connect(gain);
  gain.connect(context.destination);
}
source.stop(0);
trace = 'done';)JAVASCRIPT"),
              "done");
    EXPECT_TRUE(fallsSilent());

    output().change([this] { server_.hasSink = true; });
    ASSERT_TRUE(plays());
    EXPECT_TRUE(isSilent(output().pull(512)));
}

TEST_F(AudioApiPlayerTest, StaysSilentAfterASuspendDuringAnOutage) {
    ASSERT_EQ(run(std::string("constant(context, 0.5);") + kResume), "\"resumed\"");
    ASSERT_TRUE(plays());
    output().change([this] { server_.hasSink = false; });
    EXPECT_TRUE(fallsSilent());
    ASSERT_EQ(evaluate("context.suspend().then(() => { trace = context.state; });"), "suspended");

    EXPECT_EQ(output().timer(), 0);
    output().change([this] { server_.hasSink = true; });
    std::this_thread::sleep_for(50ms);
    EXPECT_TRUE(isSilent(output().pull(512)));
}

TEST_F(AudioApiPlayerTest, AsksForNoConnectionOnceSuspended) {
    server_.hasSink = false;
    ASSERT_EQ(run(kResume), "\"resumed\"");
    EXPECT_EQ(output().timer(), 1);
    ASSERT_EQ(evaluate("context.suspend().then(() => { trace = 'suspended'; });"), "suspended");
    EXPECT_EQ(output().timer(), 0);

    output().expireTimer();
    EXPECT_EQ(output().timer(), 0) << "an expiry already on its way must not start the attempts again";
    EXPECT_EQ(server_.connections, 1);
}

TEST_F(AudioApiPlayerTest, ReconnectsAtGrowingIntervalsUntilTheServerIsBack) {
    ASSERT_EQ(run(std::string("constant(context, 0.5);") + kResume), "\"resumed\"");
    ASSERT_TRUE(plays());
    output().change([this] { server_.running = false; });

    std::vector<int> gaps{output().timer()};
    while (gaps.size() < 5) {
        output().expireTimer();
        gaps.push_back(output().timer());
    }
    EXPECT_EQ(gaps, (std::vector<int>{1, 2, 4, 5, 5}));
    EXPECT_EQ(evaluate("settled(context.resume()).then((value) => { trace = `${value} ${context.state}`; });"),
              "undefined running")
        << "a context that waits for its output is already resumed";

    server_.running = true;
    output().expireTimer();
    ASSERT_TRUE(plays());
    EXPECT_FALSE(isSilent(output().pull(64)));
    EXPECT_EQ(server_.connections, 2);
}

TEST_F(AudioApiPlayerTest, RejectsWithoutAServerAndKeepsNothing) {
    server_.running = false;
    EXPECT_EQ(run("report(async () => [await settled(context.resume()), context.state]);"),
              R"(["rejected: Failed to resume audio context.","suspended"])");
    EXPECT_EQ(output().timer(), 0);

    server_.running = true;
    EXPECT_EQ(evaluate("settled(context.resume()).then(() => { trace = context.state; });"), "running");
    ASSERT_EQ(evaluate("context.suspend().then(() => { trace = 'suspended'; });"), "suspended");
    server_.running = false;
    output().change([] {});
    EXPECT_EQ(evaluate("settled(context.resume()).then(() => { trace = context.state; });"), "suspended");

    forgetContext();
    EXPECT_TRUE(becomes([this] {
        collectGarbage();
        return server_.outputs == 0;
    }));
}

/** The graph is large enough that nearly every collection meets the realtime thread inside a render. */
TEST_F(AudioApiPlayerTest, KeepsPlayingWithNoReferenceLeftInJavaScript) {
    ASSERT_EQ(
        run(std::string("for (let index = 0; index < 1000; index += 1) { constant(context, 0.0001); }") + kResume),
        "\"resumed\"");
    ASSERT_TRUE(plays());
    output().renderInBackground();
    forgetContext();
    for (int collection = 0; collection < 20; ++collection) {
        collectGarbage();
    }
    std::this_thread::sleep_for(50ms);

    ASSERT_EQ(server_.outputs, 1);
    output().sounding = 0;
    EXPECT_TRUE(becomes([this] { return output().sounding > 10; }));
}

TEST_F(AudioApiPlayerTest, HandsTheGraphOverWhileBothSidesUseIt) {
    ASSERT_EQ(run(std::string("globalThis.source = constant(context, 0.5);") + kResume), "\"resumed\"");
    output().renderInBackground();
    output().loseAndFindTheSinkInBackground();
    EXPECT_EQ(evaluate(R"JAVASCRIPT((async () => {
  for (let index = 0; index < 100; index += 1) {
    const gain = context.createGain({});
    source.connect(gain);
    gain.connect(context.destination);
    gain.gain.value = index / 100;
    if (index % 5 === 0) { await context.suspend(); await context.resume(); }
    gain.disconnect();
  }
  await context.close();
  trace = context.state;
})();)JAVASCRIPT"),
              "closed");
}

#ifndef RNL_SANITIZED
TEST_F(AudioApiPlayerTest, AllocatesNothingOnTheRealtimeThread) {
    ASSERT_EQ(run(std::string(R"JAVASCRIPT(
const filter = context.createBiquadFilter({});
const gain = context.createGain({});
const oscillator = context.createOscillator({});
oscillator.connect(filter);
filter.connect(gain);
gain.connect(context.destination);
gain.gain.linearRampToValueAtTime(0.1, 1);
oscillator.start(0);
play(context, samples(Array.from({ length: 1024 }, (_, index) => index / 1024)), { loop: true });
)JAVASCRIPT") + kResume),
              "\"resumed\"");
    ASSERT_TRUE(plays());

    countsAllocations = true;
    std::vector<float> samples(2 * 300);
    EXPECT_GT(std::exchange(allocations, 0), 0) << "the guard must notice an allocation";
    for (int callback = 0; callback < 500; ++callback) {
        output().renderInto(samples);
    }
    countsAllocations = false;
    EXPECT_EQ(allocations, 0);
}
#endif

/** Debug Hermes aborts when a promise outlives its runtime, and LeakSanitizer reports a context that never goes. */
class AudioApiPlayerReloadTest : public AudioApiPlayerTest {
protected:
    void playing(const std::string& source) {
        ASSERT_EQ(run(source + kResume), "\"resumed\"");
        ASSERT_TRUE(plays());
        output().renderInBackground();
        std::this_thread::sleep_for(10ms);
    }
};

TEST_F(AudioApiPlayerReloadTest, WhilePlayingMoreNodesThanAChannelHolds) {
    playing("for (let index = 0; index < 1500; index += 1) { constant(context, 0.0001); }");
}

TEST_F(AudioApiPlayerReloadTest, WhileSuspended) {
    playing("constant(context, 0.5);");
    EXPECT_EQ(evaluate("context.suspend().then(() => { trace = 'suspended'; });"), "suspended");
}

TEST_F(AudioApiPlayerReloadTest, WhileReconnecting) {
    playing("constant(context, 0.5);");
    server_.connectDelay = 50ms;
    output().change([this] { server_.running = false; });
    output().expireTimerInBackground();
    std::this_thread::sleep_for(10ms);
}

TEST_F(AudioApiPlayerReloadTest, WithOperationsQueuedBehindABlockedOne) {
    server_.connectDelay = 100ms;
    load("constant(context, 0.5); context.resume(); context.suspend(); context.resume(); trace = 'queued';");
    EXPECT_EQ(trace(), "queued");
}

} // namespace
} // namespace react_native_linux
