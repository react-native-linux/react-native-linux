# Platform identity on Linux

[Platform.linux.ts](../packages/core/src-linux/Libraries/Utilities/Platform.linux.ts) sets
`Platform.OS` to `linux`. `Platform.select` looks for `linux`, then `native`, then `default`.
The host supplies the kernel release and React Native version through `PlatformConstants`.
A test without a host gets the static fallback.

## Metro resolution

The [app template](../packages/template/template/metro.config.js) installs
[linuxResolverConfig](../packages/cli/src/linux-resolver-config.ts). Its
[resolveRequest hook](../packages/cli/src/metro-config.ts) keeps the application's React Native package
and substitutes individual files.

1. Rewrite Linux-only React Native subpaths and [package aliases](../packages/cli/src/package-aliases.ts).
   Aliases apply only to an installed Linux package and preserve the requested subpath.
2. Delegate to Metro. When resolution fails for a known platform-specific upstream file, retry with its
   configured Android or iOS variant.
3. Substitute a matching React Native override or [package overlay](../packages/cli/src/package-overlays.ts)
   for the resolved file. Package imports from the overlay resolve from the original file's location.
   Relative imports stay with the overlay.

For `@react-navigation/native-stack`, Linux selects the package’s JavaScript `NativeStackView` so
React Navigation lays out the header and its actions. See the [stack decision and limitations,
§8 item 3](research/ecosystem-compatibility.md#8-open-questions-and-what-this-report-leaves-ambiguous)
for supported presentations and ignored options.

For each source extension, Metro tries `.linux`, then `.native`, then the unsuffixed file.
The resolver tests model the order with this example.

```ts
resolvePlatformCandidates("Foo", "linux", ["ts", "js"]);
// → ["Foo.linux.ts", "Foo.native.ts", "Foo.ts", "Foo.linux.js", "Foo.native.js", "Foo.js"]
```

[Reanimated](../packages/reanimated/README.md) uses a package alias. Worklets follows normal resolution.
After [harness setup](cpp-toolchain.md#third-party-components-in-the-e2e-window-806),
run `bun run e2e --scenario reanimated-timing` to exercise animation through the UI runtime.

## Override maintenance

The [manifest](../packages/core/overrides.json) records platform files and derived overrides.
The [generated report](override-report.md) lists their upstream sources and owning issues.
The [root workspace](../package.json) pins `react-native-platform-override`.

`bun run override:check` runs during validation. It checks the manifest against the vendored version pin,
the override budget, issue references and report freshness. It may need network access to fetch upstream files.
After an intentional change, run `bun run override:report` and review the diff.

## AccessibilityInfo

Linux has no AT-SPI bridge yet. `isScreenReaderEnabled()` resolves to `false` until Linux can detect a screen reader.
The desktop portal integration reads only `color-scheme`. The Linux manager also returns `false` for bold text,
darker system colors, grayscale, inverted colors, reduced motion, reduced transparency and cross-fade preference.
These are fallback values, independent of the user's desktop settings.

React Native handles subscriptions and removal. Linux emits no change events, and the manager ignores announcements,
focus requests and content size multipliers. React Native returns `false` for high text contrast and keeps the original
timeout. Its Android-only `isAccessibilityServiceEnabled()` still rejects on Linux.
