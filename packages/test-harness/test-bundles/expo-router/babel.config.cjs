const { createRequire } = require("node:module");
const expo = createRequire(require.resolve("expo/package.json"));
module.exports = { presets: [expo.resolve("babel-preset-expo")] };
