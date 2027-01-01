import { env, stdout } from "node:process";
import { execFileSync, spawnSync } from "node:child_process";
import { existsSync, mkdirSync, readFileSync, rmSync } from "node:fs";
import path from "node:path";

const EXPORT_BUFFER_BYTES = 268_435_456;
const FAILURE_EXIT_STATUS = 1;
const FIRST_LINE_NUMBER = 1;
const FULL_COVERAGE_PERCENT = 100;
const HIT_VALUE_INDEX = 1;
const LINE_NUMBER_FIELD_INDEX = 0;
const NO_RECORDS = 0;
const PERCENT_DECIMALS = 2;
const PERCENT_SCALE = 100;
const SUCCESSFUL_EXIT_STATUS = 0;
const TAKEN_VALUE_INDEX = 3;
const UNCOVERED = "-";
const ZERO_HITS = 0;

const BRANCH_RECORD_PREFIX = "BRDA:";
const LINE_RECORD_PREFIX = "DA:";
const SOURCE_FILE_PREFIX = "SF:";
const END_OF_RECORD = "end_of_record";

const exclusionMarkerPattern = /\/\/\s*COV_EXCL:?(?<reason>.*)$/u;

const repositoryRoot = path.resolve(import.meta.dirname, "..");
const buildDirectory = path.join(repositoryRoot, "build", "test");
const testBinaryPath = path.join(buildDirectory, "bin", "rnl_core_tests");
const coverageDirectory = path.join(buildDirectory, "coverage");
const rawProfilePath = path.join(coverageDirectory, "rnl_core_tests.profraw");
const mergedProfilePath = path.join(coverageDirectory, "rnl_core_tests.profdata");

const scopedSourcePaths: readonly string[] = [
  "packages/core/src/ActivityIndicatorContent.cpp",
  "packages/core/src/Activation.cpp",
  "packages/core/src/ApplicationKey.cpp",
  "packages/core/src/AppState.cpp",
  "packages/core/src/AnimationFrameQueue.cpp",
  "packages/core/src/Appearance.cpp",
  "packages/core/src/AsyncStorage.cpp",
  "packages/core/src/AudioApiMp4.cpp",
  "packages/core/src/AutomationProtocol.cpp",
  "packages/core/src/BeastWebSocketClient.cpp",
  "packages/core/src/Clipboard.cpp",
  "packages/core/src/ClipboardTransfers.cpp",
  "packages/core/src/ColorStops.cpp",
  "packages/core/src/CurlHttpClient.cpp",
  "packages/core/src/DefaultFontFamily.cpp",
  "packages/core/src/DimensionsSource.cpp",
  "packages/core/src/EditorModel.cpp",
  "packages/core/src/EllipsizeSearch.cpp",
  "packages/core/src/ExpoAsset.cpp",
  "packages/core/src/ExpoCrypto.cpp",
  "packages/core/src/ExpoFetch.cpp",
  "packages/core/src/ExpoFileSystem.cpp",
  "packages/core/src/ExpoSQLite.cpp",
  "packages/core/src/ExpoSecureStore.cpp",
  "packages/core/src/FocusModel.cpp",
  "packages/core/src/FreedesktopNotifications.cpp",
  "packages/core/src/FontSizeScaling.cpp",
  "packages/core/src/FrameClock.cpp",
  "packages/core/src/FrameJournal.cpp",
  "packages/core/src/FrameTiming.cpp",
  "packages/core/src/FrameWake.cpp",
  "packages/core/src/ImageContent.cpp",
  "packages/core/src/InputPipeline.cpp",
  "packages/core/src/LineBoxMetrics.cpp",
  "packages/core/src/LinuxAnimationChoreographer.cpp",
  "packages/core/src/LinuxMountingManager.cpp",
  "packages/core/src/ModalHostComponent.cpp",
  "packages/core/src/MountTreeText.cpp",
  "packages/core/src/NitroPlatform.cpp",
  "packages/core/src/NotificationCenter.cpp",
  "packages/core/src/OpenUriPortal.cpp",
  "packages/core/src/OutputScale.cpp",
  "packages/core/src/PinnedFontFamilies.cpp",
  "packages/core/src/ParagraphAttributesSignature.cpp",
  "packages/core/src/ParagraphLayoutCache.cpp",
  "packages/core/src/PlatformColor.cpp",
  "packages/core/src/ReanimatedPlatform.cpp",
  "packages/core/src/RendererLadder.cpp",
  "packages/core/src/ResourceResolver.cpp",
  "packages/core/src/RetainedScene.cpp",
  "packages/core/src/RetriedCommitRelayout.cpp",
  "packages/core/src/ScrollIndicator.cpp",
  "packages/core/src/ScrollEventCadence.cpp",
  "packages/core/src/ScrollPhysics.cpp",
  "packages/core/src/SecretService.cpp",
  "packages/core/src/SeededTestScheduler.cpp",
  "packages/core/src/SerialWorker.cpp",
  "packages/core/src/SerializedSchedulerDelegate.h",
  "packages/core/src/SingleInstanceActivation.cpp",
  "packages/core/src/StubMessageQueue.cpp",
  "packages/core/src/SurfaceCommitGate.cpp",
  "packages/core/src/SurfacePresentationPolicy.cpp",
  "packages/core/src/SvgAdapter.cpp",
  "packages/core/src/SvgContent.cpp",
  "packages/core/src/SwitchContent.cpp",
  "packages/core/src/TextInputSession.cpp",
  "packages/core/src/TextInputV3State.cpp",
  "packages/core/src/TextDirection.cpp",
  "packages/core/src/TextTransform.cpp",
  "packages/core/src/ThermalSampler.cpp",
  "packages/core/src/ToplevelState.cpp",
  "packages/core/src/unistyles/NativePlatform.h",
  "packages/core/src/GpuResourceInvalidation.cpp",
  "packages/core/src/I18n.cpp",
  "packages/core/src/Intl.cpp",
  "packages/core/src/VulkanResultPolicy.cpp",
  "packages/core/src/WaylandDispatchDiagnostics.cpp",
  "packages/core/src/WaylandSerialLedger.cpp",
  "packages/core/src/WindowControlSequence.cpp",
  "packages/core/src/WindowDecorations.cpp",
  "packages/test-harness/modules/t3-native-controls/linux/DpopKeys.cpp",
];

