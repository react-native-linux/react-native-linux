import type { ElementBounds } from "./e2e/t3code-header.ts";
import type { Session } from "./t3code-header.ts";
import { strict as assert } from "node:assert";
import { checkWindow } from "./t3code-threads.ts";

const HALF = 0.5;
/** The development bundle's warning toast covers the middle of the composer, so a click lands this far inside the right end. */
const CLICK_INSET = 16;
const PLACEHOLDER = "Ask anything";
/** A point in the feed, above the composer however tall it has grown. */
const FEED_POINT = "800 200";
const DRAFT = "alpha\nbeta\ngamma";
const REPLY_TO_RETURN = "sent by return";

const press = (name: string): string[] => [`key ${name} press`, `key ${name} release`];
const chord = (modifier: string, name: string): string[] => [
  `key ${modifier} press`,
  ...press(name),
  `key ${modifier} release`,
];
/** The variant inserts Shift+Return's line break in JavaScript, which a key sent within a frame of it overtakes. */
const LINE_BREAK = ["sleep 300", ...chord("Shift_L", "Return"), "sleep 300"];

const find = (elements: readonly ElementBounds[], name: string, value: unknown): ElementBounds => {
  const element = elements.find(
    (candidate) => (name === "component" ? candidate.component : candidate.label) === value,
  );
  assert.ok(element, `no ${name} ${String(value)}`);

  return element;
};

const click = ({ bottom, right, top }: ElementBounds): string[] => {
  const point = `${String(Math.round(right - CLICK_INSET))} ${String(Math.round((top + bottom) * HALF))}`;

  return [`move ${point}`, `click ${point}`, "sleep 500"];
};

const checkDraft = (session: Session, name: string, draft: string): Promise<ElementBounds> =>
  checkWindow(session, name, (elements) => {
    const composer = find(elements, "component", "TextInput");
    assert.equal(composer.label, draft);

    return composer;
  });

/** Waits for the turn to end, when Send is back, with `message` in the feed and the composer empty again. */
const checkSent = (session: Session, name: string, message: string): Promise<ElementBounds> =>
  checkWindow(session, name, (elements) => {
    find(elements, "label", message);
    find(elements, "label", "Send");
    const composer = find(elements, "component", "TextInput");
    assert.equal(composer.label, PLACEHOLDER);

    return composer;
  });

/** Writes three lines by pointer and keyboard, the middle one last, and pastes them again after themselves. */
const writeDraft = async (session: Session): Promise<void> => {
  const empty = await checkDraft(session, "composer-empty", PLACEHOLDER);
  session.input.send([...click(empty), "type alpha", ...LINE_BREAK, "type gamma"]);
  await checkDraft(session, "composer-lines", "alpha\ngamma");
  session.input.send([...press("Home"), ...press("Left"), ...LINE_BREAK, "type beta"]);
  await checkDraft(session, "composer-middle", DRAFT);
  session.input.send([...chord("Control_L", "a"), ...chord("Control_L", "c"), ...press("Right"), "sleep 300"]);
  session.input.send(chord("Control_L", "v"));
  await checkDraft(session, "composer-pasted", `${DRAFT}${DRAFT}`);
};

/** Sends the draft with the button, then a second message with Return. */
const sendMessages = async (session: Session): Promise<void> => {
  const send = await checkWindow(session, "composer-send", (elements) => find(elements, "label", "Send"));
  session.input.send(click(send));
  const empty = await checkSent(session, "composer-sent", `${DRAFT}${DRAFT}`);
  session.input.send([...click(empty), `type ${REPLY_TO_RETURN}`, "sleep 500", ...press("Return")]);
  await checkSent(session, "composer-returned", REPLY_TO_RETURN);
};

/** In the open thread: writes and sends by pointer and keyboard, then clicks in the feed, which collapses the composer. */
const exerciseComposer = async (session: Session): Promise<void> => {
  await writeDraft(session);
  await sendMessages(session);
  session.input.send([`move ${FEED_POINT}`, `click ${FEED_POINT}`]);
  await checkDraft(session, "composer-feed-click", PLACEHOLDER);
};

export { exerciseComposer };
