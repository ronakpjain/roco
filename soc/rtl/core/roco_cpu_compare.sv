/// @file roco_cpu_compare.sv
/// @brief Parallel byte comparator.
///
/// @details
/// Four independent byte comparisons feed a prefix tree that produces
/// equality, unsigned less-than and signed less-than. The execute stage
/// uses the comparison result for branches and for the SLT/SLTU ALU
/// operations. Keeping the comparator separate from the subtract path
/// avoids putting branch resolution behind a 32-bit carry chain.
///
/// @see roco_cpu_alu

`default_nettype none

/// @brief Parallel byte comparator.
///
/// @details
/// `unsigned_lt` compares the byte lanes from most to least significant.
/// `signed_lt` selects from the sign bits and otherwise reuses the
/// unsigned result. All outputs are combinational.
module roco_cpu_compare (
  input logic [31:0] a,  ///< Left operand.
  input logic [31:0] b,  ///< Right operand.
  output logic equal,  ///< High when `a == b`.
  output logic signed_lt,  ///< High when signed `a < b`.
  output logic unsigned_lt  ///< High when unsigned `a < b`.
);
  logic [3:0] byte_lt, byte_eq;
  for (genvar k = 0; k < 4; k++) begin : g_byte
    assign byte_lt[k] = a[8*k+:8] < b[8*k+:8];
    assign byte_eq[k] = a[8*k+:8] == b[8*k+:8];
  end
  assign equal = &byte_eq;
  assign unsigned_lt = byte_lt[3] || (byte_eq[3] && byte_lt[2]) ||
                       (byte_eq[3] && byte_eq[2] && byte_lt[1]) ||
                       (byte_eq[3] && byte_eq[2] && byte_eq[1] && byte_lt[0]);
  assign signed_lt = (a[31] != b[31]) ? a[31] : unsigned_lt;
endmodule : roco_cpu_compare
