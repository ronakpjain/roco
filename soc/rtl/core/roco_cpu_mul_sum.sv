/// @file roco_cpu_mul_sum.sv
/// @brief Multiply stage two: final carry propagation.
///
/// @details
/// Adds the two carry-save terms registered by `roco_cpu_mul_term` and
/// selects the low or high 32-bit word. This runs in MEM, so the 64-bit
/// carry chain receives a full cycle; the result is registered into
/// MEM/WB.
///
/// @see roco_cpu_mul_term
/// @see roco_cpu_mul_finish

`default_nettype none
`include "roco_cpu_defs.svh"

/// @brief Final multiply add and word selection.
///
/// @details
/// `hi` selects bits 63:32 for MULH/MULHSU/MULHU and bits 31:0 for MUL.
module roco_cpu_mul_sum (
  input logic [63:0] sum1,  ///< Carry-save sum term.
  input logic [63:0] carry1,  ///< Carry-save carry term.
  input logic hi,  ///< Select the high word.
  output logic [31:0] result  ///< Selected product word.
);
  logic [63:0] product;

  assign product = sum1 + carry1;
  assign result = hi ? product[63:32] : product[31:0];
endmodule : roco_cpu_mul_sum
