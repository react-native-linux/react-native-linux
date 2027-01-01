#include "AudioApiProbe.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <jsi/instrumentation.h>
#include <jsi/jsi.h>
#include <memory>
#include <string>
#include <thread>

namespace react_native_linux {
namespace {

constexpr const char* kPrelude = R"JAVASCRIPT(
const tone = (length, frequency) =>
  samples(Array.from({ length }, (_, index) => Math.sin((2 * Math.PI * frequency * (index + 0.5)) / 48000)));
const render = async (length, build, rate = 48000) => {
  const context = createOfflineAudioContext(1, length, rate);
  build(context);
  return Array.from((await context.startRendering()).getChannelData(0));
};
// At this rate every frame time is exact, also in the single precision the package keeps loop points in.
const steps = () => samples([0.125, 0.25, 0.375, 0.5, 0.625], 32768);
const upwardCrossings = (output) => output.filter((value, index) => index > 0 && output[index - 1] < 0 && value >= 0);
const lastSound = (output) => output.findLastIndex((value) => Math.abs(value) > 1e-3);
)JAVASCRIPT";

void load(ReactHost& host, const std::string& source) { loadAudioProbe(host, kPrelude + source); }

std::string probe(const std::string& source) {
    ReactHost host;
    load(host, source);
    std::string result = awaitGlobalString(host, "trace");

    EXPECT_FALSE(host.hasReportedFatalError());
    return result;
}

TEST(AudioApiModuleTest, AnswersEveryMemberOfItsSpecification) {
    EXPECT_EQ(probe(R"JAVASCRIPT(report(async () => [
  module.install(), module.install(), module.getDevicePreferredSampleRate(), module.isFfmpegEnabled(),
  module.getSystemVolume(),
  [module.setSystemOptions({}, {}), module.disableSessionManagement(), module.observeAudioInterruptions('gain', true),
   module.activelyReclaimSession(true), module.observeVolumeChanges(true)].every((value) => value === undefined),
  await settled(module.setAudioSessionActivity(true)), await settled(module.setCommunicationDevice('speaker')),
  await settled(module.getCommunicationDevice()),
  ...await Promise.all([module.requestRecordingPermissions(), module.checkRecordingPermissions(),
    module.requestNotificationPermissions(), module.checkNotificationPermissions()]),
  Object.entries(await module.getDevicesInfo()).sort(),
  await settled(module.setInputDevice('default')),
  (await module.showNotification('playback', 'key', {})).success, (await module.hideNotification('key')).success,
  await settled(module.isNotificationActive('key')),
  await settled(module.readAndroidReleaseAssetBytesAsBase64('sound.wav')),
]);)JAVASCRIPT"),
              R"([true,true,48000,false,1,true,null,null,null,"Denied","Denied","Denied","Denied",)"
              R"([["availableInputs",[]],["availableOutputs",[]],["currentInputs",[]],["currentOutputs",[]]],)"
              R"("rejected: [audio-api] this method is unsupported on react-native-linux",false,false,false,)"
              R"("rejected: [audio-api] this method is unsupported on react-native-linux"])");
}

TEST(AudioApiModuleTest, RefusesToRecord) {
    EXPECT_NE(probe(R"JAVASCRIPT(module.install(); report(async () => createAudioRecorder({}));)JAVASCRIPT")
                  .find("recording is unsupported on react-native-linux"),
              std::string::npos);
}

TEST(AudioApiModuleTest, LoopsBetweenItsLoopPoints) {
    EXPECT_EQ(probe(R"JAVASCRIPT(module.install(); report(async () => {
  const output = await render(256, (context) =>
    play(context, steps(), { loop: true, loopStart: 1 / 32768, loopEnd: 4 / 32768 }, 1 / 32768), 32768);
  return output.every((value, index) => value === [0.25, 0.375, 0.5][index % 3]);
});)JAVASCRIPT"),
              "true");
}

TEST(AudioApiModuleTest, StartsAtItsOffsetAndEndsWithItsBuffer) {
    EXPECT_EQ(probe(R"JAVASCRIPT(module.install(); report(async () =>
  (await render(128, (context) => play(context, steps(), {}, 2 / 32768), 32768)).slice(0, 5));)JAVASCRIPT"),
              "[0.375,0.5,0.625,0,0]");
}

TEST(AudioApiModuleTest, RampsGainLinearly) {
    EXPECT_EQ(probe(R"JAVASCRIPT(module.install(); report(async () => {
  const output = await render(960, (context) => {
    const source = context.createConstantSource({});
    const gain = context.createGain({});
    gain.gain.setValueAtTime(0, 0);
    gain.gain.linearRampToValueAtTime(0.5, 480 / 48000);
    source.connect(gain);
    gain.connect(context.destination);
    source.start(0);
  });
  return output.every((value, index) => Math.abs(value - Math.min(index / 960, 0.5)) < 1e-6);
});)JAVASCRIPT"),
              "true");
}

