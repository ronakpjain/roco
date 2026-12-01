/// @file roco_cpu_amo.sv
/// @brief RV32A atomic read-modify-write operation selection.
///
/// @details
/// Computes the value written by AMOADD, AMOSWAP, AMOXOR, AMOOR, AMOAND,
/// AMOMIN, AMOMAX, AMOMINU, and AMOMAXU from the old memory word and the
/// rs2 operand. Compare-and-swap MIN/MAX share one signed/unsigned
/// comparator whose direction is selected by the AMO operation bits.
///
/// @note The old word is sampled from the cache when the operand-read phase
/// completes; this block is purely combinational. LR and SC use the
/// reservation path instead and do not pass through this module.
///
/// @see roco_cpu_mem_stage
/// @see roco_cpu_addsub

`default_nettype none

/// @brief Combinational AMO write-data generator.
///
/// @details
/// AMOADD uses the byte carry-select adder. The remaining operations are
/// bitwise or compare-select functions, so they do not add a carry chain to
/// the MEM path.
module roco_cpu_amo (
  input logic [4:0] op,  ///< `instr[31:27]` AMO operation selector.
  input logic [31:0] old_word,  ///< Value read from memory.
  input logic [31:0] operand,  ///< rs2 value.
  output logic [31:0] result  ///< Value to write back to memory.
);

  logic [31:0] sum;
  logic [3:0] amo_lt;
  logic [3:1] amo_eq;
  logic amo_unsigned_lt, amo_less;

  roco_cpu_addsub u_add (
      .a(old_word),
      .b(operand),
      .subtract(1'b0),
      .result(sum)
  );

  for (genvar b = 0; b < 4; b = b + 1) begin : g_amo_lt
    assign amo_lt[b] = old_word[8*b+:8] < operand[8*b+:8];
  end
  for (genvar b = 1; b < 4; b = b + 1) begin : g_amo_eq
    assign amo_eq[b] = old_word[8*b+:8] == operand[8*b+:8];
  end
  assign amo_unsigned_lt = amo_lt[3] || (amo_eq[3] && amo_lt[2]) ||
                           (amo_eq[3] && amo_eq[2] && amo_lt[1]) ||
                           (amo_eq[3] && amo_eq[2] && amo_eq[1] && amo_lt[0]);
  assign amo_less = (!op[3] && (old_word[31] != operand[31])) ? old_word[31] : amo_unsigned_lt;

  always_comb begin
    case (op)
      5'b00000: begin  // AMOADD
        result = sum;
      end
      5'b00001: begin  // AMOSWAP
        result = operand;
      end
      5'b00100: begin  // AMOXOR
        result = old_word ^ operand;
      end
      5'b01000: begin  // AMOOR
        result = old_word | operand;
      end
      5'b01100: begin  // AMOAND
        result = old_word & operand;
      end
      default: begin  // Signed/unsigned MIN/MAX share one comparison.
        result = (amo_less ^ op[2]) ? old_word : operand;
      end
    endcase
  end

endmodule : roco_cpu_amo
