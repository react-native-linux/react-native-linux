#pragma once

// OPDatabase.cpp uses std::find without including <algorithm>.
// https://unpkg.com/@op-engineering/op-sqlite@18.2.5/cpp/OPDatabase.cpp
#include <algorithm>
#include <cstddef>

namespace opsqlite {

// OPTypes.hpp uses unqualified nullptr_t, which libstdc++ need not expose globally.
// https://unpkg.com/@op-engineering/op-sqlite@18.2.5/cpp/OPTypes.hpp
using std::nullptr_t;

} // namespace opsqlite
