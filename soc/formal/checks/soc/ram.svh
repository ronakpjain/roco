`include "checks/common/axi_ram_burst.svh"

// Discharge the SDRAM slave's address-shape requirements at the actual
// crossbar output, with every SoC master and the controller still present.
initial assume (rst);
logic f_ram_past, f_ram_write_is_boot;
logic f_ram_write_is_d0, f_ram_write_is_d1;
logic [4:0] f_ram_write_left;
logic [31:2] f_last_lookup_word, f_last_lookup_word1;
logic [31:0] f_instruction_addr, f_instruction1_addr;
logic f_instruction_sdram, f_instruction1_sdram;
`ifdef ROCO_SOC_DC_CLIENT_FORMAL
logic f_dc_pending, f_dc1_pending;
logic [22:0] f_dc_word, f_dc1_word;
logic [4:0] f_dc_read_left, f_dc1_read_left;
logic [2:0] f_ic_read_left, f_ic1_read_left;
`endif
initial f_ram_past = 1'b0;

// Mirror the peripheral commit decodes so boot-epoch invariants stay visible
// in jobs that do not compile the control checker.
logic f_ram_mmio_commit, f_ram_warm_commit;
assign f_ram_mmio_commit =
    (dmem0_req && dmem0_valid && !dmem0_in_sdram && mmio0_done) ||
    (dmem1_req && dmem1_valid && !dmem1_in_sdram && mmio1_done);
assign f_ram_warm_commit = f_ram_mmio_commit && pwrite &&
    (pstrb == 4'hF) && (paddr[15:0] == 16'h010c) &&
    (pwdata[1:0] == 2'b00) && (pwdata[31:25] == 7'd8);

always_ff @(posedge clk) begin
  f_ram_past <= 1'b1;
  f_instruction_addr <= imem0_addr;
  f_instruction_sdram <= imem0_in_sdram;
  f_instruction1_addr <= imem1_addr;
  f_instruction1_sdram <= imem1_in_sdram;
  if (rst) begin
    {f_ram_write_left, f_ram_write_is_d0, f_ram_write_is_d1, f_ram_write_is_boot,
     f_last_lookup_word, f_last_lookup_word1} <= '0;
`ifdef ROCO_SOC_DC_CLIENT_FORMAL
    {f_dc_read_left, f_dc1_read_left, f_ic_read_left, f_ic1_read_left} <= '0;
`endif
  end else begin
`ifdef ROCO_SOC_DC_CLIENT_FORMAL
    // Native burst counters used by the D-cache memory cross-checks.  The
    // beat-order assertions live in the cache unit jobs; the counters remain
    // accurate for the memory composition.
    if (ic0_mem_req && ic0_mem_ready) f_ic_read_left <= 3'(ic0_mem_len) + 3'd1;
    if (ic0_mem_rvalid && f_ic_read_left != 0) f_ic_read_left <= f_ic_read_left - 3'd1;
    if (ic1_mem_req && ic1_mem_ready) f_ic1_read_left <= 3'(ic1_mem_len) + 3'd1;
    if (ic1_mem_rvalid && f_ic1_read_left != 0) f_ic1_read_left <= f_ic1_read_left - 3'd1;
    if (dc0_mem_req && dc0_mem_ready && !dc0_mem_we) f_dc_read_left <= 5'(dc0_mem_len) + 5'd1;
    if (dc0_mem_rvalid && f_dc_read_left != 0) f_dc_read_left <= f_dc_read_left - 5'd1;
    if (dc1_mem_req && dc1_mem_ready && !dc1_mem_we) f_dc1_read_left <= 5'(dc1_mem_len) + 5'd1;
    if (dc1_mem_rvalid && f_dc1_read_left != 0) f_dc1_read_left <= f_dc1_read_left - 5'd1;
`endif
    assert (f_boot_write_left == (f_boot_write_owned ? 5'd1 : 5'd0));
    if (boot_cache_maintenance) assert (!f_boot_write_owned);
    if (f_ram_past && !$past(rst)) begin
      assert (imem0_rsp_valid == (f_instruction_sdram ? ic0_cpu_rsp : i0_unc_rsp));
      if (imem0_rsp_valid) begin
        assert (imem0_rsp_addr == f_instruction_addr);
        assert (imem0_rsp_data == (f_instruction_sdram ? ic0_cpu_rsp_data : 32'd0));
      end
      assert (imem1_rsp_valid == (f_instruction1_sdram ? ic1_cpu_rsp : i1_unc_rsp));
      if (imem1_rsp_valid) begin
        assert (imem1_rsp_addr == f_instruction1_addr);
        assert (imem1_rsp_data == (f_instruction1_sdram ? ic1_cpu_rsp_data : 32'd0));
      end
      if ($past(dc0_mem_req && !dc0_mem_ready))
        assume ($stable({dc0_mem_req, dc0_mem_we, dc0_mem_word_addr, dc0_mem_len}));
      if ($past(dc0_mem_wvalid && !dc0_mem_wready))
        assume ($stable({dc0_mem_wvalid, dc0_mem_wdata, dc0_mem_wbe}));
      if ($past(dc1_mem_req && !dc1_mem_ready))
        assume ($stable({dc1_mem_req, dc1_mem_we, dc1_mem_word_addr, dc1_mem_len}));
      if ($past(dc1_mem_wvalid && !dc1_mem_wready))
        assume ($stable({dc1_mem_wvalid, dc1_mem_wdata, dc1_mem_wbe}));
    end
`ifdef ROCO_SOC_DC_CLIENT_FORMAL
    if (!core0_rst) begin
      assert (f_dc_pending == (f_mem_packet && dmem0_in_sdram));
      if (f_dc_pending) assert (f_dc_word == f_last_lookup_word[24:2]);
      // dmem0_req is level-held through stalls; only the retire cycle
      // (cm_ready) may observe a ready cache commit.
      if (dmem0_req && dmem0_in_sdram && dc0_cm_ready) begin
        assert (f_dc_pending && dmem0_addr[24:2] == f_dc_word);
      end
      if (dmem0_lu_valid && dmem0_lu_in_sdram) begin
        assert (!f_dc_pending || (dmem0_req && dmem0_in_sdram));
        f_dc_pending <= 1'b1;
        f_dc_word <= dmem0_lu_addr[24:2];
      end else if (dmem0_req && dmem0_in_sdram && dc0_cm_ready) f_dc_pending <= 1'b0;
    end
    if (!core1_rst) begin
      assert (f_dc1_pending == (f_mem_packet1 && dmem1_in_sdram));
      if (f_dc1_pending) assert (f_dc1_word == f_last_lookup_word1[24:2]);
      if (dmem1_req && dmem1_in_sdram && dc1_cm_ready) begin
        assert (f_dc1_pending && dmem1_addr[24:2] == f_dc1_word);
      end
      if (dmem1_lu_valid && dmem1_lu_in_sdram) begin
        assert (!f_dc1_pending || (dmem1_req && dmem1_in_sdram));
        f_dc1_pending <= 1'b1;
        f_dc1_word <= dmem1_lu_addr[24:2];
      end else if (dmem1_req && dmem1_in_sdram && dc1_cm_ready) f_dc1_pending <= 1'b0;
    end
