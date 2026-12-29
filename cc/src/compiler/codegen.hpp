#pragma once

/// @file codegen.hpp
/// @brief Stack-machine RV32 assembly generation for the supported C subset.

#include "compiler/ast.hpp"
#include "compiler/peephole.hpp"
#include "compiler/regalloc.hpp"
#include "compiler/sequence_cost.hpp"
#include "compiler/types.hpp"

#include "roco/diagnostic.hpp"
#include "roco/target.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <sstream>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace roco::cc {

// ---------------------------------------------------------------- Codegen

class Codegen {
 public:
  explicit Codegen(Program program, CompilerOptions options = {})
      : program_(std::move(program)), options_(options) {}

  std::string generate() {
    mark_reachable_functions();
    emit(".section .text");
    struct StaticBody {
      const Function* function;
      std::size_t begin;
      std::size_t end;
    };
    std::vector<StaticBody> statics;
    for (const auto& function : program_.functions) {
      if (function->defined && reachable_.count(function.get()) != 0) {
        const auto begin = output_.view().size();
        generate_function(*function);
        if (function->is_static && optimizing(OptimizationLevel::O2)) {
          statics.push_back({function.get(), begin, output_.view().size()});
        }
      }
    }
    if (!optimizing(OptimizationLevel::O1)) emit_strings();
    emit_globals();
    if (optimizing(OptimizationLevel::O1)) emit_strings();
    std::string assembly;
    // Only direct calls can reference a static function in this C subset.
    // Inlining or a folded condition can remove its last call site.
    std::size_t next = 0;
    const auto generated = output_.view();
    assembly.reserve(generated.size());
    for (const auto& body : statics) {
      if (called_.count(body.function)) continue;
      assembly.append(generated.substr(next, body.begin - next));
      next = body.end;
    }
    assembly.append(generated.substr(next));
    if (optimizing(OptimizationLevel::O1)) {
      assembly = peephole_assembly(
          assembly, optimizing(OptimizationLevel::O2) ? &options_.costs : nullptr);
    }
    return assembly;
  }

 private:
  [[noreturn]] void fail(const Token& token, const std::string& message) const {
    throw Error("codegen:" + std::to_string(token.line) + ":" +
                std::to_string(token.column) + ": " + message);
  }

  void emit(const std::string& line) {
    if (emitting_body_) {
      body_output_ << line << '\n';
    } else {
      output_ << line << '\n';
    }
  }

  std::string new_label() { return ".L" + std::to_string(label_counter_++); }

  struct TempValue {
    bool in_register = false;
    std::string reg;
  };

  static std::string spill_slot(std::size_t index) {
    return std::to_string(index * 4) + "(sp)";
  }

  void push_register(const std::string& source) {
    const std::size_t capacity =
        static_cast<std::size_t>(7 - temp_register_base_);
    if (temp_stack_.size() < capacity) {
      const std::string reg = "t" +
                              std::to_string(temp_register_base_ +
                                             static_cast<int>(temp_stack_.size()));
      emit("  mv " + reg + ", " + source);
      temp_stack_.push_back({true, reg});
      return;
    }
    if (optimizing(OptimizationLevel::O1)) {
      emit("  sw " + source + ", " + spill_slot(temp_stack_.size() - capacity));
    } else {
      emit("  addi s1, s1, -4");
      emit("  sw " + source + ", 0(s1)");
    }
    temp_stack_.push_back({false, std::string()});
    max_temp_words_ = std::max(max_temp_words_, temp_stack_.size() - capacity);
    if (temp_stack_.size() > 256) {
      throw Error("expression is too deeply nested for the compiler frame");
    }
  }

  void push_a0() { push_register("a0"); }

  void pop_to(const std::string& reg) {
    const TempValue value = temp_stack_.back();
    temp_stack_.pop_back();
    if (value.in_register) {
      emit("  mv " + reg + ", " + value.reg);
    } else if (optimizing(OptimizationLevel::O1)) {
      const auto capacity = static_cast<std::size_t>(7 - temp_register_base_);
      emit("  lw " + reg + ", " + spill_slot(temp_stack_.size() - capacity));
    } else {
      emit("  lw " + reg + ", 0(s1)");
      emit("  addi s1, s1, 4");
    }
  }

  void spill_temporaries() {
    // The values already on the stack and the saved registers coexist
    // across the call.
    max_temp_words_ = std::max(max_temp_words_, temp_stack_.size());
    // Overflow temporaries occupy low slots. Save live registers above
    // them in reverse order so nested calls cannot overwrite either set.
    std::size_t slot = temp_stack_.size();
    for (const TempValue& value : temp_stack_) {
      if (value.in_register) {
        if (optimizing(OptimizationLevel::O1)) {
          emit("  sw " + value.reg + ", " + spill_slot(--slot));
          continue;
        }
        emit("  addi s1, s1, -4");
        emit("  sw " + value.reg + ", 0(s1)");
      }
    }
  }

  void reload_temporaries() {
    std::size_t slot = 0;
    for (auto iterator = temp_stack_.rbegin(); iterator != temp_stack_.rend();
         ++iterator) {
      if (optimizing(OptimizationLevel::O1)) {
        if (iterator->in_register) {
          emit("  lw " + iterator->reg + ", " + spill_slot(slot));
        }
        ++slot;
        continue;
      }
      if (iterator->in_register) {
        emit("  lw " + iterator->reg + ", 0(s1)");
        emit("  addi s1, s1, 4");
      }
    }
  }

  void mark_reachable_functions() {
    std::vector<Function*> worklist;
    for (const auto& function : program_.functions) {
      if (function->defined && !function->is_static) {
        worklist.push_back(function.get());
      }
    }
    while (!worklist.empty()) {
      Function* function = worklist.back();
      worklist.pop_back();
      if (!function->defined || function->body == nullptr) {
        continue;
      }
      if (!reachable_.insert(function).second) {
        continue;
      }
      collect_calls(*function->body, worklist);
    }
  }

  void collect_calls(const Stmt& statement, std::vector<Function*>& worklist) {
    if (statement.expr) collect_calls(*statement.expr, worklist);
    if (statement.inc) collect_calls(*statement.inc, worklist);
    if (statement.init) collect_calls(*statement.init, worklist);
    if (statement.then_stmt) collect_calls(*statement.then_stmt, worklist);
    if (statement.else_stmt) collect_calls(*statement.else_stmt, worklist);
    if (statement.body) collect_calls(*statement.body, worklist);
    for (const auto& child : statement.statements) {
      collect_calls(*child, worklist);
    }
    for (const auto& declaration : statement.declarations) {
      if (declaration->init) collect_calls(*declaration->init, worklist);
      for (const auto& element : declaration->init_list) {
        collect_calls(*element, worklist);
      }
    }
  }

  void collect_calls(const Expr& expression, std::vector<Function*>& worklist) {
    if (expression.function != nullptr && expression.kind == ExprKind::Call &&
        expression.function->defined) {
      worklist.push_back(expression.function);
    }
    if (expression.lhs) collect_calls(*expression.lhs, worklist);
    if (expression.rhs) collect_calls(*expression.rhs, worklist);
    if (expression.third) collect_calls(*expression.third, worklist);
    for (const auto& argument : expression.args) {
      collect_calls(*argument, worklist);
    }
  }

  static bool has_call(const Expr& expression) {
    if (expression.kind == ExprKind::Call) {
      return true;
    }
    if (expression.lhs && has_call(*expression.lhs)) return true;
    if (expression.rhs && has_call(*expression.rhs)) return true;
    if (expression.third && has_call(*expression.third)) return true;
    for (const auto& argument : expression.args) {
      if (has_call(*argument)) return true;
    }
    return false;
  }

  static bool has_call(const Stmt& statement) {
    if (statement.expr && has_call(*statement.expr)) return true;
    if (statement.inc && has_call(*statement.inc)) return true;
    if (statement.init && has_call(*statement.init)) return true;
    if (statement.then_stmt && has_call(*statement.then_stmt)) return true;
    if (statement.else_stmt && has_call(*statement.else_stmt)) return true;
    if (statement.body && has_call(*statement.body)) return true;
    for (const auto& child : statement.statements) {
      if (has_call(*child)) return true;
    }
    for (const auto& declaration : statement.declarations) {
      if (declaration->init && has_call(*declaration->init)) return true;
      for (const auto& element : declaration->init_list) {
        if (has_call(*element)) return true;
      }
    }
    return false;
  }

  static bool uses_register_operand(const std::string& text,
                                    const std::string& reg) {
    std::size_t position = 0;
    while ((position = text.find(reg, position)) != std::string::npos) {
      const char before = position == 0 ? ' ' : text[position - 1];
      const std::size_t after_position = position + reg.size();
      const char after =
          after_position >= text.size() ? ' ' : text[after_position];
      const bool before_identifier =
          std::isalnum(static_cast<unsigned char>(before)) != 0 ||
          before == '_' || before == '.';
      const bool after_identifier =
          std::isalnum(static_cast<unsigned char>(after)) != 0 || after == '_';
      if (!before_identifier && !after_identifier) {
        return true;
      }
      position += reg.size();
    }
    return false;
  }

  void generate_function(const Function& function) {
    temp_stack_.clear();
    max_temp_words_ = 0;
    const bool leaf = !has_call(*function.body);

    // In a leaf function the argument registers are not clobbered by calls,
    // so scalar parameters can stay in caller-saved temporaries. Reserving
    // t0..t6 for them also shrinks the temporary-stack register range.
    argument_registers_.clear();
    temp_register_base_ = 0;
    std::unordered_set<const Decl*> excluded;
    if (optimizing(OptimizationLevel::O1) && leaf) {
      detail::LocalRegisterUseCollector collector(function);
      collector.run();
      int next_register = 0;
      for (const auto& parameter : function.params) {
        if (next_register >= 7) {
          break;
        }
        if (!is_scalar(parameter->type) || parameter->is_volatile ||
            collector.use_of(parameter.get()).address_taken) {
          continue;
        }
        argument_registers_[parameter.get()] =
            "t" + std::to_string(next_register++);
        excluded.insert(parameter.get());
      }
      temp_register_base_ = next_register;
    }

    local_registers_ = optimizing(OptimizationLevel::O1)
                           ? allocate_local_registers(function, options_.costs,
                                                       excluded)
                           : LocalRegisterPlan{};
    // Leaf locals can share the caller-saved pool with parameters. Leave
    // two temporaries for evaluating expressions without spilling.
    if (leaf && optimizing(OptimizationLevel::O2)) {
      const int count = std::min(local_registers_.used,
                                 std::max(0, 5 - temp_register_base_));
      for (const auto& [decl, slot] : local_registers_.slots) {
        if (slot < count) {
          argument_registers_[decl] = "t" + std::to_string(temp_register_base_ + slot);
        }
      }
      temp_register_base_ += count;
    }
    unroll_budget_ = 64;
    return_label_ = new_label();
    if (!function.is_static) {
      emit("  .globl " + function.name);
    }
    emit("  .type " + function.name + ", @function");
    emit(function.name + ":");

    // Generate the body first so the prologue can omit the frame and the
    // temporaries' stack pointer register when the function never needs them.
    body_output_.str(std::string());
    body_output_.clear();
    emitting_body_ = true;

    static const std::vector<std::string> arg_registers = {
        "a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7"};
    for (std::size_t i = 0; i < function.params.size(); ++i) {
      if (i >= arg_registers.size()) {
        fail(function.params[i]->token,
             "roco_cc currently supports at most eight parameters");
      }
      const std::string reg = local_register_name(function.params[i].get());
      if (!reg.empty()) {
        convert_register(function.params[i]->type, arg_registers[i]);
        emit("  mv " + reg + ", " + arg_registers[i]);
      } else {
        emit("  sw " + arg_registers[i] + ", " +
             std::to_string(function.params[i]->offset) + "(s0)");
      }
    }

    generate_statement(*function.body, function);
    if (function.name == "main" && function.type->base->kind != TypeKind::Void) {
      emit("  li a0, 0");
    }
    emit(return_label_ + ":");
    emitting_body_ = false;
    const std::string body = body_output_.str();
    const bool needs_temp_stack = max_temp_words_ != 0;
    const bool uses_frame_pointer = uses_register_operand(body, "s0");
    const bool optimized = optimizing(OptimizationLevel::O1);
    // Inlining and constant folding can remove the last call in a function.
    const bool save_ra = !leaf && (!optimized || body.find("  call ") != std::string::npos);
    const bool framed = !optimized || save_ra || needs_temp_stack || uses_frame_pointer;
    // A counted-loop transformation can eliminate an allocated index.
    std::vector<std::string> saved;
    for (int slot = 0; slot < local_registers_.used; ++slot) {
      const auto reg = LocalRegisterPlan::register_name(slot);
      if (uses_register_operand(body, reg)) saved.push_back(reg);
    }
    const int header = framed ? 16 : 0;
    const int save_size = (header + 4 * static_cast<int>(saved.size()) + 15) & ~15;
    const int frame_size =
        (function.local_area + 4 * static_cast<int>(max_temp_words_) + 15) & ~15;
    const int locals = optimized && !uses_frame_pointer && !needs_temp_stack
                           ? 0 : frame_size;
    // Preserve fp+8/fp+12 for the OS unwinder. The largest save offset
    // must fit signed imm12, as must the negative stack adjustment.
    const int combined = optimized && save_size + locals <= 2048 ? locals : 0;
    if (save_size) emit("  addi sp, sp, -" + std::to_string(save_size + combined));
    if (save_ra) {
      emit("  sw ra, " + std::to_string(combined + 12) + "(sp)");
    }
    if (framed) emit("  sw s0, " + std::to_string(combined + 8) + "(sp)");
    if (needs_temp_stack && !optimized) {
      emit("  sw s1, " + std::to_string(combined + 4) + "(sp)");
    }
    if (framed) {
      emit(combined ? "  addi s0, sp, " + std::to_string(combined) : "  mv s0, sp");
    }
    for (std::size_t slot = 0; slot < saved.size(); ++slot) {
      emit("  sw " + saved[slot] + ", " +
           std::to_string(header + 4 * static_cast<int>(slot)) + (framed ? "(s0)" : "(sp)"));
    }
    if (locals > combined) {
      emit("  addi sp, sp, -" + std::to_string(locals));
    }
    if (needs_temp_stack && !optimized) {
      emit("  addi s1, s0, -" + std::to_string(function.local_area));
    }
    output_ << body;

    if (framed) emit("  mv sp, s0");
    if (save_ra) {
      emit("  lw ra, 12(sp)");
    }
    for (std::size_t slot = 0; slot < saved.size(); ++slot) {
      emit("  lw " + saved[slot] + ", " +
           std::to_string(header + 4 * static_cast<int>(slot)) + "(sp)");
    }
    if (framed) emit("  lw s0, 8(sp)");
    if (needs_temp_stack && !optimized) {
      emit("  lw s1, 4(sp)");
    }
    if (save_size) emit("  addi sp, sp, " + std::to_string(save_size));
    emit("  ret");
    if (!temp_stack_.empty()) {
      throw Error("internal error: unbalanced compiler expression stack");
    }
  }

  int local_register_slot(const Decl* declaration) const {
    return local_registers_.slot_for(declaration);
  }

  std::string local_register_name(const Decl* declaration) const {
    const auto argument = argument_registers_.find(declaration);
    if (argument != argument_registers_.end()) {
      return argument->second;
    }
    const int slot = local_register_slot(declaration);
    return slot < 0 ? std::string() : LocalRegisterPlan::register_name(slot);
  }

  std::string simple_register_local(const Expr& expression) const {
    if (expression.kind != ExprKind::Var || expression.local == nullptr ||
        expression.local->type->kind == TypeKind::Array) {
      return {};
    }
    return local_register_name(expression.local);
  }

  /// True when the expression is a side-effect-free scalar variable read.
  /// Such a read may be moved past other plain reads or loads.
  static bool plain_scalar_read(const Expr& expression) {
    if (expression.kind != ExprKind::Var) {
      return false;
    }
    if (expression.local != nullptr) {
      return expression.local->type->kind != TypeKind::Array &&
             !expression.local->is_volatile &&
             is_scalar(expression.local->type);
    }
    if (expression.global != nullptr) {
      return expression.global->decl->type->kind != TypeKind::Array &&
             !expression.global->decl->is_volatile &&
             is_scalar(expression.global->decl->type);
    }
    return false;
  }

  void load_plain_scalar(const Expr& expression, const std::string& reg) {
    if (expression.local != nullptr) {
      load_into(expression.local->type, reg, "s0", expression.local->offset);
      return;
    }
    emit("  la " + reg + ", " + expression.global->decl->name);
    load_into(expression.global->decl->type, reg, reg, 0);
  }

  bool optimizing(OptimizationLevel level) const {
    return options_.optimization >= level;
  }

  static bool is_comparison(BinaryOp operation) {
    switch (operation) {
      case BinaryOp::Lt:
      case BinaryOp::Le:
      case BinaryOp::Gt:
      case BinaryOp::Ge:
      case BinaryOp::Eq:
      case BinaryOp::Ne:
        return true;
      default:
        return false;
    }
  }

  void emit_compare_branch_impl(BinaryOp operation, bool when_true,
                                const std::string& left_reg,
                                const std::string& right_reg, bool is_unsigned,
                                const std::string& target) {
    BinaryOp branch_operation = operation;
    if (!when_true) {
      switch (operation) {
        case BinaryOp::Eq:
          branch_operation = BinaryOp::Ne;
          break;
        case BinaryOp::Ne:
          branch_operation = BinaryOp::Eq;
          break;
        case BinaryOp::Lt:
          branch_operation = BinaryOp::Ge;
          break;
        case BinaryOp::Le:
          branch_operation = BinaryOp::Gt;
          break;
        case BinaryOp::Gt:
          branch_operation = BinaryOp::Le;
          break;
        case BinaryOp::Ge:
          branch_operation = BinaryOp::Lt;
          break;
        default:
          break;
      }
    }
    std::string mnemonic;
    std::string first = left_reg;
    std::string second = right_reg;
    switch (branch_operation) {
      case BinaryOp::Eq:
        mnemonic = "beq";
        break;
      case BinaryOp::Ne:
        mnemonic = "bne";
        break;
      case BinaryOp::Lt:
        mnemonic = is_unsigned ? "bltu" : "blt";
        break;
      case BinaryOp::Le:
        mnemonic = is_unsigned ? "bgeu" : "bge";
        first = right_reg;
        second = left_reg;
        break;
      case BinaryOp::Gt:
        mnemonic = is_unsigned ? "bltu" : "blt";
        first = right_reg;
        second = left_reg;
        break;
      case BinaryOp::Ge:
        mnemonic = is_unsigned ? "bgeu" : "bge";
        break;
      default:
        return;
    }
    emit("  " + mnemonic + " " + first + ", " + second + ", " + target);
  }

