import path from "node:path";
import { sonameStem } from "@react-native-linux/cli/dependency-floor.ts";

interface StagedCopy {
  readonly from: string;
  readonly to: string;
}

interface CoreBinarySources {
  readonly binaryPath: string;
  readonly binDirectory: string;
  readonly fontDirectory: string;
  readonly lddOutput: string;
  readonly shippedLibraries: ReadonlySet<string>;
}

interface LinkedLibrary {
  readonly name: string;
  readonly resolvedPath: string;
}

const NONE = 0;

/** `ldd`'s `name => /path (address)` and `name => not found` lines. Path-less lines are absent. */
const parseLinkedLibraries = (lddOutput: string): readonly LinkedLibrary[] =>
  lddOutput.split("\n").flatMap((line) => {
    const [name, arrow, resolved] = line.trim().split(" ");

    return arrow === "=>" ? [{ name: String(name), resolvedPath: String(resolved) }] : [];
  });

/**
 * What `bun run pack:local` copies into `packages/core/bin`: the release `rnl_window`, every library the dependency
 * floor names as shipped payload rather than a host dependency (#357), taken from wherever `ldd` resolved it for
 * this build and found again through the binary's `$ORIGIN` runpath, and the vendored fonts. `portable.marker`,
 * written beside them, is what makes `ResourceResolver` read the fonts from there (#361). A shipped library is
 * matched by its name up to `.so`, because the soname version is the host's: Arch links `libfmt.so.12` and
 * ubuntu-24.04 `libfmt.so.9`. One that `ldd` does not list, or lists as not found in any version, fails the plan.
 */
const planCoreBinary = ({
  binaryPath,
  binDirectory,
  fontDirectory,
  lddOutput,
  shippedLibraries,
}: CoreBinarySources): readonly StagedCopy[] => {
  const linked = parseLinkedLibraries(lddOutput);
  const unresolved = [...shippedLibraries].filter((shipped) => {
    const versions = linked.filter(({ name }) => sonameStem(name) === shipped);

    return versions.length === NONE || versions.some(({ resolvedPath }) => !resolvedPath.startsWith("/"));
  });

  if (unresolved.length > NONE) {
    throw new Error(`rnl_window does not resolve the shipped libraries ${unresolved.join(", ")}`);
  }

  const found = linked.filter(({ name }) => shippedLibraries.has(sonameStem(name)));

  return [
    { from: binaryPath, to: path.join(binDirectory, "rnl_window") },
    ...found.map(({ name, resolvedPath }) => ({ from: resolvedPath, to: path.join(binDirectory, name) })),
    { from: fontDirectory, to: path.join(binDirectory, "fonts") },
  ];
};

export { planCoreBinary };
