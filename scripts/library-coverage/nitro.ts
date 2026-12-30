import { readFileSync, readdirSync } from "node:fs";
import assert from "node:assert/strict";
import path from "node:path";
import { readNitroMethods } from "@react-native-linux/cli/nitro-autolinking.ts";

const readNitroMembers = (directory: string): string[] =>
  readdirSync(directory)
    .filter((file) => /^Hybrid\w+Spec\.hpp$/u.test(file))
    .flatMap((file) => {
      const owner = path.basename(file, "Spec.hpp").slice("Hybrid".length);
      const methods = readNitroMethods(readFileSync(path.join(directory, file), "utf8"));
      return methods.map((method) => `${owner}.method.${method}`);
    });

const readRawNitroMembers = (directory: string): string[] =>
  readdirSync(directory)
    .filter((file) => file.endsWith(".h"))
    .flatMap((file) => {
      const source = readFileSync(path.join(directory, file), "utf8");
      const [, owner] = /\bpublic\s+Hybrid(?<owner>\w+)Spec\b/u.exec(source) ?? [];
      const calls = source.matchAll(/\bregisterRawHybridMethod\s*\(\s*(?:"(?<method>\w+)"\s*,)?/gu);
      return Array.from(calls, ([, method]) => {
        assert.ok(
          typeof owner === "string" && typeof method === "string",
          `${file}: unsupported raw Nitro registration`,
        );
        return `${owner}.method.${method}`;
      });
    });

const readNitroRuntimeMembers = (directory: string): string[] =>
  readdirSync(directory, { encoding: "utf8", recursive: true })
    .filter((file) => file.endsWith(".cpp"))
    .flatMap((file) => {
      const calls = readFileSync(path.join(directory, file), "utf8").matchAll(
        /(?:\.register(?:Raw)?Hybrid(?:Getter|Method|Setter)\s*\(|\bPropNameID::compare\s*\(\s*runtime\s*,\s*propName\s*,\s*(?:PropNameIDCache::get\s*\(\s*runtime\s*,)?)\s*(?:"(?<member>\w+)"\s*[,)])?/gu,
      );
      return Array.from(calls, ([, member]) => {
        assert.ok(typeof member === "string", `${file}: unsupported Nitro registration`);
        return `${path.basename(file, ".cpp")}.method.${member}`;
      });
    });

export { readNitroMembers, readNitroRuntimeMembers, readRawNitroMembers };