  void emit_comparison_condition(const Expr& expression,
                                 const Function& function,
                                 const std::string& target, bool when_true) {
    const TypePtr left_type = expression.lhs->type;
    const TypePtr right_type = expression.rhs->type;
    const bool is_unsigned =
        left_type->is_unsigned || right_type->is_unsigned ||
        is_pointer(left_type) || is_pointer(right_type);
    const std::string left_register = simple_register_local(*expression.lhs);
    const std::string right_register =
        simple_register_local(*expression.rhs);
    std::int64_t constant = 0;
    if (evaluate_constant_expression(*expression.rhs, constant)) {
      std::string right_reg = "zero";
      if (!left_register.empty()) {
        if (constant != 0) {
          right_reg = "a1";
          emit("  li a1, " + std::to_string(constant));
        }
        emit_compare_branch_impl(expression.binary, when_true, left_register,
                                 right_reg, is_unsigned, target);
      } else {
        generate_expression(*expression.lhs, function);
        if (constant != 0) {
          right_reg = "a1";
          emit("  li a1, " + std::to_string(constant));
        }
        emit_compare_branch_impl(expression.binary, when_true, "a0",
                                 right_reg, is_unsigned, target);
      }
      return;
    }
    if (!left_register.empty() && !right_register.empty()) {
      emit_compare_branch_impl(expression.binary, when_true, left_register,
                               right_register, is_unsigned, target);
      return;
    }
    if (!left_register.empty() && right_register.empty() &&
        optimizing(OptimizationLevel::O1) &&
        plain_scalar_read(*expression.rhs)) {
      load_plain_scalar(*expression.rhs, "a1");
      emit_compare_branch_impl(expression.binary, when_true, left_register,
                               "a1", is_unsigned, target);
      return;
    }
    if (left_register.empty() && right_register.empty() &&
        optimizing(OptimizationLevel::O1) &&
        plain_scalar_read(*expression.lhs) &&
        plain_scalar_read(*expression.rhs)) {
      load_plain_scalar(*expression.rhs, "a0");
      load_plain_scalar(*expression.lhs, "a1");
      emit_compare_branch_impl(expression.binary, when_true, "a1", "a0",
                               is_unsigned, target);
      return;
    }
    if (!right_register.empty()) {
      generate_expression(*expression.lhs, function);
      emit_compare_branch_impl(expression.binary, when_true, "a0",
                               right_register, is_unsigned, target);
      return;
    }
    if (!left_register.empty()) {
      push_register(left_register);
      generate_expression(*expression.rhs, function);
      pop_to("a1");
      emit_compare_branch_impl(expression.binary, when_true, "a1", "a0",
                               is_unsigned, target);
      return;
    }
    generate_expression(*expression.lhs, function);
    push_a0();
    generate_expression(*expression.rhs, function);
    pop_to("a1");
    emit_compare_branch_impl(expression.binary, when_true, "a1", "a0",
                             is_unsigned, target);
  }

  void emit_branch_condition(const Expr& expression, const Function& function,
                             const std::string& target, bool when_true) {
    if (expression.kind == ExprKind::Unary &&
        expression.unary == UnaryOp::Not) {
      emit_branch_condition(*expression.lhs, function, target, !when_true);
      return;
    }
    if (expression.kind == ExprKind::Binary) {
      if (expression.binary == BinaryOp::LogAnd) {
        if (!when_true) {
          emit_branch_condition(*expression.lhs, function, target, false);
          emit_branch_condition(*expression.rhs, function, target, false);
        } else {
          const std::string skip = new_label();
          emit_branch_condition(*expression.lhs, function, skip, false);
          emit_branch_condition(*expression.rhs, function, target, true);
          emit(skip + ":");
        }
        return;
      }
      if (expression.binary == BinaryOp::LogOr) {
        if (when_true) {
          emit_branch_condition(*expression.lhs, function, target, true);
          emit_branch_condition(*expression.rhs, function, target, true);
        } else {
          const std::string skip = new_label();
          emit_branch_condition(*expression.lhs, function, skip, true);
          emit_branch_condition(*expression.rhs, function, target, false);
          emit(skip + ":");
        }
        return;
      }
      if (is_comparison(expression.binary)) {
        emit_comparison_condition(expression, function, target, when_true);
        return;
      }
    }
    const std::string condition_register =
        simple_register_local(expression);
    if (!condition_register.empty()) {
      emit(std::string(when_true ? "  bnez " : "  beqz ") +
           condition_register + ", " + target);
      return;
    }
    generate_expression(expression, function);
    emit(std::string(when_true ? "  bnez a0, " : "  beqz a0, ") + target);
  }

  struct CountedLoopPlan {
    enum class Kind { None, Reduction, Elementwise, DotProduct };
    Kind kind = Kind::None;
    std::string opcode;
    const Decl* index = nullptr;
    const Expr* bound = nullptr;
    const Decl* accumulator = nullptr;
    const Expr* pointer = nullptr;
    const Expr* destination = nullptr;
    const Expr* first = nullptr;
    const Expr* second = nullptr;
    bool bound_unsigned = false;
  };

  static bool is_vector_element(const TypePtr& type) {
    return is_integer(type) && type->size == 4;
  }

  static bool is_pure_vector_operand(const Expr& expression) {
    if (expression.kind == ExprKind::Int) {
      return true;
    }
    if (expression.kind != ExprKind::Var) {
      return false;
    }
    if (expression.local != nullptr) {
      return expression.local->type->kind != TypeKind::Array &&
             !expression.local->is_volatile &&
             is_scalar(expression.local->type);
    }
    if (expression.global != nullptr) {
      return expression.global->decl->type->kind != TypeKind::Array &&
             !expression.global->decl->is_volatile &&
             is_scalar(expression.global->decl->type);
    }
    return false;
  }

  static bool expression_mentions(const Expr& expression, const Decl* local) {
    if (expression.local == local) {
      return true;
    }
    if (expression.lhs && expression_mentions(*expression.lhs, local)) {
      return true;
    }
    if (expression.rhs && expression_mentions(*expression.rhs, local)) {
      return true;
    }
    if (expression.third && expression_mentions(*expression.third, local)) {
      return true;
    }
    for (const auto& argument : expression.args) {
      if (expression_mentions(*argument, local)) {
        return true;
      }
    }
    return false;
  }

  bool analyze_counted_loop(const Stmt& statement, CountedLoopPlan& plan) const {
    if (!optimizing(OptimizationLevel::O2) || statement.kind != StmtKind::For ||
        statement.init == nullptr || statement.expr == nullptr ||
        statement.inc == nullptr || statement.body == nullptr) {
      return false;
    }
    if (statement.init->kind != StmtKind::Declaration ||
        statement.init->declarations.size() != 1) {
      return false;
    }
    const Decl* index = statement.init->declarations[0].get();
    std::int64_t initial = 0;
    if (index->is_volatile || !is_vector_element(index->type) ||
        index->init == nullptr ||
        !constant_int(*index->init, initial) || initial != 0) {
      return false;
    }
    if (statement.expr->kind != ExprKind::Binary ||
        statement.expr->binary != BinaryOp::Lt ||
        statement.expr->lhs->kind != ExprKind::Var ||
        statement.expr->lhs->local != index ||
        !is_pure_vector_operand(*statement.expr->rhs) ||
        expression_mentions(*statement.expr->rhs, index)) {
      return false;
    }
    if (statement.inc->kind != ExprKind::Unary ||
        (statement.inc->unary != UnaryOp::PostIncrement &&
         statement.inc->unary != UnaryOp::PreIncrement) ||
        statement.inc->lhs->kind != ExprKind::Var ||
        statement.inc->lhs->local != index) {
      return false;
    }
    const Stmt* body = statement.body.get();
    if (body->kind == StmtKind::Block && body->statements.size() == 1) {
      body = body->statements[0].get();
    }
    if (body->kind != StmtKind::Expression || body->expr == nullptr ||
        body->expr->kind != ExprKind::Assign) {
      return false;
    }
    const Expr& assignment = *body->expr;
    const Expr& bound = *statement.expr->rhs;
    const TypePtr bound_type = decay(bound.type);
    if (!is_integer(bound_type) || bound_type->size != 4) {
      return false;
    }
    const bool comparison_unsigned =
        index->type->is_unsigned || bound_type->is_unsigned;
    const auto base_is_pointer = [](const Expr& base) {
      if (base.kind != ExprKind::Var ||
          (base.type->kind != TypeKind::Pointer &&
           base.type->kind != TypeKind::Array)) {
        return false;
      }
      if (base.local != nullptr) {
        return !base.local->is_volatile;
      }
      if (base.global != nullptr) {
        return !base.global->decl->is_volatile;
      }
      return false;
    };
    const auto base_is_restrict_pointer = [](const Expr& base) {
      return base.kind == ExprKind::Var && base.local != nullptr &&
             base.local->is_restrict && !base.local->is_volatile &&
             base.type->kind == TypeKind::Pointer;
    };
    const auto index_is_loop = [&](const Expr& index_expression) {
      return index_expression.kind == ExprKind::Var &&
             index_expression.local == index;
    };

    if (assignment.compound) {
      if (assignment.binary != BinaryOp::Add ||
          assignment.lhs->kind != ExprKind::Var ||
          assignment.lhs->local == nullptr ||
          assignment.lhs->local->is_volatile ||
          !is_vector_element(assignment.lhs->local->type)) {
        return false;
      }
      const Expr& value = *assignment.rhs;
      const Decl* accumulator = assignment.lhs->local;
      if (expression_mentions(bound, accumulator) || accumulator == index) {
        return false;
      }
      if (value.kind == ExprKind::Binary && value.binary == BinaryOp::Mul) {
        // Read-only inputs may alias. A register accumulator cannot be
        // observed via either pointer (address-taken locals stay in memory).
        const auto input = [&](const Expr& e) {
          return e.kind == ExprKind::Index && index_is_loop(*e.rhs) &&
                 base_is_pointer(*e.lhs) && is_vector_element(e.type) &&
                 !simple_register_local(*e.lhs).empty();
        };
        if (!input(*value.lhs) || !input(*value.rhs) ||
            local_register_name(accumulator).empty()) {
          return false;
        }
        plan.kind = CountedLoopPlan::Kind::DotProduct;
        plan.first = value.lhs->lhs.get();
        plan.second = value.rhs->lhs.get();
        plan.accumulator = accumulator;
        plan.bound = &bound;
        plan.bound_unsigned = comparison_unsigned;
        return true;
      }
      if (value.kind != ExprKind::Index || !base_is_pointer(*value.lhs) ||
          !index_is_loop(*value.rhs) || !is_vector_element(value.type) ||
          value.lhs->type->base->size != 4) {
        return false;
      }
      if (expression_mentions(*value.lhs, accumulator) ||
          expression_mentions(*value.lhs, index) ||
          (accumulator->type->kind == TypeKind::Array)) {
        return false;
      }
      plan.kind = CountedLoopPlan::Kind::Reduction;
      plan.index = index;
      plan.bound = &bound;
      plan.accumulator = accumulator;
      plan.pointer = value.lhs.get();
      plan.bound_unsigned = comparison_unsigned;
      return true;
    }

    if (assignment.lhs->kind != ExprKind::Index ||
        !base_is_restrict_pointer(*assignment.lhs->lhs) ||
        !index_is_loop(*assignment.lhs->rhs) ||
        !is_vector_element(assignment.lhs->type) ||
        assignment.lhs->lhs->type->base->size != 4 ||
        assignment.rhs->kind != ExprKind::Binary ||
        assignment.rhs->lhs->kind != ExprKind::Index ||
        assignment.rhs->rhs->kind != ExprKind::Index ||
        !base_is_restrict_pointer(*assignment.rhs->lhs->lhs) ||
        !base_is_restrict_pointer(*assignment.rhs->rhs->lhs) ||
        !index_is_loop(*assignment.rhs->lhs->rhs) ||
        !index_is_loop(*assignment.rhs->rhs->rhs) ||
        !is_vector_element(assignment.rhs->lhs->type) ||
        !is_vector_element(assignment.rhs->rhs->type) ||
        assignment.rhs->lhs->lhs->type->base->size != 4 ||
        assignment.rhs->rhs->lhs->type->base->size != 4) {
      return false;
    }
    const Decl* destination = assignment.lhs->lhs->local;
    const Decl* first = assignment.rhs->lhs->lhs->local;
    const Decl* second = assignment.rhs->rhs->lhs->local;
    if (destination == first || destination == second || first == second) {
      return false;
    }
    if (expression_mentions(bound, destination) ||
        expression_mentions(bound, first) ||
        expression_mentions(bound, second)) {
      return false;
    }
    switch (assignment.rhs->binary) {
      case BinaryOp::Add: plan.opcode = "vadd.vv"; break;
      case BinaryOp::Sub: plan.opcode = "vsub.vv"; break;
      case BinaryOp::BitAnd: plan.opcode = "vand.vv"; break;
      case BinaryOp::BitOr: plan.opcode = "vor.vv"; break;
      case BinaryOp::BitXor: plan.opcode = "vxor.vv"; break;
      default: return false;
    }
    plan.kind = CountedLoopPlan::Kind::Elementwise;
    plan.index = index;
    plan.bound = &bound;
    plan.destination = assignment.lhs->lhs.get();
    plan.first = assignment.rhs->lhs->lhs.get();
    plan.second = assignment.rhs->rhs->lhs.get();
    plan.bound_unsigned = comparison_unsigned;
    return true;
  }

  void emit_vector_bound(const Expr& bound, const Function& function,
                         const std::string& destination) {
    if (bound.kind == ExprKind::Int) {
      emit("  li " + destination + ", " + std::to_string(bound.value));
      return;
    }
    generate_expression(bound, function);
    emit("  mv " + destination + ", a0");
  }

  bool try_counted_loop(const Stmt& statement, const Function& function) {
    CountedLoopPlan plan;
    if (!analyze_counted_loop(statement, plan)) {
      return false;
    }
    if (plan.kind == CountedLoopPlan::Kind::DotProduct) {
      const std::string loop = new_label();
      const std::string done = new_label();
      const std::string sum = local_register_name(plan.accumulator);
      emit_vector_bound(*plan.bound, function, "a3");
      emit(std::string(plan.bound_unsigned ? "  beqz" : "  blez") + " a3, " + done);
      emit("  mv a1, " + simple_register_local(*plan.first));
      emit("  mv a2, " + simple_register_local(*plan.second));
      emit(loop + ":");
      emit("  lw a4, 0(a1)");
      emit("  lw a5, 0(a2)");
      emit("  addi a1, a1, 4");
      emit("  addi a2, a2, 4");
      emit("  mul a4, a4, a5");
      emit("  addi a3, a3, -1");
      emit("  add " + sum + ", " + sum + ", a4");
      emit("  bnez a3, " + loop);
      emit(done + ":");
      return true;
    }
    if (plan.kind == CountedLoopPlan::Kind::Reduction) {
      emit_vector_reduction(plan, function);
      return true;
    }
    if (plan.kind == CountedLoopPlan::Kind::Elementwise) {
      emit_vector_elementwise(plan, function);
      return true;
    }
    return false;
  }

  void emit_vector_reduction(const CountedLoopPlan& plan,
                             const Function& function) {
    const std::string loop = new_label();
    const std::string done = new_label();
    const std::string accumulator = local_register_name(plan.accumulator);
    const bool accumulator_in_memory = accumulator.empty();

    if (accumulator_in_memory) {
      load_into(plan.accumulator->type, "a7", "s0", plan.accumulator->offset);
    }
    generate_expression(*plan.pointer, function);
    emit("  mv a1, a0");
    emit_vector_bound(*plan.bound, function, "a2");
    emit(std::string(plan.bound_unsigned ? "  beqz" : "  blez") + " a2, " + done);
    emit("  vmv.v.i v0, 0");
    emit(loop + ":");
    emit("  vsetvli a3, a2, e32, m1, ta, ma");
    emit("  vle32.v v1, (a1)");
    emit("  vredsum.vs v2, v1, v0");
    emit("  vmv.x.s a0, v2");
    if (accumulator_in_memory) {
      emit("  add a7, a7, a0");
    } else {
      emit("  add " + accumulator + ", " + accumulator + ", a0");
    }
    emit("  slli a4, a3, 2");
    emit("  add a1, a1, a4");
    emit("  sub a2, a2, a3");
    emit("  bnez a2, " + loop);
    emit(done + ":");
    if (accumulator_in_memory) {
      store_register_to(plan.accumulator->type, "a7", "s0",
                        plan.accumulator->offset);
    }
  }

  void emit_vector_elementwise(const CountedLoopPlan& plan, const Function& function) {
    const std::string loop = new_label();
    const std::string done = new_label();

    generate_expression(*plan.destination, function);
    emit("  mv a1, a0");
    generate_expression(*plan.first, function);
    emit("  mv a2, a0");
    generate_expression(*plan.second, function);
    emit("  mv a3, a0");
    emit_vector_bound(*plan.bound, function, "a4");
    emit(std::string(plan.bound_unsigned ? "  beqz" : "  blez") + " a4, " + done);
    emit(loop + ":");
    emit("  vsetvli a5, a4, e32, m1, ta, ma");
    emit("  vle32.v v1, (a2)");
    emit("  vle32.v v2, (a3)");
    emit("  " + plan.opcode + " v3, v1, v2");
    emit("  vse32.v v3, (a1)");
    emit("  slli a6, a5, 2");
    emit("  add a1, a1, a6");
    emit("  add a2, a2, a6");
    emit("  add a3, a3, a6");
    emit("  sub a4, a4, a5");
    emit("  bnez a4, " + loop);
    emit(done + ":");
  }

