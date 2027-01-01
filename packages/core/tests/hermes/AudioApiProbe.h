#pragma once

#include "OnJavaScriptThread.h"

#include <cxxreact/JSBigString.h>
#include <memory>
#include <string>

namespace react_native_linux {

/** Shorthands over the package's own host objects. `report` settles the global `trace` that `awaitGlobalString` reads.
 */
inline void loadAudioProbe(ReactHost& host, const std::string& source) {
    constexpr const char* prelude = R"JAVASCRIPT(
const module = globalThis.nativeModuleProxy.AudioAPIModule;
globalThis.settled = (promise) => promise.then((value) => value, (error) => `rejected: ${error.message ?? error}`);
const report = (probe) => Promise.resolve().then(probe).then(
  (value) => { globalThis.trace = JSON.stringify(value); },
  (error) => { globalThis.trace = `failed: ${error.message ?? error}`; });
const samples = (values, rate = 48000) => {
  const buffer = createAudioBuffer(1, values.length, rate);
  buffer.copyToChannel(new Float32Array(values), 0, 0);
  return buffer;
};
const play = (context, buffer, options = {}, offset = 0, duration = undefined) => {
  const source = Object.assign(context.createBufferSource(options), options.loop ? options : {});
  source.setBuffer(buffer);
  source.connect(context.destination);
  source.start(0, offset, duration);
  return source;
};
const constant = (context, value) => {
  const source = context.createConstantSource({ offset: value });
  source.connect(context.destination);
  source.start(0);
  return source;
};
)JAVASCRIPT";

    host.loadScript(std::make_unique<facebook::react::JSBigStdString>(prelude + source), "AudioApiProbe.js");
}

} // namespace react_native_linux
