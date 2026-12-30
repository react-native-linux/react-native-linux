# Community catch-up

Use this playbook when proposing a proven Linux integration change to library maintainers.
We carry the Linux integration under [ADR-0006](../adr/0006-porting-libraries-to-linux.md).

## When a package is ready to be offered

1. **It runs.** Link the evidence that the library's public API works on Linux in an app. Follow the
   [proof requirements](linux-support-contract.md#proof).
2. **Any overlay patches are current.** Each patch has a reason and a removal condition in the
   package README. Bump to the current release and run `bun run upstream:check <lib>`.

## What the ask contains

Open one upstream issue or pull request. Include these details.

- Describe what breaks on Linux and name the affected code.
- Show the change you want upstream to adopt. Link any overlay patch files and the tag they apply to.
- Include the scenario, the command a maintainer can run and its result.
- Name the Linux code, tests and regression fixes we will own. Ask upstream for the smallest change
  their package needs to support the integration.

The first instance of this is
[issue #145](https://github.com/react-native-linux/react-native-linux/issues/145) — the Software
Mansion RFC for Reanimated and Worklets, whose ask 5 is exactly a seam: key the existing JavaScript
fallback on "this platform has no native Worklets module" rather than on `Platform.OS === 'windows'`.

## What happens to the package afterwards

Record the release that takes the change in the package README. For an overlay, drop the patch
when bumping to that release. If the published package gains working Linux support, use it and
remove the replacement package and Metro alias. If upstream declines, keep maintaining the integration
and replay any overlay patches when bumping tags.

## The template

```markdown
## Linux behavior

<what works now, what breaks without the change, and the affected code>

## Proposed change

<the change we want upstream to take>

## Diff

<patch or pull request, and the tag it applies to>

## Evidence

<scenario, test command and result>

## Ownership

<Linux code, tests and regressions we will carry>
```
