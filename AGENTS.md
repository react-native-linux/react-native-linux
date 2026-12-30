# AGENTS.md

## Prime Directive: No Overengineering

This rule outranks every other rule in this file. Solve every task with the **minimal working code** that satisfies the acceptance criteria and the test layers — nothing more.

- Reduce complexity at every decision: fewer abstractions, fewer files, fewer layers, fewer options. Add an abstraction only after the second concrete consumer exists, never for an imagined future one.
- No speculative generality: no plugin systems, no renderer-agnostic interfaces, no configuration for things with one value, no "tier" scaffolding before the first tier works end to end.
- Prefer deleting code to adding it. Prefer a 40-line direct implementation to a 200-line "extensible" one. Prefer copying a reference implementation's simple approach over inventing a clever one.
- Reuse what upstream already ships before writing anything: `ReactCxxPlatform`, the generic `cxx` renderer platforms, RN's own JSI conformance suite, Skia's modules. The best code for this project is code we did not write.
- The quality bar (tests, sanitizers, coverage) is not overengineering — it is how minimal code stays minimal. Everything else is guilty until proven necessary.

react-native-linux is a GPU-first out-of-tree React Native platform for desktop Linux: Fabric rendered through Skia (Ganesh/Vulkan) into a Wayland surface, Hermes for JavaScript, New Architecture only. The founding decision record is `docs/adr/0001-gpu-first-out-of-tree-react-native-platform-for-linux.md`; read it before proposing architectural changes. Amendments to it require a new ADR in `docs/adr/`.

## Canonical Agent Surfaces

- `AGENTS.md` is the canonical instruction file. `CLAUDE.md` is a symlink to it.
- Project skills live in `.agents/skills`; `.claude/skills` entries are symlinks to them.
- Keep instruction text provider-neutral.

## Packages

