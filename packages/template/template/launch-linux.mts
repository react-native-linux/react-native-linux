import { argv } from "node:process";
import { createHash } from "node:crypto";
import { execFileSync } from "node:child_process";

const COMMAND_ARGUMENTS_START = 2;
// D-Bus limits "org.reactnativelinux.instance.org.example.<name>" to 255 bytes.
const MAXIMUM_NAME_LENGTH = 213;
const applicationKey = "HelloWorld";
const encodedName = applicationKey.replaceAll("Z", "ZZ").replaceAll("$", "ZD").replaceAll("_", "ZU");
const applicationIdentifier =
  encodedName.length <= MAXIMUM_NAME_LENGTH
    ? `org.example.${encodedName}`
    : `org.example.long.x${createHash("sha256").update(applicationKey).digest("hex")}`;

execFileSync(
  "rnl_window",
  [
    "--fabric",
    "build/index.linux.bundle.js",
    "--module",
    applicationKey,
    "--app-id",
    applicationIdentifier,
    ...argv.slice(COMMAND_ARGUMENTS_START),
  ],
  { stdio: "inherit" },
);
