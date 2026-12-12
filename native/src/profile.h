#pragma once
#include <cstdint>

namespace v3 {
// One layout per build, checked against the exact executable at startup.
constexpr uint32_t ProfileValue(uint32_t v1151, uint32_t v1153) {
#if defined(FREIGHT_PROFILE_1153)
  return v1153;
#else
  return v1151;
#endif
}
}  // namespace v3
