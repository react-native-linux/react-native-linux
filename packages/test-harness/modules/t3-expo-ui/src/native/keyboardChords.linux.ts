export interface KeyChord {
  readonly code: string;
  readonly ctrlKey?: boolean;
  readonly shiftKey?: boolean;
}

export interface PressedKey {
  readonly code: string;
  readonly ctrlKey: boolean;
  readonly shiftKey: boolean;
  readonly altKey: boolean;
  readonly metaKey: boolean;
  readonly repeat: boolean;
  readonly isComposing: boolean;
}

// T3 Code's iOS table, with Control where an iPad has Command.
const CHORDS: ReadonlyMap<string, KeyChord> = new Map([
  ["newTask", { code: "KeyN", ctrlKey: true }],
  ["commandPalette", { code: "KeyK", ctrlKey: true }],
  ["focusSearch", { code: "KeyF", ctrlKey: true }],
  ["paletteNext", { code: "ArrowDown" }],
  ["palettePrevious", { code: "ArrowUp" }],
  ["paletteDismiss", { code: "Escape" }],
  ["back", { code: "BracketLeft", ctrlKey: true }],
  ["files", { code: "KeyF", ctrlKey: true, shiftKey: true }],
  ["terminal", { code: "KeyT", ctrlKey: true, shiftKey: true }],
  ["review", { code: "KeyR", ctrlKey: true, shiftKey: true }],
  ["copyThreadReference", { code: "KeyC", ctrlKey: true, shiftKey: true }],
  ["toggleSidebar", { code: "Backslash", ctrlKey: true }],
  ["cycleHost", { code: "KeyH", ctrlKey: true, shiftKey: true }],
  ...Array.from({ length: 9 }, (_, index): [string, KeyChord] => [
    `thread.jump.${index + 1}`,
    { code: `Digit${index + 1}`, ctrlKey: true },
  ]),
]);

const HELD_COMMANDS: ReadonlySet<string> = new Set(["paletteNext", "palettePrevious"]);

export const chordsOf = (commands: readonly string[]): KeyChord[] =>
  commands.flatMap((command) => CHORDS.get(command) ?? []);

/** The enabled command a key runs, if any. Only the palette's arrows repeat while held. */
export const commandOfKey = <Command extends string>(
  commands: readonly Command[],
  key: PressedKey,
): Command | null =>
  commands.find((command) => {
    const chord = CHORDS.get(command);

    return (
      chord !== undefined &&
      !key.isComposing &&
      !key.altKey &&
      !key.metaKey &&
      chord.code === key.code &&
      (chord.ctrlKey ?? false) === key.ctrlKey &&
      (chord.shiftKey ?? false) === key.shiftKey &&
      (!key.repeat || HELD_COMMANDS.has(command))
    );
  }) ?? null;

/**
 * The key props of a `T3KeyboardCommands` view. A key it receives ends there, as on iOS, where the command palette's
 * Modal is outside the responder chain of the view around the app.
 */
export const keyCommandProps = <Command extends string>(
  commands: readonly Command[],
  onCommand: (command: Command) => void,
) => ({
  keyDownEvents: chordsOf(commands),
  onKeyDown: (event: { readonly nativeEvent: PressedKey; stopPropagation: () => void }) => {
    event.stopPropagation();
    const command = commandOfKey(commands, event.nativeEvent);
    if (command !== null) onCommand(command);
  },
});
