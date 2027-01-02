import { chordsOf, commandOfKey, keyCommandProps } from "./src/native/keyboardChords.linux.ts";
import { describe, expect, it, vi } from "vitest";
import type { PressedKey } from "./src/native/keyboardChords.linux.ts";

const COMMANDS = ["newTask", "files", "paletteNext", "thread.jump.3", "unknown"] as const;

const key = (code: string, overrides: Partial<PressedKey> = {}): PressedKey => ({
  altKey: false,
  code,
  ctrlKey: false,
  isComposing: false,
  metaKey: false,
  repeat: false,
  shiftKey: false,
  ...overrides,
});

describe("keyboard chords", () => {
  it("claims the chord of each enabled command that has one", () => {
    expect(chordsOf(COMMANDS)).toStrictEqual([
      { code: "KeyN", ctrlKey: true },
      { code: "KeyF", ctrlKey: true, shiftKey: true },
      { code: "ArrowDown" },
      { code: "Digit3", ctrlKey: true },
    ]);
  });

  it("runs the command whose chord matches exactly", () => {
    expect(commandOfKey(COMMANDS, key("KeyN", { ctrlKey: true }))).toBe("newTask");
    expect(commandOfKey(COMMANDS, key("KeyF", { ctrlKey: true, shiftKey: true }))).toBe("files");
    expect(commandOfKey(COMMANDS, key("Digit3", { ctrlKey: true }))).toBe("thread.jump.3");
    expect(commandOfKey(["newTask"], key("KeyF", { ctrlKey: true }))).toBeNull();
    expect(commandOfKey(COMMANDS, key("KeyN"))).toBeNull();
    expect(commandOfKey(COMMANDS, key("KeyN", { ctrlKey: true, shiftKey: true }))).toBeNull();
    expect(commandOfKey(COMMANDS, key("KeyN", { altKey: true, ctrlKey: true }))).toBeNull();
    expect(commandOfKey(COMMANDS, key("KeyN", { ctrlKey: true, metaKey: true }))).toBeNull();
    expect(commandOfKey(COMMANDS, key("ArrowDown", { isComposing: true }))).toBeNull();
  });

  it("repeats the palette's arrows and nothing else", () => {
    expect(commandOfKey(COMMANDS, key("ArrowDown", { repeat: true }))).toBe("paletteNext");
    expect(commandOfKey(COMMANDS, key("KeyN", { ctrlKey: true, repeat: true }))).toBeNull();
  });

  it("runs a command only while it is enabled, and ends every key it receives", () => {
    const onCommand = vi.fn<(command: string) => void>();
    const stopPropagation = vi.fn<() => void>();
    const press = (commands: readonly string[]): unknown[][] => {
      const props = keyCommandProps(commands, onCommand);
      props.onKeyDown({ nativeEvent: key("KeyR", { ctrlKey: true, shiftKey: true }), stopPropagation });

      return [...onCommand.mock.calls];
    };

    expect(press(["review"])).toStrictEqual([["review"]]);
    expect(press([])).toStrictEqual([["review"]]);
    expect(press(["review"])).toStrictEqual([["review"], ["review"]]);
    expect(stopPropagation.mock.calls).toStrictEqual([[], [], []]);
    expect(keyCommandProps([], onCommand).keyDownEvents).toStrictEqual([]);
  });
});
