/// @file dcache.sv
/// @brief Write-back data cache with a lookup-in-EX pipeline.
///
/// @details
/// EX presents the address early enough for a registered data read, so hits
/// do not stall. MEM checks that the read still belongs to a live line and
/// can replay or miss if a peer probe raced the EX lookup.
///
/// The lookup and commit ports carry word addresses (byte address bits
/// 24:2) of the 32 MB SDRAM window, so tags hold only the address bits
/// that vary inside that window. Stores commit in MEM through the
/// byte-enable write port. A store in MEM and a lookup in EX to the same
/// word are merged because both access the array on the same edge.
///
/// The data array is split into four byte lanes for ECP5 block RAM byte
/// enables. A LUT-RAM mirror provides forwarding without the block RAM's
/// long clock-to-output delay.
///
/// @note Tag and valid arrays are reset, but tag payload RAM is not; a line
/// is only observable once its valid bit is set. A dirty line is always
/// also valid.
///
/// @see roco_cpu_ex_stage
/// @see axi4_mem_master

`default_nettype none

/// @brief Write-back data cache with coherence probes and clean flush.
///
/// @details
/// A probe can invalidate a clean line or request a targeted writeback of a
/// dirty line. Both clean and dirty lines are exclusive, so a store never
/// needs a cache upgrade. AMO operand reads are reissued if a probe revokes
/// ownership before the read is consumed.
module dcache #(
    /// Number of 32-bit words in a cache line.
    parameter int LINE_WORDS = 4,
    /// Number of cache lines.
    parameter int NUM_LINES = 256,
    /// Enable the single-cache memory checker on this instance.
    parameter bit FORMAL_CHECK = 1'b1
) (
`ifdef ROCO_SOC_DCACHE_MEMORY_FORMAL
  /// @name Formal verification hooks
  /// @{
  input logic [22:0] formal_memory_addr,
  input logic [31:0] formal_initial_word,
  input logic [31:0] formal_backing_word,
  input logic formal_cancel,
  input logic formal_boot_loading,
  input logic formal_global_reset,
  input logic formal_flush_clean,
  input logic formal_external_write,
  input logic formal_external_boot,
  input logic [31:0] formal_external_data,
  input logic [3:0] formal_external_be,
  output logic [22:0] formal_beat_word,
  output logic formal_memory_active,
  output logic formal_memory_write,
  output logic [4:0] formal_write_left,
  output logic [4:0] formal_read_left,
  output logic formal_pending,
  output logic formal_abandoned,
  output logic [22:0] formal_cpu_word,
  output logic [31:0] formal_arch_data,
  input logic [22:0] formal_probe_hub,
  input logic [22:0] formal_probe_miss0,
  input logic [22:0] formal_probe_miss1,
  output logic [3:0] formal_probe_hit,
  output logic [3:0] formal_probe_dirty,
  output logic [3:0] formal_state,
  output logic formal_flush_active,
  output logic formal_probe_active,
  output logic formal_probe_pending,
  output logic formal_probe_entry,
  output logic formal_full_entry,
  output logic formal_resume_fill,
  output logic formal_pending_miss,
  output logic formal_lookup_valid,
  output logic formal_lookup_hit,
  output logic formal_replay_lookup,
  output logic formal_snoop_q_valid,
  output logic formal_snoop_q_match,
  output logic formal_snoop_q_dirty,
  output logic [22:0] formal_snoop_line,
  output logic formal_snoop_drop,
  output logic formal_snoop_probe_match,
  output logic formal_filling,
  output logic formal_flush_busy,
  output logic [22:0] formal_write_line,
  output logic [2:0] formal_beat,
`endif
`ifdef ROCO_SOC_FENCE_FORMAL
  output logic f_idle,
  output logic f_lookup_pending,
