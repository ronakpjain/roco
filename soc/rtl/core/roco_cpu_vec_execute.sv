/// @file roco_cpu_vec_execute.sv
/// @brief Wide vector arithmetic, broadcasting and tail handling.
///
/// @details
/// Consumes the registered EX vector operands and produces one complete
/// 128-bit result. Scalar operands are broadcast at the configured SEW.
/// Reduction forms consume a separately registered reduction source.
/// Bytes outside the active mask are filled with all ones or preserved
/// from the old destination according to the tail policy.
///
/// @see roco_cpu_vec_alu
/// @see roco_cpu_vec_reduce

`default_nettype none
`include "roco_cpu_defs.svh"

/// @brief Vector arithmetic with broadcast and tail masking.
///
/// @details
/// `form` selects operand provenance: 0 uses vs1, 1 broadcasts a scalar,
/// 2 selects the reduction result, and 3 moves the scalar value. The
/// per-byte tail mux is deliberately byte-granular so tail handling does
/// not add an SEW mux after the vector arithmetic.
module roco_cpu_vec_execute (
  input logic [127:0] vs1,  ///< First vector source.
  input logic [127:0] vs2,  ///< Second vector source.
  input logic [127:0] old_vd,  ///< Previous destination for undisturbed lanes.
  input logic [31:0] scalar,  ///< Scalar source for broadcast/move forms.
  input logic [5:0] op,  ///< `RV32_VOP_*` operation selector.
  input logic [2:0] form,  ///< Operand form selector.
  input logic [15:0] active_bytes,  ///< Bytes inside vl, one bit per byte.
  input logic [15:0] fill_bytes,  ///< Tail bytes to set to all ones.
  input logic [127:0] reduction_source,  ///< Bytes feeding the reduction tree.
  input logic [2:0] sew,  ///< Selected element width: 0=e8, 1=e16, 2=e32.
  output logic [127:0] result  ///< Final vector result.
);
  logic [127:0] broadcast_data, operand_b, raw_result;
  logic [31:0] reduction;
  always_comb begin
    case (sew)
      3'd0: broadcast_data = {16{scalar[7:0]}};
      3'd1: broadcast_data = {8{scalar[15:0]}};
      default: broadcast_data = {4{scalar}};
    endcase
  end
  assign operand_b = (form == 3'b000) ? vs1 : broadcast_data;
  roco_cpu_vec_alu u_alu (
      .a(vs2),
      .b(operand_b),
      .sew(sew),
      .op(op),
      .result(raw_result)
  );
  roco_cpu_vec_reduce u_reduce (
      .source(reduction_source),
      .seed(vs1[31:0]),
      .vl(5'd16),
      .sew(sew),
      .result(reduction)
  );
  always_comb begin
    result = raw_result;
    if (op == `RV32_VOP_MOVE) result = (form == 3'b000) ? vs1 : broadcast_data;
    else if (op == `RV32_VOP_SCALAR && form != 3'b010) result = {old_vd[127:32], scalar};
    else if (op != `RV32_VOP_SCALAR && form == 3'b010) result = {96'd0, reduction};
    for (int k = 0; k < 16; k++) begin
      if (!active_bytes[k]) result[8*k+:8] = fill_bytes[k] ? 8'hff : old_vd[8*k+:8];
    end
  end
`ifdef ROCO_VECTOR_EXECUTE_FORMAL
  // Check each lane independently at all supported widths. The reduction
  // value comes from the separately checked reduction tree.
  for (genvar size = 0; size < 3; size++) begin : g_check_size
    localparam int Width = 8 << size;
    for (genvar lane = 0; lane < 128 / Width; lane++) begin : g_check_lane
      logic [Width-1:0] left, right, expected;
      assign left = vs2[Width*lane+:Width];
      assign right = form == 0 ? vs1[Width*lane+:Width] : scalar[Width-1:0];
      always_comb begin
        case (op)
          `RV32_VOP_ADD: expected = left + right;
          `RV32_VOP_SUB: expected = left - right;
          `RV32_VOP_AND: expected = left & right;
          `RV32_VOP_OR: expected = left | right;
          default: expected = left ^ right;
        endcase
        if (op == `RV32_VOP_MOVE) begin
          expected = right;
        end else if (form == 2 && op != `RV32_VOP_SCALAR) begin
          expected = lane == 0 ? reduction[Width-1:0] : 0;
        end else if (op == `RV32_VOP_SCALAR && form != 2) begin
          expected = lane < 32 / Width ? Width'(scalar >> (Width * lane)) : old_vd[Width*lane+:Width];
        end
      end
      for (genvar b = 0; b < Width / 8; b++) begin : g_check_byte
        localparam int Offset = Width * lane + 8 * b;
        always @* begin
          if (sew == 3'(size)) begin
            assert (result[Offset+:8] == (active_bytes[Offset/8] ? expected[8*b+:8] :
                                         fill_bytes[Offset/8] ? 8'hff : old_vd[Offset+:8]));
          end
        end
      end
    end
  end
  always @* begin
    cover (sew == 0 && form == 0 && op == `RV32_VOP_ADD && active_bytes == '1 && result != 0);
    cover (sew == 1 && form == 3 && op == `RV32_VOP_MOVE && active_bytes == '1 && result != 0);
    cover (sew == 2 && form == 2 && op == `RV32_VOP_REDSUM && active_bytes == 16'h000f &&
           fill_bytes == '1 && result[31:0] != 0);
  end
`endif
endmodule : roco_cpu_vec_execute
