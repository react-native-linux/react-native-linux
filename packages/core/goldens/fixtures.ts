import type { ToleranceBudget } from "./png-diff.ts";

interface GoldenFixture {
  readonly bundleFileName: string;
  readonly goldenFileName: string;
  readonly renderFlag: string;
  /** Whatever the flag needs after the output path. Empty for the flags that need nothing. */
  readonly renderArguments: readonly string[];
  /**
   * Opts a fixture out of `png-diff.ts`'s zero-tolerance default. No fixture currently sets it — see #314: #307's
   * `emoji.png` drift turned out to be a stale `packages/core/fonts` falling through to fontconfig's system
   * emoji face, not FreeType scaler rounding, and ten renders against a correctly vendored host reproduce the
   * checked-in golden byte-for-byte. The field, `compareImagesWithTolerance` and its spec stay — a real
   * cross-build rasteriser difference is still a category of drift the raster rig has no other answer for.
   */
  readonly tolerance?: ToleranceBudget;
}

const fixtures: readonly GoldenFixture[] = [
  { bundleFileName: "fabric-view.js", goldenFileName: "fabric-view.png", renderArguments: [], renderFlag: "--golden" },
  { bundleFileName: "view-props.js", goldenFileName: "view-props.png", renderArguments: [], renderFlag: "--golden" },
  {
    bundleFileName: "svg-shapes.js",
    goldenFileName: "svg-shapes.png",
    renderArguments: ["300", "340"],
    renderFlag: "--golden",
  },
  // #119: one card under direction ltr and rtl, its logical edges, row order and start radius resolved per side.
  { bundleFileName: "rtl-layout.js", goldenFileName: "rtl-layout.png", renderArguments: [], renderFlag: "--golden" },
  // #72: a paragraph's base direction from writingDirection or the inherited layout direction, in Latin text.
  { bundleFileName: "rtl-text.js", goldenFileName: "rtl-text.png", renderArguments: [], renderFlag: "--golden" },
  { bundleFileName: "rtl-script.js", goldenFileName: "rtl-script.png", renderArguments: [], renderFlag: "--golden" },
  // #253: each textAlign value in a left-to-right and a right-to-left paragraph; start and end follow the direction.
  { bundleFileName: "text-align.js", goldenFileName: "text-align.png", renderArguments: [], renderFlag: "--golden" },
  // #104: a turn about each transformOrigin over the unturned frame, and what perspective reduces to.
  {
    bundleFileName: "transform-origin.js",
    goldenFileName: "transform-origin.png",
    renderArguments: [],
    renderFlag: "--golden",
  },
  // #99: the fill, the gradient, the ring, the content clip and the child clip all cut by one rounded box.
  { bundleFileName: "rounded-box.js", goldenFileName: "rounded-box.png", renderArguments: [], renderFlag: "--golden" },
  {
    bundleFileName: "overflow-border.js",
    goldenFileName: "overflow-border.png",
    renderArguments: ["560", "220"],
    renderFlag: "--golden",
  },
  // #100: per-side colours, transparent edges, hairline widths and the corner mitres, at three scales.
  // 700 points tall rather than the default 600: the dashed and dotted row of #101 is a sixth row of tiles.
  {
    bundleFileName: "border-matrix.js",
    goldenFileName: "border-matrix.png",
    renderArguments: ["800", "700"],
    renderFlag: "--golden",
  },
  // Text is reproducible only against the fonts scripts/vendor-fonts.ts pins into packages/core/fonts.
  // Issue #41: the flag also asserts that each box still holds the paragraph it was measured for.
  { bundleFileName: "text.js", goldenFileName: "text.png", renderArguments: [], renderFlag: "--text-fit-golden" },
  // The vertical-metrics matrix of #110: every row draws its measured frame under its painted line box.
  {
    bundleFileName: "text-metrics.js",
    goldenFileName: "text-metrics.png",
    renderArguments: [],
    renderFlag: "--text-fit-golden",
  },
  // #249: the fallback chain, pictured. Every row below the Latin control needs a face Noto Sans does not have.
  // The flag asserts the emoji face's own ascent did not push the line box past the frame Yoga measured.
  // #307/#314: what looked like FreeType scaler rounding was a stale `packages/core/fonts` falling through to Fontconfig's system emoji face. Ten renders against a correctly vendored host reproduce this golden byte-for-byte, so this fixture carries zero tolerance like every other raster golden.
  {
    bundleFileName: "emoji.js",
    goldenFileName: "emoji.png",
    renderArguments: [],
    renderFlag: "--text-fit-golden",
  },
  // Issue #250's text-style matrix, proved at two font sizes: letterSpacing, textTransform, textDecorationLine
  // (with textDecorationColor and textDecorationStyle), textShadow* and fontVariant. Docs/cpp-toolchain.md's
  // *Text*, *Props implemented* table names the same rows.
  {
    bundleFileName: "text-style-matrix.js",
    goldenFileName: "text-style-matrix.png",
    renderArguments: ["960", "800"],
    renderFlag: "--text-fit-golden",
  },
  // Issue #251: head, middle, tail and clip, each at numberOfLines 1 and 2.
  // The bold amber fragment sits where the cut falls, and the last row is one token wider than its box.
  // `--text-fit-golden` asserts every truncated paragraph still fits the frame it was measured for.
  // The three-backgroundColor row proves #37926: the ellipsis carries the style of the fragment holding the first removed byte, not a kept neighbour's.
  {
    bundleFileName: "ellipsize.js",
    goldenFileName: "ellipsize.png",
    renderArguments: ["880", "960"],
    renderFlag: "--text-fit-golden",
  },
  // #372: what an unset fontFamily, "sans-serif" and "system-ui" resolve to — the vendored Noto Sans, asked for directly rather than through fontconfig, so a host's own sans-serif alias cannot answer it.
  // "serif" and "monospace" are fontconfig's own answer and are not reproducible across hosts.
  // They are proved instead by the proof-only `font-generics-fontconfig.js` fixture below, which carries no checked-in golden.
  {
    bundleFileName: "font-generics.js",
    goldenFileName: "font-generics.png",
    renderArguments: [],
    renderFlag: "--text-fit-golden",
  },
  { bundleFileName: "damage.js", goldenFileName: "damage.png", renderArguments: [], renderFlag: "--damage-golden" },
  // Issue #35: this render flag is itself the assertion, and the PNG it writes is the paint side of that proof.
  {
    bundleFileName: "hit-paint.js",
    goldenFileName: "hit-paint.png",
    renderArguments: [],
    renderFlag: "--hit-paint-golden",
  },
  // Images are reproducible only against the asset packages/core/scripts/make-test-image.ts generates.
  { bundleFileName: "image.js", goldenFileName: "image.png", renderArguments: [], renderFlag: "--golden" },
  // Issue #1059: lossy, lossless and transparent WebP beside the PNG two of them were made from.
  { bundleFileName: "image-webp.js", goldenFileName: "image-webp.png", renderArguments: [], renderFlag: "--golden" },
  // Issue #301: the post-`onLoad` tint, proving the settle waits for the handler's commit and not only the decode.
  {
    bundleFileName: "image-onload.js",
    goldenFileName: "image-onload.png",
    renderArguments: [],
    renderFlag: "--golden",
  },
  // Issue #46: the flag asserts the first frame's geometry equals the settled frame's, which is rn-macos#2857.
  {
    bundleFileName: "scroll-first-frame.js",
    goldenFileName: "scroll-first-frame.png",
    renderArguments: [],
    renderFlag: "--first-frame-golden",
  },
  // Three wheel notches is 120 points of travel; a ScrollView at rest at zero would prove nothing at all.
  {
    bundleFileName: "scroll.js",
    goldenFileName: "scroll.png",
    renderArguments: ["160", "100", "3"],
    renderFlag: "--scroll-to",
  },
  // Issue #1043: a list that rests at 120.5 is drawn at 121, so its borders and text are not smeared over two rows.
  {
    bundleFileName: "scroll-device-pixels.js",
    goldenFileName: "scroll-device-pixels.png",
    renderArguments: ["160", "100", "3"],
    renderFlag: "--scroll-to",
  },
  // Issue #840: a wheel over a row that only scrolls sideways scrolls the page under it.
  {
    bundleFileName: "scroll-axis-row.js",
    goldenFileName: "scroll-axis-row.png",
    renderArguments: ["160", "160", "2"],
    renderFlag: "--scroll-to",
  },
  // #241: a ScrollView resting at the `contentOffset` it mounted with, which is inside its own `contentInset`.
  // Fifty points of bare panel above the first row is the inset.
  // Without that band the first frame read the content box as the range; at offset zero the prop never landed.
  {
    bundleFileName: "scroll-inset.js",
    goldenFileName: "scroll-inset.png",
    renderArguments: [],
    renderFlag: "--golden",
  },
  // #239: four notches is 160 points and page two starts at 150, so a carousel resting at 160 is a broken snap.
  {
    bundleFileName: "scroll-paging.js",
    goldenFileName: "scroll-paging.png",
    renderArguments: ["180", "100", "4"],
    renderFlag: "--scroll-to",
  },
  // #240: the two rows the fixture prepends above the anchor are 160 points of content.
  // The picture after the prepend is the picture before it only if the offset moved from 120 to 280 with them.
  {
    bundleFileName: "scroll-maintain-position.js",
    goldenFileName: "scroll-maintain-position.png",
    renderArguments: ["160", "100", "3"],
    renderFlag: "--maintain-position-golden",
  },
  {
    bundleFileName: "focus.js",
    goldenFileName: "focus.png",
    renderArguments: ["3"],
    renderFlag: "--focus-tab",
  },
  // Issue #248: the other half of focus-visible — a click focuses the same first box Tab does, and draws no ring.
  {
    bundleFileName: "focus.js",
    goldenFileName: "focus-click.png",
    renderArguments: ["100", "120"],
    renderFlag: "--focus-click",
  },
  // Issue #266: the second Tab reaches a link that wraps, and each of its two lines gets a ring.
  {
    bundleFileName: "focus-link.js",
    goldenFileName: "focus-link.png",
    renderArguments: ["2"],
    renderFlag: "--focus-tab",
  },
  // Issue #248's scroll-into-view regression proof: a programmatic focus() reveals an offscreen ScrollView child.
  // Tag 14 is row4, the fifth and last row focus-scroll-list.js stacks below the viewport at rest.
  {
    bundleFileName: "focus-scroll-list.js",
    goldenFileName: "focus-command.png",
    renderArguments: ["14"],
    renderFlag: "--focus-command-golden",
  },
  // Issue #257: twenty 60 Hz frames is 333 ms, which the four 100 ms frames of the fixture put on the last one.
  // That is the frame the durations in the file select, and not the twentieth frame of the display.
  {
    bundleFileName: "animated-image.js",
    goldenFileName: "animated-image.png",
    renderArguments: ["20"],
    renderFlag: "--animated-image",
  },
  // Issue #286: the resizeMode matrix at blurRadius: 8, a blurRadius: 0 tile proving it is the plain image.
  // One animated tile is blurred at the same #257 frame twenty 60 Hz frames settles on.
  {
    bundleFileName: "image-blur.js",
    goldenFileName: "image-blur.png",
    renderArguments: ["20"],
    renderFlag: "--animated-image",
  },
  // Issue #258: capInsets nine-slice at two sizes against a plain resize of the same asset.
  // Each of defaultSource and loadingIndicatorSource draws in place of a source that never decodes.
  {
    bundleFileName: "image-props.js",
    goldenFileName: "image-props.png",
    renderArguments: [],
    renderFlag: "--golden",
  },
  // A text field draws nothing new until it is typed into: a caret and a selection are both editing state.
  {
    bundleFileName: "text-input.js",
    goldenFileName: "text-input-typing.png",
    renderArguments: ["Hello{Left}{Left}X"],
    renderFlag: "--type",
  },
  {
    bundleFileName: "text-input.js",
    goldenFileName: "text-input-selection.png",
    renderArguments: ["Hello world{Ctrl+A}"],
    renderFlag: "--type",
  },
  // Issue #343: a selection over mixed Latin and Hebrew that crosses the direction boundary.
  // Offsets 5..11 hold the Hebrew word's last two letters, drawn at its left end, and " you".
  // So the highlight is two rectangles, with the word's unselected first letters between them.
  {
    bundleFileName: "text-input.js",
    goldenFileName: "text-input-mixed-direction-selection.png",
    renderArguments: ["Hi שלום you{Shift+Left}{Shift+Left}{Shift+Left}{Shift+Left}{Shift+Left}{Shift+Left}"],
    renderFlag: "--type",
  },
  // Issue #53, case 3: seven Tabs reach a field four lines long in a two-line box, and its caret is below the box.
  {
    bundleFileName: "text-input.js",
    goldenFileName: "text-input-multiline-scroll.png",
    renderArguments: ["{Tab}{Tab}{Tab}{Tab}{Tab}{Tab}{Tab}{Ctrl+A}{Right}"],
    renderFlag: "--type",
  },
  // Issue #53, case 5: two Tabs reach the multiline field, so the selection spans a line break rather than a line.
  {
    bundleFileName: "text-input.js",
    goldenFileName: "text-input-multiline-selection.png",
    renderArguments: ["{Tab}{Tab}{Ctrl+A}"],
    renderFlag: "--type",
  },
  // Issue #256: a five-line field holding fifteen lines, inside a ScrollView, at both ends of its own window.
  // Ctrl+A then an arrow collapses the selection to one end of it, the caret motion the editing model has.
  {
    bundleFileName: "text-input-inner-scroll.js",
    goldenFileName: "text-input-inner-scroll-bottom.png",
    renderArguments: ["{Ctrl+A}{Right}"],
    renderFlag: "--type",
  },
  {
    bundleFileName: "text-input-inner-scroll.js",
    goldenFileName: "text-input-inner-scroll-top.png",
    renderArguments: ["{Ctrl+A}{Left}"],
    renderFlag: "--type",
  },
  // Issue #114: one auto-growing field before anything is typed and after three lines, its sibling following it.
  {
    bundleFileName: "text-input-grow.js",
    goldenFileName: "text-input-grow-first.png",
    renderArguments: [""],
    renderFlag: "--type",
  },
  {
    bundleFileName: "text-input-grow.js",
    goldenFileName: "text-input-grow-after.png",
    renderArguments: ["one{Enter}two{Enter}three"],
    renderFlag: "--type",
  },
  // Issue #255: the caret-at-first-glyph rule, pictured under all three alignments, one focused field per golden.
  // `--type` always spends its own first Tab reaching the fixture's first field, so `""` needs no extra press.
  {
    bundleFileName: "text-input-placeholder.js",
    goldenFileName: "text-input-placeholder-left.png",
    renderArguments: [""],
    renderFlag: "--type",
  },
  // One more Tab than the left golden above reaches the center field.
  {
    bundleFileName: "text-input-placeholder.js",
    goldenFileName: "text-input-placeholder-center.png",
    renderArguments: ["{Tab}"],
    renderFlag: "--type",
  },
  // Two more Tabs than the left golden reaches the right field.
  {
    bundleFileName: "text-input-placeholder.js",
    goldenFileName: "text-input-placeholder-right.png",
    renderArguments: ["{Tab}{Tab}"],
    renderFlag: "--type",
  },
  // Issue #255's other half: one character typed, the placeholder gone, the caret after the glyph that replaced it.
  {
    bundleFileName: "text-input-placeholder.js",
    goldenFileName: "text-input-placeholder-typed.png",
    renderArguments: ["H"],
    renderFlag: "--type",
  },
  { bundleFileName: "gradient.js", goldenFileName: "gradient.png", renderArguments: [], renderFlag: "--golden" },
  // Issue #67: outset, inset, layered, per-corner, under an ancestor clip, rotated, the legacy quartet, and spread.
  { bundleFileName: "shadow.js", goldenFileName: "shadow.png", renderArguments: [], renderFlag: "--golden" },
  // Issue #102: {no transform, scale, rotate} x {no clip, self clip, ancestor clip} x {outset, inset}, tiled.
  // 700 points tall rather than the default 600: the matrix is six rows of panels a shadow has to escape.
  {
    bundleFileName: "shadow-composition.js",
    goldenFileName: "shadow-composition.png",
    renderArguments: ["800", "700"],
    renderFlag: "--golden",
  },
  // #118: one wrapping grid at two container widths — a break-point regression is a visible difference.
  { bundleFileName: "wrapping.js", goldenFileName: "wrapping.png", renderArguments: [], renderFlag: "--golden" },
  // #73: non-finite transform, opacity and radius paint as their defaults; a zero or negative size paints nothing.
  {
    bundleFileName: "non-finite.js",
    goldenFileName: "non-finite.png",
    renderArguments: [],
    renderFlag: "--golden",
  },
  // #117: the <Image> + aspectRatio + maxWidth combination, clamped and unclamped side by side.
  {
    bundleFileName: "aspect-ratio.js",
    goldenFileName: "aspect-ratio.png",
    renderArguments: [],
    renderFlag: "--golden",
  },
  // #71: thin glyphs over opaque and transparent regions — the rasterization policy's fringing proof.
  {
    bundleFileName: "glyph-raster.js",
    goldenFileName: "glyph-raster.png",
    renderArguments: [],
    renderFlag: "--golden",
  },
  // Issue #114, item 5, and core#54304: a fixed-height multiline field's first line has to land in the same place on the first commit as it does once the run has settled.
  {
    bundleFileName: "text-input-first-frame.js",
    goldenFileName: "text-input-first-frame.png",
    renderArguments: [],
    renderFlag: "--first-frame-golden",
  },
  // Issue #114, item 4: a digits-only field's parent strips an invalid keystroke rather than adopting it, and the field's buffer falls back to what the parent actually approved, not to the value it typed.
  {
    bundleFileName: "text-input-reject.js",
    goldenFileName: "text-input-reject.png",
    renderArguments: ["3x"],
    renderFlag: "--type",
  },
  // Issue #114, item 6: a <TextInput> and a <Text> holding the same string in the same style measure to the same height — the render flag's own parity check is the assertion, and the PNG is the paint side of it.
  {
    bundleFileName: "text-input-text-height.js",
    goldenFileName: "text-input-text-height.png",
    renderArguments: [],
    renderFlag: "--text-fit-golden",
  },
  // Issue #261: <Switch> off, on, disabled and with trackColor and thumbColor, plus the controlled toggle at rest — a press changes no pixel until React commits the value back, so this is the picture nobody has pressed.
  {
    bundleFileName: "switch.js",
    goldenFileName: "switch.png",
    renderArguments: [],
    renderFlag: "--golden",
  },
  // Issue #261: the same fixture five frames after a click on its seventh tile — the thumb part-way across and the track part-way between its two colours, which is 83 ms of the 150 ms travel, and the only thing that proves the travel is animated rather than instant.
  {
    bundleFileName: "switch.js",
    goldenFileName: "switch-mid-toggle.png",
    renderArguments: ["85", "315", "5"],
    renderFlag: "--clicked-frame",
  },
  // Issue #261: twelve frames after the same click, which is 200 ms and therefore past the end of the 150 ms travel — the state the e2e scenario screenshots half a second after its own click, so the two describe one picture rather than two.
  {
    bundleFileName: "switch.js",
    goldenFileName: "switch-toggled.png",
    renderArguments: ["85", "315", "12"],
    renderFlag: "--clicked-frame",
  },
  // ADR-0005 (#794): an opaque <Modal> with a backdropColor, declared inside a clipped, transformed, half-transparent, zIndex -1 parent under a zIndex 5 sibling — it paints the whole surface, on top, with nothing beneath it showing.
  {
    bundleFileName: "modal.js",
    goldenFileName: "modal-backdrop.png",
    renderArguments: [],
    renderFlag: "--golden",
  },
  // ADR-0005 (#794): the same fixture two frames after a click on the modal's card, which swaps in a transparent <Modal> whose child View is the scrim — the rows and the zIndex 5 sibling show through it, dimmed, and the card is still on top.
  {
    bundleFileName: "modal.js",
    goldenFileName: "modal-scrim.png",
    renderArguments: ["400", "300", "2"],
    renderFlag: "--clicked-frame",
  },
  // Issue #261: <ActivityIndicator> at both sizes, with a custom colour, stopped and hidden, and stopped and held — the arc's angle is the same five frames of wall-clock time.
  {
    bundleFileName: "activity-indicator.js",
    goldenFileName: "activity-indicator.png",
    renderArguments: [],
    renderFlag: "--golden",
  },
  // #52: one bundle, three `PlatformColor` bands — as booted, under an override to dark, after clearing it — rendered three times. In a light portal with no override, bands one and three match.
  {
    bundleFileName: "appearance-color.js",
    goldenFileName: "appearance-light.png",
    renderArguments: ["light"],
    renderFlag: "--appearance-golden",
  },
  // #52: the same bundle in a dark portal, so all three bands are dark and the picture proves the scheme reached the scene rather than only the module.
  {
    bundleFileName: "appearance-color.js",
    goldenFileName: "appearance-dark.png",
    renderArguments: ["dark"],
    renderFlag: "--appearance-golden",
  },
  // #52: portal dark with `setColorScheme('light')` already in force. Band one is light because the override wins, band three is dark because clearing it falls back to what the portal said — the one band that differs from the light render, and the only picture in the triple a cached resolved colour could not produce.
  {
    bundleFileName: "appearance-color.js",
    goldenFileName: "appearance-override.png",
    renderArguments: ["dark", "light"],
    renderFlag: "--appearance-golden",
  },
];

interface ProofOnlyFixture {
  readonly bundleFileName: string;
  readonly renderFlag: string;
  readonly renderArguments: readonly string[];
}

/**
 * #372's `serif` and `monospace`: fontconfig's own answer for a CSS generic, which is the point of asking for one
 * rather than a failure to find it, and therefore whatever the host has installed rather than a vendored asset.
 * A golden PNG of that answer would not be reproducible across hosts — the same reason the RTL and Devanagari
 * goldens are deferred rather than approximated (docs/cpp-toolchain.md, *Font strategy, and why goldens need it*)
 * — so `golden.spec.ts` renders these proof-only: the render must succeed, and there is nothing checked in for
 * its pixels to match.
 */
const proofOnlyFixtures: readonly ProofOnlyFixture[] = [
  {
    bundleFileName: "font-generics-fontconfig.js",
    renderArguments: [],
    renderFlag: "--text-fit-golden",
  },
];

export { fixtures, proofOnlyFixtures };
export { checkFontsAreVendored } from "./fonts-vendored.ts";