`endif
  /// @}
  /// @name Clock, reset, and flush
  /// @{
  input logic clk,  ///< Cache clock.
  input logic rst,  ///< Asynchronous, active-high reset.
  input logic flush,  ///< Write back and invalidate all lines.
  output logic flush_done,  ///< One-cycle flush completion pulse.
  /// @}
  /// @name EX lookup port
  /// @{
  input logic lu_valid,  ///< Lookup request is valid.
  input logic [24:2] lu_addr,  ///< Word address within the SDRAM window.
  input logic [1:0] lu_offset,  ///< Byte offset within the word.
  input logic [2:0] lu_funct3,  ///< Load size for alignment.
  /// @}
  /// @name MEM commit port
  /// @{
  input logic cm_valid,  ///< Commit request is valid.
  input logic cm_amo_read,  ///< Atomic operand-read phase.
  output logic cm_amo_retry,  ///< Operand was revoked; read again.
  input logic cm_we,  ///< Commit is a store.
  input logic cm_scalar_load,  ///< Plain scalar load, excluding LR and AMO.
  input logic [24:2] cm_addr,  ///< Word address.
  input logic [31:0] cm_wdata,  ///< Store data.
  input logic [3:0] cm_be,  ///< Store byte enables.
  output logic [31:0] cm_rdata,  ///< Read data with store merging.
  output logic [31:0] cm_forward_data,  ///< Registered load-forward value.
  output logic cm_ready,  ///< Commit completed.
  output logic cm_ready_hit,  ///< Flop-based commit-address hit readiness (independent of demand).
  /// @}
  /// @name Memory-side AXI-lite-like port
  /// @{
  output logic mem_req,  ///< Request a line read or writeback.
  output logic mem_we,  ///< Request is a writeback.
  output logic [22:0] mem_word_addr,  ///< Word address of the line.
  output logic [3:0] mem_len,  ///< Beats minus one.
  input logic mem_ready,  ///< Request accepted.
  output logic mem_wvalid,  ///< Writeback beat is valid.
  input logic mem_wready,  ///< Writeback beat accepted.
  output logic [31:0] mem_wdata,  ///< Writeback data.
  output logic [3:0] mem_wbe,  ///< Writeback byte enables.
  input logic mem_rvalid,  ///< Fill beat is valid.
  input logic [31:0] mem_rdata,  ///< Fill beat data.
  input logic mem_rlast,  ///< Final fill beat.
  /// @}
  /// @name Performance counters
  /// @{
  output logic hit_pulse,  ///< One-cycle hit indication.
  output logic miss_pulse,  ///< One-cycle miss indication.
  /// @}
  /// @name Coherence snoop
  /// @{
  input logic snoop_valid,  ///< Peer probe is valid.
  input logic [22:0] snoop_addr,  ///< Probed word address.
  output logic snoop_dirty,  ///< Probed line is present and dirty.
  input logic snoop_invalidate,  ///< Invalidate a clean matching line.
  input logic snoop_writeback,  ///< Write back and invalidate a dirty line.
  output logic snoop_writeback_done,  ///< Requested writeback completed.
  /// @}
  /// @name Flush and miss observation
  /// @{
  output logic flush_busy,  ///< Hold EX while a flush or probe writeback runs.
  output logic filling,  ///< A single exclusive line refill owns the memory port.
  output logic [22:0] miss_line  ///< Line base of the in-flight miss.
  /// @}
);

  localparam int OFF_BITS = $clog2(LINE_WORDS);
  localparam int IDX_BITS = $clog2(NUM_LINES);
  localparam int DEPTH = NUM_LINES * LINE_WORDS;
  localparam int IDX_LO = OFF_BITS + 2;
  localparam int IDX_HI = IDX_LO + IDX_BITS - 1;
  // The cache addresses words inside the 32 MB SDRAM window, so a tag only
  // needs the address bits above the index that still vary inside it.
  localparam int MEM_WORD_BITS = 23;
  localparam int MEM_TAG_BITS = MEM_WORD_BITS - IDX_BITS - OFF_BITS;
  localparam logic [22:0] LINE_MASK = ~23'(LINE_WORDS - 1);
  localparam logic [OFF_BITS-1:0] LAST_BEAT = OFF_BITS'(LINE_WORDS - 1);

  typedef enum logic [3:0] {
    S_IDLE,
    S_START,
    S_WB_REQ,
    S_WB_RD,
    S_WB_WR,
    S_FILL_REQ,
    S_FILL,
    S_FLUSH,
    S_FLUSH_REQ,
    S_FLUSH_RD,
    S_FLUSH_WR
  } state_t;

  state_t state;
  logic valid_ram[0:NUM_LINES-1];
  logic dirty_ram[0:NUM_LINES-1];
  logic [MEM_TAG_BITS-1:0] tag_ram[0:NUM_LINES-1];
  // Keep the early EX lookup copy separate from the MEM/eviction ports.
  (* ram_style = "distributed" *) logic [MEM_TAG_BITS-1:0] lookup_tag_ram[0:NUM_LINES-1];

  (* no_rw_check *) logic [7:0] lane0[0:DEPTH-1];
  (* no_rw_check *) logic [7:0] lane1[0:DEPTH-1];
  (* no_rw_check *) logic [7:0] lane2[0:DEPTH-1];
  (* no_rw_check *) logic [7:0] lane3[0:DEPTH-1];

  // A LUT-RAM mirror registers its read at the fabric edge. It supplies
  // forwarding without the block RAM's long clock-to-output delay.
  // Both copies receive every byte write and refill beat.
  localparam int BANK_ADDR_BITS = (IDX_BITS + OFF_BITS > 8) ? 8 : IDX_BITS + OFF_BITS;
  localparam int BANK_DEPTH = 1 << BANK_ADDR_BITS;
  localparam int BANK_COUNT = DEPTH / BANK_DEPTH;
  logic [31:0] forward_bank_data[0:BANK_COUNT-1];
  logic [31:0] forward_raw, forward_mask;
  logic [IDX_BITS+OFF_BITS-1:0] forward_raddr;
  logic [31:0] forward_store_data_q, forward_mask_q;
  logic forward_store_q;
  logic [1:0] lookup_offset_q, forward_offset;
  logic [2:0] lookup_funct3_q, forward_funct3;
  logic forward_store;
  logic [31:0] ram_data;
  logic [IDX_BITS+OFF_BITS-1:0] ram_raddr;
  logic [IDX_BITS+OFF_BITS-1:0] ram_waddr;
  logic [31:0] ram_wdata;
  logic [3:0] ram_wbe;
  logic ram_we;
  // Word addresses: the byte offset inside a word never reaches the tag
  // RAM, index or store-to-load comparator.
  logic [24:2] lu_addr_q;
  logic lookup_valid_q;
  logic pending_miss;
  logic fill_read_q, fill_word_q, fill_ready, replay_lookup, fill_lookup_q;
  assign filling = state == S_FILL;
  logic recovery_ready;

  logic [31:0] prev_store_data;
  logic [3:0] prev_store_be;
  logic store_compare_q;
  // Capture the complete comparison alongside the read. Forwarding in
  // MEM starts from one match bit instead of a wide comparison tree.
  always_ff @(posedge clk) begin
    store_compare_q <= (cm_addr == lu_addr);
  end
  logic prev_store_match;

  logic [MEM_WORD_BITS-1:0] miss_line_word;
  logic [IDX_BITS-1:0] miss_idx;
  logic [MEM_TAG_BITS-1:0] miss_tag;
  logic [IDX_BITS-1:0] flush_idx;
  logic [OFF_BITS-1:0] beat;
  logic flush_active, probe_writeback_active, resume_fill;
  logic full_flush_entry, probe_writeback_entry, probe_writeback_pending;
  assign flush_busy = flush_active || probe_writeback_active;

  logic [IDX_BITS-1:0] wb_flush_idx;
  logic [MEM_TAG_BITS-1:0] wb_flush_tag;
  logic [MEM_WORD_BITS-1:0] victim_word;
  logic [MEM_WORD_BITS-1:0] flush_word;
  logic [31:0] merged;
  integer i;

  assign wb_flush_idx = (state == S_WB_REQ || state == S_WB_RD || state == S_WB_WR) ?
                        miss_idx : flush_idx;
  assign wb_flush_tag = tag_ram[wb_flush_idx];
  assign victim_word = {wb_flush_tag, miss_idx, {(OFF_BITS) {1'b0}}};
  assign flush_word = {wb_flush_tag, flush_idx, {(OFF_BITS) {1'b0}}};

  // Resolve the EX lookup alongside the data read so a cold miss can
  // start before the MEM request arrives.
  logic lookup_hit_q;
  logic ex_line_live_q, cm_line_live_q, luq_line_live_q;
  always_ff @(posedge clk) begin
    if ((state == S_FILL) && mem_rvalid && mem_rlast) begin
      lookup_tag_ram[miss_idx] <= miss_tag;
    end
  end
  // Count each EX lookup once, including a lookup on the final refill edge.
  // A partial line counts as a tag miss even if its word can restart early.
  assign hit_pulse = (lookup_valid_q && (state == S_IDLE) && lookup_hit_q) ||
                     (fill_lookup_q && ex_line_live_q);
  assign miss_pulse = (lookup_valid_q && (state == S_IDLE) && !lookup_hit_q) ||
                      (fill_lookup_q && !ex_line_live_q);

  // A clean hit can be invalidated at probe time. A dirty hit retains
  // ownership until its data is sent on the writeback path. The coherence
  // hub presents snoop_addr during H_PROBE (snoop_valid && !snoop_invalidate)
  // before sampling snoop_dirty/invalidating on H_SAMPLE and requesting
  // writeback on H_FLUSH; latch the tag/valid/dirty lookup on H_PROBE so
  // the 128-way valid_ram update and dirty response start from local flops.
  logic [IDX_BITS-1:0] snoop_idx;
  logic [MEM_TAG_BITS-1:0] snoop_tag;
  logic [OFF_BITS-1:0] unused_snoop_offset;
  assign unused_snoop_offset = snoop_addr[OFF_BITS-1:0];
  assign snoop_idx = snoop_addr[OFF_BITS+IDX_BITS-1:OFF_BITS];
  assign snoop_tag = snoop_addr[22:OFF_BITS+IDX_BITS];
  logic snoop_probe_match;
  assign snoop_probe_match = valid_ram[snoop_idx] && tag_ram[snoop_idx] == snoop_tag;
  logic snoop_q_valid, snoop_q_match, snoop_q_dirty;
  logic [IDX_BITS-1:0] snoop_q_idx;
  logic [22:OFF_BITS] snoop_q_line;
  logic snoop_drop;
  assign snoop_dirty = snoop_q_valid && snoop_q_match && snoop_q_dirty;
  assign snoop_drop = snoop_valid && snoop_invalidate && snoop_q_valid && snoop_q_match &&
                      !snoop_q_dirty;
  // Both MEM phases name their address. A registered data read is usable
  // only if it belongs to that word and its line still has the right tag.
  // Use this same test for EX hits, replays, and recovery after a fill.
  logic demand, read_valid_q, read_live_q, read_matches, read_live;
  logic eq_cm, eq_lu, base_ready;
  logic ex_tag_match, cm_tag_match, luq_tag_match;
  logic ex_line_live, cm_line_live, luq_line_live, demand_blocked;
  logic sel_lu_q, sel_cm_q, sel_luq_q;
  logic [24:2] target_addr, read_addr, read_addr_q;
  logic [IDX_BITS-1:0] target_idx, ex_idx, cm_idx, luq_idx;
  assign demand = cm_valid || cm_amo_read;
  assign target_addr = demand ? cm_addr : lu_addr_q;
  assign target_idx = target_addr[IDX_HI:IDX_LO];
  assign ex_idx = lu_addr[IDX_HI:IDX_LO];
  assign cm_idx = cm_addr[IDX_HI:IDX_LO];
  assign luq_idx = lu_addr_q[IDX_HI:IDX_LO];
  // Index tag/valid arrays directly from registered addresses before muxing
  // on late demand or lu_valid.
  assign ex_tag_match = lookup_tag_ram[ex_idx] == lu_addr[24:IDX_HI+1];
  assign cm_tag_match = tag_ram[cm_idx] == cm_addr[24:IDX_HI+1];
  assign luq_tag_match = tag_ram[luq_idx] == lu_addr_q[24:IDX_HI+1];
  // Avoid routing snoop tag/valid/dirty decode through read_live_q; a same-cycle
  // invalidate on the read index simply suppresses read_valid_q so the read replays.
  assign ex_line_live = valid_ram[ex_idx] && ex_tag_match;
  assign cm_line_live = valid_ram[cm_idx] && cm_tag_match;
  assign luq_line_live = valid_ram[luq_idx] && luq_tag_match;
  // Compare registered addresses in parallel before combining with late demand.
  assign eq_cm = read_addr_q == cm_addr;
  assign eq_lu = read_addr_q == lu_addr_q;
  assign read_matches = read_valid_q && (demand ? eq_cm : eq_lu);
  // Register liveness alongside the data so cm_ready does not read the
  // valid array combinationally. Block commits directly on the single-bit
  // snoop_invalidate (H_SAMPLE) and AMO reads on snoop_valid rather than
  // running a 19-bit address comparator against cross-chip snoop_addr.
  // Local stores still commit during H_PROBE and fold into snoop_q_dirty.
  // Each candidate and a one-hot selector are registered independently, so the
  // valid-array decode ends at a flop instead of feeding a mux ahead of the
  // read register. Exactly one selector is set every cycle; the masked OR
  // therefore always samples a fresh candidate and never holds a stale value.
  always_ff @(posedge clk) begin
    ex_line_live_q <= ex_line_live;
    cm_line_live_q <= cm_line_live;
    luq_line_live_q <= luq_line_live;
  end
  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      sel_lu_q <= 1'b0;
      sel_cm_q <= 1'b0;
      sel_luq_q <= 1'b0;
    end else begin
      sel_lu_q <= lu_valid;
      sel_cm_q <= !lu_valid && demand;
      sel_luq_q <= !lu_valid && !demand;
    end
  end
  assign read_live_q = (sel_lu_q & ex_line_live_q) |
                       (sel_cm_q & cm_line_live_q) |
                       (sel_luq_q & luq_line_live_q);
  assign read_live = read_live_q;
  assign demand_blocked = flush_busy || flush || probe_writeback_pending ||
                          (snoop_valid && (snoop_invalidate || cm_amo_read));
  assign recovery_ready = pending_miss && read_valid_q;
  assign base_ready = state == S_IDLE && !flush_busy && !flush && !probe_writeback_pending &&
                      !(snoop_valid && snoop_invalidate) && read_live && read_valid_q;
  // The hub holds exclusive ownership through the last beat. During that
  // interval the refill owns the write port but the read port is free.
  // Never expose a partially installed tag or forward a same-edge RAM write.
  assign fill_ready = filling && fill_read_q && cm_scalar_load && !cm_we &&
                      !cm_amo_read && !flush && !snoop_valid && !probe_writeback_pending &&
                      (fill_word_q || read_live);
  assign cm_ready_hit = (base_ready || fill_ready) && eq_cm;
  assign cm_ready = (base_ready && !(snoop_valid && cm_amo_read) &&
                    (demand ? eq_cm : ((lookup_hit_q || recovery_ready || replay_lookup) && eq_lu))) ||
                    (fill_ready && (demand ? eq_cm : eq_lu));

  // Do not pin the line against probes. If ownership is revoked while the
  // core holds an AMO operand, send it back to the read phase, not to a
  // refill followed by a store computed from the old operand.
  logic amo_operand_valid;
  logic [22:OFF_BITS] amo_operand_line;
  assign cm_amo_retry = !amo_operand_valid;
  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      amo_operand_valid <= 1'b0;
      amo_operand_line <= '0;
    end else if (cm_amo_read && cm_ready) begin
      amo_operand_valid <= 1'b1;
      amo_operand_line <= cm_addr[24:OFF_BITS+2];
    end else if ((cm_valid && cm_ready) || full_flush_entry ||
                 ((snoop_drop || probe_writeback_entry) &&
                  amo_operand_line[22:OFF_BITS] == snoop_q_line) ||
                 (state == S_FILL_REQ && mem_req && mem_ready)) begin
      amo_operand_valid <= 1'b0;
    end
  end
`ifdef ROCO_SOC_FENCE_FORMAL
  assign f_idle = state == S_IDLE;
  assign f_lookup_pending = lookup_valid_q;
