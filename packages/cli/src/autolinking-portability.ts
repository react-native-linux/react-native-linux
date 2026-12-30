import type { AutolinkingRequest } from "./linux-autolinking-types.ts";

const nonPortableIncludes = [
  { include: "<jni.h>", pattern: /^\s*#\s*include\s*<jni\.h>/mu },
  { include: "<fbjni/", pattern: /^\s*#\s*include\s*<fbjni\//mu },
  { include: "#import", pattern: /^\s*#\s*import\b/mu },
  { include: "an Apple framework header", pattern: /^\s*#\s*include\s*<(?:AppKit|Foundation|UIKit)\//mu },
];

const findNonPortableInclude = (request: AutolinkingRequest, sourcePaths: readonly string[]): string | null => {
  for (const sourcePath of sourcePaths) {
    const contents = request.readFile(sourcePath) ?? "";
    const offending = nonPortableIncludes.find(({ pattern }) => pattern.test(contents)) ?? null;

    if (offending !== null) {
      return `${sourcePath} includes ${offending.include}`;
    }
  }

  return null;
};

export { findNonPortableInclude };
