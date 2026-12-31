import { describe, expect, it } from "vitest";
import processDecelerationRate from "./processDecelerationRate.linux.ts";

const iosNormalRate = 0.998;
const iosFastRate = 0.99;
const customRate = 0.95;

describe("processDecelerationRate.linux", () => {
  it("resolves the two names to the iOS rates and keeps a number", () => {
    expect(processDecelerationRate("normal")).toBe(iosNormalRate);
    expect(processDecelerationRate("fast")).toBe(iosFastRate);
    expect(processDecelerationRate(customRate)).toBe(customRate);
  });
});
