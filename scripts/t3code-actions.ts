import { bounds, checkHeaderBounds, unique } from "./e2e/t3code-header.ts";
import { chord, click, press } from "./t3code-composer.ts";
import { read, retry, waitFor } from "./t3code-header.ts";
import type { Session } from "./t3code-header.ts";
import { strict as assert } from "node:assert";
import { checkWindow } from "./t3code-threads.ts";

const HALF = 0.5;
const WINDOW_WIDTH = 1280;

/** Waits for a node whose name starts with `name`, or for none. */
const checkNamed = (session: Session, name: string, isShown = true): Promise<void> =>
  waitFor(
    session,
    `${isShown ? "no " : ""}${name}`,
    (nodes) => nodes.some((node) => typeof node["name"] === "string" && node["name"].startsWith(name)) === isShown,
  );

const checkScreen = (session: Session, title: string): Promise<void> =>
  waitFor(session, `the ${title} screen`, (nodes) =>
    nodes.some(({ name, role }) => name === title && role === "heading"),
  );

const clickLabel = async (session: Session, label: string): Promise<void> => {
  const point = await retry(async () => {
    const { roots } = await read(session, "DumpVisualTree");
    const element = unique(bounds(roots), label);
    checkHeaderBounds(element, WINDOW_WIDTH);

    return `${String(Math.round((element.left + element.right) * HALF))} ${String(Math.round((element.top + element.bottom) * HALF))}`;
  });
  session.input.send([`move ${point}`, `click ${point}`]);
};

const openMenu = async (session: Session, button: string, item: string): Promise<void> => {
  await clickLabel(session, button);
  await checkNamed(session, item);
};

const dismiss = async (session: Session, name: string): Promise<void> => {
  session.input.send(press("Escape"));
  await checkNamed(session, name, false);
};

/**
 * One header menu by keyboard: Escape returns focus to its button, which Return opens again, and Return on the
 * highlighted item opens that item's screen, which Ctrl+[ leaves.
 */
const checkMenu = async (
  session: Session,
  { button, item, screen }: Readonly<{ button: string; item: string; screen: string }>,
): Promise<void> => {
  await openMenu(session, button, item);
  await dismiss(session, item);
  session.input.send(press("Return"));
  await checkNamed(session, item);
  session.input.send(press("Return"));
  await checkScreen(session, screen);
  await checkWindow(session, `actions-${screen}`, (elements) => unique(elements, "Back to chat"));
  session.input.send(chord("Control_L", "bracketleft"));
  await checkNamed(session, "Git controls");
};

/** An open header menu keeps the app's chords from the thread behind it, which Escape then finds. */
const checkMenuKeys = async (session: Session): Promise<void> => {
  await openMenu(session, "Git controls", "Review changes");
  session.input.send(chord("Control_L", "n"));
  await dismiss(session, "Review changes");
  await checkScreen(session, "Code fence");
};

/** Opens the files pane by keyboard: focus returns to Git controls from its menu, and Open files is before it. */
const checkFiles = async (session: Session): Promise<void> => {
  await openMenu(session, "Git controls", "Review changes");
  await dismiss(session, "Review changes");
  session.input.send([...chord("Shift_L", "Tab"), ...press("Return")]);
  await checkNamed(session, "Close inspector");
  await checkWindow(session, "actions-files", (elements) => unique(elements, "Close inspector"));
  await clickLabel(session, "Close inspector");
  await checkNamed(session, "Close inspector", false);
};

/** The open palette's chords are its own: after Ctrl+N, Escape finds the same thread. */
const checkPaletteKeys = async (session: Session): Promise<void> => {
  session.input.send(chord("Control_L", "k"));
  await checkNamed(session, "Search commands");
  session.input.send(chord("Control_L", "n"));
  await dismiss(session, "Search commands");
  await checkScreen(session, "Code fence");
};

/** Ctrl+4 runs the palette's fourth result, Open settings, whose first page beside the list is Appearance. */
const checkPaletteRun = async (session: Session): Promise<void> => {
  // T3 Code keeps a closed palette for 400 ms, in which Ctrl+K opens nothing.
  session.input.send(["sleep 500", ...chord("Control_L", "k")]);
  await checkNamed(session, "Search commands");
  session.input.send(chord("Control_L", "4"));
  await checkScreen(session, "Appearance");
};

/** A sheet's own stack keeps its Back: Thread settings, its Runtime page, and back. */
const checkSheetBack = async (session: Session): Promise<void> => {
  const settings = await checkWindow(session, "actions-settings-button", (elements) => {
    const button = elements.find(({ label }) => String(label).startsWith("Model and reasoning settings"));
    assert.ok(button, "The composer has no settings button");

    return button;
  });
  session.input.send(click(settings));
  const runtime = await checkWindow(session, "actions-thread-settings", (elements) => unique(elements, "Runtime"));
  session.input.send(click(runtime));
  await checkScreen(session, "Runtime");
  await clickLabel(session, "Go back");
  await checkScreen(session, "Thread settings");
  session.input.send(chord("Control_L", "bracketleft"));
  await checkNamed(session, "Thread settings", false);
};

const checkComposerChord = async (session: Session): Promise<void> => {
  const composer = await checkWindow(session, "actions-composer", (elements) => {
    const field = elements.find(({ component }) => component === "TextInput");
    assert.ok(field, "The thread has no composer");

    return field;
  });
  session.input.send([...click(composer), ...chord("Control_L", "n")]);
  await checkScreen(session, "New thread");
};

/** In the open thread: its header buttons and menus, the files pane, and the chords. */
const exerciseActions = async (session: Session): Promise<void> => {
  // Beside the list, the thread has no Back, as on iOS.
  await checkNamed(session, "Git controls");
  await checkNamed(session, "Go back", false);
  await checkMenu(session, { button: "Git controls", item: "Review changes", screen: "Changes" });
  await checkMenu(session, { button: "Terminal", item: "Open new terminal", screen: "Terminal" });
  await checkMenuKeys(session);
  await checkFiles(session);
  await checkSheetBack(session);
  await checkPaletteKeys(session);
  // From here the thread is left for good: both replace it, as upstream.
  await checkComposerChord(session);
  await checkPaletteRun(session);
};

export { exerciseActions };
