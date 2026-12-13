// verilog_syntax: parse-as-module-body
`ifdef ROCO_RVFI_PC_CHECKS
always @(posedge clk) begin
  if (!rst) begin
    // This fetch set has no CSR writes. The M-mode trap vector stays at
    // reset, including while a synchronous exception is pending.
    assert (!csr_wr_en && unused_csr_mtvec == 0);
    if (trap_pending) assert (!trap_is_irq_q);
    if (idex_valid && btb_update) assert (idex_pc[1:0] == 0);
  end
end
`endif
`ifdef ROCO_RVFI_NO_DIV_CHECKS
// The fetch set contains no CSR access to the translation base or mode
// registers, no interrupt or delegation state, and no instruction that
// returns from a trap. A committed write can therefore never target satp,
// mstatus, or the interrupt/delegation registers, which keeps the core in
// M mode with data translation disabled for the whole run.
always @(posedge clk) begin
`ifdef ROCO_RVFI_FORWARD_CHECKS
  // Needs the forward job's privilege and translation context: with priv
  // pinned to M mode and the interrupt registers never written, a free
  // mie/mip state stays quiescent.
  if (!rst && csr_priv == `RV32_PRIV_M) assert (!irq_req);
`endif
  if (!rst)
    assert (!(csr_wr_en && (csr_commit_addr_q == 12'h180 || csr_commit_addr_q == 12'h300 ||
                             csr_commit_addr_q == 12'h302 || csr_commit_addr_q == 12'h303 ||
                             csr_commit_addr_q == 12'h304 || csr_commit_addr_q == 12'h344)));
end
`endif

`ifdef ROCO_RVFI_RV32I_CHECKS
// The scalar faulting instruction must never produce a MEM packet. If
// trap entry waits for a CSR commit, cancellation must keep MEM empty.
always @(posedge clk) begin
  if (!rst && trap_pending && !trap_is_irq_q) assert (!exmem_valid);
end
`endif
