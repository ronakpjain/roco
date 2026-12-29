#include "roco/compiler.hpp"
#include "compiler/peephole.hpp"

#include "roco/assembler.hpp"
#include "roco/diagnostic.hpp"

#include <gtest/gtest.h>
#include <string>

namespace {

std::string compile(const std::string& source,
                     roco::OptimizationLevel level = roco::OptimizationLevel::O0) {
  roco::CompilerOptions options;
  options.optimization = level;
  return roco::compile_to_assembly(source, "test.c", options);
}

TEST(CompilerTest, SchedulesIndependentWorkAfterLateResults) {
  roco::CostModel costs;
  for (const std::string producer : {"lw a0, 0(s1)", "mul a0, s1, s2"}) {
    const std::string input = producer + "\nadd a1, a0, a2\naddi a3, a3, 1";
    EXPECT_EQ(roco::cc::peephole_assembly(input, &costs),
              "  " + producer + "\n  addi a3, a3, 1\n  add a1, a0, a2\n");
    auto fast = costs;
    fast.load = fast.multiply = fast.issue;
    EXPECT_EQ(roco::cc::peephole_assembly(input, &fast),
              roco::cc::peephole_assembly(input));
  }
}

TEST(CompilerTest, SchedulerPreservesDependenciesAndBoundaries) {
  roco::CostModel costs;
  for (const std::string tail : {
           "add a3, a1, a4", "add a2, a3, a4", "add a1, a3, a4",
           "add a3, a0, a4", "add a0, a3, a4", "addi sp, sp, 16",
           "lw a3, 0(a4)", "sw a1, 0(a4)\nli a5, 1", "call foo\nli a5, 1",
           ".Lend:\nli a5, 1", "fence\nli a5, 1", "add a3, x10, a4"}) {
    const std::string input = "lw a0, 0(s1)\nadd a1, a0, a2\n" + tail;
    EXPECT_EQ(roco::cc::peephole_assembly(input, &costs),
              roco::cc::peephole_assembly(input)) << tail;
  }
}

TEST(CompilerTest, FoldsConstantBranchesAndPreservesLiveResults) {
  roco::CostModel costs;
  const auto code = roco::cc::peephole_assembly(
      "li a0, 7\nli a1, 7\nbeq a0, a1, .Lok\nli a0, 99\n.Lok:\nret", &costs);
  EXPECT_EQ(code, "  li a0, 7\n.Lok:\n  ret\n");
}

TEST(CompilerTest, FoldsStoreDisplacementsOnlyForDeadBases) {
  roco::CostModel costs;
  const std::string store = "addi a1, a1, 12\nli a0, 8\nsb a0, 0(a1)\n";
  EXPECT_NE(roco::cc::peephole_assembly(store + "ret", &costs).find("12(a1)"),
            std::string::npos);
  EXPECT_NE(roco::cc::peephole_assembly(store + "lw a0, 4(a1)\nret", &costs)
                .find("addi a1, a1, 12"), std::string::npos);
}

TEST(CompilerTest, OverlapsDivisionWithIndependentOrderedWork) {
  roco::CostModel costs;
  const auto code = roco::cc::peephole_assembly(
      "divu a0, a1, a2\nadd a3, a0, a4\naddi a5, a5, 1\nxor a6, a5, a7\n"
      "sub a4, a5, a6\nsw a3, 0(s1)", &costs);
  EXPECT_NE(code.find("addi a5, a5, 1\n  xor a6, a5, a7\n  add a3, a0, a4\n"
                      "  sub a4, a5, a6"), std::string::npos);
}

TEST(CompilerTest, CompilesReturnConstant) {
  const std::string assembly = compile("int main(void) { return 42; }\n");
  EXPECT_NE(assembly.find("main:"), std::string::npos);
  EXPECT_NE(assembly.find("li a0, 42"), std::string::npos);
  EXPECT_NE(assembly.find("ret"), std::string::npos);
}

TEST(CompilerTest, CompilesControlFlowAndFunctions) {
  const std::string source = R"(
    int add(int a, int b) { return a + b; }
    int main(void) {
      int sum = 0;
      for (int i = 0; i < 4; i++) {
        sum += add(i, 1);
      }
      while (sum > 10) {
        sum--;
      }
      if (sum == 10) {
        return 1;
      }
      return 0;
    }
  )";
  const std::string assembly = compile(source);
  EXPECT_NE(assembly.find("add:"), std::string::npos);
  EXPECT_NE(assembly.find("main:"), std::string::npos);
  EXPECT_NE(assembly.find("call add"), std::string::npos);
}

