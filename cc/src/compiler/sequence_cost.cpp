#include "compiler/sequence_cost.hpp"

#include <algorithm>
#include <cstdlib>
#include <string_view>

namespace roco::cc {
namespace {

enum class InstructionClass {
  Alu,
  Shift,
  Compare,
  Multiply,
  Divide,
  Load,
  Store,
  Branch,
  Jump,
};

std::string_view instruction_mnemonic(const std::string& line) {
  const std::size_t begin = line.find_first_not_of(" \t");
  if (begin == std::string::npos) {
    return {};
  }
  const std::size_t end = line.find_first_of(" \t", begin);
  return std::string_view(line).substr(
      begin, end == std::string::npos ? std::string::npos : end - begin);
}

InstructionClass classify_instruction(const std::string& line) {
  const std::string_view mnemonic = instruction_mnemonic(line);
  if (mnemonic == "slli" || mnemonic == "srli" || mnemonic == "srai" ||
      mnemonic == "sll" || mnemonic == "srl" || mnemonic == "sra" ||
      mnemonic == "andi" || mnemonic == "ori" || mnemonic == "xori") {
    return InstructionClass::Shift;
  }
  if (mnemonic == "slt" || mnemonic == "sltu" || mnemonic == "slti" ||
      mnemonic == "sltiu" || mnemonic == "seqz" || mnemonic == "snez") {
    return InstructionClass::Compare;
  }
  if (mnemonic == "mul" || mnemonic == "mulh" || mnemonic == "mulhsu" ||
      mnemonic == "mulhu") {
    return InstructionClass::Multiply;
  }
  if (mnemonic == "div" || mnemonic == "divu" || mnemonic == "rem" ||
      mnemonic == "remu") {
    return InstructionClass::Divide;
  }
  if (mnemonic == "lb" || mnemonic == "lbu" || mnemonic == "lh" ||
      mnemonic == "lhu" || mnemonic == "lw") {
    return InstructionClass::Load;
  }
  if (mnemonic == "sb" || mnemonic == "sh" || mnemonic == "sw") {
    return InstructionClass::Store;
  }
  if (mnemonic == "beq" || mnemonic == "bne" || mnemonic == "blt" ||
      mnemonic == "bge" || mnemonic == "bltu" || mnemonic == "bgeu") {
    return InstructionClass::Branch;
  }
  if (mnemonic == "j" || mnemonic == "jal" || mnemonic == "jalr" ||
      mnemonic == "ret" || mnemonic == "call") {
    return InstructionClass::Jump;
  }
  return InstructionClass::Alu;
}

// Every instruction occupies at least one issue slot. With no overlap,
// result latency and non-result occupancy are both lower bounded by issue.
int instruction_cost(InstructionClass instruction, const CostModel& costs) {
  const int issue = std::max(1, costs.issue);
  switch (instruction) {
    case InstructionClass::Shift:
      return std::max(issue, costs.shift);
    case InstructionClass::Compare:
      return std::max(issue, costs.compare);
    case InstructionClass::Multiply:
      return std::max(issue, costs.multiply);
    case InstructionClass::Divide:
      return std::max(issue, costs.divide);
    case InstructionClass::Load:
      return std::max(issue, costs.load);
    case InstructionClass::Store:
      return std::max(issue, costs.store);
    case InstructionClass::Branch:
      return std::max(issue, costs.branch);
    case InstructionClass::Jump:
      return std::max(issue, costs.jump);
    case InstructionClass::Alu:
      return issue;
  }
  return issue;
}

bool immediate_operand(const std::string& line, std::int64_t& value) {
  const std::size_t comma = line.rfind(',');
  if (comma == std::string::npos) {
    return false;
  }
  const char* begin = line.c_str() + comma + 1;
  char* end = nullptr;
  value = std::strtoll(begin, &end, 10);
  return end != begin;
}

int immediate_instruction_count(std::int64_t value) {
  if (fits_signed_12(value)) {
    return 1;
  }
  const std::uint32_t bits = static_cast<std::uint32_t>(value);
  return (bits & 0xfffu) == 0 ? 1 : 2;
}

int pseudo_instruction_weight(const std::string& line,
                              InstructionClass instruction) {
  if (instruction != InstructionClass::Alu) {
    return 1;
  }
  const std::string_view mnemonic = instruction_mnemonic(line);
  if (mnemonic == "la") {
    return 2;
  }
  if (mnemonic != "li") {
    return 1;
  }
  std::int64_t value = 0;
  if (!immediate_operand(line, value)) {
    return 1;
  }
  return immediate_instruction_count(value);
}

}  // namespace

int estimate_sequence_cost(const std::vector<std::string>& sequence,
                           const CostModel& costs) {
  int cost = 0;
  for (const std::string& line : sequence) {
    const InstructionClass instruction = classify_instruction(line);
    const int weight = pseudo_instruction_weight(line, instruction);
    cost += instruction_cost(instruction, costs) * weight;
  }
  return cost;
}

}  // namespace roco::cc
