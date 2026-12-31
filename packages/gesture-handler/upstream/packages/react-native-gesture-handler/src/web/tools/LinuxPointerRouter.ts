// Linux has no DOM, so a view cannot listen for pointer events itself. GestureHandlerRootView.linux captures every
// pointer event under it and this router hands each one to the views that would have received it on web: a down
// to every attached view containing its target, and every later event for that pointer to the views that took
// the down, which is what setPointerCapture gives a web view.

import GestureHandlerOrchestrator from './GestureHandlerOrchestrator';

type PointerListener = (event: LinuxPointerEvent) => void;

interface LinuxRect {
  left: number;
  top: number;
  right: number;
  bottom: number;
}

export interface LinuxElement {
  contains(other: LinuxElement): boolean;
  getBoundingClientRect(): LinuxRect;
  readonly children?: ArrayLike<LinuxElement>;
}

export interface LinuxPointerEvent {
  clientX: number;
  clientY: number;
  x: number;
  y: number;
  pointerId: number;
  pointerType: string;
  button: number;
  timeStamp: number;
  tiltX: number;
  tiltY: number;
  target: {
    tagName: string;
    setPointerCapture(pointerId: number): void;
    releasePointerCapture(pointerId: number): void;
    hasPointerCapture(pointerId: number): boolean;
  };
}

export class LinuxView {
  private readonly listeners = new Map<string, Set<PointerListener>>();

  constructor(
    public readonly element: LinuxElement,
    private readonly isContents: boolean
  ) {}

  addEventListener(type: string, listener: PointerListener): void {
    if (!this.listeners.has(type)) {
      this.listeners.set(type, new Set());
    }
    this.listeners.get(type)!.add(listener);
    views.add(this);
  }

  removeEventListener(type: string, listener: PointerListener): void {
    this.listeners.get(type)?.delete(listener);
  }

  getBoundingClientRect(): LinuxRect {
    return this.isContents
      ? contentsBoundingRect(this.element)
      : this.element.getBoundingClientRect();
  }

  getAttribute(_name: string): string | null {
    return null;
  }

  dispatch(type: string, event: LinuxPointerEvent): void {
    this.listeners.get(type)?.forEach((listener) => listener(event));
  }
}

const hasBox = ({ left, top, right, bottom }: LinuxRect) =>
  right > left || bottom > top;

// The hook API's detector is a display: contents view, which has no box of its own: its bounds are its children's,
// as the web engine's getEffectiveBoundingRect derives them.
function contentsBoundingRect(element: LinuxElement): LinuxRect {
  const childRects = Array.from(element.children ?? [], (child) =>
    child.getBoundingClientRect()
  ).filter(hasBox);
  if (childRects.length === 0) {
    return element.getBoundingClientRect();
  }

  return {
    left: Math.min(...childRects.map((child) => child.left)),
    top: Math.min(...childRects.map((child) => child.top)),
    right: Math.max(...childRects.map((child) => child.right)),
    bottom: Math.max(...childRects.map((child) => child.bottom)),
  };
}

const views = new Set<LinuxView>();
const activeGestures = new Set<unknown>();
let isContactOpen = false;
let isContactClaimed = false;

// A gesture that activates takes the pointer from React: GestureHandlerRootView.linux claims the responder, so a
// Pressable under it ends with pressOut and no press, as RNGH cancels the JavaScript responder on Android and iOS.
export function setLinuxGestureActive(gesture: unknown, isActive: boolean): void {
  if (isActive) {
    activeGestures.add(gesture);
  } else {
    activeGestures.delete(gesture);
  }
}

// Every gesture but a Native one also claims the contacts, which stops their click and Switch change. The claim
// outlives the gesture, which ends before the release reaches React. A gesture activated by hand after the last
// contact lifted claims nothing: no release would follow to clear it.
export function claimLinuxContact(): void {
  isContactClaimed = isContactOpen;
}

export function releaseLinuxContacts(remaining: number): void {
  if (remaining === 0) {
    isContactOpen = false;
    isContactClaimed = false;
  }
}

export function isLinuxContactClaimed(): boolean {
  return isContactClaimed;
}

export function isLinuxResponderClaimed(): boolean {
  return isContactClaimed || activeGestures.size > 0;
}
const captures = new Map<number, LinuxView[]>();
const capturedTarget = {
  tagName: 'VIEW',
  setPointerCapture() {},
  releasePointerCapture() {},
  hasPointerCapture: () => true,
};

export function forgetLinuxView(view: LinuxView): void {
  views.delete(view);
}

export interface RootPointerEvent {
  target: unknown;
  nativeEvent: {
    clientX: number;
    clientY: number;
    pointerId: number;
    pointerType?: string;
    button?: number;
    tiltX?: number;
    tiltY?: number;
  };
  timeStamp: number;
}

export function routeLinuxPointerEvent(
  type: 'pointerdown' | 'pointermove' | 'pointerup' | 'pointercancel',
  rootEvent: RootPointerEvent
): void {
  const { nativeEvent } = rootEvent;
  const event: LinuxPointerEvent = {
    clientX: nativeEvent.clientX,
    clientY: nativeEvent.clientY,
    x: nativeEvent.clientX,
    y: nativeEvent.clientY,
    pointerId: nativeEvent.pointerId,
    pointerType: nativeEvent.pointerType ?? 'mouse',
    button: nativeEvent.button ?? 0,
    timeStamp: rootEvent.timeStamp,
    tiltX: nativeEvent.tiltX ?? 0,
    tiltY: nativeEvent.tiltY ?? 0,
    target: capturedTarget,
  };

  // The web orchestrator resets finished handlers in a microtask, which a browser runs between two pointer events.
  // React Native dispatches every event of one batch in a single task, so without this a press would find its own
  // handler still finished, and a gesture activating after an active Native handler ended would be cancelled by it.
  GestureHandlerOrchestrator.instance.cleanupFinishedHandlers();

  if (type === 'pointerdown') {
    // Only the primary button and a finger are touches, so only they are released by releaseLinuxContacts.
    isContactOpen ||= event.button === 0;
    const target = rootEvent.target as LinuxElement;
    const receivers = [...views].filter((view) =>
      view.element.contains(target)
    );
    captures.set(event.pointerId, receivers);
    receivers.forEach((view) => view.dispatch(type, event));
    return;
  }

  const receivers = captures.get(event.pointerId) ?? [];
  if (type !== 'pointermove') {
    captures.delete(event.pointerId);
  }
  receivers.forEach((view) => view.dispatch(type, event));
}
