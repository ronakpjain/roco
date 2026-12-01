/// @file roco_cpu_addsub.sv
/// @brief Byte carry-select adder/subtractor.
///
/// @details
/// Intended for the ECP5 carry fabric. The 32-bit operand is split into
/// four byte slices. Every slice computes its sum with carry-in zero and
/// one in parallel, and a byte-level generate/propagate chain selects the
/// final carry. This keeps a single long carry chain out of the ALU and
/// the redirect adder.
///
/// @see roco_cpu_alu
/// @see roco_cpu_sub_pair

`default_nettype none

/// @brief Byte carry-select adder/subtractor.
///
/// @details
/// Computes `a + b` when `subtract` is low and `a - b` when it is high.
/// `INITIAL_CARRY` overrides the carry input; the subtract path uses the
/// normal carry while the predecessor helper forces zero.
module roco_cpu_addsub #(
    /// -1 selects the normal add/subtract carry; 0 or 1 forces the fixed
    /// carry input used by the prediction-successor helper.
    parameter int INITIAL_CARRY = -1
) (
  input logic [31:0] a,  ///< First operand.
  input logic [31:0] b,  ///< Second operand.
  input logic subtract,  ///< Subtract when high.
  output logic [31:0] result  ///< Sum or difference.
);
  logic [31:0] operand_b;
  logic [7:0] sum_zero[0:3], sum_one[0:3];
  logic [2:0] byte_generate, byte_propagate;
  logic [3:0] carry;
  assign operand_b = b ^ {32{subtract}};
  assign carry[0] = (INITIAL_CARRY < 0) ? subtract : 1'(INITIAL_CARRY);
  for (genvar k = 0; k < 4; k++) begin : g_byte
    if (k < 3) begin : g_carry
      logic [8:0] expanded;
      assign expanded = {1'b0, a[8*k+:8]} + {1'b0, operand_b[8*k+:8]};
      assign sum_zero[k] = expanded[7:0];
      assign byte_generate[k] = expanded[8];
      assign byte_propagate[k] = &(a[8*k+:8] ^ operand_b[8*k+:8]);
    end else begin : g_high
      assign sum_zero[k] = a[8*k+:8] + operand_b[8*k+:8];
    end
    assign sum_one[k] = a[8*k+:8] + operand_b[8*k+:8] + 8'd1;
    assign result[8*k+:8] = carry[k] ? sum_one[k] : sum_zero[k];
  end
  assign carry[1] = byte_generate[0] || (byte_propagate[0] && carry[0]);
  assign carry[2] = byte_generate[1] || (byte_propagate[1] && byte_generate[0]) ||
                    (byte_propagate[1] && byte_propagate[0] && carry[0]);
  assign carry[3] = byte_generate[2] || (byte_propagate[2] && byte_generate[1]) ||
                    (byte_propagate[2] && byte_propagate[1] && byte_generate[0]) ||
                    (byte_propagate[2] && byte_propagate[1] && byte_propagate[0] && carry[0]);
endmodule : roco_cpu_addsub
