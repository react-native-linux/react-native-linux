const { getDefaultConfig } = require("expo/metro-config");
const { resolve } = require("node:path");
const { mergeConfig } = require("metro");

module.exports = mergeConfig(getDefaultConfig(__dirname), {
  watchFolders: [resolve(__dirname, "../../../..")],
});
