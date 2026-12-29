#!/usr/bin/env node
import { embedExpoAppAssets } from "./expo-app-assets.ts";
import { parseArgs } from "node:util";
import path from "node:path";

const { values } = parseArgs({
  options: {
    assets: { type: "string" },
    "project-root": { default: ".", type: "string" },
  },
});
const projectRoot = values["project-root"];

await embedExpoAppAssets(projectRoot, values.assets ?? path.join(projectRoot, "build", "assets"));
