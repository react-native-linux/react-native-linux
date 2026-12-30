#pragma once

#include <NitroModules/HybridObject.hpp>

namespace margelo::nitro::math {

class HybridMathSpec : public virtual HybridObject {
public:
    HybridMathSpec() : HybridObject(TAG) {}

    virtual double add(double left, double right) = 0;

protected:
    static constexpr auto TAG = "Math";
    void loadHybridMethods() override;
};

} // namespace margelo::nitro::math
