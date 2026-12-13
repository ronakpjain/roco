/// @file roco_cpu_ex_trap.sv
/// @brief Combinational branch resolution, alignment, and exception decode for EX.
///
/// @details
/// Evaluates conditional branch direction, prediction misprediction, memory
/// and branch-target alignment, privilege-mode legality for `MRET`/`SRET`/
/// `SFENCE.VMA`, and the synchronous exception priority encoder. Also emits
/// the retimed synchronous trap payload candidates (`sync_cause_candidate`,
/// `sync_tval_candidate`, `sync_target_candidate`) so EX can capture trap
/// metadata without waiting for the late branch-direction compare.
///
/// @note Purely combinational; `roco_cpu_ex_stage` owns trap capture,
/// deferral behind pending CSR writes, and redirect registration.
///
/// @see roco_cpu_ex_stage
/// @see roco_cpu_compare

`default_nettype none
`include "roco_cpu_defs.svh"

/// @brief Execute-stage branch, mispredict, and synchronous exception unit.
///
/// @details
/// Priority order for synchronous traps matches the RISC-V privileged
/// architecture: misaligned branch PC, instruction page fault, illegal
/// instruction, breakpoint, environment call, misaligned jump/branch target,
/// data page fault, and misaligned load/store/atomic address.
module roco_cpu_ex_trap (
  /// @name Instruction identity and decode classes
  /// @{
  input logic idex_valid,  ///< ID/EX holds a live instruction.
  input logic [31:0] idex_pc,  ///< Instruction PC.
  input logic [31:0] idex_instr,  ///< Instruction word.
  input logic [2:0] idex_funct3,  ///< Instruction funct3 field.
  input logic idex_imm_lsb,  ///< Bit 0 of decoded immediate for JALR carry check.
  input logic [31:0] rs1_fwd,  ///< Forwarded rs1 operand for JALR validation.
  input logic idex_is_branch,  ///< Conditional branch.
  input logic idex_is_jal,  ///< JAL.
  input logic idex_is_jalr,  ///< JALR.
  input logic idex_is_store,  ///< Scalar store.
  input logic idex_is_amo,  ///< Atomic read-modify-write.
  input logic idex_is_sc,  ///< Store-conditional.
  input logic idex_is_vstore,  ///< Vector store.
  input logic idex_mret,  ///< MRET.
  input logic idex_sret,  ///< SRET.
  input logic idex_is_sfence,  ///< SFENCE.VMA.
  input logic idex_illegal,  ///< Decoder rejected the encoding.
  input logic idex_ifault,  ///< Fetched instruction raised a page fault.
  input logic idex_ebreak,  ///< EBREAK.
  input logic idex_ecall,  ///< ECALL.
  /// @}
  /// @name CSR, vector, and memory fault inputs
  /// @{
  input logic ex_csr_illegal,  ///< CSR access is illegal in the current mode.
  input logic is_satp_write,  ///< Instruction writes `satp`.
  input logic vec_start_illegal,  ///< Non-zero `vstart` on a non-restartable vector op.
  input logic vec_mem_sew_illegal,  ///< Vector memory EEW mismatches active `vtype.vsew`.
  input logic [1:0] csr_priv,  ///< Current privilege mode.
  input logic csr_tsr,  ///< `mstatus.TSR`: trap `SRET` in S mode.
  input logic csr_tvm,  ///< `mstatus.TVM`: trap `SFENCE.VMA` in S mode.
  input logic scalar_is_mem,  ///< Scalar memory operation in EX.
  input logic scalar_mem_ready,  ///< Scalar memory address is prepared.
  input logic is_vec_mem,  ///< Vector memory operation in EX.
  input logic vmem_active,  ///< Vector memory sequencer is active.
  input logic vmem_done,  ///< Vector memory sequencer completed.
  input logic [31:0] mem_access_addr,  ///< Active virtual memory access address.
  input logic dmem_lu_fault,  ///< MMU raised a data page fault.
  input logic [3:0] dmem_lu_fault_cause,  ///< Data page-fault cause code.
  /// @}
  /// @name Branch comparator and prediction inputs
  /// @{
  input logic branch_equal,  ///< `rs1_fwd == rs2_fwd`.
  input logic branch_signed_lt,  ///< Signed `rs1_fwd < rs2_fwd`.
  input logic branch_unsigned_lt,  ///< Unsigned `rs1_fwd < rs2_fwd`.
  input logic [31:0] ex_branch_target,  ///< `idex_pc + idex_imm`.
  input logic [31:0] ex_jump_target,  ///< Masked JALR target address.
  input logic idex_pred_taken,  ///< Prediction attached to the instruction.
  input logic idex_pred_target_match,  ///< Direct prediction matches immediate.
  input logic idex_pred_jalr_aligned,  ///< Predicted JALR target is aligned.
  input logic [30:0] idex_pred_jalr_base,  ///< Predicted JALR target base without carry.
  input logic [30:0] idex_pred_jalr_carry,  ///< Predicted JALR target base with carry.
  input logic lu_stall,  ///< MMU/cache lookup is stalled.
  input logic vec_mem_hold,  ///< Vector/memory preparation holds fetch.
  /// @}
  /// @name Branch, redirect, and synchronous trap outputs
  /// @{
  output logic ex_branch_taken,  ///< Resolved conditional branch direction.
  output logic ex_mem_misaligned,  ///< Active memory address is misaligned.
  output logic ex_trap,  ///< Instruction raises a synchronous exception.
  output logic [31:0] ex_trap_cause,  ///< Synchronous exception cause.
  output logic [31:0] ex_trap_tval,  ///< Synchronous exception trap value.
  output logic ex_redirect,  ///< Instruction requires a frontend redirect.
  output logic [31:0] sync_cause_candidate,  ///< Retimed synchronous cause candidate.
  output logic [31:0] sync_tval_candidate,  ///< Retimed synchronous tval candidate.
  output logic sync_target_candidate  ///< Retimed tval comes from deferred target sum.
  /// @}
);

  logic ex_priv_illegal;
  logic [31:0] ex_ecall_cause;
  logic ex_target_misaligned;
  logic branch_mispredict;
  logic unused_inputs;
  assign unused_inputs = ^{ex_jump_target[31:2], ex_jump_target[0]};

  // ------------------------------------ Privilege and exception selection
  always_comb begin
    ex_priv_illegal = 1'b0;
    ex_ecall_cause = `RV32_CAUSE_ECALL_M;
    if (idex_valid) begin
      if (idex_mret && (csr_priv != `RV32_PRIV_M)) begin
        ex_priv_illegal = 1'b1;
      end
      if (idex_sret &&
          ((csr_priv == `RV32_PRIV_U) || ((csr_priv == `RV32_PRIV_S) && csr_tsr))) begin
        ex_priv_illegal = 1'b1;
      end
      if (idex_is_sfence &&
          ((csr_priv == `RV32_PRIV_U) || ((csr_priv == `RV32_PRIV_S) && csr_tvm))) begin
        ex_priv_illegal = 1'b1;
      end
      case (csr_priv)
        `RV32_PRIV_U: begin
          ex_ecall_cause = `RV32_CAUSE_ECALL_U;
        end
        `RV32_PRIV_S: begin
          ex_ecall_cause = `RV32_CAUSE_ECALL_S;
        end
        default: begin
          ex_ecall_cause = `RV32_CAUSE_ECALL_M;
        end
      endcase
    end
  end

  // ---------------------------------------- Branch, trap, redirect, MRET
  always_comb begin
    ex_branch_taken = 1'b0;
    ex_mem_misaligned = 1'b0;
    ex_target_misaligned = 1'b0;
    ex_trap = 1'b0;
    ex_trap_cause = 32'd0;
    ex_trap_tval = 32'd0;
    ex_redirect = 1'b0;
    branch_mispredict = 1'b0;
    if (idex_valid) begin
      if (idex_is_branch) begin
        case (idex_funct3)
          3'b000: ex_branch_taken = branch_equal;
          3'b001: ex_branch_taken = !branch_equal;
          3'b100: ex_branch_taken = branch_signed_lt;
          3'b101: ex_branch_taken = !branch_signed_lt;
          3'b110: ex_branch_taken = branch_unsigned_lt;
          3'b111: ex_branch_taken = !branch_unsigned_lt;
          default: ex_branch_taken = 1'b0;
        endcase
      end

      if ((scalar_is_mem && scalar_mem_ready) || (is_vec_mem && vmem_active && !vmem_done)) begin
        case (idex_funct3 == 3'b110 ? 3'b010 : idex_funct3)
          3'b001, 3'b101: ex_mem_misaligned = mem_access_addr[0];
          3'b010: ex_mem_misaligned = |mem_access_addr[1:0];
          default: ex_mem_misaligned = 1'b0;
        endcase
      end

      if (idex_is_branch && ex_branch_taken) begin
        ex_target_misaligned = |ex_branch_target[1:0];
      end else if (idex_is_jal) begin
        ex_target_misaligned = |ex_branch_target[1:0];
      end else if (idex_is_jalr) begin
        ex_target_misaligned = ex_jump_target[1];
      end

      // A branch can also have a misaligned fall-through address. Check
      // its origin without involving the late branch direction compare.
      if (idex_is_branch && (|idex_pc[1:0])) begin
        ex_trap = 1'b1;
        ex_trap_cause = `RV32_CAUSE_INSTR_MISALIGNED;
        ex_trap_tval = idex_pc;
      end else if (idex_ifault) begin
        ex_trap = 1'b1;
        ex_trap_cause = `RV32_CAUSE_INSTR_PAGE_FAULT;
        ex_trap_tval = idex_pc;
      end else if (idex_illegal || ex_csr_illegal || ex_priv_illegal || vec_start_illegal ||
                   vec_mem_sew_illegal) begin
        ex_trap = 1'b1;
        ex_trap_cause = `RV32_CAUSE_ILLEGAL;
        ex_trap_tval = idex_instr;
      end else if (idex_ebreak) begin
        ex_trap = 1'b1;
        ex_trap_cause = `RV32_CAUSE_BREAKPOINT;
      end else if (idex_ecall) begin
        ex_trap = 1'b1;
        ex_trap_cause = ex_ecall_cause;
      end else if (ex_target_misaligned) begin
        ex_trap = 1'b1;
        ex_trap_cause = `RV32_CAUSE_INSTR_MISALIGNED;
        ex_trap_tval = idex_is_jalr ? ex_jump_target : ex_branch_target;
      end else if (dmem_lu_fault) begin
        ex_trap = 1'b1;
        ex_trap_cause = {28'd0, dmem_lu_fault_cause};
        ex_trap_tval = mem_access_addr;
      end else if (ex_mem_misaligned) begin
        ex_trap = 1'b1;
        ex_trap_cause = (idex_is_store || idex_is_amo || idex_is_sc || idex_is_vstore) ?
                        `RV32_CAUSE_STORE_MISALIGNED : `RV32_CAUSE_LOAD_MISALIGNED;
        ex_trap_tval = mem_access_addr;
      end

      if (idex_is_branch) begin
        branch_mispredict = (ex_branch_taken != idex_pred_taken) ||
                            (ex_branch_taken && !idex_pred_target_match);
      end else if (idex_is_jal) begin
        branch_mispredict = !(idex_pred_taken && idex_pred_target_match);
      end else if (idex_is_jalr) begin
        branch_mispredict = !idex_pred_taken || !idex_pred_jalr_aligned ||
                            ((rs1_fwd[0] && idex_imm_lsb) ?
                             (rs1_fwd[31:1] != idex_pred_jalr_carry[30:0]) :
                             (rs1_fwd[31:1] != idex_pred_jalr_base[30:0]));
      end else begin
        // A stale taken prediction must also be repaired if the fetched
        // word is no longer a control transfer (e.g. after an alias).
        branch_mispredict = idex_pred_taken && !lu_stall && !vec_mem_hold;
      end

      ex_redirect = ex_trap || is_satp_write || idex_mret || idex_sret || branch_mispredict;
    end
  end

  // Payload class is known independently of exception validity. Capture
  // synchronous and interrupt candidates before the late branch/target
  // decision; one registered event-kind bit selects them during entry.
  always_comb begin
    sync_cause_candidate = (idex_is_store || idex_is_amo || idex_is_sc || idex_is_vstore) ?
                           `RV32_CAUSE_STORE_MISALIGNED : `RV32_CAUSE_LOAD_MISALIGNED;
    sync_tval_candidate = mem_access_addr;
    sync_target_candidate = 1'b0;
    if (idex_is_branch && (|idex_pc[1:0])) begin
      sync_cause_candidate = `RV32_CAUSE_INSTR_MISALIGNED;
      sync_tval_candidate = idex_pc;
    end else if (idex_ifault) begin
      sync_cause_candidate = `RV32_CAUSE_INSTR_PAGE_FAULT;
      sync_tval_candidate = idex_pc;
    end else if (idex_illegal || ex_csr_illegal || ex_priv_illegal || vec_start_illegal ||
                 vec_mem_sew_illegal) begin
      sync_cause_candidate = `RV32_CAUSE_ILLEGAL;
      sync_tval_candidate = idex_instr;
    end else if (idex_ebreak || idex_ecall) begin
      sync_cause_candidate = idex_ebreak ? `RV32_CAUSE_BREAKPOINT : ex_ecall_cause;
      sync_tval_candidate = 32'd0;
    end else if (idex_is_branch || idex_is_jal || idex_is_jalr) begin
      sync_cause_candidate = `RV32_CAUSE_INSTR_MISALIGNED;
      sync_tval_candidate = 32'd0;
      sync_target_candidate = 1'b1;
    end else if (dmem_lu_fault) begin
      sync_cause_candidate = {28'd0, dmem_lu_fault_cause};
    end
  end

endmodule : roco_cpu_ex_trap
