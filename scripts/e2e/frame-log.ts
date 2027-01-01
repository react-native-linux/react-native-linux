import type { FrameBudget } from "./frame-budget.ts";

const NANOSECONDS_PER_MILLISECOND = 1_000_000;
const MILLISECOND_DECIMALS = 2;
const SMALLEST_COUNT = 0;

/**
 * The last line `rnl_window --frame-log` writes. It is matched by its marker rather than by position so a run
 * that was killed mid-frame — leaving a truncated record behind — is reported as "no summary" instead of parsed
 * as one.
 */
const SUMMARY_MARKER = '"summary":true';

/**
 * The frame journal's own summary line (#345), beside `FrameTiming`'s: it is a separate JSON object rather than
 * extra keys on the same line, because the two are computed by independent pure classes on the C++ side —
 * `FrameJournal` knows nothing about `wp_presentation`, and combining their output into one struct would have
 * meant giving one of them a dependency on the other for no reason but the log format. See *Frame journal* in
 * docs/cpp-toolchain.md.
 */
const JOURNAL_SUMMARY_MARKER = '"journalSummary":true';

/** The journal's own per-frame record; `inputEvents` names the injected input the presented frame answered. */
const JOURNAL_FRAME_MARKER = '"journal":true';

const NO_FRAMES_REQUIRED = 0;
const NO_INPUT_EVENTS = 0;

interface FrameLogSummary {
  readonly discarded: number;
  readonly frames: number;
  readonly maximumNanoseconds: number;
  readonly medianNanoseconds: number;
  readonly percentile95Nanoseconds: number;
  /** True when the compositor advertised no `wp_presentation` global at all, so nothing was measured. */
  readonly unsupported: boolean;
}

interface FrameJournalSummary {
  readonly frames: number;
  readonly hangs: number;
  readonly maximumNanoseconds: number;
  readonly medianNanoseconds: number;
  readonly percentile95Nanoseconds: number;
}

const isRecord = (value: unknown): value is Record<string, unknown> =>
  typeof value === "object" && value !== null && !Array.isArray(value);

/**
 * Both parsers fail closed, which is the whole point of them: a truncated or malformed summary line has to read as
 * "no summary" — which every caller already treats as a failure — rather than as a summary of zeroes, because a
 * summary of zeroes passes `maxHangs: 0` and a `p95Ns` of 0 on a run that measured nothing at all.
 */
const parseJsonRecord = (line: string): Record<string, unknown> | null => {
  try {
    const parsed: unknown = JSON.parse(line);

    return isRecord(parsed) ? parsed : null;
  } catch {
    return null;
  }
};

/**
 * Every number in either summary is a count or a nanosecond duration, so a negative or fractional one is a
 * corrupted line rather than a small measurement: `"hangs":-1` would otherwise pass a `maxHangs: 0` budget.
 */
const readCount = (record: Record<string, unknown>, key: string): number | null => {
  const value = record[key];

  return typeof value === "number" && Number.isSafeInteger(value) && value >= SMALLEST_COUNT ? value : null;
};

/** Every field read, or none of them: one missing number is a summary that cannot be graded. */
const hasOnlyCounts = <Key extends string>(fields: Record<Key, number | null>): fields is Record<Key, number> =>
  Object.values(fields).every((value) => value !== null);

const formatMilliseconds = (nanoseconds: number): string =>
  (nanoseconds / NANOSECONDS_PER_MILLISECOND).toFixed(MILLISECOND_DECIMALS);

const parseFrameLogSummary = (frameLogText: string): FrameLogSummary | null => {
  const summaryLine = frameLogText.split("\n").findLast((line) => line.includes(SUMMARY_MARKER)) ?? "";

  if (summaryLine === "") {
    return null;
  }

  const parsed = parseJsonRecord(summaryLine);

  if (parsed === null) {
    return null;
  }

  const fields = {
    discarded: readCount(parsed, "discarded"),
    frames: readCount(parsed, "frames"),
    maximumNanoseconds: readCount(parsed, "maxNs"),
    medianNanoseconds: readCount(parsed, "p50Ns"),
    percentile95Nanoseconds: readCount(parsed, "p95Ns"),
  };

  return hasOnlyCounts(fields) ? { ...fields, unsupported: parsed["unsupported"] === true } : null;
};

