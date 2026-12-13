/// @file roco_cpu_vec_ctrl.sv
/// @brief Vector configuration decode and byte-granular lane mask preparation.
///
/// @details
/// Decodes `vsetvli`, `vsetivli`, and `vsetvl` into the next `vl`/`vtype`
/// values (LMUL=1 only: 16/8/4 elements at e8/e16/e32), flags illegal
/// non-zero `vstart` on non-restartable vector reductions, selects scalar
/// vector operands and scalar writeback values (`vset*` and `vmv.x.s`), and
/// computes byte-granular active/tail/reduction masks before the vector
/// operand staging register.
///
/// @note Masks are pre-expanded to 16 byte enables so tail policy does not
/// add an SEW mux after the vector ALU or reduction tree.
///
/// @see roco_cpu_ex_stage
/// @see roco_cpu_vec_execute

`default_nettype none
`include "roco_cpu_defs.svh"

/// @brief Combinational Zve32x configuration and operand-mask control.
///
/// @details
/// Unsupported SEW (> e32), non-unit LMUL, or non-zero reserved `vtype` bits
/// set `vill` (`vtype = 32'h8000_0000`) and `vl = 0`.
module roco_cpu_vec_ctrl (
  /// @name Instruction and scalar operand inputs
  /// @{
  input logic [31:0] idex_instr,  ///< Instruction word in EX.
  input logic idex_is_vec,  ///< Instruction is a vector op.
  input logic idex_is_vset,  ///< Instruction is `vsetvli`/`vsetivli`/`vsetvl`.
  input logic is_vec_mem,  ///< Instruction is a vector load or store.
  input logic [5:0] idex_vec_funct6,  ///< Vector operation field.
  input logic [31:0] rs1_fwd,  ///< Forwarded scalar rs1 operand.
  input logic [31:0] rs2_fwd,  ///< Forwarded scalar rs2 operand.
  /// @}
  /// @name Active vector CSR state and operands
  /// @{
  input logic [127:0] vec_vs2_data,  ///< Live `vs2` operand before staging.
  input logic [127:0] vec_vs2_q,  ///< Staged `vs2` operand for `vmv.x.s`.
  input logic [2:0] vec_sew_q,  ///< Staged SEW for `vmv.x.s` sign extension.
  input logic [4:0] vec_vl,  ///< Active vector length CSR.
  input logic [2:0] vec_vtype_sew,  ///< Active `vtype.vsew`.
  input logic vec_vtype_vta,  ///< Active `vtype.vta` tail-agnostic bit.
  input logic [31:0] vec_vstart,  ///< Active `vstart` CSR.
  /// @}
  /// @name Decoded vector configuration, scalar, and mask outputs
  /// @{
  output logic vec_start_illegal,  ///< Non-zero `vstart` on a reduction op.
  output logic [4:0] vec_vset_vl,  ///< Next `vl` for `vset*`.
  output logic [31:0] vec_vset_vtype,  ///< Next `vtype` for `vset*`.
  output logic [31:0] vec_scalar_b,  ///< Scalar or sign-extended immediate operand.
  output logic vec_scalar_wb,  ///< Instruction writes a scalar GPR result.
  output logic [31:0] vec_scalar_wdata,  ///< Scalar writeback data (`vl` or `vmv.x.s`).
  output logic [15:0] vec_active_bytes,  ///< Byte lanes updated by the vector op.
  output logic [15:0] vec_fill_bytes,  ///< Inactive lanes filled with 1s under tail-agnostic.
  output logic [127:0] vec_reduce_input  ///< Zero-masked `vs2` input for reductions.
  /// @}
);

  logic [7:0] vset_vt;
  logic vset_rsvd;
  logic vset_vill;
  logic vset_reg_form;
  logic [31:0] vset_new_vtype;
  logic [31:0] vset_new_vl;
  logic [31:0] vset_avl;
  logic [4:0] vset_vlmax;
  logic [4:0] vec_write_vl;
  logic unused_inputs;
  assign unused_inputs = ^{idex_instr[11:0], vec_vs2_q[127:32]};

  // Reductions are not restartable; all other implemented vector forms
  // either honor vstart or have the ISA's scalar-element move semantics.
  assign vec_start_illegal = idex_is_vec && !idex_is_vset && !is_vec_mem &&
                             (idex_instr[14:12] == 3'b010) &&
                             (idex_vec_funct6 != `RV32_VOP_SCALAR) && (vec_vstart != 32'd0);

  // vsetvli / vsetivli / vsetvl. An unsupported SEW or LMUL raises vill
  // and yields vl = 0.
  assign vset_reg_form = (idex_instr[31:25] == 7'b1000000);
  // Only vtype[7:0] carries configuration: the reserved upper bits must
  // be zero, and are reported through vill otherwise.
  assign vset_vt = vset_reg_form ? rs2_fwd[7:0] : idex_instr[27:20];
  assign vset_rsvd = vset_reg_form ? (|rs2_fwd[30:8]) :
                     idex_instr[31] ? (|idex_instr[29:28]) : (|idex_instr[30:28]);
  assign vset_vill = vset_rsvd || (vset_reg_form && rs2_fwd[31]) ||
                     (vset_vt[5:3] > 3'd2) || (vset_vt[2:0] != 3'd0);
  assign vset_new_vtype = vset_vill ? 32'h8000_0000 : {24'd0, vset_vt[7:3], 3'd0};
  assign vset_vlmax = 5'd16 >> vset_vt[5:3];
  assign vset_avl = idex_instr[31] && !vset_reg_form ? {27'd0, idex_instr[19:15]} :
                    (idex_instr[19:15] == 5'd0) ? {27'd0, vset_vlmax} : rs1_fwd;
  assign vset_new_vl = vset_vill ? 32'd0 :
                       (vset_avl > {27'd0, vset_vlmax}) ? {27'd0, vset_vlmax} : vset_avl;
  assign vec_vset_vl = vset_new_vl[4:0];
  assign vec_vset_vtype = vset_new_vtype;

  assign vec_scalar_b = (idex_instr[14:12] == 3'b011) ?
                        {{27{idex_instr[19]}}, idex_instr[19:15]} : rs1_fwd;

  // Select scalar vector results by instruction class, without the
  // fault/hold write-enable cone. EX/MEM validity qualifies their commit.
  assign vec_scalar_wb = idex_is_vset ||
                         (idex_is_vec && !is_vec_mem &&
                          (idex_vec_funct6 == `RV32_VOP_SCALAR) && (idex_instr[14:12] == 3'b010));
  assign vec_scalar_wdata = idex_is_vset ? vset_new_vl :
                            (vec_sew_q == 3'd0) ?
                            {{24{vec_vs2_q[7]}}, vec_vs2_q[7:0]} :
                            (vec_sew_q == 3'd1) ?
                            {{16{vec_vs2_q[15]}}, vec_vs2_q[15:0]} : vec_vs2_q[31:0];

  // Resolve lane masks while preparing operands, before reduction carry
  // compression and result selection.
  assign vec_write_vl = ((idex_instr[31:26] == `RV32_VOP_SCALAR) && (idex_instr[14:12] == 3'b110)) ||
                        ((idex_instr[31:26] != `RV32_VOP_SCALAR) && (idex_instr[14:12] == 3'b010)) ?
                        5'd1 : vec_vl;
  always_comb begin
    for (int byte_index = 0; byte_index < 16; byte_index++) begin
      int element;
      element = byte_index >> ((vec_vtype_sew == 0) ? 0 : (vec_vtype_sew == 1) ? 1 : 2);
      vec_active_bytes[byte_index] = (element < int'(vec_write_vl)) &&
          ((element >= int'(vec_vstart[4:0])) ||
           ((element == 0) && (idex_instr[31:26] == `RV32_VOP_SCALAR) &&
            (idex_instr[14:12] == 3'b110)));
      vec_fill_bytes[byte_index] = vec_vtype_vta && (element >= int'(vec_vstart[4:0]));
      vec_reduce_input[8*byte_index+:8] = (element < int'(vec_vl)) ?
                                          vec_vs2_data[8*byte_index+:8] : 8'd0;
    end
  end

endmodule : roco_cpu_vec_ctrl
