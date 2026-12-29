import { describe, expect, it } from "vitest";
import { lstatSync, readFileSync, readdirSync } from "node:fs";
import { createHash } from "node:crypto";
import { describeMissingHarnessAutolinking } from "./harness-autolinking.ts";
import path from "node:path";

it.each([
  ["react-native-safe-area-context", "5.11.1", "d334b34fb9c997d850bc6d3d93e8936d49cd4bc68a01615ae3c743eba22525c2"],
  ["react-native-svg", "15.16.1", "ad967bb48b912579d676006ffcd7138bce1820b634e7642d7fc05576ad7777c4"],
])("autolinks the unmodified %s %s npm tree", (name, _version, expectedDigest) => {
  const root = path.resolve(import.meta.dirname, "../../packages/test-harness/node_modules", name);
  const digest = createHash("sha256");

  for (const file of readdirSync(root, { encoding: "utf8", recursive: true }).toSorted()) {
    const filePath = path.join(root, file);
    if (!lstatSync(filePath).isDirectory()) {
      digest.update(file).update("\0").update(readFileSync(filePath)).update("\0");
    }
  }

  const guidance = "Upgrades change this hash. Update it only after verifying the install against the new npm archive.";
  expect(digest.digest("hex"), guidance).toBe(expectedDigest);
});

const cacheWith = (autolinkingCMake: string): string =>
  `CMAKE_BUILD_TYPE:STRING=Debug\nRNL_AUTOLINKING_CMAKE:FILEPATH=${autolinkingCMake}\nRNL_ENABLE_SKIA:BOOL=ON\n`;

describe("describeMissingHarnessAutolinking", () => {
  it("accepts a window configured with the harness's autolinking", () =>
    expect(
      describeMissingHarnessAutolinking(cacheWith("/repository/build/autolinking-harness/rnl_autolinking.cmake")),
    ).toBeNull());

  it.each([
    ["configured without autolinking", cacheWith("")],
    ["configured with another app's autolinking", cacheWith("/repository/build/autolinking-dev/rnl_autolinking.cmake")],
    ["never configured", null],
  ])("names the script and the configure flag for a window %s", (_case, cache) =>
    expect(describeMissingHarnessAutolinking(cache)).toContain(
      '"node scripts/autolink-harness.ts build/autolinking-harness", then "cmake --preset dev -DCMAKE_CXX_FLAGS_DEBUG=\'-O2 -g\' -DRNL_AUTOLINKING_CMAKE=',
    ),
  );
});
