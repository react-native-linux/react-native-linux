import { mkdtempSync, rmSync } from "node:fs";

import { execFileSync } from "node:child_process";
import path from "node:path";
import { tmpdir } from "node:os";

const CD_RATE = 44_100;
const STUDIO_RATE = 48_000;
const HIGH_RATE = 192_000;
const FULL_TURN = Math.PI + Math.PI;
const HALF = 2;
const QUARTER_TURN = Math.PI / HALF;
const NO_PHASE = 0;
const SILENCE = 0;
/** Front left and right, centre, low frequencies, back left and right. */
const SURROUND_FREQUENCIES = "500 1000 1500 60 2000 2500".split(" ").map(Number);

const NOISE_SEED = 1n;
const NOISE_FACTOR = 1_103_515_245n;
const NOISE_STEP = 12_345n;
const NOISE_MODULUS = 2_147_483_648n;
const NOISE_LOW_PART = 32_768n;

/** AudioApiDecoderTest.cpp makes the same noise. It repeats nowhere, so it matches itself at one position only. */
const noise = ({ count, span }: { count: number; span: number }): number[] => {
  let state = NOISE_SEED;

  return Array.from({ length: count }, () => {
    state = (state * NOISE_FACTOR + NOISE_STEP) % NOISE_MODULUS;

    return (Number(state / NOISE_LOW_PART) % span) - Math.floor(span / HALF);
  });
};

interface Tone {
  count: number;
  frequency: number;
  peak: number;
  phase?: number;
  rate: number;
}

const tone = ({ count, frequency, peak, phase = NO_PHASE, rate }: Tone): number[] =>
  Array.from({ length: count }, (_sample, index) =>
    Math.round(peak * Math.sin((FULL_TURN * frequency * index) / rate + phase)),
  );

const interleaved = (channels: readonly (readonly number[])[]): Buffer => {
  const [first = []] = channels;
  const samples = first.flatMap((_sample, frame) => channels.map((channel) => channel[frame] ?? SILENCE));

  return Buffer.from(Int16Array.from(samples).buffer);
};

const sounds = {
  loop: {
    channels: [tone({ count: 4410, frequency: 440, peak: 16_384, phase: QUARTER_TURN, rate: CD_RATE })],
    rate: CD_RATE,
  },
  noise: { channels: [noise({ count: 8820, span: 16_384 })], rate: CD_RATE },
  "noise-192k": { channels: [noise({ count: 38_400, span: 16 })], rate: HIGH_RATE },
  "noise-8821": { channels: [noise({ count: 8821, span: 16 })], rate: CD_RATE },
  surround: {
    channels: SURROUND_FREQUENCIES.map((frequency) => tone({ count: 9600, frequency, peak: 8000, rate: STUDIO_RATE })),
    rate: STUDIO_RATE,
  },
  tiny: { channels: [noise({ count: 900, span: 256 })], rate: CD_RATE },
};

const workDirectory = mkdtempSync(path.join(tmpdir(), "rnl-test-audio-"));
const source = (name: keyof typeof sounds): string => path.join(workDirectory, `${name}.wav`);
const asset = (name: string): string => path.join(import.meta.dirname, "..", "assets", `rnl-test-${name}`);

const apple = (name: keyof typeof sounds, output: string, ...options: string[]): void => {
  execFileSync("afconvert", ["-f", "m4af", ...options, source(name), asset(output)]);
};

const lame = (name: keyof typeof sounds, output: string, ...options: string[]): void => {
  execFileSync("lame", ["--quiet", ...options, source(name), asset(output)]);
};

const ffmpeg = (name: keyof typeof sounds, output: string, ...options: string[]): void => {
  const exact = ["-fflags", "+bitexact", "-flags:a", "+bitexact"];

  execFileSync("ffmpeg", ["-v", "error", "-y", "-i", source(name), ...options, ...exact, asset(output)]);
};

/** Needs macOS for `afconvert`, LAME 3.100 and FFmpeg 8. `afconvert` also stores the time of the run. */
try {
  for (const [name, { channels, rate }] of Object.entries(sounds)) {
    const raw = ["-f", "s16le", "-ar", `${rate}`, "-ac", `${channels.length}`, "-i", "-"];

    execFileSync("ffmpeg", ["-v", "error", ...raw, path.join(workDirectory, `${name}.wav`)], {
      input: interleaved(channels),
    });
  }

  apple("noise", "noise.m4a", "-d", "aac", "-b", "96000");
  apple("noise", "noise-he.m4a", "-d", "aach", "-b", "32000");
  apple("loop", "loop.m4a", "-d", "aac", "-b", "96000");

  lame("noise", "noise-cbr.mp3", "-b", "128", "--cbr");
  lame("noise", "noise-vbr.mp3", "-V", "4");
  lame("loop", "loop.mp3", "-b", "128", "--cbr");
  lame("tiny", "tiny.mp3", "-b", "32", "--cbr", "--resample", "44.1");

  // The encoder's noise substitution is random, so a seek would not repeat it.
  ffmpeg("noise", "noise-edit.m4a", "-c:a", "aac", "-aac_pns", "0", "-b:a", "96k");
  ffmpeg("surround", "surround.m4a", "-c:a", "aac", "-b:a", "192k");
  ffmpeg("tiny", "tiny.m4a", "-c:a", "aac", "-b:a", "24k");

  for (const name of ["noise", "noise-8821", "noise-192k", "loop", "tiny"] as const) {
    ffmpeg(name, `${name}.flac`, "-metadata_header_padding", "0");
  }
} finally {
  rmSync(workDirectory, { recursive: true });
}
