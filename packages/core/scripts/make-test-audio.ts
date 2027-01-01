import { execFileSync } from "node:child_process";
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import path from "node:path";

const WAVE_HEADER_SIZE = 44;
const PCM_FORMAT_SIZE = 16;
const SAMPLE_SIZE = 2;
const SAMPLE_BITS = 16;
const CD_RATE = 44_100;
const STUDIO_RATE = 48_000;
const HIGH_RATE = 192_000;

const wave = (rate: number, channels: readonly (readonly number[])[]): Buffer => {
  const frames = channels[0]?.length ?? 0;
  const frameSize = channels.length * SAMPLE_SIZE;
  const bytes = Buffer.alloc(WAVE_HEADER_SIZE + frames * frameSize);

  bytes.write("RIFF", 0);
  bytes.writeUInt32LE(bytes.length - 8, 4);
  bytes.write("WAVEfmt ", 8);
  bytes.writeUInt32LE(PCM_FORMAT_SIZE, 16);
  bytes.writeUInt16LE(1, 20);
  bytes.writeUInt16LE(channels.length, 22);
  bytes.writeUInt32LE(rate, 24);
  bytes.writeUInt32LE(rate * frameSize, 28);
  bytes.writeUInt16LE(frameSize, 32);
  bytes.writeUInt16LE(SAMPLE_BITS, 34);
  bytes.write("data", 36);
  bytes.writeUInt32LE(frames * frameSize, 40);

  for (const [channel, samples] of channels.entries()) {
    for (const [frame, sample] of samples.entries()) {
      bytes.writeInt16LE(sample, WAVE_HEADER_SIZE + frame * frameSize + channel * SAMPLE_SIZE);
    }
  }

  return bytes;
};

/** AudioApiDecoderTest.cpp makes the same noise. It repeats nowhere, so it matches itself at one position only. */
const noise = (count: number, span: number): number[] => {
  let state = 1;

  return Array.from({ length: count }, () => {
    state = (Math.imul(state, 1_103_515_245) + 12_345) & 0x7f_ff_ff_ff;

    return ((state >> 15) % span) - Math.floor(span / 2);
  });
};

const tone = (count: number, rate: number, frequency: number, phase: number, peak: number): number[] =>
  Array.from({ length: count }, (_sample, index) =>
    Math.round(peak * Math.sin((2 * Math.PI * frequency * index) / rate + phase)),
  );

const sounds = {
  loop: wave(CD_RATE, [tone(4410, CD_RATE, 440, Math.PI / 2, 16_384)]),
  noise: wave(CD_RATE, [noise(8820, 16_384)]),
  "noise-192k": wave(HIGH_RATE, [noise(38_400, 16)]),
  "noise-8821": wave(CD_RATE, [noise(8821, 16)]),
  surround: wave(
    STUDIO_RATE,
    [500, 1000, 1500, 60, 2000, 2500].map((frequency) => tone(9600, STUDIO_RATE, frequency, 0, 8000)),
  ),
  tiny: wave(CD_RATE, [noise(900, 256)]),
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
  for (const [name, bytes] of Object.entries(sounds)) {
    writeFileSync(path.join(workDirectory, `${name}.wav`), bytes);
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