`endif
  assign miss_line = miss_line_word;
  logic start_miss;
  assign start_miss = state == S_IDLE && !demand_blocked &&
                      (demand ? read_matches && !read_live :
                       (lookup_valid_q && !lookup_hit_q) ||
                       (replay_lookup && read_matches && !read_live));
  assign probe_writeback_pending = snoop_writeback && !snoop_writeback_done;
  assign probe_writeback_entry = (state == S_IDLE || state == S_FILL_REQ) &&
      probe_writeback_pending && snoop_q_valid && snoop_q_match && snoop_q_dirty && !flush_busy;
  assign full_flush_entry = state == S_IDLE && flush && !flush_busy && !probe_writeback_entry;

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      lookup_hit_q <= 1'b0;
      lookup_valid_q <= 1'b0;
      pending_miss <= 1'b0;
      fill_read_q <= 1'b0;
      fill_lookup_q <= 1'b0;
      fill_word_q <= 1'b0;
      replay_lookup <= 1'b0;
      read_valid_q <= 1'b0;
      read_addr_q <= '0;
    end else begin
      // Beat is the next word to be written. Only earlier words exist in
      // both the data RAM and the aligned forwarding mirror at this edge.
      fill_read_q <= filling && !snoop_valid && !flush && !(mem_rvalid && beat == LAST_BEAT);
      fill_lookup_q <= lu_valid && filling;
      fill_word_q <= (read_addr[24:IDX_LO] == miss_line_word[22:OFF_BITS]) &&
                     (read_addr[OFF_BITS+1:2] < beat);
      if (full_flush_entry) replay_lookup <= 1'b0;
      else if (lu_valid) replay_lookup <= filling;
      else if (start_miss || (cm_valid && cm_ready)) replay_lookup <= 1'b0;
      lookup_valid_q <= lu_valid && state == S_IDLE;
      if (lu_valid) lookup_hit_q <= state == S_IDLE && valid_ram[ex_idx] && ex_tag_match;
      else if (cm_valid && cm_ready) lookup_hit_q <= 1'b0;
      if (start_miss) pending_miss <= 1'b1;
      else if (cm_valid && cm_ready) pending_miss <= 1'b0;
      read_valid_q <= state == S_IDLE && !start_miss && !flush && !probe_writeback_pending &&
                      !(snoop_drop && snoop_q_idx == read_addr[IDX_HI:IDX_LO]);
      read_addr_q <= read_addr;
    end
  end

`ifdef ROCO_DCACHE_LIVE_EQUIV_FORMAL
  // Compare the retimed liveness path against a FORMAL-only shadow of the
  // original single flop, including reset.
  `include "checks/mem/dcache_live_equiv.svh"
`endif

  // EX can read the next word on the current commit edge. When EX is held,
  // replay the actual MEM word, not whatever address EX last looked up.
  assign read_addr = lu_valid ? lu_addr : target_addr;
  always_comb begin
    ram_raddr = read_addr[IDX_HI:2];
    if ((state == S_WB_RD) || (state == S_WB_WR)) begin
      ram_raddr = {miss_idx, beat};
    end else if ((state == S_FLUSH_RD) || (state == S_FLUSH_WR)) begin
      ram_raddr = {flush_idx, beat};
    end
  end

  function automatic [31:0] format_load(input logic [31:0] word_data, input logic [1:0] offset,
                                        input logic [2:0] funct3);
    logic [15:0] shifted;
    shifted = 16'(word_data >> {offset, 3'b000});
    case (funct3)
      3'b000: format_load = {{24{shifted[7]}}, shifted[7:0]};
      3'b001: format_load = {{16{shifted[15]}}, shifted[15:0]};
      3'b100: format_load = {24'd0, shifted[7:0]};
      3'b101: format_load = {16'd0, shifted[15:0]};
      default: format_load = word_data;
    endcase
  endfunction
  // The forwarding mirror is never used for writeback or flush reads.
  assign forward_raddr = read_addr[IDX_HI:2];
