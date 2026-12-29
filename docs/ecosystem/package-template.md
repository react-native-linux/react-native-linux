# Create a library overlay

Use this scaffold for a library with an upstream repository and tag. For a portable native module,
start with [the library guide](linux-support-contract.md).

## Scaffold and vendor

From the repository root, replace the placeholders with a new lowercase kebab-case name, repository URL,
tag and optional sparse checkout paths. The default path is `src`. An existing package is never overwritten.

```sh
bun run create-package <lib> <upstream-repo-url> <tag> [--sparse <path>...]
bun run upstream:bump <lib> <tag>
bun run upstream:check <lib>
```

The [scaffold](../../scripts/create-package/create-package-scaffold.ts) writes a private `package.json`,
`upstream.lock.json`, `patches/.gitkeep`, `README.md` and `linux/README.md` in `packages/<lib>`.
The first bump fills the lock's hashes and creates `upstream/`. Commit the tree, lock and patch queue together.
Workspace dependencies, vendoring and [drift checks](upstream-streaming.md#commands) may need network access.

## Finish the package

- Verify the root export. It points directly at `./upstream/<first sparse path>/index.ts`.
  Correct it and add the subpaths consumers use. See [Reanimated's exports](../../packages/reanimated/package.json).
- Add any Linux sources, CMake files, fixtures and scenarios yourself. Replace the placeholder README text with
  the actual layout and document when to remove each patch.
- Register a [Metro alias](../../packages/cli/src/package-aliases.ts) when the package can replace upstream.
  For example, Linux resolves `react-native-reanimated` to `@react-native-linux/reanimated` when installed.
  [Resolution rules](../platform-identity.md) also preserve subpaths, which the package must export.
- Keep the package private until publication.

## Conformance

Add `test-bundles/` and `e2e/*.json` next to the library. Follow the [harness setup](../cpp-toolchain.md#third-party-components-in-the-e2e-window-806)
and run `bun run e2e --scenario <name>`. The [driver](../../scripts/e2e/discovery.ts) discovers scenarios
across the workspace. See the [upstream playbook](community-catch-up.md) before proposing a patch upstream.