  static ExprPtr clone_expression(const Expr& expression) {
    auto result = std::make_unique<Expr>();
    result->kind = expression.kind;
    result->type = expression.type;
    result->token = expression.token;
    result->lvalue = expression.lvalue;
    result->value = expression.value;
    result->name = expression.name;
    result->local = expression.local;
    result->global = expression.global;
    result->function = expression.function;
    result->unary = expression.unary;
    result->binary = expression.binary;
    result->compound = expression.compound;
    if (expression.lhs) {
      result->lhs = clone_expression(*expression.lhs);
    }
    if (expression.rhs) {
      result->rhs = clone_expression(*expression.rhs);
    }
    if (expression.third) {
      result->third = clone_expression(*expression.third);
    }
    for (const auto& argument : expression.args) {
      result->args.push_back(clone_expression(*argument));
    }
    return result;
  }

  static ExprPtr substitute_parameters(
      const Expr& expression,
      const std::unordered_map<const Decl*, const Expr*>& arguments) {
    if (expression.kind == ExprKind::Var && expression.local != nullptr) {
      const auto found = arguments.find(expression.local);
      if (found != arguments.end()) {
        auto cast = std::make_unique<Expr>();
        cast->kind = ExprKind::Cast;
        cast->type = expression.local->type;
        cast->token = expression.token;
        cast->lhs = clone_expression(*found->second);
        return cast;
      }
    }
    auto result = std::make_unique<Expr>();
    result->kind = expression.kind;
    result->type = expression.type;
    result->token = expression.token;
    result->lvalue = expression.lvalue;
    result->value = expression.value;
    result->name = expression.name;
    result->local = expression.local;
    result->global = expression.global;
    result->function = expression.function;
    result->unary = expression.unary;
    result->binary = expression.binary;
    result->compound = expression.compound;
    if (expression.lhs) {
      result->lhs = substitute_parameters(*expression.lhs, arguments);
    }
    if (expression.rhs) {
      result->rhs = substitute_parameters(*expression.rhs, arguments);
    }
    if (expression.third) {
      result->third = substitute_parameters(*expression.third, arguments);
    }
    for (const auto& argument : expression.args) {
      result->args.push_back(substitute_parameters(*argument, arguments));
    }
    return result;
  }

  static bool is_effect_free_argument(const Expr& expression) {
    switch (expression.kind) {
      case ExprKind::Int:
      case ExprKind::String:
        return true;
      case ExprKind::Var:
        if (expression.local != nullptr) {
          return !expression.local->is_volatile;
        }
        if (expression.global != nullptr) {
          return !expression.global->decl->is_volatile;
        }
        return false;
      case ExprKind::Unary:
        if (expression.unary == UnaryOp::PreIncrement ||
            expression.unary == UnaryOp::PreDecrement ||
            expression.unary == UnaryOp::PostIncrement ||
            expression.unary == UnaryOp::PostDecrement) {
          return false;
        }
        return is_effect_free_argument(*expression.lhs);
      case ExprKind::Binary:
        if (expression.binary == BinaryOp::Comma) {
          return false;
        }
        return is_effect_free_argument(*expression.lhs) &&
               is_effect_free_argument(*expression.rhs);
      case ExprKind::Assign:
      case ExprKind::Call:
        return false;
      case ExprKind::Conditional:
        return is_effect_free_argument(*expression.lhs) &&
               is_effect_free_argument(*expression.rhs) &&
               is_effect_free_argument(*expression.third);
      case ExprKind::Index:
        return is_effect_free_argument(*expression.lhs) &&
               is_effect_free_argument(*expression.rhs);
      case ExprKind::Cast:
        return is_effect_free_argument(*expression.lhs);
    }
    return false;
  }

  static bool is_inline_safe_expression(
      const Expr& expression,
      const std::unordered_set<const Decl*>& parameters) {
    switch (expression.kind) {
      case ExprKind::Int:
      case ExprKind::String:
        return true;
      case ExprKind::Var:
        if (expression.local != nullptr) {
          return !expression.local->is_volatile;
        }
        if (expression.global != nullptr) {
          return !expression.global->decl->is_volatile;
        }
        return false;
      case ExprKind::Unary:
        if (expression.unary == UnaryOp::PreIncrement ||
            expression.unary == UnaryOp::PreDecrement ||
            expression.unary == UnaryOp::PostIncrement ||
            expression.unary == UnaryOp::PostDecrement) {
          return false;
        }
        if (expression.unary == UnaryOp::Address &&
            expression.lhs->kind == ExprKind::Var &&
            parameters.count(expression.lhs->local) != 0) {
          return false;
        }
        return is_inline_safe_expression(*expression.lhs, parameters);
      case ExprKind::Binary:
        if (expression.binary == BinaryOp::Comma) {
          return false;
        }
        return is_inline_safe_expression(*expression.lhs, parameters) &&
               is_inline_safe_expression(*expression.rhs, parameters);
      case ExprKind::Assign:
      case ExprKind::Call:
        return false;
      case ExprKind::Conditional:
        return is_inline_safe_expression(*expression.lhs, parameters) &&
               is_inline_safe_expression(*expression.rhs, parameters) &&
               is_inline_safe_expression(*expression.third, parameters);
      case ExprKind::Index:
        return is_inline_safe_expression(*expression.lhs, parameters) &&
               is_inline_safe_expression(*expression.rhs, parameters);
      case ExprKind::Cast:
        return is_inline_safe_expression(*expression.lhs, parameters);
    }
    return false;
  }

  static std::size_t expression_size(const Expr& expression) {
    std::size_t size = 1;
    if (expression.lhs) size += expression_size(*expression.lhs);
    if (expression.rhs) size += expression_size(*expression.rhs);
    if (expression.third) size += expression_size(*expression.third);
    for (const auto& argument : expression.args) {
      size += expression_size(*argument);
    }
    return size;
  }

  static const Expr* single_return_expression(const Function& function) {
    if (function.body == nullptr || function.body->kind != StmtKind::Block ||
        function.body->statements.size() != 1) {
      return nullptr;
    }
    const Stmt& statement = *function.body->statements[0];
    if (statement.kind != StmtKind::Return || statement.expr == nullptr) {
      return nullptr;
    }
    return statement.expr.get();
  }

  static ExprPtr substitute_constant_expression(const Expr& expression,
                                                const Decl* index,
                                                std::int64_t value) {
    if (expression.kind == ExprKind::Var && expression.local == index) {
      auto constant = std::make_unique<Expr>();
      constant->kind = ExprKind::Int;
      constant->type = index->type;
      constant->token = expression.token;
      constant->value = value;
      return constant;
    }
    auto result = std::make_unique<Expr>();
    result->kind = expression.kind;
    result->type = expression.type;
    result->token = expression.token;
    result->lvalue = expression.lvalue;
    result->value = expression.value;
    result->name = expression.name;
    result->local = expression.local;
    result->global = expression.global;
    result->function = expression.function;
    result->unary = expression.unary;
    result->binary = expression.binary;
    result->compound = expression.compound;
    if (expression.lhs) {
      result->lhs =
          substitute_constant_expression(*expression.lhs, index, value);
    }
    if (expression.rhs) {
      result->rhs =
          substitute_constant_expression(*expression.rhs, index, value);
    }
    if (expression.third) {
      result->third =
          substitute_constant_expression(*expression.third, index, value);
    }
    for (const auto& argument : expression.args) {
      result->args.push_back(
          substitute_constant_expression(*argument, index, value));
    }
    return result;
  }

  static StmtPtr substitute_constant_statement(const Stmt& statement,
                                               const Decl* index,
                                               std::int64_t value) {
    auto result = std::make_unique<Stmt>();
    result->kind = statement.kind;
    result->token = statement.token;
    if (statement.expr) {
      result->expr =
          substitute_constant_expression(*statement.expr, index, value);
    }
    if (statement.inc) {
      result->inc =
          substitute_constant_expression(*statement.inc, index, value);
    }
    if (statement.init) {
      result->init =
          substitute_constant_statement(*statement.init, index, value);
    }
    if (statement.then_stmt) {
      result->then_stmt =
          substitute_constant_statement(*statement.then_stmt, index, value);
    }
    if (statement.else_stmt) {
      result->else_stmt =
          substitute_constant_statement(*statement.else_stmt, index, value);
    }
    if (statement.body) {
      result->body =
          substitute_constant_statement(*statement.body, index, value);
    }
    for (const auto& child : statement.statements) {
      result->statements.push_back(
          substitute_constant_statement(*child, index, value));
    }
    return result;
  }

  static bool loop_body_can_unroll(const Stmt& statement) {
    if (statement.kind == StmtKind::Break ||
        statement.kind == StmtKind::Continue ||
        statement.kind == StmtKind::Declaration) {
      return false;
    }
    if (statement.init && !loop_body_can_unroll(*statement.init)) return false;
    if (statement.then_stmt &&
        !loop_body_can_unroll(*statement.then_stmt)) {
      return false;
    }
    if (statement.else_stmt &&
        !loop_body_can_unroll(*statement.else_stmt)) {
      return false;
    }
    if (statement.body && !loop_body_can_unroll(*statement.body)) {
      return false;
    }
    for (const auto& child : statement.statements) {
      if (!loop_body_can_unroll(*child)) {
        return false;
      }
    }
    return statement.declarations.empty();
  }

  static bool expression_mentions_local(const Expr& expression,
                                        const Decl* local) {
    if (expression.local == local) {
      return true;
    }
    if (expression.lhs && expression_mentions_local(*expression.lhs, local)) {
      return true;
    }
    if (expression.rhs && expression_mentions_local(*expression.rhs, local)) {
      return true;
    }
    if (expression.third &&
        expression_mentions_local(*expression.third, local)) {
      return true;
    }
    for (const auto& argument : expression.args) {
      if (expression_mentions_local(*argument, local)) {
        return true;
      }
    }
    return false;
  }

  static bool expression_breaks_unroll(const Expr& expression,
                                       const Decl* index) {
    if (expression.kind == ExprKind::Assign &&
        expression.lhs->kind == ExprKind::Var &&
        expression.lhs->local == index) {
      return true;
    }
    if (expression.kind == ExprKind::Unary &&
        (expression.unary == UnaryOp::PreIncrement ||
         expression.unary == UnaryOp::PreDecrement ||
         expression.unary == UnaryOp::PostIncrement ||
         expression.unary == UnaryOp::PostDecrement) &&
        expression.lhs->kind == ExprKind::Var &&
        expression.lhs->local == index) {
      return true;
    }
    if (expression.lhs && expression_breaks_unroll(*expression.lhs, index)) {
      return true;
    }
    if (expression.rhs && expression_breaks_unroll(*expression.rhs, index)) {
      return true;
    }
    if (expression.third && expression_breaks_unroll(*expression.third, index)) {
      return true;
    }
    for (const auto& argument : expression.args) {
      if (expression_breaks_unroll(*argument, index)) {
        return true;
      }
    }
    return false;
  }

  static bool statement_breaks_unroll(const Stmt& statement,
                                      const Decl* index) {
    if (statement.kind == StmtKind::Break ||
        statement.kind == StmtKind::Continue ||
        statement.kind == StmtKind::Declaration) {
      return true;
    }
    if (statement.expr && expression_breaks_unroll(*statement.expr, index)) {
      return true;
    }
    if (statement.inc && expression_breaks_unroll(*statement.inc, index)) {
      return true;
    }
    if (statement.init && statement_breaks_unroll(*statement.init, index)) {
      return true;
    }
    if (statement.then_stmt &&
        statement_breaks_unroll(*statement.then_stmt, index)) {
      return true;
    }
    if (statement.else_stmt &&
        statement_breaks_unroll(*statement.else_stmt, index)) {
      return true;
    }
    if (statement.body && statement_breaks_unroll(*statement.body, index)) {
      return true;
    }
    for (const auto& child : statement.statements) {
      if (statement_breaks_unroll(*child, index)) {
        return true;
      }
    }
    return !statement.declarations.empty();
  }

  static bool statement_takes_address_of(const Stmt& statement,
                                         const Decl* index) {
    if (statement.expr && expression_takes_address_of(*statement.expr, index)) {
      return true;
    }
    if (statement.inc && expression_takes_address_of(*statement.inc, index)) {
      return true;
    }
    if (statement.init && statement_takes_address_of(*statement.init, index)) {
      return true;
    }
    if (statement.then_stmt &&
        statement_takes_address_of(*statement.then_stmt, index)) {
      return true;
    }
    if (statement.else_stmt &&
        statement_takes_address_of(*statement.else_stmt, index)) {
      return true;
    }
    if (statement.body && statement_takes_address_of(*statement.body, index)) {
      return true;
    }
    for (const auto& child : statement.statements) {
      if (statement_takes_address_of(*child, index)) {
        return true;
      }
    }
    for (const auto& declaration : statement.declarations) {
      if (declaration->init &&
          expression_takes_address_of(*declaration->init, index)) {
        return true;
      }
      for (const auto& element : declaration->init_list) {
        if (expression_takes_address_of(*element, index)) {
          return true;
        }
      }
    }
    return false;
  }

  static bool expression_takes_address_of(const Expr& expression,
                                          const Decl* index) {
    if (expression.kind == ExprKind::Unary &&
        expression.unary == UnaryOp::Address &&
        expression_mentions_local(*expression.lhs, index)) {
      return true;
    }
    if (expression.lhs && expression_takes_address_of(*expression.lhs, index)) {
      return true;
    }
    if (expression.rhs && expression_takes_address_of(*expression.rhs, index)) {
      return true;
    }
    if (expression.third &&
        expression_takes_address_of(*expression.third, index)) {
      return true;
    }
    for (const auto& argument : expression.args) {
      if (expression_takes_address_of(*argument, index)) {
        return true;
      }
    }
    return false;
  }

  struct UnrollPlan {
    const Decl* index = nullptr;
    std::int64_t start = 0;
    std::int64_t count = 0;
    bool declared_in_loop = false;
  };

  bool analyze_unroll_loop(const Stmt& statement, UnrollPlan& plan) const {
    if (!optimizing(OptimizationLevel::O2) ||
        statement.kind != StmtKind::For || statement.init == nullptr ||
        statement.expr == nullptr || statement.inc == nullptr ||
        statement.body == nullptr) {
      return false;
    }
    const Decl* index = nullptr;
    std::int64_t start = 0;
    bool declared_in_loop = false;
    if (statement.init->kind == StmtKind::Declaration &&
        statement.init->declarations.size() == 1) {
      index = statement.init->declarations[0].get();
      if (index->type->kind == TypeKind::Array || !is_integer(index->type) ||
          index->type->size != 4 || index->init == nullptr ||
          !constant_int(*index->init, start)) {
        return false;
      }
      declared_in_loop = true;
    } else if (statement.init->kind == StmtKind::Expression &&
               statement.init->expr != nullptr &&
               statement.init->expr->kind == ExprKind::Assign &&
               !statement.init->expr->compound &&
               statement.init->expr->lhs->kind == ExprKind::Var &&
               statement.init->expr->lhs->local != nullptr &&
               constant_int(*statement.init->expr->rhs, start)) {
      index = statement.init->expr->lhs->local;
      if (index->type->kind == TypeKind::Array || !is_integer(index->type) ||
          index->type->size != 4 || index->is_volatile) {
        return false;
      }
    } else {
      return false;
    }
    if (statement.expr->kind != ExprKind::Binary ||
        statement.expr->lhs->kind != ExprKind::Var ||
        statement.expr->lhs->local != index ||
        (statement.expr->binary != BinaryOp::Lt &&
         statement.expr->binary != BinaryOp::Le)) {
      return false;
    }
    std::int64_t limit = 0;
    if (!constant_int(*statement.expr->rhs, limit)) {
      return false;
    }
    if (statement.inc->kind != ExprKind::Unary ||
        (statement.inc->unary != UnaryOp::PostIncrement &&
         statement.inc->unary != UnaryOp::PreIncrement) ||
        statement.inc->lhs->kind != ExprKind::Var ||
        statement.inc->lhs->local != index) {
      return false;
    }
    // Do not unroll through an unsigned wrap or a signedness conversion
    // that changes the ordering of the bounds.
    const bool unsigned_compare = index->type->is_unsigned ||
                                  statement.expr->rhs->type->is_unsigned;
    if (index->is_volatile || (unsigned_compare && (start < 0 || limit < 0)) ||
        start > 0xffffffffLL || limit > 0xffffffffLL ||
        (!index->type->is_unsigned && (start > 0x7fffffff || limit > 0x7fffffff)) ||
        (statement.expr->binary == BinaryOp::Le &&
         limit == (index->type->is_unsigned ? 0xffffffffLL : 0x7fffffffLL))) {
      return false;
    }
    std::int64_t count = limit - start;
    if (statement.expr->binary == BinaryOp::Le) {
      ++count;
    }
    if (count < 0 || count > 8 || !loop_body_can_unroll(*statement.body) ||
        statement_breaks_unroll(*statement.body, index) ||
        statement_takes_address_of(*statement.body, index)) {
      return false;
    }
    plan.index = index;
    plan.start = start;
    plan.count = count;
    plan.declared_in_loop = declared_in_loop;
    return true;
  }

  void set_local_constant(const Decl* declaration, std::int64_t value) {
    const std::string reg = local_register_name(declaration);
    if (!reg.empty()) {
      emit("  li " + reg + ", " + std::to_string(value));
      convert_register(declaration->type, reg);
      return;
    }
    emit("  li a0, " + std::to_string(value));
    store_to(declaration->type, "s0", declaration->offset);
  }

  bool try_unroll_loop(const Stmt& statement, const Function& function) {
    UnrollPlan plan;
    if (!analyze_unroll_loop(statement, plan)) {
      return false;
    }
    if (plan.count > unroll_budget_) {
      return false;
    }
    unroll_budget_ -= plan.count;
    for (std::int64_t offset = 0; offset < plan.count; ++offset) {
      StmtPtr body = substitute_constant_statement(
          *statement.body, plan.index, plan.start + offset);
      generate_statement(*body, function);
    }
    if (!plan.declared_in_loop) {
      set_local_constant(plan.index, plan.start + plan.count);
    }
    return true;
  }