const coverageTool = env["LLVM_COV"] ?? "llvm-cov";
const profileTool = env["LLVM_PROFDATA"] ?? "llvm-profdata";

interface RecordCount {
  readonly covered: number;
  readonly total: number;
}

interface RecordFieldSelector {
  readonly prefix: string;
  readonly valueIndex: number;
}

const readExcludedLines = (absolutePath: string): Set<number> => {
  const excludedLines = new Set<number>();

  for (const [index, sourceLine] of readFileSync(absolutePath, "utf8").split("\n").entries()) {
    const marker = exclusionMarkerPattern.exec(sourceLine);

    if (marker !== null) {
      const reason = marker.groups?.reason ?? "";

      if (reason.trim() === "") {
        throw new Error(`${absolutePath}:${index + FIRST_LINE_NUMBER} has a COV_EXCL marker without a reason`);
      }

      excludedLines.add(index + FIRST_LINE_NUMBER);
    }
  }

  return excludedLines;
};

const collectRecordsByFile = (lcovText: string): Map<string, string[]> => {
  const recordsByFile = new Map<string, string[]>();
  let currentRecords: string[] | null = null;

  for (const lcovLine of lcovText.split("\n")) {
    if (lcovLine.startsWith(SOURCE_FILE_PREFIX)) {
      currentRecords = [];
      recordsByFile.set(lcovLine.slice(SOURCE_FILE_PREFIX.length), currentRecords);
    } else if (lcovLine === END_OF_RECORD) {
      currentRecords = null;
    } else {
      currentRecords?.push(lcovLine);
    }
  }

  return recordsByFile;
};

const countRecords = (
  records: readonly string[],
  excludedLines: ReadonlySet<number>,
  fieldSelector: RecordFieldSelector,
): RecordCount => {
  const values = records
    .filter((record) => record.startsWith(fieldSelector.prefix))
    .map((record) => record.slice(fieldSelector.prefix.length).split(","))
    .filter((fields) => !excludedLines.has(Number(fields[LINE_NUMBER_FIELD_INDEX])))
    .map((fields) => fields[fieldSelector.valueIndex] ?? UNCOVERED);

  return {
    covered: values.filter((value) => value !== UNCOVERED && Number(value) > ZERO_HITS).length,
    total: values.length,
  };
};

