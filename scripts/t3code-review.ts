import { read, retry } from "./t3code-header.ts";
import type { Session } from "./t3code-header.ts";
import { strict as assert } from "node:assert";
import { checkWindow } from "./t3code-threads.ts";
import { execFileSync } from "node:child_process";
import { gradeScreenshot } from "./e2e/grade.ts";
import { isRecord } from "./e2e/fields.ts";
import path from "node:path";
import { windowBinaryPath } from "./e2e-processes.ts";
import { writeFileSync } from "node:fs";

interface ReviewFixture {
  readonly baseDirectory: string;
  /** Holds the session bus of the running window, which a second launch hands its link to. */
  readonly environment: NodeJS.ProcessEnv;
  readonly goldensDirectory: string;
  readonly runT3: (cliArguments: readonly string[]) => Promise<string>;
}

const FILES = ["first.ts", "second.ts"];
/** The diff and the list of files beside it. */
const PLACES = 2;

const SCREENSHOT = {
  crop: { height: 288, left: 380, top: 64, width: 640 },
  golden: "t3code-review.png",
  maxDifferentPixels: 0,
};
const COLOURS_TIMEOUT_MS = 30_000;

/** Commits two files to the project and changes one line in each. */
const changeProject = (project: string): void => {
  const git = (...gitArguments: readonly string[]): void => {
    execFileSync("git", [
      "-C",
      project,
      "-c",
      "user.name=fixture",
      "-c",
      "user.email=fixture@example.invalid",
      ...gitArguments,
    ]);
  };
  const write = (value: string): void => {
    for (const file of FILES) {
      writeFileSync(path.join(project, file), `const kept = true;\nconst changed = ${value};\n`);
    }
  };
  write("1");
  git("add", "--all");
  git("commit", "--quiet", "--message", "base");
  write("2");
};

/** The link the T3 server gives the first thread of `project`, as the app's own scheme takes it. */
const threadLink = async ({ baseDirectory, runT3 }: ReviewFixture, project: string): Promise<string> => {
  const list = await runT3(["thread", "list", "--project", project, "--json", "--base-dir", baseDirectory]);
  const threads: unknown = JSON.parse(list);
  const [thread]: readonly unknown[] = Array.isArray(threads) ? threads : [];
  assert.ok(isRecord(thread) && typeof thread["link"] === "string", "The T3 server lists no thread");

  return thread["link"].replace("https://app.t3.codes/", "t3code://");
};

/** Opens the review of a changed project by its link and checks that the coloured diff is there, not the raw patch. */
const exerciseReview = async (session: Session, fixture: ReviewFixture): Promise<void> => {
  const project = path.join(fixture.baseDirectory, "projects", "Alpha");
  changeProject(project);
  const link = `${await threadLink(fixture, project)}/review`;
  execFileSync(windowBinaryPath, ["--fabric", "forwarded", link], { env: fixture.environment });
  await checkWindow(session, "review", (elements) => {
    const labels = elements.map(({ label }) => label);
    for (const file of FILES) {
      assert.equal(labels.filter((label) => label === file).length, PLACES, `${file} is not in the diff and the list`);
    }
    assert.ok(labels.includes("const changed = 2;"), "The diff shows no changed line");
    assert.ok(!labels.some((label) => String(label).includes("raw patch")), "The review shows the raw patch");
  });
  // The rows are drawn first and get their colours from the highlighter later, which the visual tree does not show.
  const screenshotPath = path.join(session.artifacts, "threads-review.png");
  await retry(async () => {
    await read(session, "TakeScreenshot", screenshotPath);
    assert.deepEqual(gradeScreenshot(SCREENSHOT, fixture.goldensDirectory, screenshotPath).failures, []);
  }, COLOURS_TIMEOUT_MS);
};

export { exerciseReview };
