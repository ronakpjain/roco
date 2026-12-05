/// @file roco_cpu_regfile.sv
/// @brief 32 x 32-bit RISC-V integer register file.
///
/// @details
/// x0 is hardwired to zero. The combinational read ports bypass a
/// writeback write in the same cycle, so the decoder can read a value
/// produced by the instruction currently committing. The single physical
/// write port serves both the scalar writeback path and the decoupled
/// divider; the divider wins when both request a write.
///
/// The data array has no reset so it can map to distributed RAM. A
/// separate validity bitmap remembers which registers have been written,
/// and unread or unwritten registers read as zero.
///
/// @see roco_cpu_id_stage

`default_nettype none

/// @brief Dual-read, dual-writer integer register file.
///
/// @details
/// The divider port deliberately has no read bypass: the scoreboard holds
/// a dependent instruction until the divider write has landed.
module roco_cpu_regfile (
`ifdef ROCO_RVFI_GPR_STATE
  /// @name Formal verification hooks
  /// @{
  input logic [4:0] rvfi_gpr_watch_addr,
  output logic [31:0] rvfi_gpr_watch_value,
  /// @}
`endif
  input logic clk,  ///< Core clock.
  input logic rst,  ///< Asynchronous reset; clears the validity bitmap.
  /// @name Read ports
  /// @{
  input logic [4:0] rs1,  ///< First source register index.
  input logic [4:0] rs2,  ///< Second source register index.
  output logic [31:0] rdata1,  ///< rs1 value with writeback bypass.
  output logic [31:0] rdata2,  ///< rs2 value with writeback bypass.
  /// @}
  /// @name Writeback write port
  /// @{
  input logic we,  ///< Write enable from WB.
  input logic [4:0] rd,  ///< Destination register index.
  input logic [31:0] wdata,  ///< Write data.
  /// @}
  /// @name Decoupled divider write port
  /// @{
  input logic dwe,  ///< Divider result valid; has priority over `we`.
  input logic [4:0] drd,  ///< Divider destination index.
  input logic [31:0] ddata  ///< Divider result.
  /// @}
);

  // A single physical write port can serve both writers. Keep reset
  // validity separately so the data array can use distributed RAM.
  logic [31:0] regs[0:31];
  logic [31:0] valid_regs;
  logic divider_write;
  logic write_enable;
  logic [4:0] write_reg;
  logic [31:0] write_data;
  assign divider_write = dwe && (drd != 5'd0);
  assign write_enable = divider_write || (we && (rd != 5'd0));
  assign write_reg = divider_write ? drd : rd;
  assign write_data = divider_write ? ddata : wdata;

  // The data array is distributed RAM and cannot take an asynchronous
  // clear, so it stays a plain clocked write. Writers are themselves held
  // cleared during reset, which keeps the array untouched before release.
  always_ff @(posedge clk) begin
    if (write_enable) begin
      regs[write_reg] <= write_data;
    end
  end

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      valid_regs <= '0;
    end else if (write_enable) begin
      valid_regs[write_reg] <= 1'b1;
    end
  end

  // The divider port needs no read bypass: the scoreboard holds a
  // dependent instruction until the write has landed. A scalar write only
  // bypasses when it actually wins the write port; a same-cycle divider
  // write to the same register suppresses it.
  logic scalar_bypass1, scalar_bypass2;
  assign scalar_bypass1 = we && (rd == rs1) && !(divider_write && drd == rs1);
  assign scalar_bypass2 = we && (rd == rs2) && !(divider_write && drd == rs2);
  always_comb begin
    rdata1 = (rs1 == 5'd0) ? 32'd0 : scalar_bypass1 ? wdata : valid_regs[rs1] ? regs[rs1] : 32'd0;
    rdata2 = (rs2 == 5'd0) ? 32'd0 : scalar_bypass2 ? wdata : valid_regs[rs2] ? regs[rs2] : 32'd0;
  end

`ifdef ROCO_RVFI_GPR_STATE
  // Observe the stored contents without the pending scalar WB bypass.
  assign rvfi_gpr_watch_value = rvfi_gpr_watch_addr == 0 ? 32'd0 :
      valid_regs[rvfi_gpr_watch_addr] ? regs[rvfi_gpr_watch_addr] : 32'd0;
`endif

`ifdef ROCO_REGFILE_FORMAL
  `include "checks/core/scalar_regs.svh"
`endif
endmodule : roco_cpu_regfile
