#pragma once

#include "roco/target.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace roco::cc {

constexpr bool fits_signed_12(std::int64_t value) {
  return value >= -2048 && value <= 2047;
}

// Score a compiler-generated RV32 sequence, assuming no latency overlap.
// This is a codegen heuristic, not a general assembly parser or simulator.
int estimate_sequence_cost(const std::vector<std::string>& sequence,
                           const CostModel& costs);

}  // namespace roco::cc
