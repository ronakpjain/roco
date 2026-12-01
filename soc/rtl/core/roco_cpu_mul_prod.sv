/// @file roco_cpu_mul_prod.sv
/// @brief First multiply stage: four parallel partial products.
///
/// @details
/// Maps the M-extension multiply to four ECP5 DSP products. Signed high
/// halves are selected at the operand inputs so the later carry-save tree
/// does not need serial sign corrections. The four products are consumed
/// by `roco_cpu_mul_term` in the same pipeline stage.
///
/// @see roco_cpu_mul_term
/// @see roco_cpu_mul_finish

`default_nettype none
`include "roco_cpu_defs.svh"

/// @brief Four parallel partial products for RV32M multiplies.
///
/// @details
/// `p0` is the unsigned low product, `p1`/`p2` are the cross products with
/// 17-bit signed extension, and `p3` is the high product. The caller
/// aligns and compresses them in `roco_cpu_mul_term`.
module roco_cpu_mul_prod (
  input logic [31:0] a,  ///< Multiplicand.
  input logic [31:0] b,  ///< Multiplier.
  input logic [2:0] variant,  ///< `RV32_MD_*` operation selector.
  output logic [31:0] p0,  ///< Low x low product.
  output logic [33:0] p1,  ///< Low x high product.
  output logic [33:0] p2,  ///< High x low product.
  output logic [31:0] p3  ///< High x high product.
);
  logic signed [16:0] a_lo, b_lo, a_hi, b_hi;
  logic signed_a, signed_b;
  assign signed_a = (variant == `RV32_MD_MULH) || (variant == `RV32_MD_MULHSU);
  assign signed_b = (variant == `RV32_MD_MULH);
  assign a_lo = {1'b0, a[15:0]};
  assign b_lo = {1'b0, b[15:0]};
  assign a_hi = {signed_a && a[31], a[31:16]};
  assign b_hi = {signed_b && b[31], b[31:16]};
  assign p0 = a_lo * b_lo;
  assign p1 = a_lo * b_hi;
  assign p2 = a_hi * b_lo;
  assign p3 = 32'(a_hi * b_hi);
endmodule : roco_cpu_mul_prod
