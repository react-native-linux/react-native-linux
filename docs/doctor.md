# Doctor

`bun run doctor` checks selected tools, headers and package metadata and suggests packages for Arch or Ubuntu.
It makes no changes. A passing report does not prove that the project builds or that a compositor is reachable.

```sh
bun run doctor
bun run doctor --core --window
bun run doctor --json
bun run doctor --distro arch
```

With no tier flags, doctor runs every tier. Combine flags to select a subset. Missing required checks fail the
command. Optional checks only warn.

| Flag | Required probes | Optional probes |
| --- | --- | --- |
| `--core` | CMake ≥3.28, Ninja, Git, Python, double-conversion, fmt and ICU headers | ccache, clang, Boost, glog |
| `--window` | pkg-config, FreeType, Fontconfig, libwebp, Wayland client, protocols, scanner, xkbcommon and Vulkan | `WAYLAND_DISPLAY` is set, PipeWire, fdk-aac |
| `--goldens` | Weston and a lavapipe ICD or `libvulkan_lvp.so` | |
| `--coverage` | llvm-cov and llvm-profdata | |

Check the [build prerequisites](cpp-toolchain.md#prerequisites) separately. Doctor misses CURL, SQLite3,
OpenSSL 3 Crypto and the ICU 74 minimum. It doesn't check individual Wayland protocol XML files, libsystemd
or the full E2E setup.

The [probe registry](../scripts/doctor/doctor-checks.ts) defines each check, its rationale and package hints.
The [evaluator](../scripts/doctor/evaluate-check.ts) runs against an injected environment for unit tests.
