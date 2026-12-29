/// @file peephole.cpp
/// @brief Basic-block peephole cleanups for generated RV32 assembly.

#include "compiler/peephole.hpp"
#include "roco/isa.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace roco::cc {

namespace {

bool is_register(const std::string& text) {
  static const std::unordered_set<std::string> registers = {
      "zero", "ra", "sp", "gp", "tp",
      "t0",   "t1", "t2", "t3", "t4", "t5", "t6",
      "s0",   "s1", "s2", "s3", "s4", "s5", "s6", "s7", "s8", "s9", "s10",
      "s11",  "a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7",
      "fp",   "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9",
      "x10",  "x11", "x12", "x13", "x14", "x15", "x16", "x17", "x18", "x19",
      "x20",  "x21", "x22", "x23", "x24", "x25", "x26", "x27", "x28", "x29",
      "x30",  "x31"};
  return registers.count(text) != 0;
}

bool is_temp_register(const std::string& reg) {
  return reg.size() == 2 && reg[0] == 't' && reg[1] >= '0' && reg[1] <= '6';
}

std::string trim(std::string_view text) {
  std::size_t begin = 0;
  while (begin < text.size() &&
         std::isspace(static_cast<unsigned char>(text[begin])) != 0) {
    ++begin;
  }
  std::size_t end = text.size();
  while (end > begin &&
         std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
    --end;
  }
  return std::string(text.substr(begin, end - begin));
}

std::vector<std::string> split_operands(std::string_view text) {
  std::vector<std::string> operands;
  std::size_t begin = 0;
  while (begin <= text.size()) {
    std::size_t comma = text.find(',', begin);
    if (comma == std::string_view::npos) {
      const std::string last = trim(text.substr(begin));
      if (!last.empty()) {
        operands.push_back(last);
      }
      break;
    }
    const std::string operand = trim(text.substr(begin, comma - begin));
    if (!operand.empty()) {
      operands.push_back(operand);
    }
    begin = comma + 1;
  }
  return operands;
}

struct Item {
  enum class Kind { Blank, Label, Directive, Instruction };

  Kind kind = Kind::Blank;
  std::string raw;
  std::string mnemonic;
  std::vector<std::string> operands;
  bool keep = true;