/**
 * The frame journal's own summary (#345): how many presented frames were closed against a `wp_presentation`
 * result, how many of those crossed a hang threshold, and the dirty-to-present percentiles over the ones that
 * did close — see `FrameJournal` on the C++ side for why an idle-boundary present produces no sample and is
 * therefore not counted here at all.
 */
const parseFrameJournalSummary = (frameLogText: string): FrameJournalSummary | null => {
  const summaryLine = frameLogText.split("\n").findLast((line) => line.includes(JOURNAL_SUMMARY_MARKER)) ?? "";

  if (summaryLine === "") {
    return null;
  }

  const parsed = parseJsonRecord(summaryLine);

  if (parsed === null) {
    return null;
  }

  const fields = {
    frames: readCount(parsed, "frames"),
    hangs: readCount(parsed, "hangs"),
    maximumNanoseconds: readCount(parsed, "maxNs"),
    medianNanoseconds: readCount(parsed, "p50Ns"),
    percentile95Nanoseconds: readCount(parsed, "p95Ns"),
  };

  return hasOnlyCounts(fields) ? fields : null;
};

/**
 * The frame-journal half of the budget: `maxHangs` (#345) caps hang-thresholded frames and `maxJournalledFrames`
 * (#42) caps the frames that painted damage, which is how a scenario that injects a known number of changes says
 * each painted once and nothing painted after. Both are optional, and `null` opts a scenario out rather than
 * defaulting to a number nobody measured. A scenario that does gate on one but whose run produced no journal
 * summary fails the same way a run with no `FrameTiming` summary does — a truncated log names its own reason
 * rather than being silently skipped.
 */
const findFrameJournalFailures = (
  journalSummary: FrameJournalSummary | null,
  budget: FrameBudget,
  frameLogPath: string,
): readonly string[] => {
  const { maxHangs, maxJournalledFrames } = budget;

  if (maxHangs === null && maxJournalledFrames === null) {
    return [];
  }

  if (journalSummary === null) {
    return [`the window wrote no frame-journal summary to ${frameLogPath}`];
  }

  return [
    ...(maxHangs !== null && journalSummary.hangs > maxHangs
      ? [
          `${String(journalSummary.hangs)} frames hung past the frame journal's thresholds, the budget allows at ` +
            `most ${String(maxHangs)}`,
        ]
      : []),
    ...(maxJournalledFrames !== null && journalSummary.frames > maxJournalledFrames
      ? [
          `${String(journalSummary.frames)} frames painted damage, the budget allows at ` +
            `most ${String(maxJournalledFrames)}`,
        ]
      : []),
  ];
};

/**
 * How many of the log's journal records carry the input tag — the presented frames that answered injected input,
 * which is #345's e2e trace from an injected pointer event to the frame it reached. The window omits
 * `inputEvents` when a frame answered none, so an absent field is a zero; a record that cannot be parsed is
 * skipped rather than guessed at, which can only ever under-count, never fabricate a frame.
 */
const countInputAnsweredFrames = (frameLogText: string): number =>
  frameLogText
    .split("\n")
    .filter((line) => line.includes(JOURNAL_FRAME_MARKER))
    .map((line) => parseJsonRecord(line))
    .filter((record): record is Record<string, unknown> => record !== null)
    .map((record) => readCount(record, "inputEvents") ?? NO_INPUT_EVENTS)
    .filter((count) => count > NO_INPUT_EVENTS).length;

