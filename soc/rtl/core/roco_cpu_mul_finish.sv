/// @file roco_cpu_mul_finish.sv
/// @brief Single-cycle multiply reference wrapper.
///
/// @details
/// Combines the two multiply stages in one combinational cone. The
/// pipeline uses `roco_cpu_mul_term` in EX and `roco_cpu_mul_sum` in MEM;
/// this wrapper keeps the whole operation available as one unit for the
/// arithmetic testbench and the multiplier contract proof.
///
/// @see roco_cpu_mul_prod
/// @see roco_cpu_mul_term
/// @see roco_cpu_mul_sum

`default_nettype none
`include "roco_cpu_defs.svh"

/// @brief Combined multiply term compression and final add.
///
/// @details
/// Test and formal code use this wrapper when a single-cycle product is
/// easier to compare than the pipelined split.
module roco_cpu_mul_finish (
  input logic [31:0] p0,  ///< Low x low product.
  input logic [33:0] p1,  ///< Low x high product.
  input logic [33:0] p2,  ///< High x low product.
  input logic [31:0] p3,  ///< High x high product.
  input logic [2:0] variant,  ///< `RV32_MD_*` operation selector.
  output logic [31:0] result  ///< Low or high product word.
);
  logic [63:0] sum1, carry1;

  roco_cpu_mul_term u_term (
      .p0(p0),
      .p1(p1),
      .p2(p2),
      .p3(p3),
      .sum1(sum1),
      .carry1(carry1)
  );

  roco_cpu_mul_sum u_sum (
      .sum1(sum1),
      .carry1(carry1),
      .hi(variant != `RV32_MD_MUL),
      .result(result)
  );
endmodule : roco_cpu_mul_finish