`ifdef ROCO_SOC_DCACHE_MEMORY_FORMAL
  logic [IDX_BITS-1:0] formal_idx[0:3];
  logic [MEM_TAG_BITS-1:0] formal_tag[0:3];
  assign formal_idx[0] = formal_memory_addr[OFF_BITS+:IDX_BITS];
  assign formal_tag[0] = formal_memory_addr[22:OFF_BITS+IDX_BITS];
  assign formal_idx[1] = formal_probe_hub[OFF_BITS+:IDX_BITS];
  assign formal_tag[1] = formal_probe_hub[22:OFF_BITS+IDX_BITS];
  assign formal_idx[2] = formal_probe_miss0[OFF_BITS+:IDX_BITS];
  assign formal_tag[2] = formal_probe_miss0[22:OFF_BITS+IDX_BITS];
  assign formal_idx[3] = formal_probe_miss1[OFF_BITS+:IDX_BITS];
  assign formal_tag[3] = formal_probe_miss1[22:OFF_BITS+IDX_BITS];
  for (genvar probe = 0; probe < 4; probe = probe + 1) begin : g_formal_probe
    assign formal_probe_hit[probe] = valid_ram[formal_idx[probe]] &&
        tag_ram[formal_idx[probe]] == formal_tag[probe];
    assign formal_probe_dirty[probe] = formal_probe_hit[probe] && dirty_ram[formal_idx[probe]];
  end
  assign formal_state = state;
  assign formal_flush_active = flush_active;
  assign formal_probe_active = probe_writeback_active;
  assign formal_probe_pending = probe_writeback_pending;
  assign formal_probe_entry = probe_writeback_entry;
  assign formal_full_entry = full_flush_entry;
  assign formal_resume_fill = resume_fill;
  assign formal_pending_miss = pending_miss;
  assign formal_lookup_valid = lookup_valid_q;
  assign formal_lookup_hit = lookup_hit_q;
  assign formal_replay_lookup = replay_lookup;
  assign formal_snoop_q_valid = snoop_q_valid;
  assign formal_snoop_q_match = snoop_q_match;
  assign formal_snoop_q_dirty = snoop_q_dirty;
  assign formal_snoop_line = {snoop_q_line, {OFF_BITS{1'b0}}};
  assign formal_snoop_drop = snoop_drop;
  assign formal_snoop_probe_match = snoop_probe_match;
  assign formal_filling = filling;
  assign formal_flush_busy = flush_busy;
  assign formal_write_line = (state == S_WB_REQ || state == S_WB_RD ||
                              state == S_WB_WR) ? victim_word : flush_word;
  assign formal_beat = 3'(beat);
`endif
`ifdef ROCO_DCACHE_MEMORY_FORMAL
  // These two nets are also consumed by the forwarding-RAM generate block,
  // so they live at module scope even when this instance's checker is off.
  logic [31:0] f_forward_cell[BANK_COUNT];
  logic [IDX_BITS+OFF_BITS-1:0] f_location;
  if (FORMAL_CHECK) begin : g_dcache_memory_check
    `include "checks/mem/dcache_memory.svh"
  end