TEST(CompilerTest, CompilesTypesGlobalsArraysAndStrings) {
  const std::string source = R"(
    int value = 0x12345678;
    int folded = 1 + 2 * 3;
    int zero;
    char message[] = "roco";
    short half = 0x1234;
    unsigned char byte = 255;
    int *pointer = &value;
    int table[3] = {1, 2, 3};
    int main(void) {
      int local[4];
      local[0] = (int)sizeof(int);
      if (local[0] != 4) return 3;
      if (table[2] != 3) return 4;
      if (message[0] != 'r') return 5;
      if (half != 0x1234) return 6;
      if (byte != 255) return 7;
      if (*pointer != value) return 8;
      if (sizeof(short) != 2) return 9;
      return 0;
    }
  )";
  const std::string assembly = compile(source);
  EXPECT_NE(assembly.find("message:"), std::string::npos);
  EXPECT_NE(assembly.find(".word 7"), std::string::npos);
  EXPECT_NE(assembly.find("table:"), std::string::npos);
  EXPECT_NE(assembly.find("pointer:"), std::string::npos);
  EXPECT_NE(assembly.find("lh"), std::string::npos);
  EXPECT_NE(assembly.find("lbu"), std::string::npos);
  // The generated assembly must be accepted by the assembler.
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}