/**
 * The e2e half of #345's acceptance: an injected input event has to be traceable to the presented frame that
 * answered it. `inputTrace` opts a scenario in, and a run that opts in fails closed — a log without the
 * journal's summary cannot say anything about any frame, and a journal that closed no input-answering frame
 * means the injection never reached light.
 */
const findInputTraceFailures = (frameLogText: string, isRequired: boolean, frameLogPath: string): readonly string[] => {
  if (!isRequired) {
    return [];
  }

  if (parseFrameJournalSummary(frameLogText) === null) {
    return [`the window wrote no frame-journal summary to ${frameLogPath}`];
  }

  if (countInputAnsweredFrames(frameLogText) === NO_INPUT_EVENTS) {
    return [`no presented frame in ${frameLogPath} answered an injected input event in the frame journal's records`];
  }

  return [];
};

interface FrameBudgetGradeInputs {
  readonly budget: FrameBudget;
  readonly frameLogPath: string;
  readonly journalSummary: FrameJournalSummary | null;
  readonly summary: FrameLogSummary | null;
}

/**
 * Every reason the run missed its budget, so one CI failure reports both a short run and a slow one rather than
 * hiding the second behind the first.
 */
const findFrameBudgetFailures = (inputs: FrameBudgetGradeInputs): readonly string[] => {
  const { budget, frameLogPath, journalSummary, summary } = inputs;

  if (summary === null) {
    return [`the window wrote no frame-timing summary to ${frameLogPath}`];
  }

  if (summary.unsupported) {
    return [`the compositor advertised no wp_presentation, so ${frameLogPath} carries no frame timings`];
  }

  const budgetNanoseconds = (budget.p95Ms ?? Number.POSITIVE_INFINITY) * NANOSECONDS_PER_MILLISECOND;

  return [
    ...(summary.frames < (budget.minFrames ?? NO_FRAMES_REQUIRED)
      ? [`only ${String(summary.frames)} frames were presented, the budget needs at least ${String(budget.minFrames)}`]
      : []),
    ...(summary.medianNanoseconds > (budget.p50Ms ?? Number.POSITIVE_INFINITY) * NANOSECONDS_PER_MILLISECOND
      ? [
          `p50 frame time is ${formatMilliseconds(summary.medianNanoseconds)} ms, ` +
            `the budget is ${String(budget.p50Ms)} ms`,
        ]
      : []),
    ...(summary.percentile95Nanoseconds > budgetNanoseconds
      ? [
          `p95 frame time is ${formatMilliseconds(summary.percentile95Nanoseconds)} ms, ` +
            `the budget is ${String(budget.p95Ms)} ms`,
        ]
      : []),
    ...findFrameJournalFailures(journalSummary, budget, frameLogPath),
  ];
};

const describeFrameTiming = (summary: FrameLogSummary): string =>
  `${String(summary.frames)} frames, ${String(summary.discarded)} discarded, ` +
  `p50 ${formatMilliseconds(summary.medianNanoseconds)} ms, ` +
  `p95 ${formatMilliseconds(summary.percentile95Nanoseconds)} ms, ` +
  `max ${formatMilliseconds(summary.maximumNanoseconds)} ms`;

/** Printed as a note on every run with a session, budget or not — see *Frame journal* in docs/cpp-toolchain.md. */
const describeFrameJournal = (summary: FrameJournalSummary): string =>
  `${String(summary.frames)} journalled frames, ${String(summary.hangs)} hangs, ` +
  `dirty-to-present p50 ${formatMilliseconds(summary.medianNanoseconds)} ms, ` +
  `p95 ${formatMilliseconds(summary.percentile95Nanoseconds)} ms, ` +
  `max ${formatMilliseconds(summary.maximumNanoseconds)} ms`;

export {
  formatMilliseconds,
  parseJsonRecord,
  readCount,
  describeFrameJournal,
  describeFrameTiming,
  findFrameBudgetFailures,
  findInputTraceFailures,
  parseFrameJournalSummary,
  parseFrameLogSummary,
};