`endif
    if (dmem0_lu_valid) f_last_lookup_word <= dmem0_lu_addr;
    if (dmem1_lu_valid) f_last_lookup_word1 <= dmem1_lu_addr;
    // Count the real downstream AW/W handshakes. Link the observed
    // burst to the selected master, even across indefinitely long stalls.
    if (ram_aw.valid && ram_awready) begin
      f_ram_write_left <= 5'(ram_aw.len) + 5'd1;
      f_ram_write_is_d0 <= f_ram_wowner == 4'd1;
      f_ram_write_is_d1 <= f_ram_wowner == 4'd6;
      f_ram_write_is_boot <= f_ram_wowner == 4'd2;
    end
    // WLAST/count correctness is owned by the crossbar and adapter contracts.
    // Keep the counter in step for the memory jobs that share this state.
    if (ram_w.valid && ram_wready && f_ram_write_left != 0)
      f_ram_write_left <= f_ram_write_left - 1'b1;
    // Boot-epoch invariants. They keep the loader's parse phase, the released
    // CPU and a committed warm entry consistent, which makes the boot_restart
    // assertion below inductive instead of true only on reset-reachable traces.
    if (!BOOT_OVERRIDE) begin
      if (f_ram_warm_commit) assert (boot_release);
      assert (!warm_active || boot_done);
      assert (!boot_busy || (!boot_done && !warm_active && !boot_release));
    end
    if (boot_restart && !BOOT_OVERRIDE) assert (boot_done || $past(boot_done));
    if (boot_restart && !BOOT_OVERRIDE) begin
      assert (!core0_rst);
      assert (!boot_mem_req && !boot_mem_wvalid);
    end
    if (f_ram_past && !$past(rst)) begin
      assert (boot_release == $past(boot_done_eff));
      // The crossbar's slave-port contract proves these holds from master
      // stability; assume them here so the SoC composition can focus on
      // ownership, native burst order and boot maintenance.
      if ($past(ram_ar.valid && !ram_arready)) assume ($stable(ram_ar));
      if ($past(ram_aw.valid && !ram_awready)) assume ($stable(ram_aw));
      if ($past(ram_w.valid && !ram_wready)) assume ($stable(ram_w));
    end
`ifdef ROCO_SOC_DC_CLIENT_FORMAL
    if (f_mem_packet) begin
      assert (dmem0_addr[31:2] == f_last_lookup_word);
      assert (dmem0_in_sdram == (dmem0_addr[31:25] == 7'd8));
      if (dmem0_lu_valid) assert (dmem0_req);
    end
    if (f_mem_packet1) begin
      assert (dmem1_addr[31:2] == f_last_lookup_word1);
      assert (dmem1_in_sdram == (dmem1_addr[31:25] == 7'd8));
      if (dmem1_lu_valid) assert (dmem1_req);
    end
`endif
`ifdef ROCO_SOC_DC_CLIENT_FORMAL
    if (dmem0_valid || dmem0_req) assert (f_mem_packet);
    if (dmem1_valid || dmem1_req) assert (f_mem_packet1);
`endif
    cover (imem0_req);
    cover (imem1_req);
    cover (ic0_mem_req);
    cover (ic1_mem_req);
    cover (dc0_mem_req);
    cover (dc1_mem_req);
    cover (dmem0_req);
    cover (dmem1_req);
    cover (dmem0_req && dmem0_we);
    cover (dmem1_req && dmem1_we);
    cover (ram_ar.valid);
    cover (ram_aw.valid);
    cover (ram_w.valid);
    cover (boot_mem_req && boot_mem_ready);
    if (ram_ar.valid) assert (ram_burst(ram_ar.addr, ram_ar.len, ram_ar.size, ram_ar.burst));
    if (ram_aw.valid) assert (ram_burst(ram_aw.addr, ram_aw.len, ram_aw.size, ram_aw.burst));
  end
`ifdef ROCO_SOC_DC_CLIENT_FORMAL
  // CPU reset cancels its packet, but does not reset the cache. This
  // monitor proves ownership within a CPU epoch only; cache cancellation
  // across UART boot restart remains a separate composition obligation.
  if (core0_rst) {f_dc_pending, f_dc_word} <= '0;
  if (core1_rst) {f_dc1_pending, f_dc1_word} <= '0;
`endif
end
