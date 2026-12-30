# Contributing

Search [existing issues](https://github.com/react-native-linux/react-native-linux/issues) before
[filing a bug or proposal](https://github.com/react-native-linux/react-native-linux/issues/new/choose).
Report vulnerabilities [privately](SECURITY.md).

Pick a [ready issue](https://github.com/react-native-linux/react-native-linux/issues?q=is%3Aissue%20is%3Aopen%20label%3Astatus%3Aready).
Comment with what you plan to change and which files you expect to touch. A maintainer will assign the issue
and confirm the scope and tests. You don't need label permissions. Wait for assignment before branching from
`main`. If you get stuck or stop, leave a note on the issue so someone can pick up where you left off.

Read the [engineering and testing rules](AGENTS.md#engineering-rules). For architecture changes, start with
[ADR-0001](docs/adr/0001-gpu-first-out-of-tree-react-native-platform-for-linux.md).

## Checks

Run commands from the repository root. Start with `bun install --frozen-lockfile`. Native work also needs
the [Linux prerequisites and vendoring steps](README.md#build-prerequisites).

Before a push, run the short list in [AGENTS.md](AGENTS.md#toolchain). CI runs everything below; run a row locally
to reproduce a CI failure, or for what CI doesn't cover.

| Change | What checks it |
| --- | --- |
| Every change | `bun run validate` with clang-format 18. Check the output for skipped tools and suites. [CI](.github/workflows/ci.yml) also installs `desktop-file-utils` and runs additional jobs. |
| C++ | `bun run test:native` with the [Clang and LLVM setup](docs/cpp-toolchain.md#unit-tests-and-coverage). Follow the [sanitizer jobs](.github/workflows/ci.yml) for `asan`, `tsan` and their `-tests` presets. |
| Rendering | Configure `dev` with [harness autolinking](docs/cpp-toolchain.md#third-party-components-in-the-e2e-window-806) for the SVG golden, then build `hello_react` for `bun run test:golden`. Build `rnl_window` and install Weston and lavapipe for `bun run test:golden:window`. Missing binaries can skip tests. Review any [explicit golden updates](docs/cpp-toolchain.md#golden-images). |
| End-to-end | Follow the [harness setup](docs/cpp-toolchain.md#third-party-components-in-the-e2e-window-806), then run `bun run e2e --scenario pressable-click` or `bun run e2e`. Check the affected events, screenshots and frame timings. |
| Library overlays or props | `bun run upstream:check <lib>` for an overlay, `bun run prop-coverage:check` after vendoring React Native for props. |

## Pull requests

Use [Conventional Commits](AGENTS.md#git-commits-and-pull-requests) for commits and the PR title.
Use `Closes #N` for completed issues and `Refs #N` for partial work. Describe what changed, how you tested
it and any remaining gaps. Include screenshots and short recordings of affected states and flows, before
and after for fixes. For non-visual changes show the command and result. Use synthetic data and redact
private details. Review the full diff and address each review finding.
