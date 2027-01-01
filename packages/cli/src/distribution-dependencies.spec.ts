import { describe, expect, it } from "vitest";
import { computeDependencyFloor } from "./dependency-floor.ts";
import { distributionDependencies } from "./distribution-dependencies.ts";

const neededSection = " (NEEDED)             Shared library: [libc.so.6]\n";

describe("distributionDependencies", () => {
  it("names the dependencies of the Debian family in a Depends line", () => {
    const release = 'ID=ubuntu\nID_LIKE=debian\nVERSION_ID="24.04"\n';

    expect(distributionDependencies(computeDependencyFloor(neededSection), release)).toEqual({
      debian: "libc6",
      distribution: "ubuntu 24.04",
    });
  });

  it("reads a single-quoted field as a double-quoted one", () => {
    const release = "ID='arch'\nVERSION_ID='1'\n";

    expect(distributionDependencies(computeDependencyFloor(neededSection), release)).toEqual({
      arch: ["glibc"],
      distribution: "arch 1",
    });
  });

  it("lists the packages of an Arch-based distribution, which may have no version", () => {
    const release = "ID=omarchy\nID_LIKE=arch\n";

    expect(distributionDependencies(computeDependencyFloor(neededSection), release)).toEqual({
      arch: ["glibc"],
      distribution: "omarchy",
    });
  });
});
