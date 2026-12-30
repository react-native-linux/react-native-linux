#include "HybridMathSpec.hpp"

namespace margelo::nitro::math {

void HybridMathSpec::loadHybridMethods() {
    HybridObject::loadHybridMethods();
    registerHybrids(this, [](Prototype& prototype) {
        prototype.registerHybridMethod("add", &HybridMathSpec::add);
    });
}

} // namespace margelo::nitro::math
