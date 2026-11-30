#include "compiler/sequence_cost.hpp"

#include <gtest/gtest.h>

namespace roco::cc {
namespace {

TEST(SequenceCost, CountsPseudoInstructionExpansion) {
  CostModel costs;
  costs.issue = 3;
  EXPECT_EQ(estimate_sequence_cost({}, costs), 0);
  EXPECT_EQ(estimate_sequence_cost({"\tli a0, -2048"}, costs), 3);
  EXPECT_EQ(estimate_sequence_cost({"li a0, 4096"}, costs), 3);
  EXPECT_EQ(estimate_sequence_cost({"li a0, 2048"}, costs), 6);
  EXPECT_EQ(estimate_sequence_cost({"la a0, global"}, costs), 6);
}

TEST(SequenceCost, ChargesTargetLatencyAndOccupancy) {
  CostModel costs;
  costs.issue = 2;
  costs.shift = 4;
  costs.compare = 5;
  costs.multiply = 7;
  costs.divide = 19;
  costs.load = 6;
  costs.store = 3;
  costs.branch = 8;
  costs.jump = 9;
  EXPECT_EQ(estimate_sequence_cost({"addi a0, a0, 1"}, costs), 2);
  EXPECT_EQ(estimate_sequence_cost({"andi a0, a0, 3"}, costs), 4);
  EXPECT_EQ(estimate_sequence_cost({"seqz a0, a0"}, costs), 5);
  EXPECT_EQ(estimate_sequence_cost({"mul a0, a0, a1"}, costs), 7);
  EXPECT_EQ(estimate_sequence_cost({"rem a0, a0, a1"}, costs), 19);
  EXPECT_EQ(estimate_sequence_cost({"lw a0, 0(s1)"}, costs), 6);
  EXPECT_EQ(estimate_sequence_cost({"sw a0, 0(s1)"}, costs), 3);
  EXPECT_EQ(estimate_sequence_cost({"beq a0, a1, .L1"}, costs), 8);
  EXPECT_EQ(estimate_sequence_cost({"j .L2"}, costs), 9);
}

TEST(SequenceCost, FloorsCostsAtTheIssueInterval) {
  CostModel costs;
  costs.issue = 4;
  costs.load = 1;
  costs.store = 0;
  EXPECT_EQ(estimate_sequence_cost({"lw a0, 0(s1)", "sw a0, 4(s1)"}, costs), 8);
  costs.issue = 0;
  EXPECT_EQ(estimate_sequence_cost({"mv a0, a1", "sw a0, 0(s1)"}, costs), 2);
}

}  // namespace
}  // namespace roco::cc
