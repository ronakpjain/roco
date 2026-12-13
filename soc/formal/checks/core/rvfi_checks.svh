// verilog_syntax: parse-as-module-body
`ifdef ROCO_RVFI_PC_CHECKS
logic [31:0] saved_target, idex_successor, frontend_pc, after_mem_pc;
always @(posedge clk) begin
  if (if_consume) saved_target <= if_pred_target;
end
assign rvfi_mem_regwrite = exmem_regwrite;
assign idex_successor = idex_pred_taken ? saved_target : idex_pc + 32'd4;
assign frontend_pc = ex_redirect_en ? ex_redirect_pc : fetch_oldest_pc;
assign after_mem_pc = !ex_redirect_en && idex_valid ? idex_pc : frontend_pc;
assign rvfi_oldest_pc = rvfi_fwd_trap_pending ? rvfi_exception.pc :
                        exmem_valid ? exmem_pc : after_mem_pc;
always @(posedge clk) begin
  if (!rst) begin
    assert (!mem_redirect && !d_fault_q);
    assert (retire == (exmem_valid && !mem_wait));
    assert (!(rvfi_fwd_trap_pending && ex_redirect_en));
    if (ex_redirect_en) assert (ex_redirect_pc[1:0] == 0);
    if (idex_valid) begin
      assert (!idex_ifault && !idex_is_csr);
      assert (idex_pc[1:0] == 0);
      if ((idex_is_branch || idex_is_jal) && idex_pred_taken && idex_pred_target_match)
        assert (saved_target == idex_pc + idex_imm);
      if (idex_pred_jalr_aligned) begin
        assert (!saved_target[0]);
        assert (idex_pred_jalr_base[30:0] == saved_target[31:1] - idex_imm[31:1]);
        assert (idex_pred_jalr_carry[30:0] == idex_pred_jalr_base[30:0] - 31'd1);
      end
      if (!ex_redirect_en && !rvfi_fwd_trap_pending) begin
        assert (idex_successor == fetch_oldest_pc);
        // EX cannot depend on the live data of a long-latency MEM
        // producer; ID must have inserted the dependency bubble.
        if (!rvfi_fwd_mem_ready && (idex_rs1_from_mem || idex_rs2_from_mem))
          assert (exmem_valid && exmem_regwrite && !mem_result_late);
      end
    end
    if (exmem_valid) begin
      assert (rvfi_exmem.next_pc == after_mem_pc);
      if (rvfi_exmem.rs1 == 0) assert (rvfi_exmem.rs1_data == 0);
      if (rvfi_exmem.rs2 == 0) assert (rvfi_exmem.rs2_data == 0);
      assert (exmem_is_load == (exmem_instr[6:0] == 7'h03));
      assert (exmem_is_store == (exmem_instr[6:0] == 7'h23));
`ifdef ROCO_ATOMIC_STREAM_CHECKS
      assert (exmem_is_lr == (exmem_instr[6:0] == 7'h2f && exmem_instr[31:27] == 2));
      assert (exmem_is_sc == (exmem_instr[6:0] == 7'h2f && exmem_instr[31:27] == 3));
      assert (exmem_is_amo == (exmem_instr[6:0] == 7'h2f && !exmem_is_lr && !exmem_is_sc));
      if (exmem_is_lr || exmem_is_sc || exmem_is_amo) begin
        assert (exmem_alu == rvfi_exmem.vaddr && exmem_alu[1:0] == 0);
        assert (exmem_funct3 == 2 && exmem_be == 4'hf);
        assert (exmem_amo_op == exmem_instr[31:27]);
      end
`endif
      if (exmem_is_load || exmem_is_store) begin
        // Preserve the subword offset and access width even while the
        // packet waits; the ISA model's reported address is word-aligned.
        assert (exmem_alu == rvfi_exmem.vaddr);
        assert (exmem_funct3 == exmem_instr[14:12]);
        assert (exmem_alu[1:0] == rvfi_exmem.rs1_data[1:0] +
                (exmem_is_load ? exmem_instr[21:20] : exmem_instr[8:7]));
      end
    end
    // Exercise recovery from a stale taken prediction on a store.
    cover (rvfi_valid && ex_redirect_en && $past(
        idex_pred_taken && idex_is_store
    ) && |rvfi_mem_wmask);
`ifdef ROCO_RVFI_STALL_CHECKS
    cover ($past(ex_redirect_en && mem_wait && exmem_is_store) && retire && dmem_req);
`endif
  end
end
`endif

`ifdef ROCO_RVFI_GPR_WRITEBACK_CHECKS
// In the always-running RV32I harness, each reported write matches the
// scalar WB-stage output on the next cycle. Check that the divider
// cannot take the shared register-file port on that cycle.
logic writes_gpr;
assign writes_gpr = rvfi_valid && !rvfi_trap && rvfi_rd_addr != 0;
always @(posedge clk) begin
  if (!rst && !$past(rst)) begin
    assert (!(wb_we && div_wb_en));
    assert ((wb_we && wb_rd != 0) == $past(writes_gpr));
    if ($past(writes_gpr)) assert (wb_rd == $past(rvfi_rd_addr) && wb_data == $past(rvfi_rd_wdata));
  end
end
`endif

`ifdef ROCO_RVFI_FORWARD_CHECKS
`ifndef ROCO_SOC_GPR_FORWARD_FORMAL
// Inductive operand invariants for one watched architectural register.
// All are asserted, never assumed, so the reachability engine proves them
// together with the retirement property they support. fwd_hist0 is the
// value after the most recent retirement; fwd_hist1 the value before it.
// A live EX packet that captured its operand without the MEM-forwarding
// flag matches fwd_hist0, and the packet then in MEM cannot write the
// watched register: the ID hazard logic bubbles or flags every such pair.
// Held lookup operands and the EX/MEM and exception reports inherit the
// same relation, and the physical file lags one retirement behind WB.
logic [31:0] fwd_hist0, fwd_hist1;
logic fwd_watched_write, fwd_mem_w, fwd_watch_nonzero;
assign fwd_watched_write = rvfi_valid && !rvfi_trap && rvfi_rd_addr != 0 &&
                           rvfi_rd_addr == rvfi_gpr_watch_addr;
assign fwd_mem_w = exmem_valid && exmem_regwrite && exmem_rd == rvfi_gpr_watch_addr;
assign fwd_watch_nonzero = rvfi_gpr_watch_addr != 0;
assign rvfi_gpr_hist_value = fwd_hist0;
`ifdef ROCO_M_STREAM_CHECKS
logic fwd_div_write;
assign fwd_div_write = div_wb_en && div_wb_rd == rvfi_gpr_watch_addr;
`include "checks/core/m_stream.svh"
`endif
always_ff @(posedge clk or posedge rst) begin
  if (rst) begin
    fwd_hist0 <= '0;
    fwd_hist1 <= '0;
  end else begin
`ifdef ROCO_M_STREAM_CHECKS
    fwd_hist1 <= fwd_div_write ? div_wb_data : fwd_hist0;
    if (fwd_div_write) fwd_hist0 <= div_wb_data;
    else if (fwd_watched_write) fwd_hist0 <= rvfi_rd_wdata;
`else
    fwd_hist1 <= fwd_hist0;
    if (fwd_watched_write) fwd_hist0 <= rvfi_rd_wdata;
`endif
  end
end
always @(posedge clk) begin
  if (!rst) begin
    // Under the restricted fetch set this job uses, the translation base
    // and mode registers cannot enable translation, and only plain
    // FENCE appears. No translation retry or FENCE.I/SFENCE hold occurs.
    assert (!dmem_lu_stall && !fence_req);
    // The fetch set contains no privilege return and no CSR access to the
    // translation base or mode registers, so the core stays in M mode and
    // data translation stays disabled. The divider never launches, so its
    // destination tag stays at zero and a stale completion cannot take the
    // shared register-file port.
    assert (priv == 2'b11);
    assert (!(satp[31] && priv_data != 2'b11));
`ifndef ROCO_M_STREAM_CHECKS
    assert (div_rd == 0);
`endif
    // The excluded encoding classes cannot appear in live pipeline state
    // either: the queue invariants hold for accepted fetch words, and the
    // stage registers inherit them one edge later.
    if (idex_valid) begin
      assert (!idex_is_vec && !idex_is_vset && !idex_is_vload && !idex_is_vstore);
`ifndef ROCO_M_STREAM_CHECKS
      assert (!idex_is_mul);
`endif
`ifndef ROCO_ATOMIC_STREAM_CHECKS
      assert (!idex_is_amo && !idex_is_lr && !idex_is_sc);
`endif
      assert (!idex_is_sfence && !idex_is_fence_i && !idex_mret && !idex_sret);
      assert (!(idex_is_csr &&
                (idex_csr_addr == 12'h180 || idex_csr_addr == 12'h300 ||
                 idex_csr_addr == 12'h302 || idex_csr_addr == 12'h303 ||
                 idex_csr_addr == 12'h304 || idex_csr_addr == 12'h344)));
    end
    if (exmem_valid) begin
      assert (!exmem_is_vload && !exmem_is_vstore);
`ifndef ROCO_M_STREAM_CHECKS
      assert (!exmem_is_mul);
`endif
`ifndef ROCO_ATOMIC_STREAM_CHECKS
      assert (!exmem_is_amo && !exmem_is_lr && !exmem_is_sc);
`endif
    end
    if (wb_we && fwd_watch_nonzero && wb_rd == rvfi_gpr_watch_addr) assert (wb_data == fwd_hist0);
    assert (rvfi_gpr_watch_value == fwd_hist1);
    // The scoreboard advanced past hist1 only through a retirement whose
    // write is landing at the WB port right now. This alignment closes
    // the storage invariant's own inductive step.
    assert (fwd_hist0 == fwd_hist1 || (wb_we && fwd_watch_nonzero && wb_rd == rvfi_gpr_watch_addr));
    if (idex_valid && fwd_watch_nonzero && !idex_rs1_from_mem &&
        rvfi_idex_rs1 == rvfi_gpr_watch_addr) begin
      assert (idex_rs1_val == fwd_hist0);
      assert (!fwd_mem_w);
    end
    if (idex_valid && fwd_watch_nonzero && !idex_rs2_from_mem &&
        rvfi_idex_rs2 == rvfi_gpr_watch_addr) begin
      assert (idex_rs2_val == fwd_hist0);
      assert (!fwd_mem_w);
    end
    if (idex_valid && fwd_watch_nonzero && idex_rs1_from_mem && fwd_mem_w &&
        rvfi_idex_rs1 == rvfi_gpr_watch_addr)
      assert (mem_forward_data == commit_wdata);
    if (idex_valid && fwd_watch_nonzero && idex_rs2_from_mem && fwd_mem_w &&
        rvfi_idex_rs2 == rvfi_gpr_watch_addr)
      assert (mem_forward_data == commit_wdata);
    // A from-MEM capture reads its producer live out of MEM. While that
    // consumer is not itself waiting on a data lookup, the producer is
    // still the valid MEM packet: only the consumer's own lookup miss,
    // which switches it to its saved operands, can let MEM drain first.
    if (idex_valid && fwd_watch_nonzero && idex_rs1_from_mem &&
        !rvfi_fwd_mem_ready && !rvfi_fwd_cancel &&
        rvfi_idex_rs1 == rvfi_gpr_watch_addr)
      assert (fwd_mem_w);
    if (idex_valid && fwd_watch_nonzero && idex_rs2_from_mem &&
        !rvfi_fwd_mem_ready && !rvfi_fwd_cancel &&
        rvfi_idex_rs2 == rvfi_gpr_watch_addr)
      assert (fwd_mem_w);
    if (idex_valid && rvfi_fwd_mem_ready && !rvfi_fwd_cancel) begin
      // Scalar preparation waits for the previous MEM packet to drain.
      // This also holds when the prepared address will take a trap.
      assert (!exmem_valid);
      if (fwd_watch_nonzero && rvfi_idex_rs1 == rvfi_gpr_watch_addr)
        assert (rvfi_fwd_held_rs1 == fwd_hist0);
      if (fwd_watch_nonzero && rvfi_idex_rs2 == rvfi_gpr_watch_addr)
        assert (rvfi_fwd_held_rs2 == fwd_hist0);
    end
    if (exmem_valid && fwd_watch_nonzero && rvfi_exmem.rs1 == rvfi_gpr_watch_addr)
      assert (rvfi_exmem.rs1_data == fwd_hist0);
    if (exmem_valid && fwd_watch_nonzero && rvfi_exmem.rs2 == rvfi_gpr_watch_addr)
      assert (rvfi_exmem.rs2_data == fwd_hist0);
    if (rvfi_sync_exception && fwd_watch_nonzero && rvfi_exception.rs1 == rvfi_gpr_watch_addr)
      assert (rvfi_exception.rs1_data == fwd_hist0);
    if (rvfi_sync_exception && fwd_watch_nonzero && rvfi_exception.rs2 == rvfi_gpr_watch_addr)
      assert (rvfi_exception.rs2_data == fwd_hist0);
    cover (idex_valid && idex_rs1_from_mem && rvfi_idex_rs1 == rvfi_gpr_watch_addr);
    cover (idex_valid && !idex_rs1_from_mem && rvfi_idex_rs1 == rvfi_gpr_watch_addr &&
           fwd_hist0 != 0);
    cover (idex_valid && rvfi_fwd_mem_ready && rvfi_idex_rs1 == rvfi_gpr_watch_addr);
    cover (exmem_valid && rvfi_exmem.rs1 == rvfi_gpr_watch_addr && rvfi_exmem.rs1_data != 0);
    cover (rvfi_sync_exception && rvfi_exception.rs1 == rvfi_gpr_watch_addr);
  end
end
`endif
`endif

`ifdef ROCO_RVFI_INSN_CHECKS
// Instruction-identity chain for the semantic job: every live pipeline
// word stays within the fetch set the harness assumes at the response
// interface, so the upstream models can decode each retirement.
assign rvfi_fwd_idex_valid = idex_valid;
assign rvfi_fwd_exmem_valid = exmem_valid;
assign rvfi_fwd_idex_instr = idex_instr;
assign rvfi_fwd_exmem_instr = exmem_instr;
assign rvfi_fwd_exc_instr = rvfi_exception.instr;
`endif

`ifdef ROCO_RVFI_NO_DIV_INDUCTION
always @(posedge clk) begin
  if (!rst) begin
    assert (!satp[31]);
    assert (!satp_write);
  end
end
`endif

`ifdef ROCO_RVFI_NO_DIV_CHECKS
`ifndef ROCO_M_STREAM_CHECKS
always @(posedge clk) begin
  if (!rst) begin
    if (if_imem_rsp_valid)
      assert (!(if_imem_rsp_data[6:0] == 7'h33 && if_imem_rsp_data[31:25] == 1 &&
                if_imem_rsp_data[14]));
    if (idex_valid) begin
      assert (!(idex_instr[6:0] == 7'h33 && idex_instr[31:25] == 1 && idex_instr[14]));
      assert (!idex_is_div);
    end
    assert (!div_busy && !div_wb_en);
  end
end
`endif
`endif
