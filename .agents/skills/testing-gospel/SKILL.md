---
name: testing-gospel
description: The react-native-linux test harness architecture and the coverage contract. Use when adding any component, renderer feature, module, or when touching CI, coverage gates, golden images, the headless compositor rig, or the e2e driver.
---

# Testing gospel

Require 100% line and branch coverage for core C++ and 100% lines, branches, statements and functions for TypeScript. Check the measured scope in [cpp-coverage.ts](../../../scripts/cpp-coverage.ts) and [Vitest](../../../vitest.config.ts). Exclusions need documented reasons and review.

## The four layers

1. **Unit (C++/GoogleTest via CTest):** pure logic — render-tree diffing, damage-region math, prop parsing, layout adapters, animation curves. Deterministic, no GPU, no compositor. Sanitizer jobs (ASan+UBSan, TSan) run this suite on every PR.
2. **Unit (TypeScript/Vitest):** CLI, Metro platform resolution, codegen wrappers, JS-side module implementations. Colocated `*.spec.ts`.
3. **Golden images:** [Raster fixtures](../../../packages/core/goldens/golden.spec.ts) compare pixels exactly unless a fixture specifies tolerance. Window fixtures run under headless Weston with lavapipe. The [window comparator](../../../packages/core/goldens/perceptual-diff.ts) limits the fraction of pixels exceeding its channel tolerance. Regenerate explicitly and review changed PNGs in the PR.
4. **E2E:** Run Hermes bundles under headless Cage with virtual Wayland pointer and keyboard input. Assert on screenshots, event traces and `wp_presentation` feedback. Each [scenario](../../../packages/core/e2e/animated-views-120hz.json) sets its own timing thresholds. Keep the 8.33 ms hardware target separate from headless measurements. CI uploads the E2E results.

## Rules

- Every component or renderer feature PR ships all applicable layers together: unit + golden + e2e. No follow-up-test PRs.
- Flaky tests are bugs: quarantine requires an issue link and a 7-day expiry.
- Frame-timing assertions never use wall-clock sleeps; they consume `wp_presentation` feedback events.
- The harness itself is covered: diff algorithm, input injector, and trace serializer have their own unit tests.
- Keep CI runnable locally. Document one command per layer in the [check table](../../../CONTRIBUTING.md#checks). Match the distro packages used by the [workflow](../../../.github/workflows/ci.yml). Pin container images by digest when using containers.
