/// @file roco_cpu_scoreboard.sv
/// @brief Decode-stage interlock and scoreboard logic.
///
/// @details
/// Computes the one-cycle bubbles that keep the in-order pipeline correct
/// without stalling the whole front end. Six independent hazards are
/// combined into `bubble`:
/// - a divide whose destination register is still pending,
/// - a load, load-reserved, atomic, or store-conditional result needed by
///   the instruction in ID,
/// - a multiply result that completes in MEM,
/// - a younger CSR instruction that would observe an older CSR write,
/// - a read of minstret while older MEM traffic can still retire,
/// - a dependency on a late MEM result.
///
/// The divider runs decoupled, so only an instruction that needs its
/// pending destination waits. A second divide also waits in ID so EX never
/// has to stall on the divider.
///
/// @note The module is combinational. It intentionally reads the decoded
/// source and destination indices from ID even while ID/EX is held, which
/// is why the hazard logic can see the instruction that is about to issue.
///
/// @see roco_cpu
/// @see roco_cpu_id_stage
/// @see roco_cpu_divider

`default_nettype none

/// @brief Combinational hazard and dependency scoreboard.
///
/// @details
/// `mem_result_late` classifies the MEM producer as a load, LR, AMO, SC, or
/// multiply. Those results are not available from the EX/MEM register in
/// time for a directly dependent instruction, so the scoreboard inserts a
/// bubble and ID captures the final MEM value instead.
module roco_cpu_scoreboard (
  input logic if_valid,  ///< IF/ID holds a candidate instruction.
  input logic [31:0] if_instr,  ///< Candidate instruction word.
  /// @name ID/EX producer
  /// @{
  input logic idex_valid,  ///< ID/EX holds a live instruction.
  input logic idex_is_div,  ///< ID/EX instruction is a divide.
  input logic idex_is_mul,  ///< ID/EX instruction is a multiply.
  input logic idex_is_load,  ///< ID/EX instruction is a load.
  input logic idex_is_lr,  ///< ID/EX instruction is load-reserved.
  input logic idex_is_amo,  ///< ID/EX instruction is an AMO.
  input logic idex_is_sc,  ///< ID/EX instruction is store-conditional.
  input logic [4:0] idex_rd,  ///< ID/EX destination register.
  input logic idex_is_csr,  ///< ID/EX instruction is a CSR access.
  input logic [1:0] idex_csr_op,  ///< CSR read/modify/write operation.
  input logic [4:0] idex_rs1,  ///< ID/EX rs1 field, used by CSRRS/CSRRC.
  /// @}
  /// @name Combinational decode of the candidate
  /// @{
  input logic dec_use_rs1,  ///< Candidate reads rs1.
  input logic dec_use_rs2,  ///< Candidate reads rs2.
  input logic [4:0] dec_rs1,  ///< Candidate rs1 index.
  input logic [4:0] dec_rs2,  ///< Candidate rs2 index.
  input logic dec_regwrite,  ///< Candidate writes a register.
  input logic dec_is_div,  ///< Candidate is a divide.
  input logic [4:0] dec_rd,  ///< Candidate destination register.
  /// @}
  /// @name Decoupled divider and EX/MEM producer
  /// @{
  input logic div_busy,  ///< Divider engine or pending write is busy.
  input logic [4:0] div_rd,  ///< In-flight divide destination.
  input logic exmem_valid,  ///< EX/MEM holds a live instruction.
  input logic exmem_regwrite,  ///< EX/MEM instruction writes a register.
  input logic [4:0] exmem_rd,  ///< EX/MEM destination register.
  input logic exmem_is_load,  ///< EX/MEM instruction is a load.
  input logic exmem_is_lr,  ///< EX/MEM instruction is load-reserved.
  input logic exmem_is_amo,  ///< EX/MEM instruction is an AMO.
  input logic exmem_is_sc,  ///< EX/MEM instruction is store-conditional.
  input logic exmem_is_mul,  ///< EX/MEM instruction is a multiply.
  /// @}
  /// @name Individual hazards and combined bubble
  /// @{
  output logic div_conflict,  ///< Candidate depends on a divide.
  output logic load_dependency,  ///< Candidate depends on a MEM load result.
  output logic mul_conflict,  ///< Candidate depends on a MEM multiply result.
  output logic csr_write_conflict,  ///< Candidate would observe an older CSR write.
  output logic instret_conflict,  ///< Candidate reads minstret too early.
  output logic mem_result_late,  ///< EX/MEM result is not available for forwarding.
  output logic mem_result_dependency,  ///< Candidate depends on a late MEM result.
  output logic bubble  ///< Hold ID and insert one bubble this cycle.
  /// @}
);

  logic [4:0] div_pending_rd;
  logic instret_decode;
  logic unused_if_instr;
  assign unused_if_instr = ^{if_instr[19:15], if_instr[11:7]};

  assign div_pending_rd = div_busy ? div_rd : idex_rd;
  assign div_conflict = if_valid && (div_busy || (idex_valid && idex_is_div)) &&
                        (dec_is_div ||
                         ((div_pending_rd != 5'd0) &&
                          ((dec_use_rs1 && (dec_rs1 == div_pending_rd)) ||
                           (dec_use_rs2 && (dec_rs2 == div_pending_rd)) ||
                           (dec_regwrite && (dec_rd == div_pending_rd)))));

  // Wait one cycle for a memory producer so ID can capture the final MEM
  // value. EX then forwards from EX/MEM flops rather than the cache path.
  assign load_dependency = idex_valid &&
                           (idex_is_load || idex_is_lr || idex_is_amo || idex_is_sc) &&
                           (idex_rd != 5'd0) && if_valid &&
                           ((dec_use_rs1 && dec_rs1 == idex_rd) ||
                            (dec_use_rs2 && dec_rs2 == idex_rd));

  // A multiply leaves only carry-save terms in EX; the 64-bit carry
  // propagation completes in MEM. An immediate dependency needs a bubble.
  assign mul_conflict = if_valid && idex_valid && idex_is_mul && (idex_rd != 5'd0) &&
                        ((dec_use_rs1 && (dec_rs1 == idex_rd)) ||
                         (dec_use_rs2 && (dec_rs2 == idex_rd)));

  // CSR writes apply with their MEM packet. Leave one bubble before a
  // younger instruction can consume privilege, vector, or CSR state.
  assign csr_write_conflict = if_valid && idex_valid && idex_is_csr &&
                              ((idex_csr_op == 2'd0) || (idex_rs1 != 5'd0));

  assign instret_decode = (if_instr[6:0] == 7'b1110011) && (if_instr[14:12] != 3'd0) &&
                          ((if_instr[31:20] == 12'hb02) ||
                           (if_instr[31:20] == 12'hb82) ||
                           (if_instr[31:20] == 12'hc02));
  // Read the retirement counter only after all older MEM events update it.
  assign instret_conflict = if_valid && instret_decode && (idex_valid || exmem_valid);

  assign mem_result_late = exmem_is_load || exmem_is_lr || exmem_is_amo || exmem_is_sc ||
                           exmem_is_mul;
  assign mem_result_dependency = if_valid && exmem_valid && exmem_regwrite &&
                                 mem_result_late && (exmem_rd != 5'd0) &&
                                 ((dec_use_rs1 && dec_rs1 == exmem_rd) ||
                                  (dec_use_rs2 && dec_rs2 == exmem_rd));

  assign bubble = div_conflict || load_dependency || mul_conflict || csr_write_conflict ||
                  instret_conflict || mem_result_dependency;

endmodule : roco_cpu_scoreboard
