import { formatMilliseconds, parseJsonRecord, readCount } from "./frame-log.ts";
import type { FrameBudget } from "./frame-budget.ts";

const NANOSECONDS_PER_MILLISECOND = 1_000_000;
const MEDIAN_FRACTION = 0.5;
const NO_FRAMES_REQUIRED = 0;
const LAST_OF_THE_RANK = 1;

/**
 * The half of the budget read from the log's per-frame lines (#1005): the median `inputToPresentNs` of the frames
 * that answered input, and how many frames have a `frameNs`, which one painted after an idle span has not. A run in
 * which no frame answered input has no median to be inside a budget.
 */
const findFrameRecordFailures = (frameLogText: string, budget: FrameBudget): readonly string[] => {
  const records = frameLogText
    .split("\n")
    .map((line) => parseJsonRecord(line))
    .filter((record): record is Record<string, unknown> => record !== null);
  const latencies = records
    .map((record) => readCount(record, "inputToPresentNs"))
    .filter((latency) => latency !== null)
    .toSorted((first, second) => first - second);
  const medianLatency =
    latencies.at(Math.ceil(latencies.length * MEDIAN_FRACTION) - LAST_OF_THE_RANK) ?? Number.POSITIVE_INFINITY;
  const frameTimes = records.filter((record) => readCount(record, "frameNs") !== null).length;
  const latencyBudget = budget.p50InputToPresentMs ?? Number.POSITIVE_INFINITY;

  return [
    ...(medianLatency > latencyBudget * NANOSECONDS_PER_MILLISECOND
      ? [`p50 input to present is ${formatMilliseconds(medianLatency)} ms, the budget is ${String(latencyBudget)} ms`]
      : []),
    ...(frameTimes < (budget.minFrameTimes ?? NO_FRAMES_REQUIRED)
      ? [
          `only ${String(frameTimes)} frames have a frame time, ` +
            `the budget needs at least ${String(budget.minFrameTimes)}`,
        ]
      : []),
  ];
};

export { findFrameRecordFailures };
