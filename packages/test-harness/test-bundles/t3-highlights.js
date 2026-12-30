const error = globalThis.nativeModuleProxy.NitroModules.install();
if (error !== undefined) throw new Error(error);

const highlights = globalThis.NitroModulesProxy.createHybridObject('T3Highlights');
for (const language of [256, -1, 1.5, NaN]) {
  if (highlights.tokenize('x', language) !== undefined) {
    throw new Error(`T3Highlights accepted invalid language ${language}`);
  }
}

// 139 is the TSX lexer in T3 Code's highlights.generated.ts.
const records = highlights.tokenize('const greeting = `hi ${name}`; // é\r\nexport default greeting;\n', 139);

console.log(`t3-highlights: ${Array.from(new Uint32Array(records)).join(',')}`);