`else
  logic unused_formal_check;
  assign unused_formal_check = FORMAL_CHECK;
`endif
  // Read and align small banks in parallel. Select one bank before the
  // register; MEM merges the resulting one-hot data with an OR tree.
  for (genvar bank = 0; bank < BANK_COUNT; bank = bank + 1) begin : g_forward_bank
    (* ram_style = "distributed" *) logic [7:0] bank_lane0[0:BANK_DEPTH-1];
    (* ram_style = "distributed" *) logic [7:0] bank_lane1[0:BANK_DEPTH-1];
    (* ram_style = "distributed" *) logic [7:0] bank_lane2[0:BANK_DEPTH-1];
    (* ram_style = "distributed" *) logic [7:0] bank_lane3[0:BANK_DEPTH-1];
    logic [31:0] word_data;
    logic [BANK_ADDR_BITS-1:0] bank_read_addr;
    logic [BANK_ADDR_BITS-1:0] write_addr;
    assign bank_read_addr = forward_raddr[BANK_ADDR_BITS-1:0];
    assign write_addr = ram_waddr[BANK_ADDR_BITS-1:0];
    assign word_data = {
      bank_lane3[bank_read_addr],
      bank_lane2[bank_read_addr],
      bank_lane1[bank_read_addr],
      bank_lane0[bank_read_addr]
    };
