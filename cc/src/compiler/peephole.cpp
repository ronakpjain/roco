/// @file peephole.cpp
/// @brief Basic-block peephole cleanups for generated RV32 assembly.

#include "compiler/peephole.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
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

struct MemoryOperand {
  bool valid = false;
  std::string base;
  std::string offset;
};

MemoryOperand parse_memory_operand(const std::string& operand) {
  MemoryOperand result;
  const std::size_t open = operand.find('(');
  if (open == std::string::npos || operand.back() != ')') {
    return result;
  }
  const std::string base =
      operand.substr(open + 1, operand.size() - open - 2);
  if (!is_register(base)) {
    return result;
  }
  result.valid = true;
  result.base = base;
  result.offset = operand.substr(0, open);
  if (result.offset.empty()) {
    result.offset = "0";
  }
  return result;
}

bool is_store(const std::string& mnemonic) {
  return mnemonic == "sw" || mnemonic == "sh" || mnemonic == "sb" ||
         mnemonic == "fence" || mnemonic == "vse8.v" ||
         mnemonic == "vse16.v" || mnemonic == "vse32.v";
}

/// Forward a 32-bit store to a later load of the same address in the same
/// basic block. Any other store or a call clears the cache because it could
/// alias through another base register.
void forward_memory(std::vector<Item>& block) {
  struct CachedWord {
    std::string base;
    std::string offset;
    std::string value;
  };
  std::vector<CachedWord> cache;
  for (Item& item : block) {
    if (!item.keep || !item.is_instruction()) {
      continue;
    }
    if (item.mnemonic == "call") {
      cache.clear();
      continue;
    }
    if (is_store(item.mnemonic)) {
      // A store through one base can update an address cached through
      // another, so start a fresh cache containing only this word.
      cache.clear();
      if (item.mnemonic == "sw" && item.operands.size() == 2) {
        const MemoryOperand memory =
            parse_memory_operand(item.operands[1]);
        if (memory.valid) {
          cache.push_back(
              CachedWord{memory.base, memory.offset, item.operands[0]});
        }
      }
      continue;
    }
    if (item.mnemonic == "lw" && item.operands.size() == 2) {
      const MemoryOperand memory = parse_memory_operand(item.operands[1]);
      if (memory.valid) {
        const auto found =
            std::find_if(cache.rbegin(), cache.rend(),
                         [&](const CachedWord& word) {
                           return word.base == memory.base &&
                                  word.offset == memory.offset;
                         });
        if (found != cache.rend()) {
          const std::string destination = item.operands[0];
          if (destination == found->value) {
            item.keep = false;
          } else {
            item.mnemonic = "mv";
            item.operands = {destination, found->value};
            cache.push_back(
                CachedWord{memory.base, memory.offset, destination});
          }
          // The load cannot have changed memory, and the copying move keeps
          // the cached value valid.
          continue;
        }
      }
    }
    std::string written;
    if (writes_destination(item, written)) {
      cache.erase(std::remove_if(cache.begin(), cache.end(),
                                 [&](const CachedWord& word) {
                                   return word.value == written ||
                                          word.base == written;
                                 }),
                  cache.end());
    }
  }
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
    forward_memory(block);
    remove_dead_moves(block);
    const std::size_t after = static_cast<std::size_t>(
        std::count_if(block.begin(), block.end(),
                      [](const Item& item) { return item.keep; }));
    if (after == before) {
      break;
    }
  }
}

struct BasicBlock {
  std::size_t begin = 0;
  std::size_t end = 0;  // one past the last instruction item
  std::vector<std::size_t> successors;
  std::unordered_set<std::string> use;
  std::unordered_set<std::string> def;
  std::unordered_set<std::string> live_in;
  std::unordered_set<std::string> live_out;
};

std::unordered_set<std::string> instruction_defs(const Item& item) {
  std::unordered_set<std::string> defs;
  if (item.mnemonic == "call") {
    for (int index = 0; index < 8; ++index) {
      defs.insert("a" + std::to_string(index));
    }
    for (int index = 0; index < 7; ++index) {
      defs.insert("t" + std::to_string(index));
    }
    return defs;
  }
  std::string destination;
  if (writes_destination(item, destination)) {
    defs.insert(destination);
  }
  return defs;
}

std::unordered_set<std::string> instruction_uses(const Item& item) {
  std::unordered_set<std::string> uses;
  for (const std::string& reg : instruction_reads(item)) {
    uses.insert(reg);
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
      for (const std::string& reg : instruction_uses(instruction)) {
        if (block.def.count(reg) == 0) {
          block.use.insert(reg);
        }
      }
      for (const std::string& reg : instruction_defs(instruction)) {
        block.def.insert(reg);
      }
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
  for (BasicBlock& block : blocks) {
    block.live_in.clear();
    block.live_out.clear();
  }
  bool changed = true;
  while (changed) {
    changed = false;
    for (std::size_t index = blocks.size(); index-- > 0;) {
      BasicBlock& block = blocks[index];
      std::unordered_set<std::string> live_out;
      for (const std::size_t successor : block.successors) {
        live_out.insert(blocks[successor].live_in.begin(),
                        blocks[successor].live_in.end());
      }
      std::unordered_set<std::string> live_in = block.use;
      for (const std::string& reg : live_out) {
        if (block.def.count(reg) == 0) {
          live_in.insert(reg);
        }
      }
      if (live_in != block.live_in || live_out != block.live_out) {
        block.live_in = std::move(live_in);
        block.live_out = std::move(live_out);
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
    std::unordered_set<std::string> live = block.live_out;
    for (std::size_t position = block.end; position-- > block.begin;) {
      Item& item = items[position];
      if (!item.keep) {
        continue;
      }
      std::unordered_set<std::string> defs = instruction_defs(item);
      std::unordered_set<std::string> uses = instruction_uses(item);
      const bool is_move = item.mnemonic == "mv" && item.operands.size() == 2 &&
                           is_register(item.operands[0]);
      if (is_move && item.operands[0] != "sp" &&
          live.count(item.operands[0]) == 0) {
        item.keep = false;
        removed = true;
        continue;
      }
      for (const std::string& reg : defs) {
        live.erase(reg);
      }
      live.insert(uses.begin(), uses.end());
    }
  }
  return removed;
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

}  // namespace

std::string peephole_assembly(std::string_view assembly) {
  std::vector<Item> items;
  std::size_t position = 0;
  while (position <= assembly.size()) {
    const std::size_t newline = assembly.find('\n', position);
    const std::size_t end =
        newline == std::string_view::npos ? assembly.size() : newline;
    items.push_back(parse_line(std::string(assembly.substr(position, end - position))));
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

  std::string result;
  for (const Item& item : items) {
    if (!item.keep) {
      continue;
    }
    result += render(item);
    result += '\n';
  }
  return result;
}

}  // namespace roco::cc
