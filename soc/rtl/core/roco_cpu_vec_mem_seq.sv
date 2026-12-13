/// @file roco_cpu_vec_mem_seq.sv
/// @brief Unit-stride vector memory element sequencer.
///
/// @details
/// Issues one vector memory element per cycle while the execute stage holds
/// the vector instruction. The memory stage commits one element per cycle
/// behind it. Address increments are registered and only advance after a
/// successful lookup, so a cache or MMU miss preserves the current element
/// address.
///
/// The last cycle issues no request, which keeps the next instruction from
/// reaching EX while MEM is still writing the final element. A zero-length
/// operation retires as a single no-op instruction without a memory
/// request.
///
/// The module also owns `vstart` update policy: a restartable vector
/// instruction clears it, while a trapped vector memory operation records
/// the element that faulted. Reductions are not restartable and are
/// rejected in EX before this sequencer runs.
///
/// @note Only LMUL=1 is implemented. A nonzero vector memory operation must
/// use the configured SEW; a mismatched EEW would need a multi-register
/// group. Empty operations retire without checking the width.
///
/// @see roco_cpu_ex_stage
/// @see roco_cpu_mem_stage

`default_nettype none

/// @brief Element counter, address incrementer, and vstart policy.
///
/// @details
/// `vmem_start_addr` adds the vstart restart offset to the forwarded base
/// in parallel for the two possible EX operand sources. The registered
/// `vmem_base` is the only address presented to the MMU/cache lookup
/// network.
module roco_cpu_vec_mem_seq (
  input logic clk,  ///< Core clock.
  input logic rst,  ///< Asynchronous, active-high reset.
  input logic idex_valid,  ///< ID/EX holds a live instruction.
  input logic is_vec,  ///< ID/EX instruction is a vector operation.
  input logic is_vec_mem,  ///< ID/EX instruction is a vector load or store.
  input logic scalar_is_mem,  ///< ID/EX instruction is a scalar memory operation.
  input logic scalar_mem_ready,  ///< Scalar memory address is already held.
  input logic [2:0] funct3,  ///< Vector memory width encoding.
  input logic [127:0] vd_data,  ///< Current vector destination value.
  input logic [31:0] vec_vstart,  ///< Element restart index.
  input logic [4:0] vec_vl,  ///< Current vector length.
  input logic [2:0] vec_vtype_sew,  ///< Configured element width.
  input logic [31:0] memory_addr,  ///< Scalar address captured in EX.
  input logic idex_rs1_from_mem,  ///< Base operand must merge the MEM result.
  input logic idex_rs1_from_rf,  ///< Base operand came from the register file.
  input logic [31:0] mem_data,  ///< Final MEM result.
  input logic [31:0] idex_rs1_val,  ///< rs1 value captured in ID.
  input logic lu_stall,  ///< MMU/cache lookup has not completed.
  input logic halt,  ///< Freeze the sequencer.
  input logic fence_hold,  ///< A fence is draining the memory system.
  input logic cancel_ex,  ///< A trap or MEM redirect cancels the instruction.
  input logic vec_fault,  ///< The vector instruction already faulted.
  input logic trap_capture,  ///< A trap is being captured this cycle.
  input logic ex_trap,  ///< The current instruction raises a trap.
  input logic vec_arith_prepare,  ///< Arithmetic operands are being prepared.
  output logic [4:0] vmem_idx,  ///< Current element index.
  output logic [4:0] vmem_total,  ///< Number of elements in the operation.
  output logic vmem_active,  ///< A vector memory sequence is running.
  output logic [4:0] vmem_k,  ///< Registered next element index.
  output logic [31:0] vmem_addr,  ///< Address presented to the lookup.
  output logic vmem_done,  ///< No more elements to issue.
  output logic vmem_noop,  ///< Zero-length operation; retire without a request.
  output logic vmem_issue,  ///< Issue the current element this cycle.
  output logic vmem_hold,  ///< Hold the front end for vector memory.
  output logic [31:0] vmem_start_addr,  ///< Base plus vstart restart offset.
  output logic [31:0] vmem_store_data,  ///< Store element, lane-aligned.
  output logic [3:0] vmem_be,  ///< Store byte enables.
  output logic [2:0] vec_elem_sew,  ///< Element width selected by funct3.
  output logic vec_mem_sew_illegal,  ///< EEW does not match the configured SEW.
  output logic vec_vstart_we,  ///< Update vstart this cycle.
  output logic [4:0] vec_vstart_data  ///< New vstart value.
);

  logic [1:0] vmem_shift;
  logic [31:0] vmem_stride;
  logic [31:0] vmem_base;
  logic [31:0] vec_store_elem;
  logic unused_vec_vstart;
  assign unused_vec_vstart = ^vec_vstart[31:5];

  assign vmem_idx = vmem_active ? vmem_k : vec_vstart[4:0];
  assign vmem_total = vec_vl;
  assign vmem_noop = !vmem_active && (vec_vstart[4:0] >= vmem_total);
  assign vmem_done = vmem_noop || (vmem_active && (vmem_k >= vmem_total));
  assign vmem_issue = is_vec_mem && idex_valid && vmem_active && !vmem_done && !vec_fault &&
                      !halt && !fence_hold;
  assign vmem_hold = is_vec_mem && idex_valid && !vmem_done;

  // Element size in bytes: e8, e16 or e32.
  assign vmem_shift = (funct3 == 3'b000) ? 2'd0 : (funct3 == 3'b101) ? 2'd1 : 2'd2;
  assign vmem_stride = 32'd1 << vmem_shift;
  // Vector unit-stride addresses have no scalar immediate. Add the restart
  // offset in parallel for the two possible EX operand sources.
  assign vmem_start_addr =
      ({32{idex_rs1_from_mem}} & (mem_data + ({27'd0, vec_vstart[4:0]} << vmem_shift))) |
      ({32{idex_rs1_from_rf}} & (idex_rs1_val + ({27'd0, vec_vstart[4:0]} << vmem_shift)));
  assign vmem_addr = vmem_base;

  always_comb begin
    case (funct3)
      3'b000: begin
        vmem_be = 4'b0001 << vmem_addr[1:0];
      end
      3'b101: begin
        vmem_be = 4'b0011 << vmem_addr[1:0];
      end
      default: begin
        vmem_be = 4'b1111;
      end
    endcase
  end

  always_comb begin
    case (funct3)
      3'b000: begin
        vec_store_elem = {24'd0, vd_data[8*vmem_idx+:8]};
      end
      3'b101: begin
        vec_store_elem = {16'd0, vd_data[16*vmem_idx[2:0]+:16]};
      end
      default: begin
        vec_store_elem = vd_data[32*vmem_idx[1:0]+:32];
      end
    endcase
  end

  assign vmem_store_data = vec_store_elem << {vmem_addr[1:0], 3'b000};
  assign vec_elem_sew = (funct3 == 3'b000) ? 3'd0 : (funct3 == 3'b101) ? 3'd1 : 3'd2;
  assign vec_mem_sew_illegal = is_vec_mem && vec_vl != 0 && vec_elem_sew != vec_vtype_sew;

  assign vec_vstart_we = !vec_arith_prepare && idex_valid && (is_vec || is_vec_mem) &&
                         !halt && !fence_hold && !cancel_ex &&
                         ((trap_capture && is_vec_mem) ||
                          (!ex_trap && (!is_vec_mem || vmem_done)));
  assign vec_vstart_data = (trap_capture && is_vec_mem) ? vmem_idx : 5'd0;

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      vmem_active <= 1'b0;
      vmem_k <= '0;
      vmem_base <= '0;
    end else if (cancel_ex) begin
      vmem_active <= 1'b0;
      vmem_k <= '0;
    end else if (!halt && !fence_hold) begin
      if (!is_vec_mem || !idex_valid || vmem_done) begin
        vmem_active <= 1'b0;
        vmem_k <= '0;
        // Share the registered lookup address with scalar memory ops so
        // EX drives the MMU/cache index straight out of one flop bank.
        if (scalar_is_mem && idex_valid && !scalar_mem_ready) begin
          vmem_base <= memory_addr;
        end
      end else if (!vmem_active) begin
        vmem_active <= 1'b1;
        // Capture the forwarded base and restart offset before any lookup.
        vmem_k <= vec_vstart[4:0];
        vmem_base <= vmem_start_addr;
      end else if (!lu_stall) begin
        vmem_k <= vmem_idx + 5'd1;
        vmem_base <= vmem_base + vmem_stride;
      end
    end
  end

endmodule : roco_cpu_vec_mem_seq
