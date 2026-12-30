// Local structural invariants for each SoC D-cache instance.
//
// These mirror the state/metadata relations from the single-cache checker
// and the arbitrary-snoop structural proof, but apply to every instance so
// the top-level composition checker can reason about both harts.
logic f_struct_self_hit;
assign f_struct_self_hit = valid_ram[miss_idx] && tag_ram[miss_idx] == miss_tag;
logic [NUM_LINES-1:0] f_dirty_vec, f_valid_vec;
for (genvar k = 0; k < NUM_LINES; k = k + 1) begin : g_meta_vec
  assign f_dirty_vec[k] = dirty_ram[k];
  assign f_valid_vec[k] = valid_ram[k];
end
(* anyconst *) logic [IDX_BITS-1:0] f_struct_index;
logic f_struct_lookup_bad;
assign f_struct_lookup_bad = valid_ram[f_struct_index] &&
                             (lookup_tag_ram[f_struct_index] != tag_ram[f_struct_index]);

always_ff @(posedge clk) begin
  if (!rst) begin
    assert (state <= S_FLUSH_WR);
    assert ((f_dirty_vec & ~f_valid_vec) == '0);
    assert (!f_struct_lookup_bad);
    if (formal_boot_loading) assert (f_valid_vec == '0);
    if (cm_valid && cm_ready && cm_we) begin
      assert (valid_ram[cm_idx]);
      assert (tag_ram[cm_idx] == cm_addr[24:IDX_HI+1]);
    end
    assert ((miss_line_word & LINE_MASK) == miss_line_word);
    assert ({miss_tag, miss_idx} == miss_line_word[22:OFF_BITS]);

    // Miss/refill state metadata.
    if (state == S_WB_REQ || state == S_WB_RD || state == S_WB_WR) begin
      assert (dirty_ram[miss_idx]);
      assert (valid_ram[miss_idx]);
    end
    if (state == S_FILL_REQ || state == S_FILL) assert (!dirty_ram[miss_idx]);
    if (state == S_FLUSH_REQ || state == S_FLUSH_RD || state == S_FLUSH_WR) begin
      assert (dirty_ram[flush_idx]);
      assert (valid_ram[flush_idx]);
    end
    if (state == S_START || state == S_WB_REQ || state == S_WB_RD ||
        state == S_WB_WR || state == S_FILL_REQ)
      assert (pending_miss);
    if (state == S_START || state == S_WB_REQ || state == S_WB_RD ||
        state == S_WB_WR || state == S_FILL_REQ || state == S_FILL)
      assert (!f_struct_self_hit);
    if (filling) assert (!valid_ram[miss_idx]);
    if (start_miss)
      assert (!(valid_ram[target_idx] && tag_ram[target_idx] == target_addr[24:IDX_HI+1]));
    if (read_valid_q) assert (state == S_IDLE);

    // Full-flush and probe-writeback phases.
    if (probe_writeback_active) begin
      assert (state == S_FLUSH_REQ || state == S_FLUSH_RD || state == S_FLUSH_WR);
      assert (!flush_active && !flush_done);
      assert (snoop_q_valid && snoop_q_match && snoop_q_dirty);
      assert (flush_idx == snoop_q_idx);
      if (resume_fill) begin
        assert (pending_miss);
        assert (!dirty_ram[miss_idx]);
        assert (!f_struct_self_hit);
      end
    end
    if (state == S_FLUSH) begin
      assert (flush_active && !probe_writeback_active);
      assert (flush && !flush_done);
    end
    if (!probe_writeback_active &&
        (state == S_FLUSH_REQ || state == S_FLUSH_RD || state == S_FLUSH_WR)) begin
      assert (flush_active && flush && !flush_done);
    end
    if (flush_active) begin
      assert (!probe_writeback_active);
      assert (!replay_lookup);
      assert (state == S_FLUSH || state == S_FLUSH_REQ || state == S_FLUSH_RD ||
              state == S_FLUSH_WR || (state == S_IDLE && flush_done));
      if (state == S_IDLE) assert (flush_done);
    end
    if (flush_done) assert (state == S_IDLE && flush_active && !probe_writeback_active);

    // Snoop snapshot consistency.
    if (snoop_q_valid) begin
      assert (snoop_q_line[OFF_BITS+:IDX_BITS] == snoop_q_idx);
      assert (snoop_q_match == (valid_ram[snoop_q_idx] &&
              tag_ram[snoop_q_idx] == snoop_q_line[22:OFF_BITS+IDX_BITS]));
      if (snoop_q_match) assert (snoop_q_dirty == dirty_ram[snoop_q_idx]);
    end
  end
end
