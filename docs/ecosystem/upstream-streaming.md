# Upstream streaming

This workflow applies to overlays that vendor upstream source, such as
[Reanimated](../../packages/reanimated/README.md) and [Gesture Handler](../../packages/gesture-handler/README.md).
Each overlay checks in the upstream tree, its `upstream.lock.json` and the ordered `patches/` queue.
See [ADR-0002](../adr/0002-cpp-first-compatibility-layer-and-fork-and-overlay-packages.md) for the decision.

Edit `upstream/` temporarily to capture a patch or resolve a conflict. Only commit changes that
`bun run upstream:check` can reproduce from the lock and patch queue.

## The lock file

See [Reanimated's lock](../../packages/reanimated/upstream.lock.json) for a working example.

- `repo` and `tag` identify the upstream revision.
- `sparsePaths` is a non-empty cone-mode sparse checkout. Root-level files come along with any sparse
  checkout; everything else has to be listed.
- `sha256` describes the **pristine** upstream tree at that tag, before any patch is applied — one
  digest per vendored file, and a symbolic link's digest is that of its target path. Agent instruction
  files (`AGENTS.md`, `CLAUDE.md`, `GEMINI.md`, `.claude`, `.cursor`, `.cursorrules`,
  `.github/copilot-instructions.md`) are deleted from the clone at any depth before hashing, so they are
  never vendored. The digests make a moved or re-cut tag a hard failure instead of a silent
  content change, and its diff between two bumps is the honest answer to "what did upstream change".

## Commands

```bash
bun run upstream:vendor <lib>          # clone the locked tag, verify sha256, apply the queue
bun run upstream:bump <lib> <tag>      # re-vendor at a new tag, replay the queue, rewrite the lock
bun run upstream:patch <lib> <name>    # capture upstream/'s current diff as the next numbered patch
bun run upstream:check [<lib>]         # regenerate into a temp dir and diff — the CI drift gate
```

[Create a package](package-template.md) to start a new overlay. The first bump writes pristine digests
and vendors the source. Subsequent `vendor` and `check` runs verify those digests.

### Capturing a patch

Edit files in `packages/<lib>/upstream/` as you would any source, then:

```bash
bun run upstream:patch reanimated linux-shadow-nodes
```

The pristine reference is re-cloned into a temporary directory and the existing queue replayed onto
it, so what you get is exactly your edits and nothing else, as `patches/000N-linux-shadow-nodes.patch`.
Patch names are lowercase kebab case; the number is assigned in order.

Passing a `<name>` that an existing patch already has **refreshes that patch in place**: the queue is
replayed only up to the patch before it, and the file is rewritten with the same number. That is how
a conflict gets resolved without renumbering the queue.

## Bumping, and the conflict playbook

Run `bun run upstream:bump <lib> <tag>` with the new release tag. On success it replaces the tree and
updates the lock. If a patch fails to apply, the bump stops at that patch.

The lock is already at the new tag and the tree already holds the new tag with the queue applied up
to and including the failing patch — with conflict markers where `--3way` could merge, and unapplied
where it could not. So:

1. Resolve the conflict in `packages/<lib>/upstream/` by hand. That tree is the new upstream plus
   everything ahead of the failing patch, so you are resolving one patch, not the whole queue.
2. `bun run upstream:patch <lib> <name>` — refreshes that patch in place against the new tag.
3. `bun run upstream:bump <lib> <tag>` — replays from the top; the refreshed patch now applies and the
   run continues to the next one, which may conflict in turn. Repeat until it succeeds.
4. `bun run upstream:check` to confirm, then commit the lock, the tree and the refreshed patches
   together in one commit.

If a patch turns out to be obsolete — upstream fixed it — delete the file and renumber the ones after
it before re-running the bump.

## The drift gate

`bun run upstream:check` runs in the `validate` job after the codegen check. For each
`packages/*/upstream.lock.json` it re-clones, verifies the pristine digests against the lock, replays
the queue and compares the result with the checked-in tree, printing every `added`, `removed` and
`changed` path and exiting 1 on any of them. It also fails when the upstream tag no longer hashes to
the lock.

## Graduating a patch to an upstream PR

Carrying a patch forever is the fallback, not the goal. A patch is ready to be proposed upstream when
it survives at least one bump unchanged, it does not depend on anything Linux-specific that upstream
has no concept of, and the behavior it adds is covered by our test layers.

The patch paths are relative to the upstream repository root. Apply a patch in a clean checkout
of the pinned tag with `git apply -p1` and the path to the patch file.

Open the PR with the evidence the library maintainers need: what breaks on Linux without it, the test
that covers it here, and the platform's out-of-tree status. When it merges, delete the patch on the
bump that first contains it — the file disappears from the queue and the tree keeps the same content,
which `bun run upstream:check` confirms in the same commit.