  bool try_inline_call(const Expr& call, const Function& caller) {
    if (!optimizing(OptimizationLevel::O2) || call.function == nullptr ||
        !call.function->defined || call.function == &caller ||
        call.function->name == "main" || call.args.size() > 4) {
      return false;
    }
    const Function& target = *call.function;
    if (target.params.size() != call.args.size() ||
        target.type->base->kind == TypeKind::Void || has_call(*target.body)) {
      return false;
    }
    const Expr* body = single_return_expression(target);
    if (body == nullptr || expression_size(*body) > 24) {
      return false;
    }
    std::unordered_set<const Decl*> parameters;
    for (const auto& parameter : target.params) {
      parameters.insert(parameter.get());
    }
    if (!is_inline_safe_expression(*body, parameters)) {
      return false;
    }
    for (const auto& argument : call.args) {
      if (!is_effect_free_argument(*argument)) {
        return false;
      }
    }
    std::unordered_map<const Decl*, const Expr*> arguments;
    for (std::size_t index = 0; index < call.args.size(); ++index) {
      arguments[target.params[index].get()] = call.args[index].get();
    }
    ExprPtr inlined = substitute_parameters(*body, arguments);
    generate_expression(*inlined, caller);
    convert_value(target.type->base);
    return true;
  }

  void generate_statement(const Stmt& statement, const Function& function) {
    switch (statement.kind) {
      case StmtKind::Empty:
        return;
      case StmtKind::Expression:
        generate_expression(*statement.expr, function,
                            !optimizing(OptimizationLevel::O1));
        return;
      case StmtKind::Return: {
        if (statement.expr) {
          generate_expression(*statement.expr, function);
          convert_value(function.type->base);
        } else if (function.type->base->kind != TypeKind::Void) {
          emit("  li a0, 0");
        }
        emit("  j " + return_label_);
        return;
      }
      case StmtKind::Block:
        for (const auto& child : statement.statements) {
          generate_statement(*child, function);
        }
        return;
      case StmtKind::If: {
        std::int64_t condition = 0;
        if (optimizing(OptimizationLevel::O1) &&
            evaluate_constant_expression(*statement.expr, condition)) {
          if (condition != 0) {
            generate_statement(*statement.then_stmt, function);
          } else if (statement.else_stmt) {
            generate_statement(*statement.else_stmt, function);
          }
          return;
        }
        const std::string else_label = new_label();
        const std::string end_label = new_label();
        if (optimizing(OptimizationLevel::O1)) {
          emit_branch_condition(*statement.expr, function,
                                statement.else_stmt ? else_label : end_label,
                                false);
        } else {
          generate_expression(*statement.expr, function);
          emit("  beqz a0, " +
               (statement.else_stmt ? else_label : end_label));
        }
        generate_statement(*statement.then_stmt, function);
        if (statement.else_stmt) {
          emit("  j " + end_label);
          emit(else_label + ":");
          generate_statement(*statement.else_stmt, function);
        }
        emit(end_label + ":");
        return;
      }
      case StmtKind::While: {
        std::int64_t condition = 0;
        const bool constant =
            optimizing(OptimizationLevel::O1) &&
            evaluate_constant_expression(*statement.expr, condition);
        if (constant && condition == 0) {
          return;
        }
        if (!(constant && condition != 0) &&
            optimizing(OptimizationLevel::O2)) {
          // Rotate the loop so the conditional branch at the bottom replaces
          // the unconditional jump at the end of every iteration.
          const std::string start = new_label();
          const std::string test = new_label();
          const std::string end = new_label();
          break_labels_.push_back(end);
          continue_labels_.push_back(test);
          emit_branch_condition(*statement.expr, function, end, false);
          emit(start + ":");
          generate_statement(*statement.body, function);
          emit(test + ":");
          emit_branch_condition(*statement.expr, function, start, true);
          emit(end + ":");
          continue_labels_.pop_back();
          break_labels_.pop_back();
          return;
        }
        const std::string start = new_label();
        const std::string end = new_label();
        break_labels_.push_back(end);
        continue_labels_.push_back(start);
        emit(start + ":");
        if (!(constant && condition != 0)) {
          if (optimizing(OptimizationLevel::O1)) {
            emit_branch_condition(*statement.expr, function, end, false);
          } else {
            generate_expression(*statement.expr, function);
            emit("  beqz a0, " + end);
          }
        }
        generate_statement(*statement.body, function);
        emit("  j " + start);
        emit(end + ":");
        continue_labels_.pop_back();
        break_labels_.pop_back();
        return;
      }
      case StmtKind::DoWhile: {
        std::int64_t condition = 0;
        if (optimizing(OptimizationLevel::O1) &&
            evaluate_constant_expression(*statement.expr, condition)) {
          const std::string end = new_label();
          break_labels_.push_back(end);
          if (condition != 0) {
            const std::string start = new_label();
            continue_labels_.push_back(start);
            emit(start + ":");
            generate_statement(*statement.body, function);
            emit("  j " + start);
          } else {
            continue_labels_.push_back(end);
            generate_statement(*statement.body, function);
          }
          emit(end + ":");
          continue_labels_.pop_back();
          break_labels_.pop_back();
          return;
        }
        const std::string start = new_label();
        const std::string condition_label = new_label();
        const std::string end = new_label();
        break_labels_.push_back(end);
        continue_labels_.push_back(condition_label);
        emit(start + ":");
        generate_statement(*statement.body, function);
        emit(condition_label + ":");
        if (optimizing(OptimizationLevel::O1)) {
          emit_branch_condition(*statement.expr, function, start, true);
        } else {
          generate_expression(*statement.expr, function);
          emit("  bnez a0, " + start);
        }
        emit(end + ":");
        continue_labels_.pop_back();
        break_labels_.pop_back();
        return;
      }
      case StmtKind::For: {
        if (try_counted_loop(statement, function)) {
          return;
        }
        if (try_unroll_loop(statement, function)) {
          return;
        }
        std::int64_t condition = 0;
        const bool constant =
            optimizing(OptimizationLevel::O1) && statement.expr != nullptr &&
            evaluate_constant_expression(*statement.expr, condition);
        if (constant && condition == 0) {
          if (statement.init) {
            generate_statement(*statement.init, function);
          }
          return;
        }
        if (statement.expr && !(constant && condition != 0) &&
            optimizing(OptimizationLevel::O2)) {
          const std::string start = new_label();
          const std::string increment = new_label();
          const std::string test = new_label();
          const std::string end = new_label();
          break_labels_.push_back(end);
          continue_labels_.push_back(increment);
          if (statement.init) {
            generate_statement(*statement.init, function);
          }
          emit_branch_condition(*statement.expr, function, end, false);
          emit(start + ":");
          generate_statement(*statement.body, function);
          emit(increment + ":");
          if (statement.inc) {
            generate_expression(*statement.inc, function, false);
          }
          emit(test + ":");
          emit_branch_condition(*statement.expr, function, start, true);
          emit(end + ":");
          continue_labels_.pop_back();
          break_labels_.pop_back();
          return;
        }
        const std::string start = new_label();
        const std::string increment = new_label();
        const std::string end = new_label();
        break_labels_.push_back(end);
        continue_labels_.push_back(increment);
        if (statement.init) {
          generate_statement(*statement.init, function);
        }
        emit(start + ":");
        if (statement.expr && !(constant && condition != 0)) {
          if (optimizing(OptimizationLevel::O1)) {
            emit_branch_condition(*statement.expr, function, end, false);
          } else {
            generate_expression(*statement.expr, function);
            emit("  beqz a0, " + end);
          }
        }
        generate_statement(*statement.body, function);
        emit(increment + ":");
        if (statement.inc) {
          generate_expression(*statement.inc, function,
                              !optimizing(OptimizationLevel::O1));
        }
        emit("  j " + start);
        emit(end + ":");
        continue_labels_.pop_back();
        break_labels_.pop_back();
        return;
      }
      case StmtKind::Break:
        if (break_labels_.empty()) {
          fail(statement.token, "'break' outside a loop");
        }
        emit("  j " + break_labels_.back());
        return;
      case StmtKind::Continue:
        if (continue_labels_.empty()) {
          fail(statement.token, "'continue' outside a loop");
        }
        emit("  j " + continue_labels_.back());
        return;
      case StmtKind::Declaration:
        for (const auto& declaration : statement.declarations) {
          if (declaration->init) {
            const std::string reg = local_register_name(declaration.get());
            if (!reg.empty()) {
              std::int64_t constant = 0;
              if (constant_int(*declaration->init, constant)) {
                emit("  li " + reg + ", " + std::to_string(constant));
                convert_register(declaration->type, reg);
                continue;
              }
              const std::string source =
                  simple_register_local(*declaration->init);
              if (!source.empty()) {
                if (source != reg) {
                  emit("  mv " + reg + ", " + source);
                }
                convert_register(declaration->type, reg);
                continue;
              }
            }
            generate_expression(*declaration->init, function);
            convert_value(declaration->type);
            if (reg.empty()) {
              emit("  sw a0, " + std::to_string(declaration->offset) +
                   "(s0)");
            } else {
              emit("  mv " + reg + ", a0");
            }
          }
        }
        return;
    }
  }

  void generate_expression(const Expr& expression, const Function& function,
                           bool need_value = true) {
    if (!need_value && optimizing(OptimizationLevel::O1) &&
        (expression.kind == ExprKind::Int ||
         expression.kind == ExprKind::String)) {
      return;
    }
    switch (expression.kind) {
      case ExprKind::Int:
        emit("  li a0, " + std::to_string(expression.value));
        return;
      case ExprKind::String:
        referenced_strings_.insert(expression.name);
        emit("  la a0, " + expression.name);
        return;
      case ExprKind::Var: {
        TypePtr object_type = expression.type;
        if (expression.local != nullptr) {
          object_type = expression.local->type;
        } else if (expression.global != nullptr) {
          object_type = expression.global->decl->type;
        }
        if (object_type->kind != TypeKind::Array && expression.local != nullptr) {
          load_local(*expression.local, expression.type, "a0");
          return;
        }
        generate_address(expression, function);
        if (object_type->kind != TypeKind::Array) {
          load(expression.type);
        }
        return;
      }
      case ExprKind::Unary:
        generate_unary(expression, function, need_value);
        return;
      case ExprKind::Binary:
        generate_binary(expression, function, need_value);
        return;
      case ExprKind::Assign:
        generate_assignment(expression, function, need_value);
        return;
      case ExprKind::Conditional: {
        const std::string else_label = new_label();
        const std::string end_label = new_label();
        if (optimizing(OptimizationLevel::O1)) {
          emit_branch_condition(*expression.lhs, function, else_label, false);
        } else {
          generate_expression(*expression.lhs, function);
          emit("  beqz a0, " + else_label);
        }
        generate_expression(*expression.rhs, function, need_value);
        emit("  j " + end_label);
        emit(else_label + ":");
        generate_expression(*expression.third, function, need_value);
        emit(end_label + ":");
        return;
      }
      case ExprKind::Call:
        if (try_inline_call(expression, function)) {
          return;
        }
        generate_call(expression, function);
        return;
      case ExprKind::Index:
        if (try_constant_index_load(expression)) {
          return;
        }
        if (optimizing(OptimizationLevel::O1) && is_scalar(expression.type)) {
          std::int64_t offset = 0;
          if (constant_byte_offset(*expression.rhs, expression.type->size,
                                   offset)) {
            generate_expression(*expression.lhs, function);
            if (fits_signed_12(offset)) {
              load_into(expression.type, "a0", "a0",
                        static_cast<int>(offset));
            } else {
              emit_add_to_a0(offset);
              load(expression.type);
            }
            return;
          }
          if (try_fast_index_load(expression, function)) {
            return;
          }
        }
        generate_address(expression, function);
        // A subscript with an array type is a row of a multidimensional
        // array: its value is the row address, so there is nothing to load.
        if (expression.type->kind != TypeKind::Array) {
          load(expression.type);
        }
        return;
      case ExprKind::Cast: {
        std::int64_t constant = 0;
        if (optimizing(OptimizationLevel::O1) &&
            (is_integer(expression.type) ||
             expression.type->kind == TypeKind::Pointer) &&
            evaluate_constant_expression(*expression.lhs, constant)) {
          if (need_value) {
            emit("  li a0, " +
                 std::to_string(convert_constant_bits(expression.type,
                                                      constant)));
          }
          return;
        }
        generate_expression(*expression.lhs, function, need_value);
        if (need_value || !optimizing(OptimizationLevel::O1)) {
          convert_value(expression.type);
        }
        return;
      }
    }
  }

  void generate_unary(const Expr& expression, const Function& function,
                      bool need_value = true) {
    switch (expression.unary) {
      case UnaryOp::Plus:
        generate_expression(*expression.lhs, function, need_value);
        return;
      case UnaryOp::Negate:
      case UnaryOp::Not:
      case UnaryOp::BitNot: {
        const bool use_value =
            need_value || !optimizing(OptimizationLevel::O1);
        const std::string reg = simple_register_local(*expression.lhs);
        if (use_value && !reg.empty()) {
          const std::string operation =
              expression.unary == UnaryOp::Negate
                  ? "neg a0, "
                  : expression.unary == UnaryOp::Not ? "seqz a0, "
                                                    : "not a0, ";
          emit("  " + operation + reg);
          return;
        }
        generate_expression(*expression.lhs, function, need_value);
        if (use_value) {
          emit(expression.unary == UnaryOp::Negate
                   ? "  neg a0, a0"
                   : expression.unary == UnaryOp::Not ? "  seqz a0, a0"
                                                      : "  not a0, a0");
        }
        return;
      }
      case UnaryOp::Dereference:
        generate_expression(*expression.lhs, function);
        load(expression.type);
        return;
      case UnaryOp::Address:
        generate_address(*expression.lhs, function);
        return;
      case UnaryOp::PreIncrement:
      case UnaryOp::PreDecrement:
      case UnaryOp::PostIncrement:
      case UnaryOp::PostDecrement:
        generate_increment(expression, function, need_value);
        return;
    }
  }

  void generate_increment(const Expr& expression, const Function& function,
                          bool need_value = true) {
    if (expression.lhs->kind == ExprKind::Var &&
        expression.lhs->local != nullptr &&
        expression.lhs->local->type->kind != TypeKind::Array) {
      const bool increment = expression.unary == UnaryOp::PreIncrement ||
                             expression.unary == UnaryOp::PostIncrement;
      const bool post = expression.unary == UnaryOp::PostIncrement ||
                        expression.unary == UnaryOp::PostDecrement;
      const std::int64_t delta = increment ? 1 : -1;
      const std::string reg = local_register_name(expression.lhs->local);
      if (!reg.empty()) {
        const std::int64_t step =
            is_pointer(expression.type)
                ? static_cast<std::int64_t>(expression.type->base->size) *
                      delta
                : delta;
        const std::string amount = std::to_string(step);
        if (!need_value) {
          emit("  addi " + reg + ", " + reg + ", " + amount);
          convert_register(expression.lhs->type, reg);
          return;
        }
        if (post) {
          emit("  mv a0, " + reg);
          emit("  addi " + reg + ", " + reg + ", " + amount);
          convert_register(expression.lhs->type, reg);
          return;
        }
        emit("  addi a0, " + reg + ", " + amount);
        convert_value(expression.lhs->type);
        emit("  mv " + reg + ", a0");
        return;
      }
      load_from(expression.lhs->type, "s0", expression.lhs->local->offset);
      if (post && need_value) {
        emit("  mv a2, a0");
      }
      if (is_pointer(expression.type)) {
        const std::int64_t step =
            static_cast<std::int64_t>(expression.type->base->size) * delta;
        emit("  addi a0, a0, " + std::to_string(step));
      } else {
        emit("  addi a0, a0, " + std::to_string(delta));
      }
      store_to(expression.lhs->type, "s0", expression.lhs->local->offset);
      if (optimizing(OptimizationLevel::O1)) {
        if (need_value) {
          if (post) {
            emit("  mv a0, a2");
          } else {
            convert_value(expression.lhs->type);
          }
        }
      } else {
        convert_value(expression.lhs->type);
        if (post) {
          emit("  mv a0, a2");
        }
      }
      return;
    }
    generate_address(*expression.lhs, function);
    push_a0();
    load(expression.lhs->type);
    const bool increment = expression.unary == UnaryOp::PreIncrement ||
                           expression.unary == UnaryOp::PostIncrement;
    const bool post = expression.unary == UnaryOp::PostIncrement ||
                      expression.unary == UnaryOp::PostDecrement;
    if (post && need_value) {
      emit("  mv a2, a0");
    }
    const std::int64_t delta = increment ? 1 : -1;
    if (is_pointer(expression.type)) {
      const std::int64_t step =
          static_cast<std::int64_t>(expression.type->base->size) * delta;
      if (optimizing(OptimizationLevel::O1)) {
        emit_add_to_a0(step);
      } else {
        emit("  li a1, " + std::to_string(step));
        emit("  add a0, a0, a1");
      }
    } else {
      emit("  addi a0, a0, " + std::to_string(delta));
    }
    pop_to("a1");
    store(expression.lhs->type);
    if (optimizing(OptimizationLevel::O1)) {
      if (need_value) {
        if (post) {
          emit("  mv a0, a2");
        } else {
          convert_value(expression.lhs->type);
        }
      }
    } else {
      convert_value(expression.lhs->type);
      if (post) {
        emit("  mv a0, a2");
      }
    }
  }