- [Core](packages/core) hosts Hermes, Fabric, the renderer and native modules.
- [CLI](packages/cli/README.md) handles Metro, autolinking and packaging. [Template](packages/template/README.md) initializes apps.
- [Test harness](packages/test-harness) supplies the app and fixtures for the [test layers](CONTRIBUTING.md#checks).
- Library support lives in [Expo](packages/expo/README.md), [Gesture Handler](packages/gesture-handler/README.md),
  [Reanimated](packages/reanimated/README.md) and [Enriched Markdown](packages/enriched-markdown/README.md).

## Library Ports

- Follow the [Linux port guide](docs/ecosystem/linux-support-contract.md).
- A library in the [ecosystem matrix](packages/cli/src/ecosystem-matrix.ts) may be added as a test-only
  entry in [the test harness manifest](packages/test-harness/package.json), pinned to the exact version
  used by the flagship. Any other new dependency needs the maintainer's agreement.

## Reference Implementations

Never design platform plumbing from scratch without first checking how the maintained desktop platforms did it:

- **react-native-windows** (microsoft/react-native-windows) — the structural model: out-of-tree platform layout, `vnext/` C++ Fabric composition renderer, platform overrides, codegen wiring, CI shape.
- **react-native-macos** (microsoft/react-native-macos) — fork-based platform maintenance, upstream-merge cadence, desktop interaction patterns (pointer, keyboard, menus).
- **react-native-harmony** and **react-native-skia/react-native-skia** (Kudo/NAGRA, dormant) — out-of-tree New Architecture registration and Skia-based RN rendering respectively.

Use the `rn-reference` skill for how to mine these efficiently.

## Engineering Rules

1. Use C++20 for `core`. Follow the root `.clang-format` and `.clang-tidy` configurations. No raw owning pointers; RAII everywhere.
2. TypeScript strict mode everywhere. Do not use `any`; model unknown data as `unknown`, validate, then narrow. No `as` type assertions (`as const` is allowed), no `@ts-ignore`/`@ts-expect-error`.
3. No explanatory comments; prefer clearer names and smaller functions. Comments only for constraints the code cannot express (protocol quirks, upstream bug workarounds — with links).
4. Full descriptive names. No abbreviations like `cfg`, `idx`, `ctx`, `mgr`.
5. Every renderer feature must be observable: expose it through the test harness (golden image, event trace, or frame-timing probe) in the same PR that adds it.
6. Threading contracts are load-bearing: JS thread, commit/layout thread, render thread. Any code crossing threads states its contract in the type or the class docblock and is covered by a TSan-clean test.

## Testing Gospel (non-negotiable, day one)

- **Unit, C++:** GoogleTest via CTest. Require 100% line and branch coverage for core source. The LLVM gate measures `scopedSourcePaths` in [cpp-coverage.ts](scripts/cpp-coverage.ts). Exclusions require a `// COV_EXCL` marker with a reason and API-level review.
- **Unit, TypeScript:** Require 100% statements, branches, functions and lines. [Vitest](vitest.config.ts) defines the measured files and V8 thresholds. Use `bun run test`. Bare `bun test` uses a different runner without branch coverage.
- **Sanitizers:** ASan+UBSan and TSan must pass on every PR. [CI](.github/workflows/ci.yml) runs the Hermes and core suites separately from the window job. A sanitizer failure blocks merge. No suppression files without an issue link.
- **Golden images:** Every visual capability needs a checked-in fixture. Compare raster images exactly by default and window images with per-channel tolerance under headless Weston and lavapipe. Regenerate explicitly and review the images in the PR diff.
- **E2E:** Run real bundles under headless Cage with virtual Wayland pointer and keyboard input. Assert on screenshots, event traces and `wp_presentation` timings.
- **Performance:** Gate regressions in CI against each scenario's stated frame budget. Track measured results. The 120 Hz hardware target is 8.33 ms per frame (#20).

- New components and renderer features land with all applicable layers in the same PR: unit + golden + e2e. A PR that adds behavior without tests is incomplete by definition.

See the `testing-gospel` skill for the harness architecture and commands.

## Toolchain

Use the [pinned Bun workspace](package.json), `catalog:` versions, `bun.lock` and isolated installs. Never switch to the hoisted linker. Fix any symlink resolution issue in the affected package. [bunfig.toml](bunfig.toml) disables automatic environment file loading. Node runs Metro, Vitest and code generation.

Write the CLI, harness and scripts in strict TypeScript. JavaScript is limited to runtime inputs such as [test bundles](packages/core/test-bundles) and files required by loaders, including the template configs and [commitlint config](commitlint.config.mjs).

Once a change is final, run `bun run format:check`, `bun run ts`, `bun run lint` and the tests you added or changed (`bunx --no-install vitest run <spec>`: `bun run test` also holds the coverage gate, which one spec can't meet). CI runs `bun run validate` and the native suites, so don't run those locally first. Run one only to reproduce a CI failure, or for what CI doesn't cover, and then check the output for skipped tools. Follow the [check table](CONTRIBUTING.md#checks) for additional layers. [CI](.github/workflows/ci.yml) separately checks commits, codegen, upstream trees, props and native jobs.

- Use Bun's formatter and type-aware linter. Keep [formatting](.oxfmtrc.json), [lint rules](.oxlintrc.json) and [strict compiler settings](tsconfig.json) in their configs. Enable every lint category and justify exceptions per rule. No ESLint, Prettier or Biome.
- Use clang-format 18 for C++. The [CMake presets](CMakePresets.json) export compile commands but do not run clang-tidy. A `NOLINT` needs a stated reason and API-level review.

Deliberately excluded until proven necessary (Prime Directive): cppcheck, include-what-you-use, pre-commit hook frameworks, markdownlint.

## Git Commits And Pull Requests

Conventional Commits for commit messages and PR titles: `type(scope): short description`. The scope is the lane the change belongs to — `core`, `renderer`, `text`, `input`, `a11y`, `animation`, `cli`, `harness`, `modules`, `packaging`, `testing`, `infra`, `tooling` — or `research`/`adr` for a document; only repo-wide `docs`, `chore` and `ci` may omit the scope. Types: `feat`, `fix`, `refactor`, `chore`, `docs`, `ci`, `test`, `perf`, `build`. The gate is [commitlint](commitlint.config.mjs) in CI's `meta` job, applied to the PR title and to every commit the PR carries; the squash-merge flow makes the PR title the landed commit, so one rule set governs both.

Never mention AI tools, bots, generated output, co-authors, or automation services in commits, PR titles, or PR descriptions.

After opening a PR, review the complete diff and iterate on this instruction:

> Ensure all overengineering is removed, reduce complexity, and use a state-of-the-art solution with the minimal code possible while following all repository standards.

Fix every vital improvement to correctness, simplicity, repository consistency and required test coverage in the same PR. Repeat the review after each revision until no vital improvements remain. Prefer proven upstream and existing repository approaches; keep the declared scope and file-ownership rules. Test each changed result, then follow the final checks in [Toolchain](#toolchain).

## Issue Tracking

File an issue before branching. Include acceptance criteria and the commands for the required test layers. [M0–M5](https://github.com/react-native-linux/react-native-linux/milestones) are milestones. Link new work as a sub-issue of the relevant epic under [#1](https://github.com/react-native-linux/react-native-linux/issues/1).

## Bot Reviews

Automated reviewers (CodeRabbit today, any review bot after it) review every pull request, and their findings are addressed the same way a human reviewer's are:

- **Valid finding — fix it** in the PR, in the same commit series as the change it comments on.
- **Invalid finding — answer it** in the PR with the specific, checkable reason it will not be implemented (a rule in this file, an ADR, a measured number, or the lane boundary that owns the file). "Will not be implemented" without the why is not an answer.

Neither ignored nor blanket-dismissed findings count as addressed. A PR is not ready to merge while a bot finding is open without a fix or a written answer. Fixing a finding inside another lane's file still goes through the lane's owner, exactly like any other edit.

## Multi-agent protocol

Maintainers' agents follow `~/.agent-config/agent-protocol.md`. Everyone else follows [CONTRIBUTING.md](CONTRIBUTING.md).
Use `agent-issue` for the shared claim format, ownership check and issue lifecycle. Only the verified holder may change claim labels.
Use `agent:<model-slug>` with the resolved model ID normalized by the protocol, including dots written as hyphens.

- Base branch is `main`. The session that owns the PR squash-merges it.
- Open one PR per session.
- Each issue must name the check layers it requires beyond `bun run validate`, which CI runs.
- `priority:P0` means a milestone or a flagship app ([#24](https://github.com/react-native-linux/react-native-linux/issues/24) or [#634](https://github.com/react-native-linux/react-native-linux/issues/634)) cannot ship without the change.

### Lanes

The most specific matching path takes precedence. The claim's `Files:` line records exact ownership, including any agreed cross-lane edits.

| Lane | Labels | Files |
| --- | --- | --- |
| Host and window | `area:core` | `packages/core/src/{ReactHost,FabricHost,Hermes*,LinuxMountingManager,Window*,WaylandWindow}.*`, `packages/core/CMakeLists.txt` |
| Rendering and text | `area:renderer`, `area:text` | `packages/core/src/{RetainedScene,ScenePainter,Skia*,Scroll*,Image*,Text*,Paragraph*,Golden*,BundleRunner}.*`, `packages/core/{goldens,test-bundles}/**` |
| Animation | `area:animation` | `packages/core/src/{Animation*,LinuxAnimation*,LinuxUIScheduler,Reanimated*,Worklets*}.*`, `packages/reanimated/**` |
| Input | `area:input` | `packages/core/src/{Input*,WaylandSeat,WaylandSerialLedger,FocusModel,EditorModel}.*`, `packages/gesture-handler/**` |
| Accessibility and IME | `area:a11y` | `packages/core/src/{Automation*,TextInputV3State,TextInputClient}.*`, `packages/core/e2e/accessibility*.json`, `packages/core/test-bundles/accessibility*.js` |
| Testing | `area:testing` | `packages/core/tests/**` (including `hermes/`), `packages/*/e2e/**`, `packages/test-harness/**`, `scripts/e2e*.ts`, `scripts/e2e/**` |
| CLI and app setup | `area:cli` | `packages/cli/**`, `packages/template/**`, `scripts/{autolink*,codegen*}.ts`, `scripts/codegen-core/**` |
| Modules | `area:modules` | `packages/core/src/{TurboModuleRegistry,Expo*,Clipboard*,AsyncStorage}.*`, `packages/core/src-linux/**`, `packages/{expo,enriched-markdown}/**` |
| Packaging | `area:packaging` | `packages/cli/src/{linux-package*,linux-install*,linux-bundle*,desktop-entry*,hicolor*}.ts`, `scripts/pack-local.ts`, `scripts/pack-local/**` |
| Infrastructure | `area:infra` | `.github/**`, `docs/**`, `*.md`, `CMakePresets.json`, `scripts/{vendor*,validate*,format*}.ts` |

### [Labels](https://github.com/react-native-linux/react-native-linux/labels)

| Family | Set by | Meaning |
| --- | --- | --- |
| `kind:` | Filer or triager | Type of change |
| `area:` | Filer or triager | Owning lane |
| `priority:` | Filer proposes, maintainer confirms | P0 through P3 in scheduling order |
| `status:` | Maintainer or owning session | One of ready, in-progress, blocked or review. No status means untriaged. |
| `origin:` | Filer or triager | Where the evidence came from |
| `platform-parity:` | Filer or triager | Platform whose behavior Linux should match |
| `needs:` | Anyone during triage | Missing triage, reproduction or decision |
| `epic` | Maintainer | Parent tracking related sub-issues |

Use the milestone epic for M1–M5 respectively (#173–#177), or the specific epic for
[ecosystem compatibility](https://github.com/react-native-linux/react-native-linux/issues/96),
[test parity](https://github.com/react-native-linux/react-native-linux/issues/209) or
[T3 Code](https://github.com/react-native-linux/react-native-linux/issues/634).
If the intended parent is full, attach the issue to #1 and link the intended parent in its body.
