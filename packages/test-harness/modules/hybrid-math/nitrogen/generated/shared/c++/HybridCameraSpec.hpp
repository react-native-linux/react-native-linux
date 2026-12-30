#pragma once

#include <NitroModules/HybridObject.hpp>

namespace margelo::nitro::math {

class HybridCameraSpec : public virtual HybridObject {
public:
    virtual void capture() = 0;
};

} // namespace margelo::nitro::math
