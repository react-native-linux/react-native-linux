// The liveness half of issue #263: a requestAnimationFrame loop keeps running while nothing else repaints.
//
// hello_react --fabric packages/core/test-bundles/raf-idle.js
// rnl_window --fabric packages/core/test-bundles/raf-idle.js --frames 240
//
// The bundle commits one static view and nothing more until tick 120, so after the first frame there is no mounting
// damage, no scroll and no native animation — nothing that would make the window redraw except the pending rAF
// request itself. `ReactHost::hasPendingTimers` is what reports that request to the frame clock, and a frame
// clock that did not count it would let an occluded or inactive-workspace window stop drawing, which is what
// react-native#57592 looks like from JavaScript: rAF stalls until something else wakes the loop up.
//
// What this fixture proves and what it does not: cage always delivers `wl_surface.frame`, and no scenario step
// can suspend it, so this is "the loop keeps ticking while nothing else repaints" — never "the loop ticks on the
// fallback timeout alone". The fallback claim is proved in
// `AnimationFrameQueueTest.TheFallbackDeadlineKeepsDrawingWhenOnlyAnAnimationFrameIsPending`, which composes the
// queue with `FrameClock` the way `WindowSession::hasPendingWork` does and never lets a frame callback arrive.
//
// The tick lines are the proof. They are printed every thirtieth callback so a run of a few hundred frames is a
// handful of lines rather than a wall, and the counter is monotonic, so "kept ticking" is an ordered trace
// assertion rather than a screenshot.
//
// The scenario also moves the pointer meanwhile: neither a loop that changes nothing (#1005) nor input may run it
// ahead of the display, so the ninety ticks up to tick 120 take at least 1400ms of a 60 Hz output.
//
// Tick 120 changes the color. The frame that shows it ends the span without a presented frame that `minIdleGapMs`
// measures, so an idle tick that presents fails the scenario.

const surfaceId = 1;
const fabric = globalThis.nativeFabricUIManager;

if (fabric === undefined) {
  throw new Error('nativeFabricUIManager was not installed');
}

// One unflattened view and nothing else, because the point of the fixture is what happens between commits.
const boxHandle = {};
const box = fabric.createNode(
  2,
  'View',
  surfaceId,
  { marginLeft: 40, marginTop: 40, width: 160, height: 90, backgroundColor: 0xff3366cc | 0 },
  boxHandle,
);
const rootChildren = fabric.createChildSet();

fabric.appendChildToSet(rootChildren, box);
fabric.completeRoot(surfaceId, rootChildren);

const TICK_REPORT_INTERVAL = 30;
const RECOLOR_TICK = 120;
const SHORTEST_NINETY_TICKS_MS = 1400;

let tickCount = 0;
let firstReportTimestamp = 0;

const tick = (timestamp) => {
  tickCount += 1;

  if (tickCount % TICK_REPORT_INTERVAL === 0) {
    console.log('raf-idle: tick ' + tickCount);
  }

  if (tickCount === TICK_REPORT_INTERVAL) {
    firstReportTimestamp = timestamp;
  }

  if (tickCount === RECOLOR_TICK) {
    if (timestamp - firstReportTimestamp < SHORTEST_NINETY_TICKS_MS) {
      console.log('raf-idle: outran the display');
    }

    const recoloredChildren = fabric.createChildSet();

    fabric.appendChildToSet(recoloredChildren, fabric.cloneNodeWithNewProps(box, { backgroundColor: 0xff98c379 | 0 }));
    fabric.completeRoot(surfaceId, recoloredChildren);
  }

  requestAnimationFrame(tick);
};

requestAnimationFrame(tick);

console.log('raf-idle: committed surface ' + surfaceId);
