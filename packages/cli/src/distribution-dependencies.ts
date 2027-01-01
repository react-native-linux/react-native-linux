import { archDependencyList, debianDependencyLine } from "./dependency-floor.ts";
import type { computeDependencyFloor } from "./dependency-floor.ts";

type DistributionDependencies = { readonly distribution: string } & (
  | { readonly arch: readonly string[] }
  | { readonly debian: string }
);

/** The dependencies in the build distribution's own format, read from its `/etc/os-release`. */
const distributionDependencies = (
  floor: ReturnType<typeof computeDependencyFloor>,
  osRelease: string,
): DistributionDependencies => {
  const field = (key: string): string =>
    new RegExp(`^${key}=["']?(?<value>[^"'\\n]*)["']?$`, "mu").exec(osRelease)?.groups?.["value"] ?? "";
  const distribution = `${field("ID")} ${field("VERSION_ID")}`.trim();

  return `${field("ID")} ${field("ID_LIKE")}`.split(" ").includes("arch")
    ? { arch: archDependencyList(floor), distribution }
    : { debian: debianDependencyLine(floor), distribution };
};

export { distributionDependencies };
export type { DistributionDependencies };
