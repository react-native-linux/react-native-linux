import { AppRegistry, Text } from "react-native";
import { AudioContext, AudioManager, OfflineAudioContext } from "react-native-audio-api";

const SAMPLE_RATE = 48_000;
const FRAMES = 480;
const LEVEL = 0.25;
const FREQUENCY = 440;

const report = (line: string): void => console.log(`audio-api: ${line}`);

const renderOffline = async (): Promise<void> => {
  const context = new OfflineAudioContext(1, FRAMES, SAMPLE_RATE);
  const source = context.createConstantSource();
  const gain = context.createGain();

  gain.gain.value = LEVEL;
  source.connect(gain);
  gain.connect(context.destination);
  source.start();

  const rendered = await context.startRendering();
  const samples = rendered.getChannelData(0);

  report(`rendered ${rendered.length} frames, all ${samples.every((sample) => sample === LEVEL) ? LEVEL : "WRONG"}`);
};

/** The scene runs without a sound server. */
const startWithoutServer = async (): Promise<void> => {
  const context = new AudioContext();
  const oscillator = context.createOscillator();

  oscillator.frequency.value = FREQUENCY;
  oscillator.connect(context.destination);
  oscillator.start();

  try {
    await context.resume();
    report("FAILED: started without a server");
  } catch {
    report(`${context.state} without a server`);
  }
};

const check = async (): Promise<void> => {
  const permission = await AudioManager.checkRecordingPermissions();

  report(`${AudioManager.getDevicePreferredSampleRate()} Hz, recording ${permission}`);
  await renderOffline();
  await startWithoutServer();
  report("complete");
};

const AudioApiApp = (): React.JSX.Element => <Text>audio-api</Text>;

AppRegistry.registerComponent("AudioApi", () => AudioApiApp);
AppRegistry.runApplication("AudioApi", { initialProps: {}, rootTag: 1 });
check().catch((error: unknown) => report(`FAILED: ${String(error)}`));
