/// @file roco_cpu_vec_alu.sv
/// @brief Vector element arithmetic unit.
///
/// @details
/// Applies one operation to every element of a 128-bit operand pair at
/// the configured SEW. The same operation is evaluated in parallel for
/// e8, e16 and e32 lanes; the select at the end chooses the configured
/// width. Tail handling is performed by `roco_cpu_vec_execute`, which
/// masks lanes beyond vl.
///
/// @see roco_cpu_vec_execute
/// @see roco_cpu_vec_reduce

`default_nettype none
`include "roco_cpu_defs.svh"

/// @brief Vector element ALU for e8, e16 and e32.
///
/// @details
/// Integer add, subtract, AND, OR and XOR are supported. The default case
/// is XOR, matching the decoder's operation encoding.
module roco_cpu_vec_alu (
  input logic [127:0] a,  ///< Left operand (vs2).
  input logic [127:0] b,  ///< Right operand (vs1 or a broadcast scalar).
  input logic [2:0] sew,  ///< Selected element width: 0=e8, 1=e16, 2=e32.
  input logic [5:0] op,  ///< `RV32_VOP_*` operation selector.
  output logic [127:0] result  ///< Element-wise result at `sew`.
);

  logic [127:0] r8;
  logic [127:0] r16;
  logic [127:0] r32;
  integer k;

  always_comb begin
    r8 = '0;
    r16 = '0;
    r32 = '0;
    for (k = 0; k < 16; k = k + 1) begin
      case (op)
        `RV32_VOP_ADD: begin
          r8[8*k+:8] = a[8*k+:8] + b[8*k+:8];
        end
        `RV32_VOP_SUB: begin
          r8[8*k+:8] = a[8*k+:8] - b[8*k+:8];
        end
        `RV32_VOP_AND: begin
          r8[8*k+:8] = a[8*k+:8] & b[8*k+:8];
        end
        `RV32_VOP_OR: begin
          r8[8*k+:8] = a[8*k+:8] | b[8*k+:8];
        end
        default: begin
          r8[8*k+:8] = a[8*k+:8] ^ b[8*k+:8];
        end
      endcase
    end
    for (k = 0; k < 8; k = k + 1) begin
      case (op)
        `RV32_VOP_ADD: begin
          r16[16*k+:16] = a[16*k+:16] + b[16*k+:16];
        end
        `RV32_VOP_SUB: begin
          r16[16*k+:16] = a[16*k+:16] - b[16*k+:16];
        end
        `RV32_VOP_AND: begin
          r16[16*k+:16] = a[16*k+:16] & b[16*k+:16];
        end
        `RV32_VOP_OR: begin
          r16[16*k+:16] = a[16*k+:16] | b[16*k+:16];
        end
        default: begin
          r16[16*k+:16] = a[16*k+:16] ^ b[16*k+:16];
        end
      endcase
    end
    for (k = 0; k < 4; k = k + 1) begin
      case (op)
        `RV32_VOP_ADD: begin
          r32[32*k+:32] = a[32*k+:32] + b[32*k+:32];
        end
        `RV32_VOP_SUB: begin
          r32[32*k+:32] = a[32*k+:32] - b[32*k+:32];
        end
        `RV32_VOP_AND: begin
          r32[32*k+:32] = a[32*k+:32] & b[32*k+:32];
        end
        `RV32_VOP_OR: begin
          r32[32*k+:32] = a[32*k+:32] | b[32*k+:32];
        end
        default: begin
          r32[32*k+:32] = a[32*k+:32] ^ b[32*k+:32];
        end
      endcase
    end
    case (sew)
      3'd0: begin
        result = r8;
      end
      3'd1: begin
        result = r16;
      end
      default: begin
        result = r32;
      end
    endcase
  end

endmodule : roco_cpu_vec_alu
