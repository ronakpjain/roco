// Cross-hart D-cache coherence invariants for the SoC composition.
//
// The single-cache checker proves data consistency at one watched word for
// hart0. Induction also needs both caches' metadata and the hub phase
// relations, because an arbitrary induction state can otherwise pair a hub
// flush with an unrelated cache writeback and duplicate the watched line in
// both caches.
localparam logic [22:0] F_COH_LINE_MASK = ~23'd7;
localparam logic [3:0] F_DS_IDLE    = 4'd0;
localparam logic [3:0] F_DS_START   = 4'd1;
localparam logic [3:0] F_DS_WB_REQ  = 4'd2;
localparam logic [3:0] F_DS_WB_RD   = 4'd3;
localparam logic [3:0] F_DS_WB_WR   = 4'd4;
localparam logic [3:0] F_DS_FILL_REQ= 4'd5;
localparam logic [3:0] F_DS_FILL    = 4'd6;
localparam logic [3:0] F_DS_FLUSH   = 4'd7;
localparam logic [3:0] F_DS_FL_REQ  = 4'd8;
localparam logic [3:0] F_DS_FL_RD   = 4'd9;
localparam logic [3:0] F_DS_FL_WR   = 4'd10;
localparam logic [2:0] F_H_IDLE   = 3'd0;
localparam logic [2:0] F_H_PROBE  = 3'd1;
localparam logic [2:0] F_H_SAMPLE = 3'd2;
localparam logic [2:0] F_H_FLUSH  = 3'd3;
localparam logic [2:0] F_H_GRANT  = 3'd4;
localparam logic [2:0] F_H_FILL   = 3'd5;
localparam logic [2:0] F_H_SETTLE = 3'd6;
localparam logic [1:0] F_AX_READ  = 2'd1;
localparam logic [1:0] F_AX_WRITE = 2'd2;
wire f_coh_dc0_wstate = (dc0_state == F_DS_WB_RD) ||
    (dc0_state == F_DS_WB_WR) || (dc0_state == F_DS_FL_RD) ||
    (dc0_state == F_DS_FL_WR);
wire f_coh_dc1_wstate = (dc1_state == F_DS_WB_RD) ||
    (dc1_state == F_DS_WB_WR) || (dc1_state == F_DS_FL_RD) ||
    (dc1_state == F_DS_FL_WR);

wire [3:0] f_coh_owner_state = hub_owner ? dc1_state : dc0_state;
wire [22:0] f_coh_owner_miss = hub_owner ? dc1_miss_line : dc0_miss_line;
wire f_coh_owner_filling = hub_owner ? dc1_filling : dc0_filling;
wire f_coh_owner_hit_h = hub_owner ? dc1_probe_hit[1] : dc0_probe_hit[1];
wire f_coh_peer_hit_h = hub_owner ? dc0_probe_hit[1] : dc1_probe_hit[1];
wire f_coh_peer_dirty_h = hub_owner ? dc0_probe_dirty[1] : dc1_probe_dirty[1];
wire f_coh_owner_hit_w = hub_owner ? dc1_probe_hit[0] : dc0_probe_hit[0];
wire f_coh_peer_hit_w = hub_owner ? dc0_probe_hit[0] : dc1_probe_hit[0];
wire f_coh_peer_probe_active = hub_owner ? dc0_probe_active : dc1_probe_active;
wire f_coh_owner_probe_active = hub_owner ? dc1_probe_active : dc0_probe_active;
wire f_coh_peer_snoop_q_valid = hub_owner ? dc0_snoop_q_valid : dc1_snoop_q_valid;
wire f_coh_peer_snoop_q_match = hub_owner ? dc0_snoop_q_match : dc1_snoop_q_match;
wire f_coh_peer_snoop_q_dirty = hub_owner ? dc0_snoop_q_dirty : dc1_snoop_q_dirty;
wire [22:0] f_coh_peer_snoop_line = hub_owner ? dc0_snoop_line : dc1_snoop_line;
wire f_coh_peer_snoop_wb = hub_owner ? hub_wb0 : hub_wb1;
wire f_coh_peer_snoop_wb_done = hub_owner ? hub_wb_done0 : hub_wb_done1;
wire f_coh_full0 = (dc0_state == F_DS_FLUSH) ||
    (!dc0_probe_active && (dc0_state == F_DS_FL_REQ ||
                           dc0_state == F_DS_FL_RD ||
                           dc0_state == F_DS_FL_WR));
wire f_coh_full1 = (dc1_state == F_DS_FLUSH) ||
    (!dc1_probe_active && (dc1_state == F_DS_FL_REQ ||
                           dc1_state == F_DS_FL_RD ||
                           dc1_state == F_DS_FL_WR));

