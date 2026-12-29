#pragma once

/// @file peephole.hpp
/// @brief Basic-block peephole cleanups for generated RV32 assembly.

#include "roco/target.hpp"

#include <string>
#include <string_view>

namespace roco::cc {

/** @brief Remove redundant moves and jumps from generated assembly.
 *
 * The pass works one basic block at a time. It propagates register copies so
 * later instructions use the original register, drops moves whose result is
 * overwritten before it is read, and removes an unconditional jump that
 * targets the label immediately following it. It never changes memory
 * operations or control flow other than that redundant jump.
 */
std::string peephole_assembly(std::string_view assembly,
                              const CostModel* scheduling_costs = nullptr);

}  // namespace roco::cc
