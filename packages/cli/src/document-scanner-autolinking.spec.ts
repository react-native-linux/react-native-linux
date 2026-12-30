import { expect, it } from "vitest";
import { generateAutolinkingCMake, generateAutolinkingRegistration } from "./autolinking-cmake.ts";
import type { AutolinkingRequest } from "./linux-autolinking-types.ts";
import { discoverLinuxAutolinking } from "./linux-autolinking.ts";

it("registers DocumentScanner only for apps that link the package", () => {
  const name = "react-native-document-scanner-plugin";
  const request: AutolinkingRequest = {
    applicationConfigPath: "/app/react-native.config.js",
    dependencies: [{ name, platforms: { android: { sourceDir: "/app/scanner/android" } }, root: "/app/scanner" }],
    listSourceFiles: () => [],
    optedOutDependencyNames: new Set<string>(),
    readFile: () => null,
  };
  const attached = discoverLinuxAutolinking(request).filter((verdict) => verdict.kind === "linked");
  expect(generateAutolinkingCMake(attached, [], "/app/build")).toContain("set(RNL_DOCUMENT_SCANNER ON)");
  expect(generateAutolinkingRegistration(attached, [])).toContain("std::make_shared<DocumentScanner>");
  expect(discoverLinuxAutolinking({ ...request, optedOutDependencyNames: new Set([name]) })).toMatchObject([
    { kind: "opted-out" },
  ]);
});