  bool is_instruction() const { return kind == Kind::Instruction; }
};

Item parse_line(const std::string& line) {
  Item item;
  item.raw = line;
  const std::string text = trim(line);
  if (text.empty()) {
    item.kind = Item::Kind::Blank;
    return item;
  }
  if (text.back() == ':') {
    item.kind = Item::Kind::Label;
    return item;
  }
  if (text.front() == '.') {
    item.kind = Item::Kind::Directive;
    return item;
  }
  item.kind = Item::Kind::Instruction;
  const std::size_t space = text.find_first_of(" \t");
  if (space == std::string::npos) {
    item.mnemonic = text;
    return item;
  }
  item.mnemonic = text.substr(0, space);
  item.operands = split_operands(text.substr(space + 1));
  return item;
}

bool writes_destination(const Item& item, std::string& destination) {
  static const std::unordered_set<std::string> writers = {
      "add",   "sub",   "mul",   "mulh",  "mulhu", "mulhsu", "div",
      "divu",  "rem",   "remu",  "sll",   "srl",   "sra",    "slt",
      "sltu",  "xor",   "or",    "and",   "addi",  "slti",   "sltiu",
      "xori",  "ori",   "andi",  "slli",  "srli",  "srai",   "lui",
      "auipc", "lw",    "lb",    "lbu",   "lh",    "lhu",    "mv",
      "neg",   "not",   "seqz",  "snez",  "li",    "la",     "jal",
      "jalr",  "csrrw", "csrrs", "csrrc", "vsetvli", "vsetivli",
      "vsetvl", "vmv.x.s"};
  if (writers.count(item.mnemonic) == 0 || item.operands.empty()) {
    return false;
  }
  if (!is_register(item.operands[0])) {
    return false;
  }
  destination = item.operands[0];
  return true;
}

bool is_branch(const std::string& mnemonic) {
  static const std::unordered_set<std::string> branches = {
      "beq",  "bne", "blt",  "bge",  "bltu", "bgeu", "beqz", "bnez",
      "bltz", "bgez", "blez", "bgtz", "bgt", "ble",  "bgtu", "bleu"};
  return branches.count(mnemonic) != 0;
}

bool ends_block(const std::string& mnemonic) {
  return is_branch(mnemonic) || mnemonic == "j" || mnemonic == "ret" ||
         mnemonic == "tail";
}

std::string register_in_operand(const std::string& operand) {
  if (is_register(operand)) {
    return operand;
  }
  const std::size_t open = operand.find('(');
  if (open == std::string::npos || operand.back() != ')') {
    return {};
  }
  const std::string base = operand.substr(open + 1, operand.size() - open - 2);
  return is_register(base) ? base : std::string();
}

void rewrite_operand(std::string& operand,
                     const std::unordered_map<std::string, std::string>& copies) {
  if (is_register(operand)) {
    const auto found = copies.find(operand);
    if (found != copies.end()) {
      operand = found->second;
    }
    return;
  }
  const std::size_t open = operand.find('(');
  if (open == std::string::npos || operand.back() != ')') {
    return;
  }
  const std::string base = operand.substr(open + 1, operand.size() - open - 2);
  if (!is_register(base)) {
    return;
  }
  const auto found = copies.find(base);
  if (found != copies.end()) {
    operand = operand.substr(0, open + 1) + found->second + ")";
  }
}

std::vector<std::string> instruction_reads(const Item& item) {
  std::vector<std::string> reads;
  if (item.mnemonic == "call") {
    for (int index = 0; index < 8; ++index) {
      reads.push_back("a" + std::to_string(index));
    }
    return reads;
  }
  if (item.mnemonic == "ret") {
    reads.push_back("a0");
    reads.push_back("ra");
    return reads;
  }
  std::string destination;
  const bool has_destination = writes_destination(item, destination);
  for (std::size_t index = 0; index < item.operands.size(); ++index) {
    if (has_destination && index == 0 &&
        is_register(item.operands[index])) {
      continue;
    }
    const std::string reg = register_in_operand(item.operands[index]);
    if (!reg.empty()) {
      reads.push_back(reg);
    }
  }
  return reads;
}

bool reads_register(const Item& item, const std::string& reg) {
  const std::vector<std::string> reads = instruction_reads(item);
  return std::find(reads.begin(), reads.end(), reg) != reads.end();
}

void forget_register(std::unordered_map<std::string, std::string>& copies,
                     const std::string& reg) {
  copies.erase(reg);
  for (auto iterator = copies.begin(); iterator != copies.end();) {
    if (iterator->second == reg) {
      iterator = copies.erase(iterator);
    } else {
      ++iterator;
    }
  }
}

void propagate_copies(std::vector<Item>& block) {
  std::unordered_map<std::string, std::string> copies;
  for (Item& item : block) {
    if (!item.keep || !item.is_instruction()) {
      continue;
    }
    if (item.mnemonic == "call") {
      copies.clear();
      continue;
    }
    std::string destination;
    const bool has_destination = writes_destination(item, destination);
    for (std::size_t index = 0; index < item.operands.size(); ++index) {
      if (has_destination && index == 0 &&
          is_register(item.operands[index])) {
        continue;
      }
      rewrite_operand(item.operands[index], copies);
    }
    if (has_destination) {
      forget_register(copies, destination);
    }
    if (item.mnemonic == "mv" && item.operands.size() == 2 &&
        is_register(item.operands[0]) && is_register(item.operands[1])) {
      if (item.operands[0] == item.operands[1]) {
        item.keep = false;
        continue;
      }
      copies[item.operands[0]] = item.operands[1];
    }
  }
}

void remove_dead_moves(std::vector<Item>& block) {
  for (std::size_t index = 0; index < block.size(); ++index) {
    Item& item = block[index];
    if (!item.keep || !item.is_instruction() || item.mnemonic != "mv" ||
        item.operands.size() != 2 || !is_register(item.operands[0])) {
      continue;
    }
    const std::string& destination = item.operands[0];
    bool remove = false;
    for (std::size_t next = index + 1; next < block.size(); ++next) {
      Item& candidate = block[next];
      if (!candidate.keep || !candidate.is_instruction()) {
        continue;
      }
      if (reads_register(candidate, destination)) {
        break;
      }
      if (candidate.mnemonic == "call") {
        if (is_temp_register(destination)) {
          remove = true;
        }
        break;
      }
      std::string written;
      if (writes_destination(candidate, written) && written == destination) {
        remove = true;
        break;
      }
      if (ends_block(candidate.mnemonic)) {
        if (candidate.mnemonic == "ret" &&
            (is_temp_register(destination) ||
             (destination.size() == 2 && destination[0] == 's'))) {
          remove = true;
        }
        break;
      }
    }
    if (remove) {
      item.keep = false;
    }
  }
}

void optimize_block(std::vector<Item>& block) {
  // The copy cleanup can expose another dead move, so iterate to a small
  // fixed point. The sequence is short and this is the only cost.
  for (int iteration = 0; iteration < 3; ++iteration) {
    const std::size_t before = static_cast<std::size_t>(
        std::count_if(block.begin(), block.end(),
                      [](const Item& item) { return item.keep; }));
    propagate_copies(block);
    remove_dead_moves(block);
    const std::size_t after = static_cast<std::size_t>(
        std::count_if(block.begin(), block.end(),
                      [](const Item& item) { return item.keep; }));
    if (after == before) {
      break;
    }
  }
}

using RegisterMask = std::uint32_t;

// Only scalar registers enter these sets. Normalize ABI names and xN aliases.
RegisterMask register_bit(const std::string& name) {
  const int number = isa::parse_register(name);
  return number < 0 ? 0 : RegisterMask{1} << number;
}

struct BasicBlock {
  std::size_t begin = 0;
  std::size_t end = 0;  // one past the last instruction item
  std::vector<std::size_t> successors;
  RegisterMask use = 0;
  RegisterMask def = 0;
  RegisterMask live_in = 0;
  RegisterMask live_out = 0;
};

RegisterMask instruction_defs(const Item& item) {
  if (item.mnemonic == "call") {
    // a0-a7, t0-t2, t3-t6.
    return (0xffu << 10) | (7u << 5) | (15u << 28);
  }
  std::string destination;
  return writes_destination(item, destination) ? register_bit(destination) : 0;
}

RegisterMask instruction_uses(const Item& item) {
  RegisterMask uses = 0;
  for (const std::string& reg : instruction_reads(item)) {
    uses |= register_bit(reg);
  }
  return uses;
}

std::vector<BasicBlock> build_blocks(const std::vector<Item>& items,
                                     std::unordered_map<std::string,
                                                        std::size_t>& labels) {
  std::vector<BasicBlock> blocks;
  std::vector<std::string> pending_labels;
  std::size_t index = 0;
  while (index < items.size()) {
    const Item& item = items[index];
    if (item.kind == Item::Kind::Label) {
      pending_labels.push_back(trim(item.raw).substr(0, trim(item.raw).size() - 1));
      ++index;
      continue;
    }
    if (!item.is_instruction()) {
      pending_labels.clear();
      ++index;
      continue;
    }
    BasicBlock block;
    block.begin = index;
    while (index < items.size() && items[index].is_instruction()) {
      const Item& instruction = items[index];
      block.use |= instruction_uses(instruction) & ~block.def;
      block.def |= instruction_defs(instruction);
      ++index;
      if (ends_block(instruction.mnemonic)) {
        break;
      }
    }
    block.end = index;
    const std::size_t block_index = blocks.size();
    for (const std::string& label : pending_labels) {
      labels[label] = block_index;
    }
    pending_labels.clear();
    blocks.push_back(std::move(block));
  }

  for (std::size_t block_index = 0; block_index < blocks.size(); ++block_index) {
    BasicBlock& block = blocks[block_index];
    const Item& last = items[block.end - 1];
    if (is_branch(last.mnemonic) || last.mnemonic == "j" ||
        last.mnemonic == "tail") {
      if (!last.operands.empty()) {
        const std::string& target = last.operands.back();
        const auto found = labels.find(target);
        if (found != labels.end()) {
          block.successors.push_back(found->second);
        }
      }
    }
    const bool falls_through =
        !ends_block(last.mnemonic) || is_branch(last.mnemonic);
    if (falls_through && block_index + 1 < blocks.size()) {
      block.successors.push_back(block_index + 1);
    }
  }
  return blocks;
}

void compute_liveness(std::vector<BasicBlock>& blocks) {
  bool changed = true;
  while (changed) {
    changed = false;
    for (std::size_t index = blocks.size(); index-- > 0;) {
      BasicBlock& block = blocks[index];
      RegisterMask live_out = 0;
      for (const std::size_t successor : block.successors) {
        live_out |= blocks[successor].live_in;
      }
      const RegisterMask live_in = block.use | (live_out & ~block.def);
      if (live_in != block.live_in || live_out != block.live_out) {
        block.live_in = live_in;
        block.live_out = live_out;
        changed = true;
      }
    }
  }
}

/// Remove moves whose destination is not live after the move. The dataflow
/// models calls, branches, and returns, so it can clean up values that are
/// only needed on the path that produced them.
bool remove_dead_moves_globally(std::vector<Item>& items) {
  std::unordered_map<std::string, std::size_t> labels;
  std::vector<BasicBlock> blocks = build_blocks(items, labels);
  if (blocks.empty()) {
    return false;
  }
  compute_liveness(blocks);
  bool removed = false;
  for (BasicBlock& block : blocks) {
    RegisterMask live = block.live_out;
    for (std::size_t position = block.end; position-- > block.begin;) {
      Item& item = items[position];
      if (!item.keep) {
        continue;
      }
      const RegisterMask defs = instruction_defs(item);
      const bool is_move = item.mnemonic == "mv" && item.operands.size() == 2 &&
                           is_register(item.operands[0]);
      if (is_move && defs != register_bit("sp") && (live & defs) == 0) {
        item.keep = false;
        removed = true;
        continue;
      }
      live = (live & ~defs) | instruction_uses(item);
    }
  }
  return removed;
}

// Only move register operations with a single explicit destination. Keep
// memory accesses, PC-relative pairs, calls and unknown operations in place.
bool movable(const Item& item) {
  static const std::unordered_set<std::string> ops = {
      "add", "sub", "sll", "srl", "sra", "slt", "sltu", "xor", "or", "and",
      "addi", "slti", "sltiu", "xori", "ori", "andi", "slli", "srli", "srai",
      "mv", "neg", "not", "seqz", "snez", "li", "lui",
      "mul", "mulh", "mulhu", "mulhsu"};
  std::string rd;
  if (!ops.count(item.mnemonic) || !writes_destination(item, rd) ||
      rd == "sp" || rd == "zero") {
    return false;
  }
  // Codegen uses ABI names. Never compare two spellings of a register.
  for (const auto& operand : item.operands) {
    if (operand == "fp" || operand.front() == 'x') {
      return false;
    }
  }
  return true;
}

void schedule_results(std::vector<Item>& items, const CostModel& costs) {
  static const std::unordered_set<std::string> loads = {"lw", "lh", "lhu", "lb", "lbu"};
  static const std::unordered_set<std::string> multiplies = {"mul", "mulh", "mulhu", "mulhsu"};
  static const std::unordered_set<std::string> divides = {"div", "divu", "rem", "remu"};
  const int issue = std::max(1, costs.issue);
  for (std::size_t i = 0; i + 2 < items.size(); ++i) {
    const auto& producer = items[i];
    const int latency = loads.count(producer.mnemonic) ? costs.load :
                        multiplies.count(producer.mnemonic) ? costs.multiply :
                        divides.count(producer.mnemonic) ? costs.divide : 0;
    std::string rd;
    if (latency <= issue || !writes_destination(producer, rd) || rd == "zero" ||
        rd == "fp" || rd.front() == 'x' || !movable(items[i + 1]) ||
        !reads_register(items[i + 1], rd)) {
      continue;
    }
    // Keep selected instructions in order. Track only the instructions
    // that each candidate would cross, plus the pending result itself.
    RegisterMask written = register_bit(rd);
    RegisterMask read = 0;
    std::size_t insert = i + 1;
    int slots = (latency - 1) / issue;
    for (std::size_t j = i + 1; j < items.size() && j - i <= 6; ++j) {
      if (!movable(items[j])) {
        break;
      }
      const RegisterMask dest = instruction_defs(items[j]);
      const RegisterMask sources = instruction_uses(items[j]);
      if (!(dest & (read | written)) && !(sources & written)) {
        std::rotate(items.data() + insert, items.data() + j, items.data() + j + 1);
        ++insert;
        if (--slots == 0) break;
      } else {
        written |= dest;
        read |= sources;
      }
    }
  }
}

std::string render(const Item& item) {
  switch (item.kind) {
    case Item::Kind::Blank:
      return std::string();
    case Item::Kind::Label:
    case Item::Kind::Directive:
      return item.raw;
    case Item::Kind::Instruction:
      break;
  }
  std::string line = "  " + item.mnemonic;
  if (!item.operands.empty()) {
    line += " ";
    for (std::size_t index = 0; index < item.operands.size(); ++index) {
      if (index != 0) {
        line += ", ";
      }
      line += item.operands[index];
    }
  }
  return line;
}

void optimize_instruction_runs(std::vector<Item>& items) {
  std::size_t index = 0;
  while (index < items.size()) {
    if (!items[index].is_instruction()) {
      ++index;
      continue;
    }
    std::size_t end = index;
    std::vector<Item> block;
    while (end < items.size() && items[end].is_instruction()) {
      block.push_back(std::move(items[end]));
      const bool boundary = ends_block(block.back().mnemonic);
      ++end;
      if (boundary) {
        break;
      }
    }
    optimize_block(block);
    for (std::size_t offset = 0; offset < block.size(); ++offset) {
      items[index + offset] = std::move(block[offset]);
    }
    index = end;
  }
}

// Fold only adjacent producers within the block, using live-out on both
// branch edges to check that no later instruction needs the old result.
void fold_temporaries(std::vector<Item>& items) {
  std::unordered_map<std::string, std::size_t> labels;
  auto blocks = build_blocks(items, labels);
  compute_liveness(blocks);
  for (const auto& block : blocks) {
    RegisterMask live = block.live_out;
    for (auto i = block.end; i-- > block.begin;) {
      auto& item = items[i];
      if (!item.keep) continue;
      if (item.mnemonic == "li" && item.operands.size() == 2 &&
          (item.operands[0] == "a0" || item.operands[0] == "a1") &&
          !(live & instruction_defs(item))) {
        item.keep = false;
        continue;
      }
      if (i > block.begin && item.operands.size() == 2) {
        auto& prev = items[i - 1];
        if (item.mnemonic == "mv" && (prev.mnemonic == "li" || prev.mnemonic == "la") &&
            prev.operands.size() == 2 && prev.operands[0] == "a0" &&
            item.operands[1] == "a0" && item.operands[0].starts_with("t") &&
            !(live & register_bit("a0"))) {
          prev.operands[0] = item.operands[0];
          item.keep = false;
          continue;
        }
        if ((item.mnemonic == "sw" || item.mnemonic == "sh" || item.mnemonic == "sb") &&
            item.operands[0] == "a0" && item.operands[1] == "0(a1)" &&
            !(live & register_bit("a1"))) {
          auto base = i - 1;
          if (base > block.begin && prev.mnemonic == "li" &&
              prev.operands.size() == 2 && prev.operands[0] == "a0") --base;
          auto& add = items[base];
          if (add.mnemonic == "addi" && add.operands.size() == 3 &&
              add.operands[0] == "a1" && add.operands[1] == "a1") {
            item.operands[1] = add.operands[2] + "(a1)";
            add.keep = false;
          }
        }
      }
      live = (live & ~instruction_defs(item)) | instruction_uses(item);
    }
  }
}

}  // namespace

