# Upstream streaming

This workflow applies to overlays that vendor upstream source, such as
[Reanimated](../../packages/reanimated/README.md) and [Gesture Handler](../../packages/gesture-handler/README.md).
Each overlay checks in the upstream tree, its `upstream.lock.json` and the ordered `patches/` queue.
[ADR-0006](../adr/0006-porting-libraries-to-linux.md) reserves overlays for libraries that need them.

Edit `upstream/` temporarily to capture a patch or resolve a conflict. Only commit changes that
`bun run upstream:check` can reproduce from the lock and patch queue.

## Creating an overlay

From the repository root, supply a lowercase kebab-case name, an upstream repository URL and a release
tag. The default sparse path is `src`. The scaffold refuses to overwrite an existing package.

```sh
bun run create-package <lib> <upstream-repo-url> <tag> [--sparse <path>...]
bun run upstream:bump <lib> <tag>
bun run upstream:check <lib>
```

The [scaffold](../../scripts/create-package/create-package-scaffold.ts) creates a private package
with a lock file, a patch directory and README placeholders. The first bump writes pristine digests
and creates `upstream/`. Commit the tree, lock and patch queue together.

- Verify the root export, which starts at `./upstream/<first sparse path>/index.ts`. Export the
  subpaths consumers use. See [Reanimated's exports](../../packages/reanimated/package.json).
- Add the required Linux sources and CMake files. Document the package layout and when to remove
  each patch in the README.
- Register a [Metro alias](../../packages/cli/src/package-aliases.ts) when the package can replace
  upstream. The [resolution rules](../platform-identity.md) preserve subpaths.
- Follow the [proof requirements](linux-support-contract.md#proof) and keep the package private
  until publication.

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

Apply a patch in a clean checkout of the pinned tag with `git apply -p1` and the path to the patch
file. Follow the [community catch-up playbook](community-catch-up.md) when proposing it upstream.
When a release includes the change, remove the patch as part of that tag bump.
