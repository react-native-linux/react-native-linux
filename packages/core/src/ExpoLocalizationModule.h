#pragma once

#include <memory>

namespace facebook::react {

class CallInvoker;
class TurboModule;

} // namespace facebook::react

namespace react_native_linux {

/** ADR-0004. Calls run on the JavaScript thread. Process locale settings emit no live change events. */
std::shared_ptr<facebook::react::TurboModule>
makeExpoLocalizationModule(std::shared_ptr<facebook::react::CallInvoker> jsInvoker);

} // namespace react_native_linux