std::string peephole_assembly(std::string_view assembly, const CostModel* scheduling_costs) {
  std::vector<Item> items;
  std::size_t position = 0;
  while (position <= assembly.size()) {
    const std::size_t newline = assembly.find('\n', position);
    const std::size_t end =
        newline == std::string_view::npos ? assembly.size() : newline;
    Item item = parse_line(std::string(assembly.substr(position, end - position)));
    // Inlined constant expressions can leave two identical materializations.
    // Keep both until liveness proves which values survive at the target.
    if (scheduling_costs && item.mnemonic == "beq" && item.operands.size() == 3 &&
        item.operands[0] == "a0" && item.operands[1] == "a1" && items.size() >= 2) {
      const auto& lhs = items[items.size() - 2];
      const auto& rhs = items.back();
      if (lhs.mnemonic == "li" && rhs.mnemonic == "li" &&
          lhs.operands.size() == 2 && rhs.operands.size() == 2 &&
          lhs.operands[0] == "a0" && rhs.operands[0] == "a1" &&
          lhs.operands[1] == rhs.operands[1]) {
        item = parse_line("j " + item.operands[2]);
      }
    }
    // A label or section directive may introduce a new entry point.
    const bool unreachable = !items.empty() && item.is_instruction() &&
        (items.back().mnemonic == "j" || items.back().mnemonic == "ret" ||
         items.back().mnemonic == "tail");
    if (!unreachable) {
      items.push_back(std::move(item));
    }
    if (newline == std::string_view::npos) {
      break;
    }
    position = newline + 1;
  }

  // Optimize each run of straight-line instructions, splitting at labels,
  // directives, blank lines, and control-flow instructions. Then use whole
  // function liveness to drop values that are never read; removing one move
  // can make the instruction that produced its source dead too.
  optimize_instruction_runs(items);
  for (int round = 0; round < 3; ++round) {
    if (!remove_dead_moves_globally(items)) {
      break;
    }
    optimize_instruction_runs(items);
  }

  // Drop a jump whose target is the next label; labels emit no code, so a
  // run of labels is also a fall-through target.
  for (std::size_t jump = 0; jump < items.size(); ++jump) {
    Item& item = items[jump];
    if (!item.keep || !item.is_instruction() || item.mnemonic != "j" ||
        item.operands.size() != 1) {
      continue;
    }
    const std::string target = item.operands[0];
    for (std::size_t next = jump + 1; next < items.size(); ++next) {
      if (items[next].kind == Item::Kind::Blank) {
        continue;
      }
      if (items[next].kind != Item::Kind::Label) {
        break;
      }
      if (trim(items[next].raw) == target + ":") {
        item.keep = false;
        break;
      }
    }
  }

  if (scheduling_costs) {
    items.erase(std::remove_if(items.begin(), items.end(),
                               [](const Item& item) { return !item.keep; }), items.end());
    schedule_results(items, *scheduling_costs);
    fold_temporaries(items);
  }
  std::string result;
  for (std::size_t i = 0; i < items.size(); ++i) {
    const Item& item = items[i];
    if (!item.keep) {
      continue;
    }
    // Fold the low half of la into a load that overwrites its own base.
    // Do this after liveness: the new relocation anchor is a local label.
    if (scheduling_costs && item.mnemonic == "la" && item.operands.size() == 2 &&
        i + 1 < items.size()) {
      const Item& next = items[i + 1];
      const auto& rd = item.operands[0];
      const auto& op = next.mnemonic;
      if ((op == "lw" || op == "lh" || op == "lhu" || op == "lb" || op == "lbu") &&
          next.operands.size() == 2 && next.operands[0] == rd &&
          next.operands[1] == "0(" + rd + ")") {
        const std::string anchor = ".Lload" + std::to_string(i);
        result += anchor + ":\n  auipc " + rd + ", %pcrel_hi(" + item.operands[1] +
                  ")\n  " + op + " " + rd + ", %pcrel_lo(" + anchor + ")(" + rd + ")\n";
        ++i;
        continue;
      }
    }
    result += render(item);
    result += '\n';
  }
  return result;
}

}  // namespace roco::cc
