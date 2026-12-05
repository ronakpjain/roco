// Observe the real fence handshake without assuming CPU or RAM traffic.
// The sequencer can serve either hart; track the actual owner and check the
// matching completion signal instead of treating every fence as hart 0's.
initial assume (rst);
logic f_fence_pending, f_fence_clean, f_fence_drained;
logic f_fence_history;
logic f_boot_epoch, f_boot_clean, f_boot_invalidated;
initial f_fence_history = 1'b0;

// A demand fence completes when the owner's cache is clean.  Boot
// maintenance cleans both caches because neither hart is trusted yet.
// Use the sequencer's own owner signal so induction cannot invent a
// different hart than the one whose flush is actually running.
logic f_flush_done;
assign f_flush_done = boot_cache_maintenance
    ? (dcache_flush_done0 && dcache_flush_done1)
    : (fence_owner ? dcache_flush_done1 : dcache_flush_done0);
logic f_fence_done;
assign f_fence_done = fence_done0 || fence_done1;

always_ff @(posedge clk) begin
  f_fence_history <= 1'b1;
  if (rst) begin
    {f_boot_epoch, f_boot_clean, f_boot_invalidated} <= '0;
  end else begin
    if ((boot_restart && !BOOT_OVERRIDE) || warm_restart) begin
      f_boot_epoch <= 1'b1;
      {f_boot_clean, f_boot_invalidated} <= '0;
    end else begin
      if (boot_cache_maintenance && f_flush_done) f_boot_clean <= 1'b1;
      if (boot_cache_maintenance && icache_flush) f_boot_invalidated <= 1'b1;
    end
  end
  if (rst) begin
    {f_fence_pending, f_fence_clean, f_fence_drained} <= '0;
  end else if ((boot_restart && !BOOT_OVERRIDE) ||
               warm_restart ||
               ((core0_fence_req || core1_fence_req) && fence_state == F_IDLE)) begin
    f_fence_pending <= 1'b1;
    {f_fence_clean, f_fence_drained} <= '0;
  end else if (f_fence_done) begin
    {f_fence_pending, f_fence_clean, f_fence_drained} <= '0;
  end else begin
    if (dcache_flush && f_flush_done) f_fence_clean <= 1'b1;
    if (f_fence_clean && c_ready_synced) f_fence_drained <= 1'b1;
  end

  if (!rst) begin
    if (!core0_rst) assert (boot_done_eff);
    if (fence_state != F_IDLE && !boot_cache_maintenance) assert (boot_done_eff && boot_release);
    if (f_boot_invalidated) assert (f_boot_clean);
    if (f_boot_epoch && !boot_cache_maintenance) assert (f_boot_clean && f_boot_invalidated);
    if (fence_state != F_IDLE)
      assert (core0_fence_req || core1_fence_req || core0_rst ||
              boot_cache_maintenance || warm_active);
    // The selected hart holds its request until its own done pulse.  Without
    // this, induction can pair an arbitrary monitor owner with the other
    // hart's cache-flush completion.
    if (fence_state != F_IDLE && !boot_cache_maintenance && !warm_active)
      assert (fence_owner ? core1_fence_req : core0_fence_req);
    // Warm maintenance has no demand-fence owner and is handled above.
    if (boot_cache_maintenance && (fence_state == F_DRAIN || fence_state == F_ICACHE))
      assert (f_boot_clean);
    if (boot_cache_maintenance) begin
      assert (core0_rst && !dmem0_req && !dmem0_lu_valid && !trace0_valid && !boot_mem_ready);
      assert (f_boot_epoch && fence_state != F_IDLE);
    end
    if (cache_rst)
      assert (boot_cache_maintenance && f_boot_clean && f_fence_drained && icache_flush);
    if (cache_rst) assert (f_dc_idle && !f_dc_lookup_pending);
    if (f_boot_epoch && boot_mem_req && boot_mem_ready)
      assert (f_boot_clean && f_boot_invalidated && !cache_rst && !boot_cache_maintenance);
    if (core0_fence_req) assert (!dmem0_req && !dmem0_lu_valid && !trace0_valid);
    if (core1_fence_req) assert (!dmem1_req && !dmem1_lu_valid && !trace1_valid);
    if (trace0_valid && trace0_instr[6:0] == 7'h0f && trace0_instr[14:12] == 3'd1)
      assert (fence_done0);
    if (trace1_valid && trace1_instr[6:0] == 7'h0f && trace1_instr[14:12] == 3'd1)
      assert (fence_done1);
    if (dcache_flush) assert (f_fence_pending && !f_fence_clean && !icache_flush);
    // The sequencer must hold the flush request until the owning cache
    // reports completion; the cache relies on that caller contract.
    if (f_fence_pending && !f_fence_clean) assert (dcache_flush);
    if (icache_flush) assert (f_fence_pending && f_fence_clean && f_fence_drained);
    if (f_fence_done) begin
      assert (f_fence_pending && f_fence_clean && f_fence_drained);
      assert (!dcache_flush && !icache_flush);
      if (fence_done0) assert (!ic0_cpu_rsp);
      if (fence_done1) assert (!ic1_cpu_rsp);
    end
    cover (core0_fence_req);
    cover (core1_fence_req);
    cover (dcache_flush);
    cover (icache_flush);
    cover (fence_done0);
    cover (fence_done1);
    cover (cache_rst);
    if (f_fence_history && !$past(rst)) begin
      if ($past(dcache_flush && !f_flush_done)) assert (dcache_flush);
      if ($past(ic0_mem_req && !ic0_mem_ready))
        assert ($stable({ic0_mem_req, ic0_mem_word_addr, ic0_mem_len}));
      if ($past(ic1_mem_req && !ic1_mem_ready))
        assert ($stable({ic1_mem_req, ic1_mem_word_addr, ic1_mem_len}));
      if (icache_flush) assert ($past(c_ready_synced && f_fence_clean));
      if (f_fence_done) assert ($past(icache_flush));
    end

    // Check the actual SoC's phase correspondence, not an assumption
    // about the controller's hidden state at the induction boundary.
    assert (f_fence_pending == (fence_state != F_IDLE || f_fence_done));
    assert (f_fence_clean == (fence_state == F_DRAIN || fence_state == F_ICACHE || f_fence_done));
    assert (f_fence_drained == (fence_state == F_ICACHE || f_fence_done));
    assert (dcache_flush == (fence_state == F_DCACHE));
    assert (icache_flush == (fence_state == F_ICACHE));
  end
end