  void generate_assignment(const Expr& expression, const Function& function,
                           bool need_value = true) {
    if (!expression.compound) {
      if (expression.lhs->kind == ExprKind::Var &&
          expression.lhs->local != nullptr &&
          expression.lhs->local->type->kind != TypeKind::Array) {
        const std::string reg =
            local_register_name(expression.lhs->local);
        if (!reg.empty() && !need_value) {
          const std::string rhs_register =
              simple_register_local(*expression.rhs);
          if (!rhs_register.empty()) {
            if (rhs_register != reg) {
              emit("  mv " + reg + ", " + rhs_register);
            }
            convert_register(expression.lhs->type, reg);
            return;
          }
          std::int64_t constant = 0;
          if (constant_int(*expression.rhs, constant)) {
            emit("  li " + reg + ", " + std::to_string(constant));
            convert_register(expression.lhs->type, reg);
            return;
          }
        }
        generate_expression(*expression.rhs, function);
        if (reg.empty()) {
          store_to(expression.lhs->type, "s0",
                   expression.lhs->local->offset);
          convert_result(expression.lhs->type, need_value);
        } else {
          convert_value(expression.lhs->type);
          emit("  mv " + reg + ", a0");
        }
        return;
      }
      if (expression.lhs->kind == ExprKind::Var &&
          expression.lhs->global != nullptr &&
          expression.lhs->global->decl->type->kind != TypeKind::Array) {
        generate_expression(*expression.rhs, function);
        emit("  la a1, " + expression.lhs->global->decl->name);
        store(expression.lhs->type);
        convert_result(expression.lhs->type, need_value);
        return;
      }
      if (try_constant_index_store(expression, function, need_value)) {
        return;
      }
      if (try_fast_index_store(expression, function, need_value)) {
        return;
      }
      generate_address(*expression.lhs, function);
      push_a0();
      generate_expression(*expression.rhs, function);
      pop_to("a1");
      store(expression.lhs->type);
      convert_result(expression.lhs->type, need_value);
      return;
    }

    const bool local_compound =
        expression.lhs->kind == ExprKind::Var &&
        expression.lhs->local != nullptr &&
        expression.lhs->local->type->kind != TypeKind::Array;
    std::int64_t immediate = 0;
    const bool pointer_compound =
        is_pointer(expression.lhs->type) &&
        (expression.binary == BinaryOp::Add ||
         expression.binary == BinaryOp::Sub) &&
        is_integer(expression.rhs->type);
    bool immediate_compound =
        optimizing(OptimizationLevel::O1) &&
        evaluate_constant_expression(*expression.rhs, immediate) &&
        (is_integer(expression.lhs->type) || pointer_compound);
    if (immediate_compound && pointer_compound) {
      const std::int64_t signed_scale =
          static_cast<std::int64_t>(expression.lhs->type->base->size);
      if (immediate >
              std::numeric_limits<std::int32_t>::max() / signed_scale ||
          immediate <
              std::numeric_limits<std::int32_t>::min() / signed_scale) {
        immediate_compound = false;
      } else {
        immediate *= signed_scale;
      }
    }
    if (immediate_compound) {
      bool is_unsigned = expression.lhs->type->is_unsigned ||
                         expression.rhs->type->is_unsigned;
      if (expression.binary == BinaryOp::Shr) {
        is_unsigned = expression.lhs->type->is_unsigned;
      }
      if (local_compound) {
        const std::string lhs_register =
            local_register_name(expression.lhs->local);
        if (!lhs_register.empty() &&
            immediate_is_direct(expression.binary, immediate)) {
          emit_immediate(expression.binary, immediate, expression.lhs->type,
                         expression.rhs->type, lhs_register, lhs_register);
          convert_register(expression.lhs->type, lhs_register);
          if (need_value) {
            emit("  mv a0, " + lhs_register);
          }
          return;
        }
        load_local(*expression.lhs->local, expression.lhs->type, "a0");
        if (emit_immediate(expression.binary, immediate,
                           expression.lhs->type, expression.rhs->type)) {
          finish_local_store(*expression.lhs->local, expression.lhs->type,
                             need_value);
          return;
        }
        push_a0();
        generate_expression(*expression.rhs, function);
        if (pointer_compound) {
          emit_scale_a0(expression.lhs->type->base->size);
        }
        pop_to("a1");
        apply_binary(expression.binary, expression.lhs->type,
                     expression.rhs->type, is_unsigned);
        finish_local_store(*expression.lhs->local, expression.lhs->type,
                           need_value);
        return;
      }
      generate_address(*expression.lhs, function);
      push_a0();
      load(expression.lhs->type);
      if (emit_immediate(expression.binary, immediate,
                         expression.lhs->type, expression.rhs->type)) {
        pop_to("a1");
        store(expression.lhs->type);
        convert_result(expression.lhs->type, need_value);
        return;
      }
      push_a0();
      generate_expression(*expression.rhs, function);
      if (pointer_compound) {
        emit_scale_a0(expression.lhs->type->base->size);
      }
      pop_to("a1");
      apply_binary(expression.binary, expression.lhs->type,
                   expression.rhs->type, is_unsigned);
      pop_to("a1");
      store(expression.lhs->type);
      convert_result(expression.lhs->type, need_value);
      return;
    }
    if (local_compound) {
      bool is_unsigned = expression.lhs->type->is_unsigned ||
                         expression.rhs->type->is_unsigned;
      if (expression.binary == BinaryOp::Shr) {
        is_unsigned = expression.lhs->type->is_unsigned;
      }
      const std::string lhs_register =
          local_register_name(expression.lhs->local);
      const std::string rhs_register =
          simple_register_local(*expression.rhs);
      const bool scale_rhs =
          is_pointer(expression.lhs->type) &&
          is_integer(expression.rhs->type) &&
          expression.lhs->type->base->size > 1;
      if (!lhs_register.empty()) {
        if (!rhs_register.empty() && !scale_rhs) {
          apply_binary_impl(expression.binary, lhs_register, rhs_register,
                            is_unsigned, lhs_register);
        } else {
          generate_expression(*expression.rhs, function);
          if (scale_rhs) {
            emit_scale_a0(expression.lhs->type->base->size);
          }
          apply_binary_impl(expression.binary, lhs_register, "a0",
                            is_unsigned, lhs_register);
        }
        convert_register(expression.lhs->type, lhs_register);
        if (need_value) {
          emit("  mv a0, " + lhs_register);
        }
        return;
      }
      generate_expression(*expression.rhs, function);
      if (scale_rhs) {
        emit_scale_a0(expression.lhs->type->base->size);
      }
      emit("  mv a2, a0");
      load_local(*expression.lhs->local, expression.lhs->type, "a1");
      emit("  mv a0, a2");
      apply_binary(expression.binary, expression.lhs->type,
                   expression.rhs->type, is_unsigned);
      finish_local_store(*expression.lhs->local, expression.lhs->type,
                         need_value);
      return;
    }
    generate_address(*expression.lhs, function);
    push_a0();
    load(expression.lhs->type);
    push_a0();
    generate_expression(*expression.rhs, function);
    if (is_pointer(expression.lhs->type) &&
        is_integer(expression.rhs->type)) {
      emit_scale_a0(expression.lhs->type->base->size);
    }
    pop_to("a1");
    bool is_unsigned = expression.lhs->type->is_unsigned ||
                       expression.rhs->type->is_unsigned;
    if (expression.binary == BinaryOp::Shr) {
      is_unsigned = expression.lhs->type->is_unsigned;
    }
    apply_binary(expression.binary, expression.lhs->type, expression.rhs->type,
                 is_unsigned);
    pop_to("a1");
    store(expression.lhs->type);
    convert_result(expression.lhs->type, need_value);
  }

  static bool constant_int(const Expr& expression, std::int64_t& value) {
    if (expression.kind == ExprKind::Int) {
      value = expression.value;
      return true;
    }
    if (expression.kind == ExprKind::Unary &&
        expression.unary == UnaryOp::Negate && expression.lhs &&
        constant_int(*expression.lhs, value)) {
      value = -value;
      return true;
    }
    return false;
  }

  static std::int64_t convert_constant_bits(const TypePtr& type,
                                            std::int64_t value) {
    const std::uint32_t bits = static_cast<std::uint32_t>(value);
    switch (type->kind) {
      case TypeKind::Char:
        if (type->is_unsigned) {
          return static_cast<std::int64_t>(bits & 0xffU);
        }
        return static_cast<std::int64_t>(
            static_cast<std::int32_t>(bits << 24) >> 24);
      case TypeKind::Short:
        if (type->is_unsigned) {
          return static_cast<std::int64_t>(bits & 0xffffU);
        }
        return static_cast<std::int64_t>(
            static_cast<std::int32_t>(bits << 16) >> 16);
      case TypeKind::Int:
      case TypeKind::Long:
      case TypeKind::Pointer:
        if (type->is_unsigned) {
          return static_cast<std::int64_t>(bits);
        }
        return static_cast<std::int64_t>(static_cast<std::int32_t>(bits));
      default:
        break;
    }
    return value;
  }

  static bool fold_binary_constant(BinaryOp operation, std::int64_t left,
                                   std::int64_t right, bool is_unsigned,
                                   std::int64_t& result) {    const std::uint32_t left_bits = static_cast<std::uint32_t>(left);
    const std::uint32_t right_bits = static_cast<std::uint32_t>(right);
    const std::int32_t left_signed = static_cast<std::int32_t>(left_bits);
    const std::int32_t right_signed = static_cast<std::int32_t>(right_bits);
    switch (operation) {
      case BinaryOp::Add:
        result = static_cast<std::int32_t>(left_bits + right_bits);
        return true;
      case BinaryOp::Sub:
        result = static_cast<std::int32_t>(left_bits - right_bits);
        return true;
      case BinaryOp::Mul:
        result = static_cast<std::int32_t>(left_bits * right_bits);
        return true;
      case BinaryOp::Div:
        if (right_bits == 0 ||
            (!is_unsigned && left_signed == std::numeric_limits<std::int32_t>::min() &&
             right_signed == -1)) {
          return false;
        }
        result = is_unsigned
                     ? static_cast<std::int64_t>(left_bits / right_bits)
                     : static_cast<std::int64_t>(left_signed / right_signed);
        return true;
      case BinaryOp::Mod:
        if (right_bits == 0 ||
            (!is_unsigned && left_signed == std::numeric_limits<std::int32_t>::min() &&
             right_signed == -1)) {
          return false;
        }
        result = is_unsigned
                     ? static_cast<std::int64_t>(left_bits % right_bits)
                     : static_cast<std::int64_t>(left_signed % right_signed);
        return true;
      case BinaryOp::Shl:
        result = static_cast<std::int32_t>(left_bits
                                          << (right_bits & 31U));
        return true;
      case BinaryOp::Shr:
        result = is_unsigned
                     ? static_cast<std::int64_t>(left_bits >> (right_bits & 31U))
                     : static_cast<std::int64_t>(left_signed >>
                                                 (right_bits & 31U));
        return true;
      case BinaryOp::Lt:
        result = is_unsigned ? left_bits < right_bits
                             : left_signed < right_signed;
        return true;
      case BinaryOp::Le:
        result = is_unsigned ? left_bits <= right_bits
                             : left_signed <= right_signed;
        return true;
      case BinaryOp::Gt:
        result = is_unsigned ? left_bits > right_bits
                             : left_signed > right_signed;
        return true;
      case BinaryOp::Ge:
        result = is_unsigned ? left_bits >= right_bits
                             : left_signed >= right_signed;
        return true;
      case BinaryOp::Eq:
        result = left_bits == right_bits;
        return true;
      case BinaryOp::Ne:
        result = left_bits != right_bits;
        return true;
      case BinaryOp::BitAnd:
        result = static_cast<std::int32_t>(left_bits & right_bits);
        return true;
      case BinaryOp::BitOr:
        result = static_cast<std::int32_t>(left_bits | right_bits);
        return true;
      case BinaryOp::BitXor:
        result = static_cast<std::int32_t>(left_bits ^ right_bits);
        return true;
      case BinaryOp::LogAnd:
      case BinaryOp::LogOr:
      case BinaryOp::Comma:
        break;
    }
    return false;
  }

  static bool evaluate_constant_expression(const Expr& expression,
                                           std::int64_t& value) {
    switch (expression.kind) {
      case ExprKind::Int:
        value = expression.value;
        return true;
      case ExprKind::Unary: {
        std::int64_t operand = 0;
        if (!evaluate_constant_expression(*expression.lhs, operand)) {
          return false;
        }
        switch (expression.unary) {
          case UnaryOp::Plus:
            value = operand;
            return true;
          case UnaryOp::Negate:
            value = static_cast<std::int32_t>(
                0U - static_cast<std::uint32_t>(operand));
            return true;
          case UnaryOp::Not:
            value = operand == 0 ? 1 : 0;
            return true;
          case UnaryOp::BitNot:
            value = static_cast<std::int32_t>(
                ~static_cast<std::uint32_t>(operand));
            return true;
          default:
            return false;
        }
      }
      case ExprKind::Binary: {
        std::int64_t left = 0;
        std::int64_t right = 0;
        const TypePtr left_type = decay(expression.lhs->type);
        const TypePtr right_type = decay(expression.rhs->type);
        if (!is_integer(left_type) || !is_integer(right_type) ||
            left_type->size != 4 || right_type->size != 4) {
          return false;
        }
        return evaluate_constant_expression(*expression.lhs, left) &&
               evaluate_constant_expression(*expression.rhs, right) &&
               fold_binary_constant(expression.binary, left, right,
                                    left_type->is_unsigned ||
                                        right_type->is_unsigned,
                                    value);
      }
      case ExprKind::Conditional: {
        std::int64_t condition = 0;
        if (!evaluate_constant_expression(*expression.lhs, condition)) {
          return false;
        }
        return evaluate_constant_expression(
            condition != 0 ? *expression.rhs : *expression.third, value);
      }
      case ExprKind::Cast: {
        std::int64_t operand = 0;
        if (!evaluate_constant_expression(*expression.lhs, operand) ||
            (!is_integer(expression.type) &&
             expression.type->kind != TypeKind::Pointer)) {
          return false;
        }
        value = convert_constant_bits(expression.type, operand);
        return true;
      }
      default:
        return false;
    }
  }

  static bool is_power_of_two(std::size_t value) {
    return value != 0 && (value & (value - 1)) == 0;
  }

  static unsigned power_of_two_shift(std::size_t value) {
    unsigned shift = 0;
    while ((std::size_t{1} << shift) < value) {
      ++shift;
    }
    return shift;
  }

  void emit_scale_a0(std::size_t scale) {
    if (scale <= 1) {
      return;
    }
    const std::vector<std::string> fallback = scale_fallback_sequence(scale);
    if (optimizing(OptimizationLevel::O2) &&
        scale <= static_cast<std::size_t>(
                     std::numeric_limits<std::int32_t>::max()) &&
        emit_constant_multiply(static_cast<std::int32_t>(scale), fallback)) {
      return;
    }
    if (!optimizing(OptimizationLevel::O2) &&
        optimizing(OptimizationLevel::O1) && is_power_of_two(scale)) {
      emit("  slli a0, a0, " +
           std::to_string(power_of_two_shift(scale)));
      return;
    }
    emit_sequence(fallback);
  }

  void emit_pointer_difference_scale(std::size_t scale) {
    if (scale <= 1) {
      return;
    }
    const std::vector<std::string> fallback =
        pointer_divide_fallback_sequence(scale);
    if (optimizing(OptimizationLevel::O2)) {
      std::vector<std::string> best = fallback;
      int best_cost = estimate_sequence_cost(fallback, options_.costs);
      if (is_power_of_two(scale)) {
        consider_sequence(best, best_cost,
                          {"srai a0, a0, " +
                           std::to_string(power_of_two_shift(scale))});
      }
      emit_sequence(best);
      return;
    }
    if (optimizing(OptimizationLevel::O1) && is_power_of_two(scale)) {
      emit("  srai a0, a0, " +
           std::to_string(power_of_two_shift(scale)));
      return;
    }
    emit_sequence(fallback);
  }

  void emit_add_to_a0(std::int64_t offset) {
    if (offset == 0) {
      return;
    }
    if (fits_signed_12(offset)) {
      emit("  addi a0, a0, " + std::to_string(offset));
      return;
    }
    emit("  li a1, " + std::to_string(offset));
    emit("  add a0, a0, a1");
  }

