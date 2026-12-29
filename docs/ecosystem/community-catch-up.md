# Community catch-up

Use this playbook when proposing a change from a [vendored overlay](upstream-streaming.md)
to its upstream maintainers. We maintain Linux integration here until they agree to take a change.

## When a package is ready to be offered

1. **It runs.** The library's own public API works on Linux in an app, not only in a unit test. For a
   renderer-touching library that means a golden or an e2e scenario under `packages/<lib>/e2e/`.
2. **The queue is small.** Explain why each patch exists and when to remove it in the package README.
3. **The queue replays on the current release.** Bump to that tag and run `bun run upstream:check <lib>`.
4. **The in-tree checks pass.** Link the [scenario](package-template.md#conformance) and its evidence.
   A [standalone conformance kit](https://github.com/react-native-linux/react-native-linux/issues/157) is pending.

## What the ask contains

One issue or pull request upstream, in this order:

- **What Linux needs, in their vocabulary.** Not "we built a platform"; rather "this file branches on
  `Platform.OS` and there is no branch that fits a platform without a native module for X".
- **The diff.** Our patch queue is already in `git apply -p1` shape against their tag, so it
  transfers as a pull request without translation. Link the patch files.
- **The evidence.** The conformance run and the scenario that proves the behaviour, with the command
  a maintainer can run.
- **What we will carry.** Name the Linux sources, their tests and who fixes regressions.
- **What we are asking them to own.** Usually far less than the whole port — most often a seam:
  a platform-agnostic branch instead of a hard-coded platform name, an extension point, or a
  published type. Ask for the seam, not for adoption.

The first instance of this is
[issue #145](https://github.com/react-native-linux/react-native-linux/issues/145) — the Software
Mansion RFC for Reanimated and Worklets, whose ask 5 is exactly a seam: key the existing JavaScript
fallback on "this platform has no native Worklets module" rather than on `Platform.OS === 'windows'`.

## What happens to the package afterwards

A package shrinks as upstream adopts pieces. Three outcomes, in order of preference:

- **Upstream takes the seam.** The corresponding patch is deleted from the queue on the next
  `bun run upstream:bump <lib> <tag>`, and the package README records which release absorbed it. This is the goal:
  the package carries less Linux-specific code.
- **Upstream takes nothing.** Maintain the overlay and bump the tag explicitly. The drift gate
  replays the pinned version only.
- **Upstream takes the whole thing.** The package becomes an alias and is deleted; the alias entry in
  `packages/cli/src/package-aliases.ts` goes with it.

A package is never deleted because the ask was declined. Declining is the expected answer during the
validation phase — that is what "validation phase" means.

## The template

Copy this into the upstream issue and fill it in. Keep it short; a maintainer reads the first
paragraph and the diff.

```markdown
## What this is

`@react-native-linux/<lib>` carries <lib> on Linux (Wayland, Skia/Vulkan, Fabric-only, React Native
<version>). It works today as an overlay: your source at <tag> plus <N> patches. This is not a
request to support Linux — it is a request for one seam so the overlay can shrink.

## The seam we are asking for

<one paragraph, in their terms, naming the file and the branch>

## The diff

<links to patches/000N-*.patch>

## Evidence

<the conformance command and its output; the scenario; the screenshot or trace>

## Who carries what

We carry <Linux sources, CI, breakage>. You would carry <the seam only>.
```

## What we do not do

- We do not open the ask before the package works. An unproven port is a support burden dressed as a
  contribution.
- We do not fork upstream repositories on GitHub. The overlay lives here, so their issue tracker
  stays theirs.
- We do not ask for a platform in their CI matrix until we can offer a runner for it.
