/// @file roco_cpu_mul_term.sv
/// @brief Multiply stage one: carry-save term compression.
///
/// @details
/// Compresses the four partial products into two 64-bit carry-save terms.
/// All arithmetic is modulo 2^64. Registering the terms at EX/MEM keeps
/// the final carry propagation out of the execute cycle. An ECP5 carry
/// chain cannot cross a PFU column, so a 64-bit carry-propagate sum is the
/// most expensive part of the operation and belongs in MEM.
///
/// @see roco_cpu_mul_prod
/// @see roco_cpu_mul_sum

`default_nettype none
`include "roco_cpu_defs.svh"

/// @brief Compress four partial products into sum and carry terms.
///
/// @details
/// Two layers of full adders reduce the four aligned terms. The output is
/// not the final product; `roco_cpu_mul_sum` adds `sum1 + carry1` in MEM.
module roco_cpu_mul_term (
  input logic [31:0] p0,  ///< Low x low product.
  input logic [33:0] p1,  ///< Low x high product.
  input logic [33:0] p2,  ///< High x low product.
  input logic [31:0] p3,  ///< High x high product.
  output logic [63:0] sum1,  ///< Carry-save sum term.
  output logic [63:0] carry1  ///< Carry-save carry term.
);
  logic [63:0] term0, term1, term2, term3;
  logic [63:0] sum0, carry0;

  assign term0 = {32'd0, p0};
  assign term1 = {{14{p1[33]}}, p1, 16'd0};
  assign term2 = {{14{p2[33]}}, p2, 16'd0};
  assign term3 = {p3, 32'd0};

  assign sum0 = term0 ^ term1 ^ term2;
  assign carry0 = ((term0 & term1) | (term0 & term2) | (term1 & term2)) << 1;
  assign sum1 = sum0 ^ carry0 ^ term3;
  assign carry1 = ((sum0 & carry0) | (sum0 & term3) | (carry0 & term3)) << 1;
endmodule : roco_cpu_mul_term
