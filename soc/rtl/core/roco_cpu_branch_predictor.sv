/// @file roco_cpu_branch_predictor.sv
/// @brief Bimodal branch predictor with a branch target buffer.
///
/// @details
/// 32 entries are indexed by `pc[6:2]`. Each entry holds a two-bit
/// saturating counter (00 strongly not-taken through 11 strongly taken)
/// plus a BTB tag, target, and direct-branch metadata. The IF stage
/// predicts taken only when the counter says taken and a matching BTB
/// entry exists. The prediction travels through the fetch queue and ID/EX
/// so EX compares it with the resolved outcome without rereading a table
/// that younger updates may already have changed.
///
/// Resolution increments the counter on taken and decrements it on
/// not-taken. Taken branches, JALs, and JALRs install their target.
/// Indirect jumps predict their most recently resolved target; EX
/// verifies that target before younger instructions may commit.
///
/// @note The tag, target, and immediate arrays are not reset so they stay
/// out of the asynchronous reset cone and map to distributed RAM. Only
/// the valid and counter arrays are cleared on reset or flush.
///
/// @see roco_cpu_if_stage
/// @see roco_cpu_ex_stage

`default_nettype none

/// @brief Bimodal BTB predictor with a direct-target fast path.
///
/// @details
/// A direct prediction carries the branch immediate so the fetch queue can
/// verify the target without another address adder. `if_pred_direct` is
/// only meaningful while `if_pred_taken` is high.
module roco_cpu_branch_predictor #(
    /// Number of predictor entries; must be a power of two.
    parameter int ENTRIES = 32
) (
  input logic clk,  ///< Core clock.
  input logic rst,  ///< Asynchronous reset; clears valid and counters.
  input logic flush,  ///< Clear all predictions after a redirect.
  /// @name Fetch-side prediction
  /// @{
  input logic [31:0] if_pc,  ///< Fetch PC being looked up.
  output logic if_pred_taken,  ///< Predict taken for this PC.
  output logic [31:0] if_pred_target,  ///< Predicted target address.
  output logic if_pred_direct,  ///< Entry describes a direct branch.
  output logic [20:0] if_pred_imm,  ///< Trained branch immediate.
  /// @}
  /// @name Execute-side update
  /// @{
  input logic [31:2] ex_pc,  ///< Resolved PC, word-aligned.
  input logic ex_update,  ///< Commit this resolution into the table.
  input logic ex_is_branch,  ///< Resolved instruction is a conditional branch.
  input logic ex_is_jal,  ///< Resolved instruction is JAL.
  input logic ex_is_jalr,  ///< Resolved instruction is JALR.
  input logic ex_taken,  ///< Resolved branch was taken.
  input logic [20:0] ex_imm,  ///< Resolved branch immediate.
  input logic [31:0] ex_target  ///< Resolved target address.
  /// @}
);

  localparam int IDX_BITS = $clog2(ENTRIES);
  localparam int TAG_LO   = IDX_BITS + 2;
  localparam int TAG_BITS = 32 - TAG_LO;

  logic [1:0] counters[0:ENTRIES-1];
  logic [TAG_BITS-1:0] tags[0:ENTRIES-1];
  logic [31:0] targets[0:ENTRIES-1];
  logic valid[0:ENTRIES-1];
  logic direct[0:ENTRIES-1];
  logic [20:0] immediates[0:ENTRIES-1];

  logic [IDX_BITS-1:0] if_idx;
  logic [IDX_BITS-1:0] ex_idx;
  logic [TAG_BITS-1:0] if_tag;
  logic [TAG_BITS-1:0] ex_tag;
  logic if_btb_hit;
  logic [1:0] counter_next;
  integer i;

  assign if_idx = if_pc[IDX_BITS+1:2];
  assign if_tag = if_pc[31:TAG_LO];
  assign ex_idx = ex_pc[IDX_BITS+1:2];
  assign ex_tag = ex_pc[31:TAG_LO];

  assign if_btb_hit = valid[if_idx] && (tags[if_idx] == if_tag);

  assign if_pred_taken = counters[if_idx][1] && if_btb_hit;
  // The target is consumed only when if_pred_taken is asserted. Fetch
  // computes its own sequential PC, so a miss need not select a fallback
  // address through the tag comparator and wide target mux.
  assign if_pred_target = targets[if_idx];
  // A matching PC tag and direct-branch immediate identify the target
  // without putting another address sum in the decode stage.
  assign if_pred_direct = direct[if_idx] && (if_pc[1:0] == 2'b00);
  assign if_pred_imm = immediates[if_idx];

  always_comb begin
    counter_next = counters[ex_idx];
    if (ex_taken) begin
      if (counter_next != 2'b11) begin
        counter_next = counter_next + 2'd1;
      end
    end else begin
      if (counter_next != 2'b00) begin
        counter_next = counter_next - 2'd1;
      end
    end
  end

  // Yosys only accepts an asynchronous reset branch guarded by the reset
  // signal alone, so the flush clear repeats the same entry sweep instead of
  // sharing one `rst || flush` branch.
  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      for (i = 0; i < ENTRIES; i = i + 1) begin
        valid[i] <= 1'b0;
        counters[i] <= 2'b01;
      end
    end else if (flush) begin
      for (i = 0; i < ENTRIES; i = i + 1) begin
        valid[i] <= 1'b0;
        counters[i] <= 2'b01;
      end
    end else if (ex_update) begin
      if (ex_is_branch) begin
        counters[ex_idx] <= counter_next;
        if (ex_taken) begin
          valid[ex_idx] <= 1'b1;
        end
      end else if (ex_is_jal || ex_is_jalr) begin
        counters[ex_idx] <= 2'b11;
        valid[ex_idx] <= 1'b1;
      end
    end
  end

  // Tag and target arrays carry no reset value, so they stay out of the
  // asynchronous reset cone and keep mapping to distributed RAM.
  always_ff @(posedge clk) begin
    if (ex_update && (((ex_is_branch && ex_taken)) || ex_is_jal || ex_is_jalr)) begin
      tags[ex_idx] <= ex_tag;
      targets[ex_idx] <= ex_target;
      direct[ex_idx] <= !ex_is_jalr;
      immediates[ex_idx] <= ex_imm;
    end
  end

`ifdef ROCO_RVFI_PC_CHECKS
  `define ROCO_BTB_FORMAL
`endif
`ifdef ROCO_IRQ_PIPELINE_CHECKS
  `define ROCO_BTB_FORMAL
`endif
`ifdef ROCO_SOC_PC_FORMAL
  `define ROCO_BTB_FORMAL
`endif
`ifdef ROCO_BTB_FORMAL
  // A matching tag and immediate stand in for a wide direct-target compare
  // in ID/EX. Prove that the BTB maintains the relation this relies on.
  for (genvar slot = 0; slot < ENTRIES; slot++) begin : g_direct_target
    logic [31:0] entry_pc;
    assign entry_pc = {tags[slot], IDX_BITS'(slot), 2'b00};
    always @(posedge clk) begin
      if (!rst && valid[slot]) begin
        assert (targets[slot][1:0] == 0);
        if (direct[slot])
          assert (targets[slot] == entry_pc + {{11{immediates[slot][20]}}, immediates[slot]});
      end
    end
  end
`endif
  `undef ROCO_BTB_FORMAL
endmodule : roco_cpu_branch_predictor