`ifdef ROCO_DCACHE_MEMORY_FORMAL
    if (FORMAL_CHECK) begin : g_formal_forward
      assign f_forward_cell[bank] = {
        bank_lane3[f_location[BANK_ADDR_BITS-1:0]],
        bank_lane2[f_location[BANK_ADDR_BITS-1:0]],
        bank_lane1[f_location[BANK_ADDR_BITS-1:0]],
        bank_lane0[f_location[BANK_ADDR_BITS-1:0]]
      };
    end
`endif
    always_ff @(posedge clk) begin
      forward_bank_data[bank] <= (forward_raddr >> BANK_ADDR_BITS) == bank ? format_load(
          word_data, forward_offset, forward_funct3
      ) : 32'd0;
      if (ram_we && ((ram_waddr >> BANK_ADDR_BITS) == bank)) begin
        if (ram_wbe[0]) bank_lane0[write_addr] <= ram_wdata[7:0];
        if (ram_wbe[1]) bank_lane1[write_addr] <= ram_wdata[15:8];
        if (ram_wbe[2]) bank_lane2[write_addr] <= ram_wdata[23:16];
        if (ram_wbe[3]) bank_lane3[write_addr] <= ram_wdata[31:24];
      end
    end
  end
  always_comb begin
    forward_raw = '0;
    for (int bank = 0; bank < BANK_COUNT; bank++) forward_raw |= forward_bank_data[bank];
  end
  assign forward_store = (state == S_IDLE) && cm_valid && cm_ready && cm_we && lu_valid;
  for (genvar b = 0; b < 4; b = b + 1) begin : g_forward_mask
    assign forward_mask[8*b+:8] = {8{cm_be[b]}};
  end
  assign forward_offset = lu_valid ? lu_offset : lookup_offset_q;
  assign forward_funct3 = lu_valid ? lu_funct3 : lookup_funct3_q;
  always_ff @(posedge clk) begin
    ram_data <= {lane3[ram_raddr], lane2[ram_raddr], lane1[ram_raddr], lane0[ram_raddr]};
    // Register alignment and store matching independently. Formatting the
    // byte mask also selects the sign-extension bits of partial loads.
    forward_store_q <= forward_store;
    forward_store_data_q <= format_load(cm_wdata, forward_offset, forward_funct3);
    forward_mask_q <= format_load(forward_mask, forward_offset, forward_funct3);
    if (lu_valid) begin
      lookup_offset_q <= lu_offset;
      lookup_funct3_q <= lu_funct3;
    end
  end

  always_comb begin
    ram_we = 1'b0;
    ram_waddr = {lu_addr[IDX_HI:IDX_LO], lu_addr[OFF_BITS+1:2]};
    ram_wdata = cm_wdata;
    ram_wbe = cm_be;
    // A level-held commit strobe must not write the array before the
    // commit is accepted: an early write would clobber the victim line
    // that a pending miss is about to write back.
    if (state == S_IDLE) begin
      if (cm_valid && cm_ready && cm_we) begin
        ram_we = 1'b1;
        ram_waddr = {cm_addr[IDX_HI:IDX_LO], cm_addr[OFF_BITS+1:2]};
      end
    end else if (state == S_FILL) begin
      if (mem_rvalid) begin
        ram_we = 1'b1;
        ram_waddr = {miss_idx, beat};
        ram_wdata = mem_rdata;
        ram_wbe = 4'hf;
      end
    end
  end

  always_ff @(posedge clk) begin
    if (ram_we) begin
      if (ram_wbe[0]) begin
        lane0[ram_waddr] <= ram_wdata[7:0];
      end
      if (ram_wbe[1]) begin
        lane1[ram_waddr] <= ram_wdata[15:8];
      end
      if (ram_wbe[2]) begin
        lane2[ram_waddr] <= ram_wdata[23:16];
      end
      if (ram_wbe[3]) begin
        lane3[ram_waddr] <= ram_wdata[31:24];
      end
    end
  end

  assign prev_store_match = store_compare_q;
  assign merged[7:0] = (prev_store_match && prev_store_be[0]) ? prev_store_data[7:0] : ram_data[7:0];
  assign merged[15:8] = (prev_store_match && prev_store_be[1]) ? prev_store_data[15:8] : ram_data[15:8];
  assign merged[23:16] = (prev_store_match && prev_store_be[2]) ? prev_store_data[23:16] : ram_data[23:16];
  assign merged[31:24] = (prev_store_match && prev_store_be[3]) ? prev_store_data[31:24] : ram_data[31:24];
  assign cm_rdata = merged;
  assign cm_forward_data = (forward_store_q && prev_store_match) ?
                           ((forward_raw & ~forward_mask_q) |
                            (forward_store_data_q & forward_mask_q)) : forward_raw;

  // Gate S_FILL_REQ on the registered pending probe-writeback flag instead of
  // combinational tag/dirty decode; probe_writeback_entry implies
  // probe_writeback_pending, so a fill never launches over an active probe WB.
  assign mem_req = (state == S_WB_REQ) || (state == S_FILL_REQ && !probe_writeback_pending) ||
                   (state == S_FLUSH_REQ);
  assign mem_we = (state == S_WB_REQ) || (state == S_FLUSH_REQ);
  assign mem_word_addr = (state == S_WB_REQ) ? victim_word :
                         (state == S_FLUSH_REQ) ? flush_word : miss_line_word;
  assign mem_len = 4'(LINE_WORDS - 1);
  assign mem_wvalid = (state == S_WB_WR) || (state == S_FLUSH_WR);
  assign mem_wdata = ram_data;
  assign mem_wbe = 4'hf;

  logic wb_last, fl_last, fill_mutates_valid;
  assign wb_last = (state == S_WB_WR) && mem_wready && (beat == LAST_BEAT);
  assign fl_last = (state == S_FLUSH_WR) && mem_wready && (beat == LAST_BEAT);
  assign fill_mutates_valid = (state == S_FILL_REQ && mem_req && mem_ready) ||
                              (state == S_FILL && mem_rvalid && mem_rlast);

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      state <= S_IDLE;
      lu_addr_q <= '0;
      prev_store_data <= '0;
      prev_store_be <= '0;
      miss_line_word <= '0;
      miss_idx <= '0;
      miss_tag <= '0;
      flush_idx <= '0;
      beat <= '0;
      flush_active <= 1'b0;
      flush_done <= 1'b0;
      probe_writeback_active <= 1'b0;
      snoop_writeback_done <= 1'b0;
      snoop_q_valid <= 1'b0;
      snoop_q_match <= 1'b0;
      snoop_q_dirty <= 1'b0;
      snoop_q_idx <= '0;
      snoop_q_line <= '0;
      resume_fill <= 1'b0;
      for (i = 0; i < NUM_LINES; i = i + 1) begin
        valid_ram[i] <= 1'b0;
        dirty_ram[i] <= 1'b0;
      end
    end else begin
      if (!flush) begin
        flush_done <= 1'b0;
        flush_active <= 1'b0;
      end

      if (lu_valid) begin
        lu_addr_q <= lu_addr;
      end

      if (snoop_drop) valid_ram[snoop_q_idx] <= 1'b0;
      if (!snoop_writeback) snoop_writeback_done <= 1'b0;
      else if (!snoop_q_valid || !snoop_q_match || !snoop_q_dirty) snoop_writeback_done <= 1'b1;

      if (snoop_valid && !snoop_invalidate) begin
        snoop_q_valid <= !fill_mutates_valid && !(probe_writeback_active && fl_last && flush_idx == snoop_idx);
        snoop_q_idx <= snoop_idx;
        snoop_q_line <= snoop_addr[22:OFF_BITS];
        snoop_q_match <= snoop_probe_match;
        snoop_q_dirty <= (dirty_ram[snoop_idx] ||
                          (cm_valid && cm_ready && cm_we && cm_idx == snoop_idx)) &&
                         !(wb_last && miss_idx == snoop_idx) &&
                         !(fl_last && flush_idx == snoop_idx);
      end else if ((snoop_valid && snoop_invalidate) || probe_writeback_pending) begin
        if (fill_mutates_valid || snoop_drop ||
            (probe_writeback_active && fl_last && flush_idx == snoop_q_idx)) begin
          snoop_q_valid <= 1'b0;
        end else if ((wb_last && miss_idx == snoop_q_idx) ||
                     (fl_last && flush_idx == snoop_q_idx)) begin
          snoop_q_dirty <= 1'b0;
        end
      end else begin
        snoop_q_valid <= 1'b0;
      end

      // Readiness already includes liveness and same-cycle invalidation.
      // Only the store that writes the RAM is allowed to mark it dirty.
      prev_store_be <= forward_store ? cm_be : 4'b0000;
      if (cm_valid && cm_ready && cm_we) begin
        prev_store_data <= cm_wdata;
        dirty_ram[cm_addr[IDX_HI:IDX_LO]] <= 1'b1;
      end

      case (state)
        S_IDLE: begin
          if (full_flush_entry) begin
            flush_active <= 1'b1;
            flush_done <= 1'b0;
            flush_idx <= '0;
            state <= S_FLUSH;
          end else if (start_miss) begin
            miss_idx <= target_idx;
            miss_tag <= target_addr[24:IDX_HI+1];
            miss_line_word <= target_addr & LINE_MASK;
            state <= S_START;
          end
        end
        S_START: begin
          if (dirty_ram[miss_idx]) begin
            state <= S_WB_REQ;
          end else begin
            state <= S_FILL_REQ;
          end
        end
        S_WB_REQ: begin
          if (mem_ready) begin
            beat <= '0;
            state <= S_WB_RD;
          end
        end
        S_WB_RD: begin
          state <= S_WB_WR;
        end
        S_WB_WR: begin
          if (mem_wready) begin
            if (beat == LAST_BEAT) begin
              dirty_ram[miss_idx] <= 1'b0;
              state <= S_FILL_REQ;
            end else begin
              beat <= beat + 1'b1;
              state <= S_WB_RD;
            end
          end
        end
        S_FILL_REQ: begin
          if (mem_req && mem_ready) begin
            valid_ram[miss_idx] <= 1'b0;
            beat <= '0;
            state <= S_FILL;
          end
        end
        S_FILL: begin
          if (mem_rvalid) begin
            if (mem_rlast) begin
              valid_ram[miss_idx] <= 1'b1;
              dirty_ram[miss_idx] <= 1'b0;
              state <= S_IDLE;
            end else begin
              beat <= beat + 1'b1;
            end
          end
        end
        S_FLUSH: begin
          if (dirty_ram[flush_idx]) begin
            state <= S_FLUSH_REQ;
          end else if (flush_idx == IDX_BITS'(NUM_LINES - 1)) begin
            flush_done <= 1'b1;
            state <= S_IDLE;
          end else begin
            flush_idx <= flush_idx + 1'b1;
          end
        end
        S_FLUSH_REQ: begin
          if (mem_ready) begin
            beat <= '0;
            state <= S_FLUSH_RD;
          end
        end
        S_FLUSH_RD: begin
          state <= S_FLUSH_WR;
        end
        S_FLUSH_WR: begin
          if (mem_wready) begin
            if (beat == LAST_BEAT) begin
              dirty_ram[flush_idx] <= 1'b0;
              if (probe_writeback_active) begin
                valid_ram[flush_idx] <= 1'b0;
                probe_writeback_active <= 1'b0;
                flush_done <= 1'b0;
                snoop_writeback_done <= 1'b1;
                if (resume_fill) state <= S_FILL_REQ;
                else state <= S_IDLE;
              end else if (flush_idx == IDX_BITS'(NUM_LINES - 1)) begin
                flush_done <= 1'b1;
                state <= S_IDLE;
              end else begin
                flush_idx <= flush_idx + 1'b1;
                state <= S_FLUSH;
              end
            end else begin
              beat <= beat + 1'b1;
              state <= S_FLUSH_RD;
            end
          end
        end
        default: begin
          state <= S_IDLE;
        end
      endcase

      // The peer may need a dirty line even while our own fill waits for
      // its grant. Drain that line without consuming or abandoning our miss.
      if (probe_writeback_entry) begin
        probe_writeback_active <= 1'b1;
        resume_fill <= state == S_FILL_REQ;
        flush_idx <= snoop_q_idx;
        state <= S_FLUSH_REQ;
      end
    end
  end

`ifdef ROCO_DCACHE_SNOOP_FORMAL
  // Structural safety with arbitrary snoops and bus stalls. No backing
  // data model is needed to prove these metadata invariants.
  (* anyconst *) logic [IDX_BITS-1:0] f_snoop_index;
  initial assume (rst);
  always_ff @(posedge clk) begin
    if (!rst) begin
      assert (!dirty_ram[f_snoop_index] || valid_ram[f_snoop_index]);
      if (valid_ram[f_snoop_index])
        assert (lookup_tag_ram[f_snoop_index] == tag_ram[f_snoop_index]);
      if (snoop_q_valid && snoop_q_idx == f_snoop_index) begin
        assert (snoop_q_match == (valid_ram[f_snoop_index] &&
                tag_ram[f_snoop_index] == snoop_q_line[22:OFF_BITS+IDX_BITS]));
        if (snoop_q_match) assert (snoop_q_dirty == dirty_ram[f_snoop_index]);
        assert (snoop_q_line[OFF_BITS+:IDX_BITS] == snoop_q_idx);
      end
      if ((read_valid_q || (filling && fill_read_q)) && read_live_q &&
          read_addr_q[IDX_HI:IDX_LO] == f_snoop_index)
        assert (valid_ram[f_snoop_index] && tag_ram[f_snoop_index] == read_addr_q[24:IDX_HI+1]);
      if (cm_ready && filling) begin
        assert (cm_scalar_load && !cm_we && !cm_amo_read && !snoop_valid);
        if (fill_word_q) begin
          assert (target_addr[24:IDX_LO] == miss_line_word[22:OFF_BITS]);
          assert (target_addr[OFF_BITS+1:2] < beat);
        end
      end
      if (cm_ready && target_idx == f_snoop_index && !(filling && fill_word_q)) begin
        assert (valid_ram[f_snoop_index]);
        assert (tag_ram[f_snoop_index] == target_addr[24:IDX_HI+1]);
        assert (!(snoop_drop && snoop_q_idx == f_snoop_index));
      end
      if (amo_operand_valid && amo_operand_line[OFF_BITS+:IDX_BITS] == f_snoop_index) begin
        assert (valid_ram[f_snoop_index]);
        assert (tag_ram[f_snoop_index] == amo_operand_line[22:OFF_BITS+IDX_BITS]);
      end
      if (state == S_FILL) assert (!amo_operand_valid);
      if (probe_writeback_active) begin
        assert (state == S_FLUSH_REQ || state == S_FLUSH_RD || state == S_FLUSH_WR);
        if (amo_operand_valid && amo_operand_line[OFF_BITS+:IDX_BITS] == f_snoop_index)
          assert (flush_idx != f_snoop_index);
      end
      if ((state == S_FILL_REQ || (probe_writeback_active && resume_fill)) &&
          miss_idx == f_snoop_index)
        assert (!dirty_ram[f_snoop_index]);
    end
  end
`endif

  // The D-cache unit proof owns miss-line alignment; do not duplicate it at
  // the SoC composition boundary.

`ifdef ROCO_SOC_FENCE_FORMAL
  (* anyconst *) logic [IDX_BITS-1:0] f_flush_index;
  always_ff @(posedge clk) begin
    if (!rst) begin
      // The standalone `dcache-memory` job owns the cache's caller contract
      // and active-flush state checks.  The SoC job composes the real caller
      // and only needs the scanned-index invariant plus completion.
      if (flush_active && (state == S_FLUSH || state == S_FLUSH_REQ ||
                           state == S_FLUSH_RD || state == S_FLUSH_WR)) begin
        if (f_flush_index < flush_idx) assert (!dirty_ram[f_flush_index]);
      end
      // A new full flush must not inherit the previous completion pulse.
      if (flush_done && $past(flush_active && flush && !flush_done && !probe_writeback_active))
        assert (!dirty_ram[f_flush_index]);
    end
  end
`endif

  // The tag array carries no reset value. A line is only observable once its
  // valid bit is set in the state machine above, so the tag RAM stays out of
  // the asynchronous reset cone.
  always_ff @(posedge clk) begin
    if ((state == S_FILL) && mem_rvalid && mem_rlast) begin
      tag_ram[miss_idx] <= miss_tag;
    end
  end

`ifdef ROCO_SOC_DCACHE_MEMORY_FORMAL
  // Local structural invariants for both SoC caches. The single-cache data
  // checker only watches one instance; composition needs both instances'
  // metadata to stay mutually consistent with the coherence hub.
  `include "checks/mem/dcache_structural.svh"
`endif

endmodule : dcache