  static bool constant_byte_offset(const Expr& index, std::size_t scale,
                                   std::int64_t& offset) {
    std::int64_t value = 0;
    if (!evaluate_constant_expression(index, value)) {
      return false;
    }
    if (scale == 0) {
      return false;
    }
    const std::int64_t signed_scale = static_cast<std::int64_t>(scale);
    if (value > static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max()) /
                    signed_scale ||
        value < static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::min()) /
                    signed_scale) {
      return false;
    }
    offset = value * signed_scale;
    return true;
  }

  static int highest_bit(std::uint32_t value) {
    int bit = -1;
    while (value != 0) {
      ++bit;
      value >>= 1;
    }
    return bit;
  }

  static int count_bits(std::uint32_t value) {
    int count = 0;
    while (value != 0) {
      count += static_cast<int>(value & 1u);
      value >>= 1;
    }
    return count;
  }

  /// Emit `a0 = base + index * scale` for a simple register index, returning
  /// the frame displacement that can be folded into the final load or store.
  /// Only unit and power-of-two scales take this path; other scales keep the
  /// cost-model-driven sequence in the general address path.
  bool emit_index_address(const Expr& index_expression,
                          const Function& function, int& displacement) {
    displacement = 0;
    const Expr& base = *index_expression.lhs;
    const std::size_t scale = index_expression.type->size;
    const std::string index_register =
        simple_register_local(*index_expression.rhs);
    if (index_register.empty() || scale == 0) {
      return false;
    }
    const bool unit = scale == 1;
    if (!unit && !is_power_of_two(scale)) {
      return false;
    }
    const unsigned shift = unit ? 0u : power_of_two_shift(scale);
    const auto scaled_into = [&](const std::string& destination) {
      if (unit) {
        if (destination != index_register) {
          emit("  mv " + destination + ", " + index_register);
        }
      } else {
        emit("  slli " + destination + ", " + index_register + ", " +
             std::to_string(shift));
      }
    };

    if (base.kind == ExprKind::Var && base.local != nullptr) {
      if (base.local->type->kind == TypeKind::Array) {
        if (unit) {
          emit("  add a0, s0, " + index_register);
        } else {
          scaled_into("a0");
          emit("  add a0, a0, s0");
        }
        displacement = base.local->offset;
        return true;
      }
      const std::string base_register = local_register_name(base.local);
      if (!base_register.empty()) {
        if (unit) {
          emit("  add a0, " + base_register + ", " + index_register);
        } else {
          scaled_into("a0");
          emit("  add a0, " + base_register + ", a0");
        }
        return true;
      }
      const std::string offset = std::to_string(base.local->offset);
      if (unit) {
        emit("  lw a0, " + offset + "(s0)");
        emit("  add a0, a0, " + index_register);
      } else {
        scaled_into("a0");
        emit("  lw a1, " + offset + "(s0)");
        emit("  add a0, a1, a0");
      }
      return true;
    }

    if (base.kind == ExprKind::Var && base.global != nullptr) {
      const bool is_array = base.global->decl->type->kind == TypeKind::Array;
      if (unit) {
        emit("  la a0, " + base.global->decl->name);
        if (!is_array) {
          emit("  lw a0, 0(a0)");
        }
        emit("  add a0, a0, " + index_register);
      } else {
        scaled_into("a0");
        emit("  la a1, " + base.global->decl->name);
        if (!is_array) {
          emit("  lw a1, 0(a1)");
        }
        emit("  add a0, a1, a0");
      }
      return true;
    }

    // A row address or a dereference is itself an lvalue: compute its address
    // first and then add the scaled index, without the temporary stack.
    const bool computed_base =
        base.kind == ExprKind::Index ||
        (base.kind == ExprKind::Unary &&
         base.unary == UnaryOp::Dereference);
    if (!computed_base) {
      return false;
    }
    generate_address(base, function);
    if (unit) {
      emit("  add a0, a0, " + index_register);
    } else {
      emit("  slli a1, " + index_register + ", " + std::to_string(shift));
      emit("  add a0, a0, a1");
    }
    return true;
  }

  bool try_fast_index_load(const Expr& expression, const Function& function) {
    if (!optimizing(OptimizationLevel::O1) ||
        expression.kind != ExprKind::Index || !is_scalar(expression.type)) {
      return false;
    }
    int displacement = 0;
    if (!emit_index_address(expression, function, displacement)) {
      return false;
    }
    if (displacement != 0 && !fits_signed_12(displacement)) {
      emit_add_to_a0(displacement);
      displacement = 0;
    }
    load_into(expression.type, "a0", "a0", displacement);
    return true;
  }

  bool try_fast_index_store(const Expr& expression,
                            const Function& function, bool need_value) {
    if (!optimizing(OptimizationLevel::O1) || expression.compound) {
      return false;
    }
    const Expr& target = *expression.lhs;
    if (target.kind != ExprKind::Index || !is_scalar(target.type)) {
      return false;
    }
    const std::string rhs_register = simple_register_local(*expression.rhs);
    std::int64_t constant = 0;
    const bool constant_rhs = constant_int(*expression.rhs, constant);
    const bool plain_rhs = plain_scalar_read(*expression.rhs);
    if (rhs_register.empty() && !constant_rhs && !plain_rhs) {
      return false;
    }
    int displacement = 0;
    if (!emit_index_address(target, function, displacement)) {
      return false;
    }
    if (displacement != 0 && !fits_signed_12(displacement)) {
      emit_add_to_a0(displacement);
      displacement = 0;
    }
    if (!rhs_register.empty()) {
      store_register_to(target.type, rhs_register, "a0", displacement);
      if (need_value) {
        emit("  mv a0, " + rhs_register);
        convert_value(target.type);
      }
      return true;
    }
    if (constant_rhs) {
      const std::string value = constant == 0 ? "zero"
                                               : std::string("a1");
      if (constant != 0) {
        emit("  li a1, " + std::to_string(constant));
      }
      store_register_to(target.type, value, "a0", displacement);
      if (need_value) {
        emit("  li a0, " + std::to_string(constant));
        convert_value(target.type);
      }
      return true;
    }
    load_plain_scalar(*expression.rhs, "a1");
    store_register_to(target.type, "a1", "a0", displacement);
    if (need_value) {
      emit("  mv a0, a1");
      convert_value(target.type);
    }
    return true;
  }

  std::vector<std::string> temporary_push_sequence(
      const std::string& source) const {
    const std::size_t capacity =
        static_cast<std::size_t>(7 - temp_register_base_);
    if (temp_stack_.size() < capacity) {
      return {"mv t" + std::to_string(temp_register_base_ +
                                      static_cast<int>(temp_stack_.size())) +
              ", " + source};
    }
    if (optimizing(OptimizationLevel::O1)) {
      return {"sw " + source + ", " + spill_slot(temp_stack_.size() - capacity)};
    }
    return {"addi s1, s1, -4", "sw " + source + ", 0(s1)"};
  }

  std::vector<std::string> temporary_pop_sequence(
      const std::string& destination) const {
    const std::size_t capacity =
        static_cast<std::size_t>(7 - temp_register_base_);
    if (temp_stack_.size() < capacity) {
      return {"mv " + destination + ", t" +
              std::to_string(temp_register_base_ +
                             static_cast<int>(temp_stack_.size()))};
    }
    if (optimizing(OptimizationLevel::O1)) {
      return {"lw " + destination + ", " + spill_slot(temp_stack_.size() - capacity)};
    }
    return {"lw " + destination + ", 0(s1)", "addi s1, s1, 4"};
  }

  std::vector<std::string> binary_fallback_sequence(
      const std::string& operation, std::int64_t value) const {
    std::vector<std::string> sequence = temporary_push_sequence("a0");
    sequence.push_back("li a0, " + std::to_string(value));
    std::vector<std::string> pop = temporary_pop_sequence("a1");
    sequence.insert(sequence.end(), pop.begin(), pop.end());
    sequence.push_back(operation);
    return sequence;
  }

  std::vector<std::string> scale_fallback_sequence(
      std::size_t scale) const {
    return {"li a1, " + std::to_string(scale), "mul a0, a0, a1"};
  }

  std::vector<std::string> pointer_divide_fallback_sequence(
      std::size_t scale) const {
    return {"li a1, " + std::to_string(scale), "div a0, a0, a1"};
  }

  void emit_sequence(const std::vector<std::string>& sequence) {
    for (const std::string& line : sequence) {
      emit("  " + line);
    }
  }

  void consider_sequence(std::vector<std::string>& best, int& best_cost,
                         std::vector<std::string> candidate) const {
    const int cost = estimate_sequence_cost(candidate, options_.costs);
    if (cost < best_cost) {
      best_cost = cost;
      best = std::move(candidate);
    }
  }

  bool emit_constant_multiply(
      std::int32_t value, const std::vector<std::string>& fallback) {
    std::vector<std::string> best;
    int best_cost = std::numeric_limits<int>::max();
    if (value == 0) {
      consider_sequence(best, best_cost, {"li a0, 0"});
    } else if (value == 1) {
      consider_sequence(best, best_cost, {});
    } else if (value == -1) {
      consider_sequence(best, best_cost, {"neg a0, a0"});
    } else {
      const bool negative = value < 0;
      const std::uint32_t magnitude =
          negative ? 0u - static_cast<std::uint32_t>(value)
                   : static_cast<std::uint32_t>(value);
      const auto with_sign = [&](std::vector<std::string> sequence) {
        if (negative) {
          sequence.push_back("neg a0, a0");
        }
        return sequence;
      };

      if (is_power_of_two(static_cast<std::size_t>(magnitude))) {
        const unsigned shift = power_of_two_shift(magnitude);
        consider_sequence(best, best_cost,
                          with_sign({"slli a0, a0, " +
                                     std::to_string(shift)}));
      }

      const int bits = count_bits(magnitude);
      if (bits == 2) {
        const int high = highest_bit(magnitude);
        int low = 0;
        while ((magnitude & (1u << low)) == 0) {
          ++low;
        }
        if (low == 0) {
          consider_sequence(
              best, best_cost,
              with_sign({"slli a1, a0, " + std::to_string(high),
                         "add a0, a0, a1"}));
        } else {
          consider_sequence(
              best, best_cost,
              with_sign({"slli a1, a0, " + std::to_string(high),
                         "slli a0, a0, " + std::to_string(low),
                         "add a0, a0, a1"}));
        }
      }
      if (bits == 3) {
        const int high = highest_bit(magnitude);
        int middle = high - 1;
        while (middle >= 0 && (magnitude & (1u << middle)) == 0) {
          --middle;
        }
        int low = 0;
        while ((magnitude & (1u << low)) == 0) {
          ++low;
        }
        std::vector<std::string> sequence = {
            "slli a1, a0, " + std::to_string(high),
            "slli a2, a0, " + std::to_string(middle),
            "add a1, a1, a2"};
        if (low == 0) {
          sequence.push_back("add a0, a1, a0");
        } else {
          sequence.push_back("slli a0, a0, " + std::to_string(low));
          sequence.push_back("add a0, a1, a0");
        }
        consider_sequence(best, best_cost, with_sign(std::move(sequence)));
      }

      for (int low = 0; low < 31; ++low) {
        const std::uint64_t power = std::uint64_t{1} << low;
        const std::uint64_t sum = static_cast<std::uint64_t>(magnitude) + power;
        if (sum > 0x80000000ULL ||
            !is_power_of_two(static_cast<std::size_t>(sum))) {
          continue;
        }
        const int high = static_cast<int>(power_of_two_shift(sum));
        if (high <= low || high > 31) {
          continue;
        }
        if (low == 0) {
          consider_sequence(
              best, best_cost,
              with_sign({"slli a1, a0, " + std::to_string(high),
                         "sub a0, a1, a0"}));
        } else {
          consider_sequence(
              best, best_cost,
              with_sign({"slli a1, a0, " + std::to_string(high),
                         "slli a0, a0, " + std::to_string(low),
                         "sub a0, a1, a0"}));
        }
      }

      if (magnitude != 1) {
        std::vector<std::string> sequence = {"mv a1, a0"};
        const int high = highest_bit(magnitude);
        for (int bit = high - 1; bit >= 0; --bit) {
          sequence.push_back("slli a0, a0, 1");
          if ((magnitude & (1u << bit)) != 0) {
            sequence.push_back("add a0, a0, a1");
          }
        }
        consider_sequence(best, best_cost, with_sign(std::move(sequence)));
      }
    }

    const int fallback_cost = estimate_sequence_cost(fallback, options_.costs);
    if (best_cost < fallback_cost) {
      emit_sequence(best);
      return true;
    }
    return false;
  }

  bool emit_constant_divmod(BinaryOp operation, std::int32_t value,
                            bool is_unsigned,
                            const std::vector<std::string>& fallback) {
    std::vector<std::string> best;
    int best_cost = std::numeric_limits<int>::max();
    const auto consider = [&](std::vector<std::string> candidate) {
      consider_sequence(best, best_cost, std::move(candidate));
    };
    const bool is_mod = operation == BinaryOp::Mod;
    const std::uint32_t bits = static_cast<std::uint32_t>(value);
    if (is_unsigned) {
      if (bits == 0) {
        return false;
      }
      if (bits == 1) {
        consider(is_mod ? std::vector<std::string>{"li a0, 0"}
                        : std::vector<std::string>{});
      } else if (is_power_of_two(static_cast<std::size_t>(bits))) {
        const unsigned shift = power_of_two_shift(bits);
        if (is_mod) {
          const std::uint32_t mask = bits - 1u;
          if (mask <= 2047u) {
            consider({"andi a0, a0, " + std::to_string(mask)});
          } else {
            consider({"li a1, " + std::to_string(mask),
                      "and a0, a0, a1"});
          }
        } else {
          consider({"srli a0, a0, " + std::to_string(shift)});
        }
      } else {
        return false;
      }
    } else {
      if (value == 0) {
        return false;
      }
      if (value == 1 || value == -1) {
        if (is_mod) {
          consider({"li a0, 0"});
        } else if (value == 1) {
          consider({});
        } else {
          consider({"neg a0, a0"});
        }
      } else {
        const bool negative = value < 0;
        const std::uint32_t magnitude =
            negative ? 0u - static_cast<std::uint32_t>(value)
                     : static_cast<std::uint32_t>(value);
        if (!is_power_of_two(static_cast<std::size_t>(magnitude))) {
          return false;
        }
        const unsigned shift = power_of_two_shift(magnitude);
        if (!is_mod) {
          std::vector<std::string> sequence = {
              "srai a1, a0, 31",
              "srli a1, a1, " + std::to_string(32u - shift),
              "add a0, a0, a1",
              "srai a0, a0, " + std::to_string(shift)};
          if (negative) {
            sequence.push_back("neg a0, a0");
          }
          consider(std::move(sequence));
        } else {
          std::vector<std::string> sequence = {
              "srai a1, a0, 31",
              "srli a1, a1, " + std::to_string(32u - shift),
              "add a0, a0, a1"};
          const std::uint32_t mask = magnitude - 1u;
          if (mask <= 2047u) {
            sequence.push_back("andi a0, a0, " + std::to_string(mask));
          } else {
            sequence.push_back("li a2, " + std::to_string(mask));
            sequence.push_back("and a0, a0, a2");
          }
          sequence.push_back("sub a0, a0, a1");
          consider(std::move(sequence));
        }
      }
    }

    const int fallback_cost = estimate_sequence_cost(fallback, options_.costs);
    if (best_cost < fallback_cost) {
      emit_sequence(best);
      return true;
    }
    return false;
  }

  static bool immediate_is_direct(BinaryOp operation, std::int64_t value) {
    switch (operation) {
      case BinaryOp::Add:
        return value != 0 && fits_signed_12(value);
      case BinaryOp::Sub:
        return value != 0 && fits_signed_12(value) &&
               fits_signed_12(-value);
      case BinaryOp::BitAnd:
      case BinaryOp::BitOr:
      case BinaryOp::BitXor:
      case BinaryOp::Eq:
      case BinaryOp::Ne:
      case BinaryOp::Lt:
      case BinaryOp::Ge:
        return fits_signed_12(value);
      case BinaryOp::Le:
      case BinaryOp::Gt:
        return fits_signed_12(value) && fits_signed_12(value + 1);
      case BinaryOp::Shl:
      case BinaryOp::Shr:
        return value >= 0 && value <= 31;
      default:
        return false;
    }
  }

  bool emit_immediate(BinaryOp operation, std::int64_t value,
                      const TypePtr& left_type, const TypePtr& right_type,
                      const std::string& source = "a0",
                      const std::string& destination = "a0") {
    const bool is_unsigned = left_type->is_unsigned ||
                             right_type->is_unsigned ||
                             is_pointer(left_type) || is_pointer(right_type);
    std::string destination_reg = destination;
    std::string source_reg = source;
    const bool constant_select =
        operation == BinaryOp::Mul || operation == BinaryOp::Div ||
        operation == BinaryOp::Mod;
    if (constant_select) {
      if (source_reg != "a0") {
        emit("  mv a0, " + source_reg);
        source_reg = "a0";
      }
      if (destination_reg != "a0") {
        throw Error(
            "internal error: constant immediate destination must be a0");
      }
    }
    if (optimizing(OptimizationLevel::O2) &&
        (operation == BinaryOp::Mul || operation == BinaryOp::Div ||
         operation == BinaryOp::Mod)) {
      if (value < std::numeric_limits<std::int32_t>::min() ||
          value > std::numeric_limits<std::int32_t>::max()) {
        return false;
      }
      const std::int32_t constant = static_cast<std::int32_t>(value);
      if (operation == BinaryOp::Mul) {
        return emit_constant_multiply(
            constant,
            binary_fallback_sequence("mul a0, a1, a0", constant));
      }
      std::string mnemonic;
      if (operation == BinaryOp::Div) {
        mnemonic = is_unsigned ? "divu a0, a1, a0" : "div a0, a1, a0";
      } else {
        mnemonic = is_unsigned ? "remu a0, a1, a0" : "rem a0, a1, a0";
      }
      return emit_constant_divmod(
          operation, constant, is_unsigned,
          binary_fallback_sequence(mnemonic, constant));
    }
    if (optimizing(OptimizationLevel::O1)) {
      // The source has already been evaluated, including volatile reads.
      const auto bits = static_cast<std::uint32_t>(value);
      if ((bits == 0 && (operation == BinaryOp::Add || operation == BinaryOp::Sub ||
                         operation == BinaryOp::BitOr || operation == BinaryOp::BitXor ||
                         operation == BinaryOp::Shl || operation == BinaryOp::Shr)) ||
          (bits == 0xffffffffu && operation == BinaryOp::BitAnd)) {
        if (destination != source) emit("  mv " + destination + ", " + source);
        return true;
      }
      if ((bits == 0 && operation == BinaryOp::BitAnd) ||
          (bits == 0xffffffffu && operation == BinaryOp::BitOr)) {
        emit("  li " + destination + (bits == 0 ? ", 0" : ", -1"));
        return true;
      }
      if (bits == 0 && (operation == BinaryOp::Eq || operation == BinaryOp::Ne)) {
        emit(std::string(operation == BinaryOp::Eq ? "  seqz " : "  snez ") +
             destination + ", " + source);
        return true;
      }
      if (is_unsigned && bits == 0xffffffffu &&
          (operation == BinaryOp::Le || operation == BinaryOp::Gt)) {
        emit("  li " + destination + (operation == BinaryOp::Le ? ", 1" : ", 0"));
        return true;
      }
      if (is_unsigned && bits == 0 &&
          (operation == BinaryOp::Le || operation == BinaryOp::Gt)) {
        emit(std::string(operation == BinaryOp::Le ? "  seqz " : "  snez ") +
             destination + ", " + source);
        return true;
      }
      if (operation == BinaryOp::Sub && value == 2048) {
        emit("  addi " + destination + ", " + source + ", -2048");
        return true;
      }
      if (operation == BinaryOp::BitAnd || operation == BinaryOp::BitOr ||
          operation == BinaryOp::BitXor || operation == BinaryOp::Eq ||
          operation == BinaryOp::Ne) {
        value = static_cast<std::int32_t>(bits);
      }
    }
    if (!fits_signed_12(value)) {
      return false;
    }
    switch (operation) {
      case BinaryOp::Add:
        if (value != 0) {
          emit("  addi " + destination_reg + ", " + source_reg + ", " +
               std::to_string(value));
        }
        return true;
      case BinaryOp::Sub:
        if (!fits_signed_12(-value)) return false;
        if (value != 0) {
          emit("  addi " + destination_reg + ", " + source_reg + ", " +
               std::to_string(-value));
        }
        return true;
      case BinaryOp::BitAnd:
        emit("  andi " + destination_reg + ", " + source_reg + ", " +
             std::to_string(value));
        return true;
      case BinaryOp::BitOr:
        emit("  ori " + destination_reg + ", " + source_reg + ", " +
             std::to_string(value));
        return true;
      case BinaryOp::BitXor:
        emit("  xori " + destination_reg + ", " + source_reg + ", " +
             std::to_string(value));
        return true;
      case BinaryOp::Shl:
        if (value < 0 || value > 31) return false;
        emit("  slli " + destination_reg + ", " + source_reg + ", " +
             std::to_string(value));
        return true;
      case BinaryOp::Shr:
        if (value < 0 || value > 31) return false;
        emit(std::string(left_type->is_unsigned ? "  srli " : "  srai ") +
             destination_reg + ", " + source_reg + ", " +
             std::to_string(value));
        return true;
      case BinaryOp::Eq:
        emit("  xori " + destination_reg + ", " + source_reg + ", " +
             std::to_string(value));
        emit("  seqz " + destination_reg + ", " + destination_reg);
        return true;
      case BinaryOp::Ne:
        emit("  xori " + destination_reg + ", " + source_reg + ", " +
             std::to_string(value));
        emit("  snez " + destination_reg + ", " + destination_reg);
        return true;
      case BinaryOp::Lt:
        emit(std::string(is_unsigned ? "  sltiu " : "  slti ") +
             destination_reg + ", " + source_reg + ", " +
             std::to_string(value));
        return true;
      case BinaryOp::Ge:
        emit(std::string(is_unsigned ? "  sltiu " : "  slti ") +
             destination_reg + ", " + source_reg + ", " +
             std::to_string(value));
        emit("  xori " + destination_reg + ", " + destination_reg + ", 1");
        return true;
      case BinaryOp::Le:
        if (!fits_signed_12(value + 1)) return false;
        emit(std::string(is_unsigned ? "  sltiu " : "  slti ") +
             destination_reg + ", " + source_reg + ", " +
             std::to_string(value + 1));
        return true;
      case BinaryOp::Gt:
        if (!fits_signed_12(value + 1)) return false;
        emit(std::string(is_unsigned ? "  sltiu " : "  slti ") +
             destination_reg + ", " + source_reg + ", " +
             std::to_string(value + 1));
        emit("  xori " + destination_reg + ", " + destination_reg + ", 1");
        return true;
      default:
        return false;
    }
  }

  void load_into(const TypePtr& type, const std::string& reg,
                 const std::string& base, int offset) {
    switch (type->kind) {
      case TypeKind::Char:
        emit(std::string(type->is_unsigned ? "  lbu " : "  lb ") + reg + ", " +
             std::to_string(offset) + "(" + base + ")");
        return;
      case TypeKind::Short:
        emit(std::string(type->is_unsigned ? "  lhu " : "  lh ") + reg + ", " +
             std::to_string(offset) + "(" + base + ")");
        return;
      case TypeKind::Int:
      case TypeKind::Long:
      case TypeKind::Pointer:
        emit("  lw " + reg + ", " + std::to_string(offset) + "(" + base + ")");
        return;
      default:
        break;
    }
    throw Error("cannot load a value of this type");
  }

  void load_from(const TypePtr& type, const std::string& base, int offset) {
    load_into(type, "a0", base, offset);
  }

  void load_local(const Decl& local, const TypePtr& type,
                  const std::string& reg) {
    const std::string assigned = local_register_name(&local);
    if (!assigned.empty()) {
      emit("  mv " + reg + ", " + assigned);
    } else {
      load_into(type, reg, "s0", local.offset);
    }
  }

  void finish_local_store(const Decl& local, const TypePtr& type,
                          bool need_value) {
    const std::string assigned = local_register_name(&local);
    if (!assigned.empty()) {
      convert_value(type);
      emit("  mv " + assigned + ", a0");
    } else {
      store_to(type, "s0", local.offset);
      convert_result(type, need_value);
    }
  }

  void store_to(const TypePtr& type, const std::string& base, int offset) {
    switch (type->kind) {
      case TypeKind::Char:
        emit("  sb a0, " + std::to_string(offset) + "(" + base + ")");
        return;
      case TypeKind::Short:
        emit("  sh a0, " + std::to_string(offset) + "(" + base + ")");
        return;
      case TypeKind::Int:
      case TypeKind::Long:
      case TypeKind::Pointer:
        emit("  sw a0, " + std::to_string(offset) + "(" + base + ")");
        return;
      default:
        break;
    }
    throw Error("cannot store a value of this type");
  }

  void store_register_to(const TypePtr& type, const std::string& value,
                         const std::string& base, int offset) {
    switch (type->kind) {
      case TypeKind::Char:
        emit("  sb " + value + ", " + std::to_string(offset) + "(" + base +
             ")");
        return;
      case TypeKind::Short:
        emit("  sh " + value + ", " + std::to_string(offset) + "(" + base +
             ")");
        return;
      case TypeKind::Int:
      case TypeKind::Long:
      case TypeKind::Pointer:
        emit("  sw " + value + ", " + std::to_string(offset) + "(" + base +
             ")");
        return;
      default:
        break;
    }
    throw Error("cannot store a value of this type");
  }

  struct FlattenedIndex {
    bool valid = false;
    const Expr* root = nullptr;
    std::int64_t offset = 0;
  };

  static FlattenedIndex flatten_constant_index(const Expr& expression) {
    FlattenedIndex result;
    if (expression.kind != ExprKind::Index) {
      return result;
    }
    std::int64_t total = 0;
    const Expr* current = &expression;
    while (current->kind == ExprKind::Index) {
      std::int64_t value = 0;
      if (!evaluate_constant_expression(*current->rhs, value)) {
        return result;
      }
      const std::int64_t scale =
          static_cast<std::int64_t>(current->type->size);
      if (scale == 0 ||
          value > std::numeric_limits<std::int32_t>::max() / scale ||
          value < std::numeric_limits<std::int32_t>::min() / scale) {
        return result;
      }
      total += value * scale;
      if (total > std::numeric_limits<std::int32_t>::max() ||
          total < std::numeric_limits<std::int32_t>::min()) {
        return result;
      }
      const Expr& base = *current->lhs;
      if (base.kind == ExprKind::Var) {
        result.valid = true;
        result.root = &base;
        result.offset = total;
        return result;
      }
      if (base.kind == ExprKind::Index && base.type->kind == TypeKind::Array) {
        current = &base;
        continue;
      }
      return result;
    }
    return result;
  }

  bool emit_lvalue_base_into(const Expr& root, const std::string& reg) {
    if (root.kind != ExprKind::Var) {
      return false;
    }
    if (root.local != nullptr) {
      if (root.local->type->kind == TypeKind::Array) {
        emit("  addi " + reg + ", s0, " +
             std::to_string(root.local->offset));
        return true;
      }
      const std::string assigned = local_register_name(root.local);
      if (!assigned.empty()) {
        if (assigned != reg) {
          emit("  mv " + reg + ", " + assigned);
        }
        return true;
      }
      load_into(root.local->type, reg, "s0", root.local->offset);
      return true;
    }
    if (root.global != nullptr) {
      emit("  la " + reg + ", " + root.global->decl->name);
      if (root.global->decl->type->kind != TypeKind::Array) {
        load_into(root.global->decl->type, reg, reg, 0);
      }
      return true;
    }
    return false;
  }

  void add_offset_to_register(const std::string& reg, std::int64_t offset) {
    if (offset == 0) {
      return;
    }
    if (fits_signed_12(offset)) {
      emit("  addi " + reg + ", " + reg + ", " +
           std::to_string(offset));
      return;
    }
    emit("  li a0, " + std::to_string(offset));
    emit("  add " + reg + ", " + reg + ", a0");
  }

  bool try_constant_index_load(const Expr& expression) {
    if (!optimizing(OptimizationLevel::O1) ||
        expression.kind != ExprKind::Index || !is_scalar(expression.type)) {
      return false;
    }
    std::int64_t offset = 0;
    if (expression.lhs->kind == ExprKind::Var &&
        constant_byte_offset(*expression.rhs, expression.type->size, offset)) {
      const Expr& base = *expression.lhs;
      if (base.local != nullptr &&
          base.local->type->kind == TypeKind::Array) {
        const std::int64_t total =
            static_cast<std::int64_t>(base.local->offset) + offset;
        if (total < std::numeric_limits<int>::min() ||
            total > std::numeric_limits<int>::max() ||
            !fits_signed_12(total)) {
          return false;
        }
        load_from(expression.type, "s0", static_cast<int>(total));
        return true;
      }
      if (base.global != nullptr &&
          base.global->decl->type->kind == TypeKind::Array &&
          fits_signed_12(offset)) {
        emit("  la a0, " + base.global->decl->name);
        load_into(expression.type, "a0", "a0", static_cast<int>(offset));
        return true;
      }
    }
    const FlattenedIndex flat = flatten_constant_index(expression);
    if (expression.lhs->kind == ExprKind::Var || !flat.valid ||
        !emit_lvalue_base_into(*flat.root, "a1")) {
      return false;
    }
    add_offset_to_register("a1", flat.offset);
    load_into(expression.type, "a0", "a1", 0);
    return true;
  }

  bool try_constant_index_store(const Expr& expression,
                                const Function& function, bool need_value) {
    if (!optimizing(OptimizationLevel::O1) || expression.compound ||
        expression.lhs->kind != ExprKind::Index ||
        !is_scalar(expression.lhs->type)) {
      return false;
    }
    std::int64_t offset = 0;
    const bool constant_target =
        expression.lhs->lhs->kind == ExprKind::Var &&
        constant_byte_offset(*expression.lhs->rhs, expression.lhs->type->size,
                             offset);
    if (constant_target) {
      const Expr& base = *expression.lhs->lhs;
      if (base.local != nullptr &&
          base.local->type->kind == TypeKind::Array) {
        const std::int64_t total =
            static_cast<std::int64_t>(base.local->offset) + offset;
        if (total < std::numeric_limits<int>::min() ||
            total > std::numeric_limits<int>::max() ||
            !fits_signed_12(total)) {
          return false;
        }
        generate_expression(*expression.rhs, function);
        if (!optimizing(OptimizationLevel::O1)) {
          convert_value(expression.lhs->type);
        }
        store_to(expression.lhs->type, "s0", static_cast<int>(total));
        convert_result(expression.lhs->type, need_value);
        return true;
      }
      if (base.global != nullptr &&
          base.global->decl->type->kind == TypeKind::Array &&
          fits_signed_12(offset)) {
        generate_expression(*expression.rhs, function);
        if (!optimizing(OptimizationLevel::O1)) {
          convert_value(expression.lhs->type);
        }
        emit("  la a1, " + base.global->decl->name);
        store_to(expression.lhs->type, "a1", static_cast<int>(offset));
        convert_result(expression.lhs->type, need_value);
        return true;
      }
    }

    const FlattenedIndex flat = flatten_constant_index(*expression.lhs);
    if (expression.lhs->lhs->kind == ExprKind::Var || !flat.valid) {
      return false;
    }
    const std::string rhs_register = simple_register_local(*expression.rhs);
    std::int64_t constant = 0;
    const bool constant_rhs =
        evaluate_constant_expression(*expression.rhs, constant);
    const bool plain_rhs = plain_scalar_read(*expression.rhs);
    if (rhs_register.empty() && !constant_rhs && !plain_rhs) {
      return false;
    }
    if (!emit_lvalue_base_into(*flat.root, "a1")) {
      return false;
    }
    add_offset_to_register("a1", flat.offset);
    if (!rhs_register.empty()) {
      store_register_to(expression.lhs->type, rhs_register, "a1", 0);
      if (need_value) {
        emit("  mv a0, " + rhs_register);
        convert_value(expression.lhs->type);
      }
      return true;
    }
    if (constant_rhs) {
      if (constant == 0) {
        store_register_to(expression.lhs->type, "zero", "a1", 0);
      } else {
        emit("  li a0, " + std::to_string(constant));
        store_register_to(expression.lhs->type, "a0", "a1", 0);
      }
      if (need_value) {
        emit("  li a0, " + std::to_string(constant));
      }
      convert_result(expression.lhs->type, need_value);
      return true;
    }
    load_plain_scalar(*expression.rhs, "a0");
    store_register_to(expression.lhs->type, "a0", "a1", 0);
    if (need_value) {
      convert_value(expression.lhs->type);
    }
    return true;
  }

  void generate_binary(const Expr& expression, const Function& function,
                       bool need_value = true) {
    if (expression.binary == BinaryOp::LogAnd ||
        expression.binary == BinaryOp::LogOr) {
      if (!need_value && optimizing(OptimizationLevel::O1)) {
        const std::string end = new_label();
        emit_branch_condition(expression, function, end, false);
        emit(end + ":");
        return;
      }
      const std::string short_label = new_label();
      const std::string end_label = new_label();
      generate_expression(*expression.lhs, function);
      if (expression.binary == BinaryOp::LogAnd) {
        emit("  beqz a0, " + short_label);
      } else {
        emit("  bnez a0, " + short_label);
      }
      generate_expression(*expression.rhs, function);
      emit("  snez a0, a0");
      emit("  j " + end_label);
      emit(short_label + ":");
      emit(expression.binary == BinaryOp::LogAnd ? "  li a0, 0"
                                                 : "  li a0, 1");
      emit(end_label + ":");
      return;
    }
    if (expression.binary == BinaryOp::Comma) {
      generate_expression(*expression.lhs, function, false);
      generate_expression(*expression.rhs, function, need_value);
      return;
    }
    if (optimizing(OptimizationLevel::O1)) {
      std::int64_t left_value = 0;
      std::int64_t right_value = 0;
      const TypePtr left_type = decay(expression.lhs->type);
      const TypePtr right_type = decay(expression.rhs->type);
      std::int64_t folded = 0;
      if (is_integer(left_type) && is_integer(right_type) &&
          left_type->size == 4 && right_type->size == 4 &&
          evaluate_constant_expression(*expression.lhs, left_value) &&
          evaluate_constant_expression(*expression.rhs, right_value) &&
          fold_binary_constant(expression.binary, left_value, right_value,
                               left_type->is_unsigned ||
                                   right_type->is_unsigned,
                               folded)) {
        if (need_value) {
          emit("  li a0, " + std::to_string(folded));
        }
        return;
      }
    }
    if (!need_value && optimizing(OptimizationLevel::O1)) {
      generate_expression(*expression.lhs, function, false);
      generate_expression(*expression.rhs, function, false);
      return;
    }

    // Reuse identical binary expressions on register locals. Requiring both
    // operands to be register variables excludes loads and side effects.
    if (optimizing(OptimizationLevel::O2)) {
      const Expr& left = *expression.lhs;
      const Expr& right = *expression.rhs;
      if (left.kind == ExprKind::Binary && right.kind == ExprKind::Binary &&
          left.binary == right.binary && is_integer(left.type) &&
          is_integer(left.lhs->type) && is_integer(left.rhs->type) &&
          !simple_register_local(*left.lhs).empty() &&
          !simple_register_local(*left.rhs).empty() &&
          right.lhs->kind == ExprKind::Var && right.rhs->kind == ExprKind::Var &&
          left.lhs->local == right.lhs->local && left.rhs->local == right.rhs->local) {
        generate_expression(left, function);
        apply_binary_impl(expression.binary, "a0", "a0", left.type->is_unsigned, "a0");
        return;
      }
    }
    // Decay at the type level so row addresses from multidimensional
    // subscripts scale by their element size in pointer arithmetic.
    const TypePtr left_type = decay(expression.lhs->type);
    const TypePtr right_type = decay(expression.rhs->type);
    const bool pointer_arith =
        (expression.binary == BinaryOp::Add ||
         expression.binary == BinaryOp::Sub) &&
        is_pointer(left_type);
    bool is_unsigned = left_type->is_unsigned || right_type->is_unsigned;
    if (is_pointer(left_type) || is_pointer(right_type)) {
      is_unsigned = true;
    }
    if (expression.binary == BinaryOp::Shr) {
      is_unsigned = left_type->is_unsigned;
    }
    const std::string left_register = simple_register_local(*expression.lhs);
    const std::string right_register =
        simple_register_local(*expression.rhs);
    const bool pointer_difference =
        expression.binary == BinaryOp::Sub && is_pointer(left_type) &&
        is_pointer(right_type);
    const bool scale_right =
        pointer_arith && is_integer(right_type) &&
        left_type->base->size > 1;

    std::int64_t immediate = 0;
    const bool rhs_constant = optimizing(OptimizationLevel::O1) && is_integer(right_type)
        ? evaluate_constant_expression(*expression.rhs, immediate)
        : constant_int(*expression.rhs, immediate);
    if (!rhs_constant && optimizing(OptimizationLevel::O2) &&
        is_integer(left_type) && is_integer(right_type) &&
        (expression.binary == BinaryOp::Add || expression.binary == BinaryOp::Mul ||
         expression.binary == BinaryOp::BitAnd || expression.binary == BinaryOp::BitOr ||
         expression.binary == BinaryOp::BitXor || expression.binary == BinaryOp::Eq ||
         expression.binary == BinaryOp::Ne) &&
        evaluate_constant_expression(*expression.lhs, immediate)) {
      generate_expression(*expression.rhs, function);
      if (!emit_immediate(expression.binary, immediate, right_type, left_type)) {
        emit("  li a1, " + std::to_string(immediate));
        apply_binary_impl(expression.binary, "a1", "a0", is_unsigned, "a0");
      }
      return;
    }
    if (rhs_constant) {
      if (pointer_arith && is_integer(right_type)) {
        immediate *= static_cast<std::int64_t>(left_type->base->size);
      }
      if (!left_register.empty() &&
          immediate_is_direct(expression.binary, immediate)) {
        emit_immediate(expression.binary, immediate, left_type, right_type,
                       left_register);
        return;
      }
      generate_expression(*expression.lhs, function);
      if (emit_immediate(expression.binary, immediate, left_type,
                         right_type)) {
        return;
      }
      push_a0();
      emit("  li a0, " + std::to_string(immediate));
      pop_to("a1");
    } else {
      if (!left_register.empty() && !right_register.empty() &&
          !scale_right) {
        apply_binary_impl(expression.binary, left_register, right_register,
                          is_unsigned, "a0");
        if (pointer_difference) {
          emit_pointer_difference_scale(left_type->base->size);
        }
        return;
      }
      // A plain scalar variable needs no temporary-stack round trip: load it
      // directly into the operand register next to the value being computed.
      const bool left_plain = optimizing(OptimizationLevel::O1) &&
                              plain_scalar_read(*expression.lhs);
      const bool right_plain = optimizing(OptimizationLevel::O1) &&
                               plain_scalar_read(*expression.rhs);
      if (left_plain && !right_register.empty()) {
        load_plain_scalar(*expression.lhs, "a1");
        if (scale_right) {
          emit("  mv a0, " + right_register);
          emit_scale_a0(left_type->base->size);
          apply_binary_impl(expression.binary, "a1", "a0", is_unsigned,
                            "a0");
        } else {
          apply_binary_impl(expression.binary, "a1", right_register,
                            is_unsigned, "a0");
        }
        if (pointer_difference) {
          emit_pointer_difference_scale(left_type->base->size);
        }
        return;
      }
      if (!left_register.empty() && right_plain) {
        load_plain_scalar(*expression.rhs, "a0");
        if (scale_right) {
          emit_scale_a0(left_type->base->size);
        }
        apply_binary_impl(expression.binary, left_register, "a0",
                          is_unsigned, "a0");
        if (pointer_difference) {
          emit_pointer_difference_scale(left_type->base->size);
        }
        return;
      }
      if (left_plain && right_plain) {
        load_plain_scalar(*expression.rhs, "a0");
        if (scale_right) {
          emit_scale_a0(left_type->base->size);
        }
        load_plain_scalar(*expression.lhs, "a1");
        apply_binary_impl(expression.binary, "a1", "a0", is_unsigned, "a0");
        if (pointer_difference) {
          emit_pointer_difference_scale(left_type->base->size);
        }
        return;
      }
      if (!right_register.empty() && !scale_right) {
        generate_expression(*expression.lhs, function);
        emit("  mv a1, a0");
        apply_binary_impl(expression.binary, "a1", right_register,
                          is_unsigned, "a0");
        if (pointer_difference) {
          emit_pointer_difference_scale(left_type->base->size);
        }
        return;
      }
      if (!left_register.empty()) {
        push_register(left_register);
      } else {
        generate_expression(*expression.lhs, function);
        push_a0();
      }
      generate_expression(*expression.rhs, function);
      if (scale_right) {
        emit_scale_a0(left_type->base->size);
      }
      pop_to("a1");
    }
    if (pointer_difference) {
      emit("  sub a0, a1, a0");
      emit_pointer_difference_scale(left_type->base->size);
      return;
    }
    apply_binary(expression.binary, left_type, right_type, is_unsigned);
  }

  void apply_binary_impl(BinaryOp operation, const std::string& left,
                         const std::string& right, bool is_unsigned,
                         const std::string& destination) {
    switch (operation) {
      case BinaryOp::Add:
        emit("  add " + destination + ", " + left + ", " + right);
        return;
      case BinaryOp::Sub:
        emit("  sub " + destination + ", " + left + ", " + right);
        return;
      case BinaryOp::Mul:
        emit("  mul " + destination + ", " + left + ", " + right);
        return;
      case BinaryOp::Div:
        emit((is_unsigned ? "  divu " : "  div ") + destination + ", " +
             left + ", " + right);
        return;
      case BinaryOp::Mod:
        emit((is_unsigned ? "  remu " : "  rem ") + destination + ", " +
             left + ", " + right);
        return;
      case BinaryOp::Shl:
        emit("  sll " + destination + ", " + left + ", " + right);
        return;
      case BinaryOp::Shr:
        emit((is_unsigned ? "  srl " : "  sra ") + destination + ", " +
             left + ", " + right);
        return;
      case BinaryOp::Lt:
        emit((is_unsigned ? "  sltu " : "  slt ") + destination + ", " +
             left + ", " + right);
        return;
      case BinaryOp::Le:
        emit((is_unsigned ? "  sltu " : "  slt ") + destination + ", " +
             right + ", " + left);
        emit("  xori " + destination + ", " + destination + ", 1");
        return;
      case BinaryOp::Gt:
        emit((is_unsigned ? "  sltu " : "  slt ") + destination + ", " +
             right + ", " + left);
        return;
      case BinaryOp::Ge:
        emit((is_unsigned ? "  sltu " : "  slt ") + destination + ", " +
             left + ", " + right);
        emit("  xori " + destination + ", " + destination + ", 1");
        return;
      case BinaryOp::Eq:
        emit("  sub " + destination + ", " + left + ", " + right);
        emit("  seqz " + destination + ", " + destination);
        return;
      case BinaryOp::Ne:
        emit("  sub " + destination + ", " + left + ", " + right);
        emit("  snez " + destination + ", " + destination);
        return;
      case BinaryOp::BitAnd:
        emit("  and " + destination + ", " + left + ", " + right);
        return;
      case BinaryOp::BitOr:
        emit("  or " + destination + ", " + left + ", " + right);
        return;
      case BinaryOp::BitXor:
        emit("  xor " + destination + ", " + left + ", " + right);
        return;
      case BinaryOp::LogAnd:
      case BinaryOp::LogOr:
      case BinaryOp::Comma:
        break;
    }
    throw Error("internal error: invalid binary operator");
  }

  void apply_binary(BinaryOp operation, const TypePtr& left_type,
                    const TypePtr& right_type, bool is_unsigned) {
    (void)left_type;
    (void)right_type;
    apply_binary_impl(operation, "a1", "a0", is_unsigned, "a0");
  }

  // Codegen keeps persistent locals in t/s registers or frame slots.
  // These argument forms can be emitted straight to aN without using any
  // other argument register, preserving left-to-right evaluation order.
  static bool direct_argument(const Expr& arg) {
    std::int64_t value;
    return evaluate_constant_expression(arg, value) || arg.kind == ExprKind::String ||
           (arg.kind == ExprKind::Var && (arg.local || arg.global)) ||
           (arg.kind == ExprKind::Unary && arg.unary == UnaryOp::Address &&
            arg.lhs->kind == ExprKind::Var && (arg.lhs->local || arg.lhs->global));
  }

  void emit_direct_argument(const Expr& arg, const std::string& reg) {
    std::int64_t value;
    if (evaluate_constant_expression(arg, value)) {
      emit("  li " + reg + ", " + std::to_string(value));
      return;
    }
    if (arg.kind == ExprKind::String) {
      referenced_strings_.insert(arg.name);
      emit("  la " + reg + ", " + arg.name);
      return;
    }
    const bool address = arg.kind == ExprKind::Unary;
    const Expr& var = address ? *arg.lhs : arg;
    const Decl& decl = var.local ? *var.local : *var.global->decl;
    if (address || decl.type->kind == TypeKind::Array) {
      if (var.local) {
        emit("  addi " + reg + ", s0, " + std::to_string(decl.offset));
      } else {
        emit("  la " + reg + ", " + decl.name);
      }
    } else if (var.local) {
      load_local(decl, var.type, reg);
    } else {
      load_plain_scalar(var, reg);
    }
  }

  void generate_call(const Expr& expression, const Function& function) {
    if (expression.args.size() > 8) {
      fail(expression.token,
           "roco_cc currently supports at most eight call arguments");
    }
    if (optimizing(OptimizationLevel::O2) && expression.args.size() > 1 &&
        std::all_of(expression.args.begin() + 1, expression.args.end(),
                    [](const auto& arg) { return direct_argument(*arg); })) {
      generate_expression(*expression.args[0], function);
      for (std::size_t i = 1; i < expression.args.size(); ++i) {
        emit_direct_argument(*expression.args[i], "a" + std::to_string(i));
      }
    } else if (expression.args.size() == 1) {
      generate_expression(*expression.args[0], function);
    } else {
      static const std::vector<std::string> arg_registers = {
          "a0", "a1", "a2", "a3", "a4", "a5", "a6", "a7"};
      const bool direct_constants = optimizing(OptimizationLevel::O1);
      for (const auto& argument : expression.args) {
        std::int64_t value = 0;
        if (direct_constants && constant_int(*argument, value)) {
          continue;
        }
        generate_expression(*argument, function);
        push_a0();
      }
      for (std::size_t i = expression.args.size(); i > 0; --i) {
        std::int64_t value = 0;
        if (direct_constants &&
            constant_int(*expression.args[i - 1], value)) {
          emit("  li " + arg_registers[i - 1] + ", " +
               std::to_string(value));
        } else {
          pop_to(arg_registers[i - 1]);
        }
      }
    }
    spill_temporaries();
    called_.insert(expression.function);
    emit("  call " + expression.function->name);
    reload_temporaries();
  }

  void generate_address(const Expr& expression, const Function& function) {
    switch (expression.kind) {
      case ExprKind::Var:
        if (expression.local != nullptr) {
          emit("  addi a0, s0, " + std::to_string(expression.local->offset));
        } else if (expression.global != nullptr) {
          emit("  la a0, " + expression.global->decl->name);
        } else {
          fail(expression.token, "internal error: unresolved variable");
        }
        return;
      case ExprKind::Unary:
        if (expression.unary == UnaryOp::Dereference) {
          generate_expression(*expression.lhs, function);
          return;
        }
        break;
      case ExprKind::Index: {
        std::int64_t offset = 0;
        if (optimizing(OptimizationLevel::O1) &&
            constant_byte_offset(*expression.rhs, expression.type->size,
                                 offset)) {
          generate_expression(*expression.lhs, function);
          emit_add_to_a0(offset);
          return;
        }
        if (optimizing(OptimizationLevel::O1)) {
          int displacement = 0;
          if (emit_index_address(expression, function, displacement)) {
            emit_add_to_a0(displacement);
            return;
          }
        }
        generate_expression(*expression.lhs, function);
        push_a0();
        generate_expression(*expression.rhs, function);
        emit_scale_a0(expression.type->size);
        pop_to("a1");
        emit("  add a0, a1, a0");
        return;
      }
      default:
        break;
    }
    fail(expression.token, "expression is not an lvalue");
  }

  void load(const TypePtr& type) {
    switch (type->kind) {
      case TypeKind::Char:
        emit(type->is_unsigned ? "  lbu a0, 0(a0)" : "  lb a0, 0(a0)");
        return;
      case TypeKind::Short:
        emit(type->is_unsigned ? "  lhu a0, 0(a0)" : "  lh a0, 0(a0)");
        return;
      case TypeKind::Int:
      case TypeKind::Long:
      case TypeKind::Pointer:
        emit("  lw a0, 0(a0)");
        return;
      case TypeKind::Void:
      case TypeKind::Array:
      case TypeKind::Function:
        break;
    }
    throw Error("cannot load a value of this type");
  }

  void store(const TypePtr& type) {
    switch (type->kind) {
      case TypeKind::Char:
        emit("  sb a0, 0(a1)");
        return;
      case TypeKind::Short:
        emit("  sh a0, 0(a1)");
        return;
      case TypeKind::Int:
      case TypeKind::Long:
      case TypeKind::Pointer:
        emit("  sw a0, 0(a1)");
        return;
      case TypeKind::Void:
      case TypeKind::Array:
      case TypeKind::Function:
        break;
    }
    throw Error("cannot store a value of this type");
  }

  void convert_register(const TypePtr& type, const std::string& reg) {
    if (type->kind == TypeKind::Char) {
      if (type->is_unsigned) {
        emit("  andi " + reg + ", " + reg + ", 255");
      } else {
        emit("  slli " + reg + ", " + reg + ", 24");
        emit("  srai " + reg + ", " + reg + ", 24");
      }
    } else if (type->kind == TypeKind::Short) {
      if (type->is_unsigned) {
        emit("  slli " + reg + ", " + reg + ", 16");
        emit("  srli " + reg + ", " + reg + ", 16");
      } else {
        emit("  slli " + reg + ", " + reg + ", 16");
        emit("  srai " + reg + ", " + reg + ", 16");
      }
    }
  }

  void convert_value(const TypePtr& type) { convert_register(type, "a0"); }

  void convert_result(const TypePtr& type, bool need_value) {
    if (need_value || !optimizing(OptimizationLevel::O1)) {
      convert_value(type);
    }
  }

  std::unordered_set<const Function*> called_;
  std::unordered_set<std::string> referenced_strings_;

  void emit_strings() {
    if (program_.strings.empty()) {
      return;
    }
    emit("  .section .rodata");
    for (const StringLiteral& literal : program_.strings) {
      if (optimizing(OptimizationLevel::O1) &&
          !referenced_strings_.count(literal.label)) continue;
      emit(literal.label + ":");
      std::string line = "  .byte ";
      std::size_t count = 0;
      for (const char character : literal.bytes) {
        const auto byte = static_cast<unsigned char>(character);
        if (count != 0) {
          line += ", ";
        }
        line += std::to_string(static_cast<unsigned int>(byte));
        ++count;
        if (count == 16) {
          emit(line);
          line = "  .byte ";
          count = 0;
        }
      }
      if (count != 0) {
        emit(line);
      }
      emit("  .byte 0");
    }
  }

  std::string static_expression(const Expr& expression) {
    if (expression.kind == ExprKind::Int) {
      return std::to_string(expression.value);
    }
    if (expression.kind == ExprKind::String) {
      referenced_strings_.insert(expression.name);
      return expression.name;
    }
    if (expression.kind == ExprKind::Unary &&
        expression.unary == UnaryOp::Address) {
      const Expr& operand = *expression.lhs;
      if (operand.kind == ExprKind::Var && operand.global != nullptr) {
        return operand.global->decl->name;
      }
      throw Error("unsupported address constant in global initializer");
    }
    if (expression.kind == ExprKind::Cast) {
      return static_expression(*expression.lhs);
    }
    if (expression.kind == ExprKind::Var && expression.global != nullptr) {
      if (expression.global->decl->type->kind == TypeKind::Array) {
        return expression.global->decl->name;
      }
      throw Error("global scalar value is not a link-time constant");
    }
    if (expression.kind == ExprKind::Binary &&
        (expression.binary == BinaryOp::Add ||
         expression.binary == BinaryOp::Sub)) {
      const std::string left = static_expression(*expression.lhs);
      const std::string right = static_expression(*expression.rhs);
      const bool left_symbol = !is_number(left);
      const bool right_symbol = !is_number(right);
      if (left_symbol && !right_symbol) {
        return left + (expression.binary == BinaryOp::Add ? "+" : "-") + right;
      }
      if (!left_symbol && right_symbol &&
          expression.binary == BinaryOp::Add) {
        return right + "+" + left;
      }
      throw Error("unsupported symbol arithmetic in global initializer");
    }
    if (expression.kind == ExprKind::Unary &&
        expression.unary == UnaryOp::Negate &&
        expression.lhs->kind == ExprKind::Int) {
      return std::to_string(-expression.lhs->value);
    }
    throw Error("global initializer is not a link-time constant");
  }

  static bool is_number(const std::string& text) {
    if (text.empty()) {
      return false;
    }
    std::size_t index = 0;
    if (text[0] == '-' || text[0] == '+') {
      index = 1;
    }
    if (index >= text.size()) {
      return false;
    }
    for (; index < text.size(); ++index) {
      if (!std::isdigit(static_cast<unsigned char>(text[index]))) {
        return false;
      }
    }
    return true;
  }

  std::size_t global_alignment(const Decl& declaration,
                               const TypePtr& type) const {
    if (!optimizing(OptimizationLevel::O1) ||
        (type->kind != TypeKind::Array && !declaration.is_volatile)) {
      return type->align;
    }
    const int line = options_.costs.data_cache_line;
    if (line <= 1) {
      return type->align;
    }
    return std::max(type->align, static_cast<std::size_t>(line));
  }

  void emit_globals() {
    for (const auto& global : program_.globals) {
      if (!global->defined || global->decl->type->kind == TypeKind::Function) {
        continue;
      }
      const Decl& declaration = *global->decl;
      const TypePtr& type = declaration.type;
      const bool has_initializer =
          declaration.init != nullptr || !declaration.init_list.empty() ||
          declaration.has_brace_init;
      const std::size_t alignment = global_alignment(declaration, type);
      if (!has_initializer) {
        emit("  .section .bss");
        emit_alignment(alignment);
        if (!global->is_static && !global->is_extern) {
          emit("  .globl " + declaration.name);
        }
        emit(declaration.name + ":");
        emit("  .zero " + std::to_string(type->size));
        continue;
      }

      emit("  .section .data");
      emit_alignment(alignment);
      if (!global->is_static && !global->is_extern) {
        emit("  .globl " + declaration.name);
      }
      emit(declaration.name + ":");

      if (type->kind == TypeKind::Array) {
        if (declaration.init != nullptr) {
          if (declaration.init->kind != ExprKind::String ||
              type->base->kind != TypeKind::Char) {
            throw Error("unsupported array initializer");
          }
          emit_string_array(*declaration.init, type);
        } else {
          emit_array_initializer(declaration, type);
        }
        continue;
      }

      if (declaration.init == nullptr) {
        emit("  .zero " + std::to_string(type->size));
        continue;
      }
      const std::string value = static_expression(*declaration.init);
      emit_value(type, value);
    }
  }

  void emit_alignment(std::size_t alignment) {
    std::size_t exponent = 0;
    std::size_t value = 1;
    while (value < alignment) {
      value *= 2;
      ++exponent;
    }
    emit("  .p2align " + std::to_string(exponent));
  }

  void emit_value(const TypePtr& type, const std::string& value) {
    switch (type->kind) {
      case TypeKind::Char:
        emit("  .byte " + value);
        return;
      case TypeKind::Short:
        emit("  .half " + value);
        return;
      case TypeKind::Int:
      case TypeKind::Long:
      case TypeKind::Pointer:
        emit("  .word " + value);
        return;
      default:
        break;
    }
    throw Error("unsupported global initializer type");
  }

  void emit_string_array(const Expr& string, const TypePtr& type) {
    std::size_t written = 0;
    // The string bytes live in Program::strings under the literal label.
    const StringLiteral* literal = nullptr;
    for (const StringLiteral& candidate : program_.strings) {
      if (candidate.label == string.name) {
        literal = &candidate;
        break;
      }
    }
    if (literal == nullptr) {
      throw Error("internal error: missing string literal");
    }
    for (const char character : literal->bytes) {
      if (written >= type->length) {
        throw Error("initializer string is too long");
      }
      const auto byte = static_cast<unsigned char>(character);
      emit("  .byte " + std::to_string(static_cast<unsigned int>(byte)));
      ++written;
    }
    while (written < type->length) {
      emit("  .byte 0");
      ++written;
    }
  }

  void emit_array_initializer(const Decl& declaration, const TypePtr& type) {
    std::size_t written = 0;
    for (const auto& element : declaration.init_list) {
      if (written >= type->length) {
        throw Error("too many array initializers");
      }
      emit_value(type->base, static_expression(*element));
      ++written;
    }
    while (written < type->length) {
      const std::string zero = "0";
      emit_value(type->base, zero);
      ++written;
    }
  }

  Program program_;
  CompilerOptions options_;
  std::ostringstream output_;
  std::ostringstream body_output_;
  bool emitting_body_ = false;
  std::unordered_set<Function*> reachable_;
  std::vector<TempValue> temp_stack_;
  std::size_t max_temp_words_ = 0;
  std::unordered_map<const Decl*, std::string> argument_registers_;
  int temp_register_base_ = 0;
  int unroll_budget_ = 0;
  LocalRegisterPlan local_registers_;
  std::uint64_t label_counter_ = 0;
  std::string return_label_;
  std::vector<std::string> break_labels_;
  std::vector<std::string> continue_labels_;
};


}  // namespace roco::cc