TEST(CompilerTest, CompilesCasts) {
  const std::string assembly = compile(R"(
    int value = (int)0x1234;
    int main(void) {
      char c = (char)300;
      unsigned char u = (unsigned char)-1;
      int *p = (int *)&value;
      return (int)c + (int)u + *p;
    }
  )");
  EXPECT_NE(assembly.find(".word 4660"), std::string::npos);
  EXPECT_NE(assembly.find("andi a0, a0, 255"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}

TEST(CompilerTest, CompilesUnaryOperatorsAndShortInt) {
  const std::string assembly = compile(R"(
    int main(void) {
      short int value = 3;
      int a = 1;
      int b = +a;
      int c = ++a;
      int d = a++;
      return b + c + d + value;
    }
  )");
  EXPECT_NE(assembly.find("lh a0"), std::string::npos);
  EXPECT_NE(assembly.find("addi a0, a0, 1"), std::string::npos);
}


TEST(CompilerTest, FoldsNestedConstantsAtO1) {
  const char* source = "int main(void) { return (2 + 3) * 4; }\n";
  const std::string baseline = compile(source);
  const std::string optimized = compile(source, roco::OptimizationLevel::O1);
  EXPECT_NE(optimized.find("li a0, 20"), std::string::npos);
  EXPECT_EQ(baseline.find("li a0, 20"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(optimized, "compiler-output.S"));
}

TEST(CompilerTest, FoldsUnsignedConstantsWith32BitSemantics) {
  const std::string assembly = compile(R"(
    unsigned int wrap = 0xffffffffu + 1u;
    unsigned int half = 0xffffffffu / 2u;
    int compare = 0xffffffffu > 1u;
    int trunc = -7 / 2;
  )");
  EXPECT_NE(assembly.find(".word 0"), std::string::npos);
  EXPECT_NE(assembly.find(".word 2147483647"), std::string::npos);
  EXPECT_NE(assembly.find(".word 1"), std::string::npos);
  EXPECT_NE(assembly.find(".word -3"), std::string::npos);
}

TEST(CompilerTest, FoldsConstantConditionalsAtO1) {
  const std::string assembly = compile(R"(
    int main(void) {
      int value = 1;
      int dead = 0 ? (value = 2) : 3;
      return value + dead;
    }
  )", roco::OptimizationLevel::O1);
  EXPECT_NE(assembly.find("li a0, 3"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}


TEST(CompilerTest, LowersConditionsToDirectBranchesAtO1) {
  const char* source = R"(
    int test(int x, int y) {
      if (x < y) return 1;
      return 0;
    }
    int unsigned_test(unsigned int x) {
      if (x < 5u) return 1;
      return 0;
    }
  )";
  const std::string optimized = compile(source, roco::OptimizationLevel::O1);
  EXPECT_NE(optimized.find("bge a0, a1"), std::string::npos);
  EXPECT_NE(optimized.find("bgeu a0, a1"), std::string::npos);
  EXPECT_EQ(optimized.find("slt a0, a1, a0"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(optimized, "compiler-output.S"));
}

TEST(CompilerTest, RemovesConstantConditionalBranchesAtO1) {
  const char* source = R"(
    int main(void) {
      if (1 > 2) return 12345;
      return 6789;
    }
  )";
  const std::string baseline = compile(source);
  const std::string optimized = compile(source, roco::OptimizationLevel::O1);
  EXPECT_NE(baseline.find("li a0, 12345"), std::string::npos);
  EXPECT_EQ(optimized.find("li a0, 12345"), std::string::npos);
  EXPECT_NE(optimized.find("li a0, 6789"), std::string::npos);
}

TEST(CompilerTest, ShortCircuitsLogicalConditionsAtO1) {
  const std::string assembly = compile(R"(
    int both(int x, int y) {
      if (x != 0 && y != 0) return 7;
      return 0;
    }
  )", roco::OptimizationLevel::O1);
  EXPECT_EQ(assembly.find("snez a0, a0"), std::string::npos);
  EXPECT_NE(assembly.find("beq a0, zero"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}


TEST(CompilerTest, ScalesIndexesWithShiftsAtO1) {
  const std::string assembly = compile(R"(
    int get(int *p, int index) { return p[index]; }
    void put(int *p, int index, int value) { p[index] = value; }
  )", roco::OptimizationLevel::O1);
  EXPECT_NE(assembly.find("slli a0, a1, 2"), std::string::npos);
  EXPECT_EQ(assembly.find("li a1, 4\n  mul a0, a0, a1"),
            std::string::npos);
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}

TEST(CompilerTest, FoldsConstantIndexesIntoLoadsAtO1) {
  const std::string assembly = compile(R"(
    int table[4];
    int get(int *p) { return p[3]; }
    int global(void) { return table[2]; }
    int local(void) {
      int values[4];
      return values[2];
    }
    int distance(int *p, int *q) { return p - q; }
  )", roco::OptimizationLevel::O1);
  EXPECT_NE(assembly.find("lw a0, 12(a0)"), std::string::npos);
  EXPECT_NE(assembly.find("la a0, table\n  lw a0, 8(a0)"),
            std::string::npos);
  EXPECT_NE(assembly.find("lw a0, -8(s0)"), std::string::npos);
  EXPECT_NE(assembly.find("srai a0, a0, 2"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}


TEST(CompilerTest, PassesMultidimensionalRowsByAddress) {
  const std::string source = R"(
    static char names[4][24];
    void put(char *p);
    void pass(unsigned i) { put(names[i]); }
    char *row(unsigned i) { return names[i]; }
    char *next(unsigned i) { return names[i] + 1; }
  )";
  const std::string assembly = compile(source);
  // Rows scale by their 24-byte size, and a row address is never loaded.
  EXPECT_NE(assembly.find("li a1, 24"), std::string::npos);
  EXPECT_EQ(assembly.find("lw a0, 0(a0)"), std::string::npos);
  EXPECT_EQ(assembly.find("lb a0, 0(a0)"), std::string::npos);
  EXPECT_NE(assembly.find("call put"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}

TEST(CompilerTest, IndexesMultidimensionalArraysByRow) {
  const std::string source = R"(
    static unsigned counts[3][8];
    unsigned get(unsigned i, unsigned j) { return counts[i][j]; }
    void set(unsigned i, unsigned j, unsigned value) { counts[i][j] = value; }
  )";
  const std::string assembly = compile(source);
  // Rows scale by 32 bytes, elements load and store as words.
  EXPECT_NE(assembly.find("li a1, 32"), std::string::npos);
  EXPECT_NE(assembly.find("lw a0, 0(a0)"), std::string::npos);
  EXPECT_NE(assembly.find("sw a0, 0(a1)"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}

TEST(CompilerTest, AllocatesHotLocalsToCalleeSavedRegisters) {
  const char* source = R"(
    int sum(int n) {
      int total = 0;
      for (int i = 0; i < n; i++) total += i;
      return total;
    }
  )";
  const std::string baseline = compile(source);
  EXPECT_NE(baseline.find("lw a0, -"), std::string::npos);
  EXPECT_EQ(baseline.find("s2"), std::string::npos);

  const std::string optimized =
      compile(source, roco::OptimizationLevel::O1);
  EXPECT_NE(optimized.find("sw s2, 0(sp)"), std::string::npos);
  EXPECT_NE(optimized.find("lw s2, 0(sp)"), std::string::npos);
  EXPECT_EQ(optimized.find("sw s0,"), std::string::npos);
  EXPECT_NE(optimized.find("bge s"), std::string::npos);
  EXPECT_NE(optimized.find("add s"), std::string::npos);
  EXPECT_EQ(optimized.find("lw a0, -"), std::string::npos);
  EXPECT_EQ(optimized.find("sw a0, -"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(optimized, "compiler-output.S"));
}

TEST(CompilerTest, KeepsAddressTakenLocalsInMemory) {
  const std::string assembly = compile(R"(
    int read(int value) {
      int *pointer = &value;
      return *pointer;
    }
  )", roco::OptimizationLevel::O1);
  EXPECT_NE(assembly.find("sw a0, -4(s0)"), std::string::npos);
  EXPECT_NE(assembly.find("addi a0, s0, -4"), std::string::npos);
  EXPECT_EQ(assembly.find("s2"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}

TEST(CompilerTest, OperatesDirectlyOnRegisterLocals) {
  const std::string assembly = compile(R"(
    int quad(int scale) {
      int value = scale;
      return value + value + value + value;
    }
    char bump(char input) {
      char value = input;
      value++;
      value += 1;
      return value;
    }
  )", roco::OptimizationLevel::O1);
  EXPECT_NE(assembly.find("add a0, a0, s2"), std::string::npos);
  EXPECT_NE(assembly.find("addi s2, s2, 1"), std::string::npos);
  EXPECT_NE(assembly.find("srai s2, s2, 24"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}

TEST(CompilerTest, KeepsVolatileLocalsInMemory) {
  const std::string assembly = compile(R"(
    int read(volatile int value) { return value + value + value; }
  )", roco::OptimizationLevel::O1);
  EXPECT_NE(assembly.find("lw a0, -4(s0)"), std::string::npos);
  EXPECT_EQ(assembly.find("s2"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}

TEST(CompilerTest, AlignsSharedGlobalsToTheCacheLine) {
  const char* source = R"(
    volatile int flag;
    int table[2];
    int scalar;
  )";
  const std::string baseline = compile(source);
  EXPECT_EQ(baseline.find(".p2align 5"), std::string::npos);

  const std::string aligned =
      compile(source, roco::OptimizationLevel::O1);
  EXPECT_NE(aligned.find(".p2align 5\n  .globl flag"), std::string::npos);
  EXPECT_NE(aligned.find(".p2align 5\n  .globl table"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(aligned, "compiler-output.S"));
}

TEST(CompilerTest, OmitsReturnAddressSaveInLeafFunctions) {
  const std::string assembly = compile(R"(
    int leaf(int value) { return value + 1; }
  )");
  EXPECT_EQ(assembly.find("sw ra"), std::string::npos);
  EXPECT_EQ(assembly.find("lw ra"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}

TEST(CompilerTest, StoresDiscardedRegisterAssignmentsDirectly) {
  const std::string assembly = compile(R"(
    int choose(void) {
      int value = 0;
      value = 1;
      value = 2;
      return value + value + value;
    }
  )", roco::OptimizationLevel::O1);
  EXPECT_NE(assembly.find("li s2, 2"), std::string::npos);
  EXPECT_EQ(assembly.find("li a0, 2\n  mv s2, a0"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}

TEST(CompilerTest, DropsDeadExpressionResultsAtO1) {
  const char* decrement = "int f(int x) { while (x) x--; return x; }\n";
  const char* discard = "int f(int x, int y) { x + y; return x; }\n";
  const char* postfix = "int f(int x) { int old = x++; return old + x; }\n";

  const std::string baseline = compile(decrement);
  const std::string optimized =
      compile(decrement, roco::OptimizationLevel::O1);
  EXPECT_NE(baseline.find("mv a2, a0"), std::string::npos);
  EXPECT_EQ(optimized.find("mv a2, a0"), std::string::npos);

  const std::string discard_baseline = compile(discard);
  const std::string discard_optimized =
      compile(discard, roco::OptimizationLevel::O1);
  EXPECT_NE(discard_baseline.find("add a0, a1, a0"), std::string::npos);
  EXPECT_EQ(discard_optimized.find("add a0, a1, a0"), std::string::npos);

  const std::string postfix_optimized =
      compile(postfix, roco::OptimizationLevel::O1);
  EXPECT_NE(postfix_optimized.find("sw a0, -8(s0)"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(optimized, "compiler-output.S"));
  EXPECT_NO_THROW(roco::assemble(discard_optimized, "compiler-output.S"));
  EXPECT_NO_THROW(roco::assemble(postfix_optimized, "compiler-output.S"));
}


TEST(CompilerTest, StrengthReducesConstantsAtO2) {
  const char* source = R"(
    int multiply(int x) { return x * 11; }
    int divide(int x) { return x / 4; }
    int remainder(int x) { return x % 4; }
    unsigned int udivide(unsigned int x) { return x / 8u; }
    unsigned int uremainder(unsigned int x) { return x % 8u; }
  )";
  const std::string baseline = compile(source, roco::OptimizationLevel::O1);
  const std::string optimized = compile(source, roco::OptimizationLevel::O2);
  EXPECT_NE(baseline.find("mul a0, "), std::string::npos);
  EXPECT_EQ(optimized.find("mul a0, "), std::string::npos);
  EXPECT_EQ(optimized.find("div a0, "), std::string::npos);
  EXPECT_EQ(optimized.find("rem a0, "), std::string::npos);
  EXPECT_NE(optimized.find("srai a1, a0, 31"), std::string::npos);
  EXPECT_NE(optimized.find("andi a0, a0, 3"), std::string::npos);
  EXPECT_NE(optimized.find("srli a0, a0, 3"), std::string::npos);
  EXPECT_NE(optimized.find("andi a0, a0, 7"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(optimized, "compiler-output.S"));
}

TEST(CompilerTest, UsesCostModelToChooseInstructionSequences) {
  const char* source = "int f(int x) { return (x * 11) + (x / 4); }\n";
  roco::CompilerOptions options;
  options.optimization = roco::OptimizationLevel::O2;

  options.costs.multiply = 1;
  options.costs.divide = 1;
  const std::string cheap =
      roco::compile_to_assembly(source, "cost.c", options);
  EXPECT_NE(cheap.find("mul a0, "), std::string::npos);
  EXPECT_NE(cheap.find("div a0, "), std::string::npos);

  options.costs.multiply = 2;
  options.costs.divide = 20;
  const std::string expensive =
      roco::compile_to_assembly(source, "cost.c", options);
  EXPECT_EQ(expensive.find("mul a0, "), std::string::npos);
  EXPECT_EQ(expensive.find("div a0, "), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(expensive, "compiler-output.S"));
}


TEST(CompilerTest, UsesCostModelForAddressScaling) {
  const char* source = "int row(int a[][12], int i) { return a[i][0]; }\n";
  roco::CompilerOptions options;
  options.optimization = roco::OptimizationLevel::O2;

  // The direct scale fallback is `li` + `mul`, not the temporary-stack
  // fallback used by a general binary expression. At the default costs it
  // ties the three-instruction shift/add sequence, so `mul` remains.
  const std::string tied = roco::compile_to_assembly(source, "scale.c", options);
  EXPECT_NE(tied.find("mul a0, a0, a1"), std::string::npos);

  options.costs.multiply = 3;
  const std::string strengthened =
      roco::compile_to_assembly(source, "scale.c", options);
  EXPECT_EQ(strengthened.find("mul a0, a0, a1"), std::string::npos);
  EXPECT_NE(strengthened.find("slli"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(strengthened, "compiler-output.S"));

  // A general constant multiply has the two temporary moves in its fallback,
  // so the same constant already prefers shifts at the default multiply cost.
  options.costs.multiply = 2;
  const std::string generic = roco::compile_to_assembly(
      "int times(int x) { return x * 12; }\n", "scale.c", options);
  EXPECT_EQ(generic.find("mul a0, a1, a0"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(generic, "compiler-output.S"));
}

TEST(CompilerTest, UsesCostModelForPointerDifferences) {
  const char* source =
      "int distance(int *a, int *b) { return a - b; }\n";
  roco::CompilerOptions options;
  options.optimization = roco::OptimizationLevel::O2;

  const std::string shifted =
      roco::compile_to_assembly(source, "pointer.c", options);
  EXPECT_NE(shifted.find("srai a0, a0, 2"), std::string::npos);
  EXPECT_EQ(shifted.find("div a0, a0, a1"), std::string::npos);

  options.costs.shift = 100;
  options.costs.divide = 1;
  const std::string divided =
      roco::compile_to_assembly(source, "pointer.c", options);
  EXPECT_NE(divided.find("div a0, a0, a1"), std::string::npos);
  EXPECT_EQ(divided.find("srai a0, a0, 2"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(divided, "compiler-output.S"));
}

TEST(CompilerTest, MaterializesConstantCallArgumentsDirectlyAtO1) {
  const char* source = R"(
    int add(int a, int b) { return a + b; }
    int main(void) { return add(4, 5); }
  )";
  const std::string baseline = compile(source);
  const std::string optimized = compile(source, roco::OptimizationLevel::O1);
  EXPECT_NE(baseline.find("mv t1, a0"), std::string::npos);
  EXPECT_EQ(optimized.find("mv t1, a0"), std::string::npos);
  EXPECT_NE(optimized.find("li a0, 4"), std::string::npos);
  EXPECT_NE(optimized.find("li a1, 5"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(optimized, "compiler-output.S"));
}


TEST(CompilerTest, CanonicalizesConstantsToTheRightAtO1) {
  const char* source = R"(
    int multiply(int x) { return 3 * x; }
    int compare(int x) {
      if (5 > x) return 1;
      return 0;
    }
  )";
  const std::string optimized = compile(source, roco::OptimizationLevel::O1);
  EXPECT_NE(optimized.find("li a1, 5\n  bge a0, a1"),
            std::string::npos);
  const std::string strengthened =
      compile(source, roco::OptimizationLevel::O2);
  EXPECT_EQ(strengthened.find("mul a0, a1, a0"), std::string::npos);
  EXPECT_NE(strengthened.find("slli a1, a0, 1"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(strengthened, "compiler-output.S"));
}


TEST(CompilerTest, AppliesImmediateCompoundAssignmentsAtO1) {
  const char* source = R"(
    int add(int x) { x += 1; return x; }
    int scale(int x) { x *= 3; return x; }
    int divide(int x) { x /= 4; return x; }
  )";
  const std::string optimized = compile(source, roco::OptimizationLevel::O1);
  EXPECT_NE(optimized.find("addi t0, a0, 1"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(optimized, "compiler-output.S"));

  const std::string strengthened =
      compile(source, roco::OptimizationLevel::O2);
  EXPECT_EQ(strengthened.find("mul a0, a1, a0"), std::string::npos);
  EXPECT_EQ(strengthened.find("div a0, a1, a0"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(strengthened, "compiler-output.S"));
}

TEST(CompilerTest, AutoVectorizesRestrictAddLoopAtO2) {
  const char* source = R"(
    void add(int *restrict d, const int *restrict x, const int *restrict y,
             unsigned n) {
      for (unsigned i = 0; i < n; i++) d[i] = x[i] + y[i];
    }
  )";
  const std::string scalar = compile(source, roco::OptimizationLevel::O1);
  const std::string vectorized = compile(source, roco::OptimizationLevel::O2);
  EXPECT_EQ(scalar.find("vsetvli"), std::string::npos);
  EXPECT_NE(vectorized.find("vsetvli a5, a4, e32, m1, ta, ma"),
            std::string::npos);
  EXPECT_NE(vectorized.find("vle32.v v1"), std::string::npos);
  EXPECT_NE(vectorized.find("vle32.v v2"), std::string::npos);
  EXPECT_NE(vectorized.find("vadd.vv v3, v1, v2"), std::string::npos);
  EXPECT_NE(vectorized.find("vse32.v v3"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(vectorized, "compiler-output.S"));
}

TEST(CompilerTest, AdvancesIndependentDotProductPointers) {
  const auto code = compile(R"(
    int dot(int *p, int *q, int n) {
      int sum = 0;
      for (int i = 0; i < n; i++) sum += p[i] * q[i];
      return sum;
    }
  )", roco::OptimizationLevel::O2);
  EXPECT_NE(code.find("mul a4, a4, a5"), std::string::npos);
  EXPECT_EQ(code.find("slli"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(code, "dot.S"));
}

TEST(CompilerTest, ReusesDisjointLoopRegistersOnly) {
  const auto code = compile(R"(
    int f(int n) {
      int sum = 0;
      for (int i=0; i<n; ++i) sum += i;
      for (int j=0; j<n; ++j) sum -= j;
      return sum;
    }
  )", roco::OptimizationLevel::O1);
  EXPECT_NE(code.find("sw s3,"), std::string::npos);
  EXPECT_EQ(code.find("sw s4,"), std::string::npos);
}

TEST(CompilerTest, KeepsLeafLoopLocalsOffStack) {
  const auto code = compile("int f(int n){int s=0; while(n>0) s+=n--; return s;}",
                            roco::OptimizationLevel::O2);
  EXPECT_EQ(code.find("sp,"), std::string::npos);
  EXPECT_NE(code.find("add "), std::string::npos);
}

TEST(CompilerTest, RemovesFoldedCallsAndInlinedStaticBodies) {
  const auto code = compile(R"(
    int slow(void);
    static int inc(int x) { return x + 1; }
    int f(int x) { if (2 * 3 == 7) return slow(); return inc(x); }
  )", roco::OptimizationLevel::O2);
  EXPECT_EQ(code.find("inc:"), std::string::npos);
  EXPECT_EQ(code.find("call "), std::string::npos);
  EXPECT_EQ(code.find("sw ra"), std::string::npos);
}

TEST(CompilerTest, FoldsIndexAndCommutedMask) {
  const auto code = compile("int f(int *p){return (128-1) & p[1+2];}",
                            roco::OptimizationLevel::O2);
  EXPECT_NE(code.find("12("), std::string::npos);
  EXPECT_NE(code.find("andi "), std::string::npos);
}

TEST(CompilerTest, ReusesPureProductsOnly) {
  const auto code = compile("int f(int x,int y){return x*y+x*y;}",
                            roco::OptimizationLevel::O2);
  EXPECT_NE(code.find("mul "), std::string::npos);
  EXPECT_EQ(code.find("mul "), code.rfind("mul "));
  const auto other = compile("int f(int x,int y,int z){return x*y+x*z;}",
                             roco::OptimizationLevel::O2);
  EXPECT_NE(other.find("mul "), other.rfind("mul "));
}

TEST(CompilerTest, DoesNotUnrollAnUnsignedWrappingLoop) {
  const auto code = compile(R"(
    unsigned f(void) {
      unsigned sum = 0;
      for (unsigned i = 0xfffffffeu; i <= 0xffffffffu; i++) sum += i;
      return sum;
    }
  )", roco::OptimizationLevel::O2);
  EXPECT_NE(code.find("bgeu "), std::string::npos);
}

TEST(CompilerTest, PreservesAliasesAndJumpTargetsDuringCleanup) {
  const auto code = roco::cc::peephole_assembly(
      "mv t6, a0\nj .Luse\nli a0, 44\n.Luse:\nadd a0, x31, a1\nret");
  EXPECT_NE(code.find("mv t6, a0"), std::string::npos);
  EXPECT_EQ(code.find("44"), std::string::npos);
  EXPECT_NE(code.find(".Luse:"), std::string::npos);
}

TEST(CompilerTest, PoolsLiteralsAndKeepsWritableArraysSeparate) {
  const auto code = compile(R"(
    char text[4] = "abc";
    char *p = "xyz";
    char *f(void) { return "xyz"; }
  )", roco::OptimizationLevel::O2);
  EXPECT_EQ(code.find(".LC0:"), std::string::npos);
  EXPECT_NE(code.find(".LC1:"), std::string::npos);
  EXPECT_EQ(code.find(".LC2:"), std::string::npos);
  EXPECT_NE(code.find("text:"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(code, "pool.S"));
}

TEST(CompilerTest, UsesPairedRelocationsForScalarLoad) {
  const auto code = compile("int x; int f(void) { return x; }",
                            roco::OptimizationLevel::O2);
  EXPECT_NE(code.find("%pcrel_hi(x)"), std::string::npos);
  EXPECT_NE(code.find("%pcrel_lo(.Lload"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(code, "load.S"));
}

TEST(CompilerTest, VectorizesRestrictIntegerOperations) {
  for (const auto& [op, instruction] :
       {std::pair{"-", "vsub.vv"}, {"&", "vand.vv"}, {"|", "vor.vv"}, {"^", "vxor.vv"}}) {
    const auto code = compile(std::string(
        "void f(int *restrict d, int *restrict a, int *restrict b, int n) {"
        "for (int i=0; i<n; i++) d[i] = a[i] ") + op + " b[i]; }",
        roco::OptimizationLevel::O2);
    EXPECT_NE(code.find(instruction), std::string::npos);
    EXPECT_NE(code.find("bnez a4,"), std::string::npos);
    EXPECT_NO_THROW(roco::assemble(code, "vector.S"));
  }
}

TEST(CompilerTest, AutoVectorizesReductionLoopAtO2) {
  const char* source = R"(
    int sum(const int *values, unsigned n) {
      int total = 0;
      for (unsigned i = 0; i < n; i++) total += values[i];
      return total;
    }
  )";
  const std::string scalar = compile(source, roco::OptimizationLevel::O1);
  const std::string vectorized = compile(source, roco::OptimizationLevel::O2);
  EXPECT_EQ(scalar.find("vredsum.vs"), std::string::npos);
  EXPECT_NE(vectorized.find("vredsum.vs v2, v1, v0"), std::string::npos);
  EXPECT_NE(vectorized.find("vle32.v v1"), std::string::npos);
  EXPECT_NE(vectorized.find("vmv.x.s a0, v2"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(vectorized, "compiler-output.S"));
}

TEST(CompilerTest, KeepsElementwiseAddScalarWithoutRestrict) {
  const char* source = R"(
    void add(int *d, const int *x, const int *y, unsigned n) {
      for (unsigned i = 0; i < n; i++) d[i] = x[i] + y[i];
    }
  )";
  const std::string assembly = compile(source, roco::OptimizationLevel::O2);
  EXPECT_EQ(assembly.find("vsetvli"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}

TEST(CompilerTest, ChecksSignedVectorLoopBounds) {
  const char* source = R"(
    int sum(const int *values, int n) {
      int total = 0;
      for (int i = 0; i < n; i++) total += values[i];
      return total;
    }
  )";
  const std::string assembly = compile(source, roco::OptimizationLevel::O2);
  EXPECT_NE(assembly.find("blez "), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}

TEST(CompilerTest, UnrollsSmallConstantLoopsAtO2) {
  const char* source = R"(
    int f(void) {
      int values[4];
      for (int i = 0; i < 4; i++) values[i] = i + 1;
      return values[0] + values[3];
    }
  )";
  const std::string scalar = compile(source, roco::OptimizationLevel::O1);
  const std::string unrolled = compile(source, roco::OptimizationLevel::O2);
  EXPECT_NE(scalar.find("bge"), std::string::npos);
  EXPECT_EQ(unrolled.find("bge"), std::string::npos);
  EXPECT_EQ(unrolled.find("blt"), std::string::npos);
  EXPECT_NE(unrolled.find("sw a0, -16(s0)"), std::string::npos);
  EXPECT_NE(unrolled.find("sw a0, -12(s0)"), std::string::npos);
  EXPECT_NE(unrolled.find("sw a0, -8(s0)"), std::string::npos);
  EXPECT_NE(unrolled.find("sw a0, -4(s0)"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(unrolled, "compiler-output.S"));
}

TEST(CompilerTest, FoldsNestedConstantIndexes) {
  const char* source = R"(
    static int table[2][3];
    int read(void) { return table[1][2]; }
    int write(void) { table[1][2] = 7; return table[1][2]; }
  )";
  const std::string assembly = compile(source, roco::OptimizationLevel::O1);
  EXPECT_NE(assembly.find("la a1, table\n  addi a1, a1, 20"),
            std::string::npos);
  EXPECT_NE(assembly.find("sw a0, 0(a1)"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}

TEST(CompilerTest, InlinesPureLeafCallsAtO2) {
  const char* source = R"(
    int twice(int x) { return x + x; }
    int apply(int y) { return twice(y) + 1; }
  )";
  const std::string scalar = compile(source, roco::OptimizationLevel::O1);
  const std::string inlined = compile(source, roco::OptimizationLevel::O2);
  EXPECT_NE(scalar.find("call twice"), std::string::npos);
  EXPECT_EQ(inlined.find("call twice"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(inlined, "compiler-output.S"));
}

TEST(CompilerTest, KeepsCallsWithSideEffectingArguments) {
  const char* source = R"(
    int twice(int x) { return x + x; }
    int apply(void) { int y = 1; return twice(y++); }
  )";
  const std::string assembly = compile(source, roco::OptimizationLevel::O2);
  EXPECT_NE(assembly.find("call twice"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}

TEST(CompilerTest, PreservesVolatileStoreLoadPairs) {
  const std::string assembly = compile(R"(
    int f(void) {
      volatile int value = 0;
      value = 1;
      return value;
    }
  )", roco::OptimizationLevel::O2);
  EXPECT_NE(assembly.find("sw a0, -4(s0)"), std::string::npos);
  EXPECT_NE(assembly.find("lw a0, -4(s0)"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}

TEST(CompilerTest, KeepsVolatileVectorBasesScalar) {
  const std::string assembly = compile(R"(
    int sum(volatile const int *values, unsigned n) {
      int total = 0;
      for (unsigned i = 0; i < n; i++) total += values[i];
      return total;
    }
  )", roco::OptimizationLevel::O2);
  EXPECT_EQ(assembly.find("vsetvli"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}

TEST(CompilerTest, ReportsUnsupportedConstructs) {
  EXPECT_THROW(compile("#include <stdio.h>\n"), roco::Error);
  EXPECT_THROW(compile("struct point { int x; };\n"), roco::Error);
  EXPECT_THROW(compile("int main(void) { return missing; }\n"), roco::Error);
  EXPECT_THROW(
      compile("int main(void) { char text[4] = \"roco\"; return 0; }\n"),
      roco::Error);
  EXPECT_THROW(compile("int f(int x, ...) { return x; }\n"), roco::Error);
}

}  // namespace

TEST(CompilerTest, PreprocessesMacrosAndConditionals) {
  const std::string assembly = compile(R"(
    #define BASE 7
    #define ADD(a, b) ((a) + (b))
    #if defined(BASE) && BASE == 7
    int value = ADD(BASE, 1);
    #else
    #error BASE is missing
    #endif
    int main(void) {
      return value;
    }
  )");
  EXPECT_NE(assembly.find(".word 8"), std::string::npos);
  EXPECT_NE(assembly.find("main:"), std::string::npos);
}

TEST(CompilerTest, SupportsTypedefsIncludesAndAttributes) {
  const std::string assembly = compile(R"(
    #include <stdint.h>
    typedef uint32_t word;
    __attribute__((noinline)) static word identity(word value) {
      return value;
    }
    int main(void) {
      word value = (word)-1;
      return (int)(identity(value) & 1u);
    }
  )");
  EXPECT_NE(assembly.find("identity:"), std::string::npos);
  EXPECT_NE(assembly.find("main:"), std::string::npos);
  EXPECT_NO_THROW(roco::assemble(assembly, "compiler-output.S"));
}

TEST(CompilerTest, RemovesUnusedStaticFunctions) {
  const std::string assembly = compile(R"(
    static int unused(void) { return 7; }
    static int used(void) { return 3; }
    int main(void) { return used(); }
  )");
  EXPECT_EQ(assembly.find("unused:"), std::string::npos);
  EXPECT_NE(assembly.find("used:"), std::string::npos);
  EXPECT_NE(assembly.find("call used"), std::string::npos);
}

TEST(CompilerTest, UsesImmediateAndDirectLocalForms) {
  const std::string assembly = compile(R"(
    int add_seven(int value) { return value + 7; }
    int bump(void) {
      int value = 1;
      value++;
      return value;
    }
  )");
  EXPECT_NE(assembly.find("addi a0, a0, 7"), std::string::npos);
  EXPECT_NE(assembly.find("sw a0,"), std::string::npos);
  EXPECT_EQ(assembly.find("mv t0, a0\n  lw a0"), std::string::npos);
}