TEST(AudioApiModuleTest, FreesTheNodesOfAFinishedRender) {
    ReactHost host;
    load(host, R"JAVASCRIPT(module.install();
globalThis.context = createOfflineAudioContext(1, 256, 48000);
globalThis.sources = Array.from({ length: 1500 }, () => constant(context, 0.5));
report(async () => (await context.startRendering()).length);)JAVASCRIPT");
    ASSERT_EQ(awaitGlobalString(host, "trace"), "256");

    std::weak_ptr<facebook::jsi::HostObject> collectedLast;
    const auto forget = [&host](const char* name) {
        return onJavaScriptThread<bool>(host, [name](facebook::jsi::Runtime& runtime) {
            runtime.global().setProperty(runtime, name, facebook::jsi::Value::undefined());
            runtime.instrumentation().collectGarbage("test");
            return true;
        });
    };
    onJavaScriptThread<bool>(host, [&collectedLast](facebook::jsi::Runtime& runtime) {
        const auto object = std::make_shared<facebook::jsi::HostObject>();
        collectedLast = object;
        runtime.global().setProperty(runtime, "marker", facebook::jsi::Object::createFromHostObject(runtime, object));
        return true;
    });

    // The collector works in the background. Waiting for room in the graph's queue would stop it before the marker.
    forget("sources");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    for (int attempt = 0; attempt < 10 && !collectedLast.expired(); ++attempt) {
        forget("marker");
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    EXPECT_TRUE(collectedLast.expired());
}

TEST(AudioApiModuleTest, PlaysFasterAndHigher) {
    EXPECT_EQ(probe(R"JAVASCRIPT(module.install(); report(async () => {
  const measure = async (options) => {
    const output = await render(9600, (context) => play(context, tone(4800, 480), options));
    return [Math.round(lastSound(output) / 100), upwardCrossings(output.slice(0, 2400)).length];
  };
  return [await measure({}), await measure({ playbackRate: 2 }), await measure({ detune: 1200 })];
});)JAVASCRIPT"),
              "[[48,23],[24,47],[24,47]]");
}

constexpr const char* kWave = R"JAVASCRIPT(
const wave = (frames) => {
  const view = new DataView(new ArrayBuffer(44 + frames * 2));
  const text = (offset, value) => [...value].forEach((character, index) =>
    view.setUint8(offset + index, character.charCodeAt(0)));
  text(0, 'RIFF'); view.setUint32(4, 36 + frames * 2, true); text(8, 'WAVEfmt ');
  view.setUint32(16, 16, true); view.setUint16(20, 1, true); view.setUint16(22, 1, true);
  view.setUint32(24, 24000, true); view.setUint32(28, 48000, true); view.setUint16(32, 2, true);
  view.setUint16(34, 16, true); text(36, 'data'); view.setUint32(40, frames * 2, true);
  for (let index = 0; index < frames; index += 1) { view.setInt16(44 + index * 2, (index % 256) * 64, true); }
  return new Uint8Array(view.buffer);
};
module.install();
const decoder = createAudioDecoder();
)JAVASCRIPT";

TEST(AudioApiModuleTest, DecodesAWaveFile) {
    EXPECT_EQ(probe(std::string(kWave) + R"JAVASCRIPT(report(async () => {
  const same = await decoder.decodeWithMemoryBlock(wave(2400), 24000);
  const resampled = await decoder.decodeWithMemoryBlock(wave(2400), 48000);
  const decoded = Array.from(same.getChannelData(0));
  return [same.length, same.numberOfChannels, decoded.every((value, index) => value === ((index % 256) * 64) / 32768),
    resampled.length];
});)JAVASCRIPT"),
              "[2400,1,true,4800]");
}

/** A file source opens its file on creation and reads it on a thread of its own, so a short render may end first. */
TEST(AudioApiModuleTest, PlaysAFileAndStaysSilentForABrokenOne) {
    EXPECT_EQ(probe(std::string(kWave) + "const directory = '" RNL_TEST_ASSET_DIR "';" + R"JAVASCRIPT(
const listen = async (source, length = 9600) => {
  let duration;
  const output = await render(length, (context) => {
    const node = context.createFileSource({ source });
    duration = node.duration;
    node.connect(context.destination);
    node.start(0);
    node.seekToTime(0.05);
  });
  return [Math.round(duration * 1000), lastSound(output) >= 0];
};
report(async () => {
  let played;
  for (let attempt = 0; attempt < 9 && !played?.[1]; attempt += 1) {
    played = await listen(`${directory}/rnl-test-noise.m4a`, 9600 * 2 ** attempt);
  }
  return [played, await listen(new ArrayBuffer(4096)), await listen(new ArrayBuffer(0)), await listen(directory)];
});)JAVASCRIPT"),
              "[[200,true],[0,false],[0,false],[0,false]]");
}