always_ff @(posedge clk) begin
  if (!rst) begin
    assert (hub_state <= F_H_SETTLE);
    assert ((hub_addr & F_COH_LINE_MASK) == hub_addr);
    assert ((dc0_miss_line & F_COH_LINE_MASK) == dc0_miss_line);
    assert ((dc1_miss_line & F_COH_LINE_MASK) == dc1_miss_line);
    assert (!(dc0_probe_hit[0] && dc1_probe_hit[0]));
    assert (!(dc0_probe_dirty[0] && dc1_probe_dirty[0]));
    if (cache_rst) assert (hub_state == F_H_IDLE);
    if (core0_rst && !boot_cache_maintenance) begin
      assert (hub_state == F_H_IDLE);
      assert (dc0_state == F_DS_IDLE && dc1_state == F_DS_IDLE);
      assert (!dc0_filling && !dc1_filling);
      assert (!dc0_probe_active && !dc1_probe_active);
      assert (!dc0_lookup_valid && !dc1_lookup_valid);
      assert (!dc0_lookup_hit && !dc1_lookup_hit);
      assert (!dc0_pending_miss && !dc1_pending_miss);
      assert (!dc0_replay_lookup && !dc1_replay_lookup);
      assert (!dmem0_req && !dmem1_req);
      assert (!dmem0_lu_valid && !dmem1_lu_valid);
      assert (!dmem0_amo_read && !dmem1_amo_read);
    end
    if (boot_cache_maintenance && (fence_state == 2'd2 || fence_state == 2'd3)) begin
      assert (dc0_state == F_DS_IDLE && dc1_state == F_DS_IDLE);
      assert (!dc0_filling && !dc1_filling);
      assert (!dc0_probe_active && !dc1_probe_active);
      assert (!dc0_lookup_valid && !dc1_lookup_valid);
      assert (!dc0_replay_lookup && !dc1_replay_lookup);
      assert (!dmem0_req && !dmem1_req);
      assert (!dmem0_lu_valid && !dmem1_lu_valid);
      assert (!dmem0_amo_read && !dmem1_amo_read);
    end

    // A full-flush cache keeps its flush request asserted while it runs.
    if (f_coh_full0) assert (dcache_flush0);
    if (f_coh_full1) assert (dcache_flush1);

    // Each D-cache AXI master's transaction phase mirrors its cache state.
    if (!cache_rst) begin
      if (dc0_axi_state == F_AX_READ) assert (dc0_state == F_DS_FILL);
      if (dc0_state == F_DS_FILL) assert (dc0_axi_state == F_AX_READ);
      if (dc0_axi_state == F_AX_WRITE) assert (f_coh_dc0_wstate);
      if (f_coh_dc0_wstate) begin
        assert (dc0_axi_state == F_AX_WRITE);
        assert (dc0_axi_rem == dc0_mem_len - {1'b0, dc0_beat});
      end
      if (dc1_axi_state == F_AX_READ) assert (dc1_state == F_DS_FILL);
      if (dc1_state == F_DS_FILL) assert (dc1_axi_state == F_AX_READ);
      if (dc1_axi_state == F_AX_WRITE) assert (f_coh_dc1_wstate);
      if (f_coh_dc1_wstate) begin
        assert (dc1_axi_state == F_AX_WRITE);
        assert (dc1_axi_rem == dc1_mem_len - {1'b0, dc1_beat});
      end
    end
    if (!cache_rst && f_coh_dc0_wstate) begin
      assert (dc_write_word == dc0_write_line + 23'(dc0_beat));
      if (f_ram_wowner == 4'd1 && f_ram_wr_phase == 2'd1) assert (dc0_beat == 3'd0);
    end
    if (!cache_rst && f_coh_dc1_wstate) begin
      assert (dc1_write_word == dc1_write_line + 23'(dc1_beat));
      if (f_ram_wowner == 4'd6 && f_ram_wr_phase == 2'd1) assert (dc1_beat == 3'd0);
    end

    // A cache may only be filling the line the hub is currently filling
    // for that cache, and the peer must have relinquished it first.
    if (dc0_filling)
      assert (hub_state == F_H_FILL && !hub_owner &&
              hub_addr == dc0_miss_line && !dc1_probe_hit[1]);
    if (dc1_filling)
      assert (hub_state == F_H_FILL && hub_owner && hub_addr == dc1_miss_line && !dc0_probe_hit[1]);

    // Probe writebacks belong to the hub's flush phase for the peer only.
    if (dc0_probe_active) assert (hub_state == F_H_FLUSH && hub_owner && dc0_probe_dirty[1]);
    if (dc1_probe_active) assert (hub_state == F_H_FLUSH && !hub_owner && dc1_probe_dirty[1]);

    // Hub request phases keep the selected owner waiting on its miss line.
    if (hub_state == F_H_PROBE || hub_state == F_H_SAMPLE ||
        hub_state == F_H_FLUSH || hub_state == F_H_GRANT) begin
      assert (f_coh_owner_state == F_DS_FILL_REQ);
      assert (hub_addr == f_coh_owner_miss);
      assert (!f_coh_owner_hit_h);
    end
    if (hub_state == F_H_GRANT) assert (!f_coh_peer_hit_h);
    if (hub_state == F_H_FILL) begin
      assert (f_coh_owner_state == F_DS_FILL);
      assert (hub_addr == f_coh_owner_miss);
      assert (f_coh_owner_filling);
      assert (!f_coh_owner_hit_h);
      assert (!f_coh_peer_hit_h);
    end
    if (hub_state == F_H_SETTLE) begin
      assert (f_coh_owner_state == F_DS_IDLE);
      assert (hub_addr == f_coh_owner_miss);
      assert (f_coh_owner_hit_h);
      assert (!f_coh_peer_hit_h);
    end

    if (hub_state == F_H_SAMPLE) begin
      assert (f_coh_peer_snoop_q_valid);
      assert (f_coh_peer_snoop_line == hub_addr);
      assert (f_coh_peer_snoop_q_match == f_coh_peer_hit_h);
      if (f_coh_peer_snoop_q_match) assert (f_coh_peer_snoop_q_dirty == f_coh_peer_dirty_h);
    end
    if (hub_state == F_H_FLUSH) begin
      assert (f_coh_peer_snoop_line == hub_addr);
      assert (f_coh_peer_snoop_wb);
      if (f_coh_peer_probe_active) assert (f_coh_peer_hit_h);
    end
    if (hub_state == F_H_SAMPLE || hub_state == F_H_FLUSH ||
        hub_state == F_H_GRANT || hub_state == F_H_FILL ||
        hub_state == F_H_SETTLE)
      assert (f_coh_peer_snoop_line == hub_addr);
  end
end
