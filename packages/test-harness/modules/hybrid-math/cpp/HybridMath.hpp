#pragma once

#include "HybridMathSpec.hpp"

namespace margelo::nitro::math {

class HybridMath final : public HybridMathSpec {
public:
    HybridMath() : HybridObject(TAG) {}

    double add(double left, double right) override { return left + right; }
};

} // namespace margelo::nitro::math