/** The seek queue holds 15, and the decoder reads and drains on a thread of its own, which a short render outruns. */
TEST(AudioApiModuleTest, PlaysOnAfterManySeeksAtOnce) {
    EXPECT_EQ(probe(std::string(kWave) + "const source = '" RNL_TEST_ASSET_DIR "/rnl-test-noise.m4a';" + R"JAVASCRIPT(
const playsOn = async (length) => {
  const context = createOfflineAudioContext(1, 24000 + length, 48000);
  const node = context.createFileSource({ source, loop: true });
  node.connect(context.destination);
  node.start(0);
  const pauses = [0.1, 0.2, 0.3, 0.4, 0.5].map((time) => context.suspend(time));
  const rendering = context.startRendering();
  for (const pause of pauses) {
    await pause;
    for (let count = 0; count < 20; count += 1) {
      node.seekToTime(count / 200);
      node.preservesPitch = count % 2 === 0;
    }
    context.resume();
  }
  const lastPause = Math.ceil((0.5 * 48000) / 128) * 128;
  return lastSound((await rendering).getChannelData(0).slice(lastPause)) >= 0;
};
report(async () => {
  let isPlaying = false;
  for (let attempt = 0; attempt < 9 && !isPlaying; attempt += 1) { isPlaying = await playsOn(9600 * 2 ** attempt); }
  return isPlaying;
});)JAVASCRIPT"),
              "true");
}

TEST(AudioApiModuleTest, RejectsSoundItCannotDecode) {
    const std::filesystem::path directory = std::filesystem::path(::testing::TempDir()) / "rnl-undecodable";
    std::filesystem::create_directories(directory);
    std::ofstream(directory / "empty.wav").flush();
    std::ofstream(directory / "junk.m4a") << std::string(4096, 'x');

    EXPECT_EQ(probe(std::string(kWave) + "const directory = '" + directory.string() + "';" + R"JAVASCRIPT(
const manyChannels = wave(2400);
new DataView(manyChannels.buffer).setUint16(22, 33, true);
new DataView(manyChannels.buffer).setUint16(32, 66, true);
const inputs = {
  missing: () => decoder.decodeWithFilePath(directory + '/missing.wav', 48000),
  directory: () => decoder.decodeWithFilePath(directory, 48000),
  empty: () => decoder.decodeWithFilePath(directory + '/empty.wav', 48000),
  junk: () => decoder.decodeWithFilePath(directory + '/junk.m4a', 48000),
  tooShort: () => decoder.decodeWithMemoryBlock(new Uint8Array(8), 48000),
  headerOnly: () => decoder.decodeWithMemoryBlock(wave(2400).slice(0, 44), 48000),
  manyChannels: () => decoder.decodeWithMemoryBlock(manyChannels, 48000),
  brokenBase64: () => decoder.decodeWithPCMInBase64('%%%', 48000, 1, true),
  shortBase64: () => decoder.decodeWithPCMInBase64('A', 48000, 1, true),
};
report(async () => {
  const answers = await Promise.all(Object.entries(inputs).map(async ([name, decode]) => [name, await settled(decode())]));
  return answers.filter(([, answer]) => !String(answer).startsWith('rejected: ')).map(([name]) => name);
});)JAVASCRIPT"),
              "[]");
    std::filesystem::remove_all(directory);
}

struct ReloadCase {
    const char* name;
    const char* script;
};

constexpr ReloadCase kOfflineReloads[] = {
    {"Scheduled", "createOfflineAudioContext(2, 48000, 48000).suspend(0.1);"},
    {"Suspended", "const waiting = createOfflineAudioContext(2, 48000, 48000);"
                  "waiting.suspend(0.1); waiting.startRendering();"},
    {"Rendering", "createOfflineAudioContext(2, 48000 * 600, 48000).startRendering();"},
    {"Queued", "const twice = createOfflineAudioContext(2, 48000, 48000); twice.suspend(0.1);"
               "twice.startRendering(); twice.resume(); twice.startRendering();"},
    {"Decoding", "decoder.decodeWithMemoryBlock(wave(960000), 44100);"},
    {"DecodingAac", "for (let count = 0; count < 200; count += 1) {"
                    "decoder.decodeWithFilePath('" RNL_TEST_ASSET_DIR "/rnl-test-noise.m4a', 48000); }"},
};

/** Debug Hermes aborts when a promise outlives its runtime, and LeakSanitizer reports a context that never goes. */
class AudioApiReloadTest : public ::testing::TestWithParam<ReloadCase> {};

TEST_P(AudioApiReloadTest, LeavesNothingBehind) {
    for (int delay = 0; delay < 5; ++delay) {
        ReactHost host;
        load(host, std::string(kWave) + GetParam().script);
        host.runUntilQuiescent(std::chrono::milliseconds(50));
        std::this_thread::sleep_for(std::chrono::milliseconds(delay * 2));
        EXPECT_FALSE(host.hasReportedFatalError());
    }
}

INSTANTIATE_TEST_SUITE_P(Offline, AudioApiReloadTest, ::testing::ValuesIn(kOfflineReloads),
                         [](const auto& info) { return std::string(info.param.name); });

} // namespace
} // namespace react_native_linux