const formatPercent = (count: RecordCount): string =>
  count.total === NO_RECORDS
    ? FULL_COVERAGE_PERCENT.toFixed(PERCENT_DECIMALS)
    : ((count.covered / count.total) * PERCENT_SCALE).toFixed(PERCENT_DECIMALS);

const findRecords = (recordsByFile: ReadonlyMap<string, string[]>, scopedPath: string): readonly string[] | null => {
  const absolutePath = path.join(repositoryRoot, scopedPath);

  for (const [reportedPath, records] of recordsByFile) {
    if (path.resolve(buildDirectory, reportedPath) === absolutePath) {
      return records;
    }
  }

  return null;
};

const buildCoverageFailures = (scopedPath: string, lines: RecordCount, branches: RecordCount): readonly string[] => {
  const failures: string[] = [];

  if (lines.total === NO_RECORDS) {
    failures.push(`${scopedPath}: the lcov export carried no line records; check the llvm-cov version`);
  }

  if (lines.covered !== lines.total) {
    failures.push(`${scopedPath}: line coverage is ${formatPercent(lines)}%, the gate is ${FULL_COVERAGE_PERCENT}%`);
  }

  if (branches.covered !== branches.total) {
    failures.push(
      `${scopedPath}: branch coverage is ${formatPercent(branches)}%, the gate is ${FULL_COVERAGE_PERCENT}%`,
    );
  }

  return failures;
};

const gradeSource = (recordsByFile: ReadonlyMap<string, string[]>, scopedPath: string): readonly string[] => {
  const records = findRecords(recordsByFile, scopedPath);

  if (records === null) {
    return [`${scopedPath}: no coverage mapping in the profile; is it compiled into rnl_core_tests?`];
  }

  const excludedLines = readExcludedLines(path.join(repositoryRoot, scopedPath));
  const lines = countRecords(records, excludedLines, { prefix: LINE_RECORD_PREFIX, valueIndex: HIT_VALUE_INDEX });
  const branches = countRecords(records, excludedLines, {
    prefix: BRANCH_RECORD_PREFIX,
    valueIndex: TAKEN_VALUE_INDEX,
  });

  stdout.write(
    `${scopedPath}: lines ${formatPercent(lines)}% (${lines.covered}/${lines.total}), ` +
      `branches ${formatPercent(branches)}% (${branches.covered}/${branches.total})\n`,
  );

  return buildCoverageFailures(scopedPath, lines, branches);
};

const runTestBinary = (): void => {
  const testRun = spawnSync(testBinaryPath, [], {
    cwd: buildDirectory,
    env: { ...env, LLVM_PROFILE_FILE: rawProfilePath },
    stdio: "inherit",
  });

  if (testRun.status !== SUCCESSFUL_EXIT_STATUS) {
    throw new Error(`${testBinaryPath} exited with status ${String(testRun.status)}`);
  }
};

const exportLcov = (): string => {
  execFileSync(profileTool, ["merge", "-sparse", rawProfilePath, "-o", mergedProfilePath], { stdio: "inherit" });

  return execFileSync(
    coverageTool,
    ["export", testBinaryPath, `--instr-profile=${mergedProfilePath}`, "--format=lcov"],
    { encoding: "utf8", maxBuffer: EXPORT_BUFFER_BYTES },
  );
};

if (existsSync(testBinaryPath)) {
  rmSync(coverageDirectory, { force: true, recursive: true });
  mkdirSync(coverageDirectory, { recursive: true });
  runTestBinary();

  const recordsByFile = collectRecordsByFile(exportLcov());
  const failures = scopedSourcePaths.flatMap((scopedPath) => gradeSource(recordsByFile, scopedPath));

  for (const failure of failures) {
    stdout.write(`${failure}\n`);
  }

  process.exitCode = failures.length === NO_RECORDS ? SUCCESSFUL_EXIT_STATUS : FAILURE_EXIT_STATUS;
} else {
  stdout.write(`${testBinaryPath} is missing. Build it with "cmake --build build/test --target rnl_core_tests".\n`);
  process.exitCode = FAILURE_EXIT_STATUS;
}
