/// @file axi4_xbar.sv
/// @brief Nine-master, two-slave AXI4 crossbar.
///
/// @details
/// Slave 0 covers the SDRAM window `0x1000_0000`-`0x11FF_FFFF`; slave 1
/// covers every other address. Bursts must stay within one window. Each
/// master may have one read and one write outstanding independently; IDs
/// pass through unchanged.
///
/// Master map (hart0, shared, hart1):
/// - m0: hart0 I-cache
/// - m1: hart0 D-cache
/// - m2: boot ROM
/// - m3: hart0 page-table walker
/// - m4: hart0 MMIO
/// - m5: hart1 I-cache
/// - m6: hart1 D-cache
/// - m7: hart1 page-table walker
/// - m8: hart1 MMIO
///
/// The slave-side AR/AW/W muxes and the per-master R/B muxes terminate in
/// register slices, so a request path never spans both harts and the
/// fabric in one cycle. Round-robin arbitration is registered before an
/// owner is locked; the selected live request is rechecked before use.
///
/// @note Slaves observe AW before W because the W slice handshake uses its
/// drain side. AR uses the push side; R has no ordering constraint and the
/// earlier advance shortens miss latency.
///
/// @see axi4_register_slice

`include "axi4_defs.svh"
`default_nettype none

/// @brief Dual-hart AXI4 crossbar with registered returns.
///
/// @details
/// Each slave has an independent read and write owner FSM. A new AW is
/// admitted only into an empty AW slice, so at most one address is
/// outstanding ahead of the drain-side FSM.
module axi4_xbar (
  input logic clk,  ///< Fabric clock.
  input logic rst,  ///< Asynchronous, active-high reset.
`ifdef ROCO_SOC_MMIO_FORMAL
  /// @name Formal slave-1 owner hooks.
  /// @{
  output logic [3:0] f_periph_read_owner,
  output logic [3:0] f_periph_write_owner,
  output logic [1:0] f_periph_rd_phase,
  output logic [1:0] f_periph_wr_phase,
  output logic [1:0] f_m4_r_count,
  output logic [1:0] f_m8_r_count,
  output logic [1:0] f_m4_b_count,
  output logic [1:0] f_m8_b_count,
  output logic [39:0] f_m4_r_head,
  output logic [39:0] f_m8_r_head,
  output logic [6:0] f_m4_b_head,
  output logic [6:0] f_m8_b_head,
  /// @}
`endif
  /// @name Master 0: hart0 I-cache
  /// @{
  input axi4_aw_t m0_aw,
  output logic m0_aw_ready,
  input axi4_w_t m0_w,
  output logic m0_w_ready,
  input logic m0_b_ready,
  output axi4_b_t m0_b,
  input axi4_ar_t m0_ar,
  output logic m0_ar_ready,
  input logic m0_r_ready,
  output axi4_r_t m0_r,
  /// @}
  /// @name Master 1: hart0 D-cache
  /// @{
  input axi4_aw_t m1_aw,
  output logic m1_aw_ready,
  input axi4_w_t m1_w,
  output logic m1_w_ready,
  input logic m1_b_ready,
  output axi4_b_t m1_b,
  input axi4_ar_t m1_ar,
  output logic m1_ar_ready,
  input logic m1_r_ready,
  output axi4_r_t m1_r,
  /// @}
  /// @name Master 2: boot ROM
  /// @{
  input axi4_aw_t m2_aw,
  output logic m2_aw_ready,
  input axi4_w_t m2_w,
  output logic m2_w_ready,
  input logic m2_b_ready,
  output axi4_b_t m2_b,
  input axi4_ar_t m2_ar,
  output logic m2_ar_ready,
  input logic m2_r_ready,
  output axi4_r_t m2_r,
  /// @}
  /// @name Master 3: hart0 page-table walker
  /// @{
  input axi4_aw_t m3_aw,
  output logic m3_aw_ready,
  input axi4_w_t m3_w,
  output logic m3_w_ready,
  input logic m3_b_ready,
  output axi4_b_t m3_b,
  input axi4_ar_t m3_ar,
  output logic m3_ar_ready,
  input logic m3_r_ready,
  output axi4_r_t m3_r,
  /// @}
  /// @name Master 4: hart0 MMIO
  /// @{
  input axi4_aw_t m4_aw,
  output logic m4_aw_ready,
  input axi4_w_t m4_w,
  output logic m4_w_ready,
  input logic m4_b_ready,
  output axi4_b_t m4_b,
  input axi4_ar_t m4_ar,
  output logic m4_ar_ready,
  input logic m4_r_ready,
  output axi4_r_t m4_r,
  /// @}
  /// @name Master 5: hart1 I-cache
  /// @{
  input axi4_aw_t m5_aw,
  output logic m5_aw_ready,
  input axi4_w_t m5_w,
  output logic m5_w_ready,
  input logic m5_b_ready,
  output axi4_b_t m5_b,
  input axi4_ar_t m5_ar,
  output logic m5_ar_ready,
  input logic m5_r_ready,
  output axi4_r_t m5_r,
  /// @}
  /// @name Master 6: hart1 D-cache
  /// @{
  input axi4_aw_t m6_aw,
  output logic m6_aw_ready,
  input axi4_w_t m6_w,
  output logic m6_w_ready,
  input logic m6_b_ready,
  output axi4_b_t m6_b,
  input axi4_ar_t m6_ar,
  output logic m6_ar_ready,
  input logic m6_r_ready,
  output axi4_r_t m6_r,
  /// @}
  /// @name Master 7: hart1 page-table walker
  /// @{
  input axi4_aw_t m7_aw,
  output logic m7_aw_ready,
  input axi4_w_t m7_w,
  output logic m7_w_ready,
  input logic m7_b_ready,
  output axi4_b_t m7_b,
  input axi4_ar_t m7_ar,
  output logic m7_ar_ready,
  input logic m7_r_ready,
  output axi4_r_t m7_r,
  /// @}
  /// @name Master 8: hart1 MMIO
  /// @{
  input axi4_aw_t m8_aw,
  output logic m8_aw_ready,
  input axi4_w_t m8_w,
  output logic m8_w_ready,
  input logic m8_b_ready,
  output axi4_b_t m8_b,
  input axi4_ar_t m8_ar,
  output logic m8_ar_ready,
  input logic m8_r_ready,
  output axi4_r_t m8_r,
  /// @}
  /// @name Slave 0: SDRAM window
  /// @{
  output axi4_aw_t s0_aw,
  input logic s0_aw_ready,
  output axi4_w_t s0_w,
  input logic s0_w_ready,
  output logic s0_b_ready,
  input axi4_b_t s0_b,
  output axi4_ar_t s0_ar,
  input logic s0_ar_ready,
  output logic s0_r_ready,
  input axi4_r_t s0_r,
  /// @}
  /// @name Slave 1: peripheral window
  /// @{
  output axi4_aw_t s1_aw,
  input logic s1_aw_ready,
  output axi4_w_t s1_w,
  input logic s1_w_ready,
  output logic s1_b_ready,
  input axi4_b_t s1_b,
  output axi4_ar_t s1_ar,
  input logic s1_ar_ready,
  output logic s1_r_ready,
  /// @}
`ifdef ROCO_SOC_RAM_FORMAL
  /// @name Formal verification hooks
  /// @{
  output logic f_ram_wphase,
  output logic [3:0] f_ram_wowner,
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
  output logic [1:0] f_w_entries,
  output axi4_w_t f_w_tail,
  output logic f_ram_rd_data,
  output logic [1:0] f_ram_wr_phase,
  output logic [1:0] f_ram_ar_count0,
  output logic [1:0] f_ram_r_m0_count,
  output logic [1:0] f_ram_r_m1_count,
  output axi4_r_t f_ram_r_m0_head,
  output axi4_r_t f_ram_r_m1_head,
`endif
`endif
`ifdef ROCO_SOC_DC_CLIENT_FORMAL
  output logic f_ram_read_d,
  output logic f_ram_read_i,
  output logic f_ram_read_d1,
  output logic f_ram_read_i1,
`endif
  /// @}
  input axi4_r_t s1_r  ///< Slave 1 read-data channel.
);
  localparam logic [3:0] NO_OWNER = 4'd9;
  typedef enum logic [1:0] {
    Idle,
    Address,
    Data,
    Response
  } phase_t;
  phase_t rd[2], wr[2];
  logic [3:0] ro[2], wo[2], rr[2], rw[2];
`ifdef ROCO_SOC_MMIO_FORMAL
  assign f_periph_read_owner = ro[1];
  assign f_periph_write_owner = wo[1];
  assign f_periph_rd_phase = rd[1];
  assign f_periph_wr_phase = wr[1];
  logic [1:0] f_r_count[9], f_b_count[9];
  logic [39:0] f_r_head[9];
  logic [6:0] f_b_head[9];
  assign f_m4_r_count = f_r_count[4];
  assign f_m8_r_count = f_r_count[8];
  assign f_m4_b_count = f_b_count[4];
  assign f_m8_b_count = f_b_count[8];
  assign f_m4_r_head = f_r_head[4];
  assign f_m8_r_head = f_r_head[8];
  assign f_m4_b_head = f_b_head[4];
  assign f_m8_b_head = f_b_head[8];
`endif
  logic [3:0] r_pick[2], w_pick[2];
  logic [8:0] r_reserved, w_reserved;
  logic [8:0] ar_req[2], aw_req[2];
  logic [8:0] ar_req_q[2], aw_req_q[2];
  // Use vectors for payload arrays so the Yosys frontend preserves each
  // element's width. Named fields are accessed through scalar aliases.
  logic [$bits(m0_ar)-1:0] mar[9], sar[2];
  logic [$bits(m0_aw)-1:0] maw[9], saw[2];
  logic [$bits(m0_w)-1:0] mw[9], sw[2];
  logic [$bits(m0_r)-1:0] mr[9], sr[2];
  logic [$bits(m0_b)-1:0] mb[9], sb[2];
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
  logic [$bits(m0_r)-1:0] f_r_slot0[9];
  logic [1:0] f_r_count[9];
  assign f_ram_r_m0_count = f_r_count[0];
  assign f_ram_r_m1_count = f_r_count[1];
  assign f_ram_r_m0_head = f_r_slot0[0];
  assign f_ram_r_m1_head = f_r_slot0[1];
`endif
  logic [8:0] mrr;
  assign mrr = {
    m8_r_ready,
    m7_r_ready,
    m6_r_ready,
    m5_r_ready,
    m4_r_ready,
    m3_r_ready,
    m2_r_ready,
    m1_r_ready,
    m0_r_ready
  };
  logic [8:0] mbr;
  assign mbr = {
    m8_b_ready,
    m7_b_ready,
    m6_b_ready,
    m5_b_ready,
    m4_b_ready,
    m3_b_ready,
    m2_b_ready,
    m1_b_ready,
    m0_b_ready
  };
  logic [1:0] sar_ready;
  assign sar_ready = {s1_ar_ready, s0_ar_ready};
  logic [1:0] saw_ready;
  assign saw_ready = {s1_aw_ready, s0_aw_ready};
  logic [1:0] sw_ready;
  assign sw_ready = {s1_w_ready, s0_w_ready};
  logic [1:0] sr_ready, sb_ready;
  logic [8:0] mar_ready, maw_ready, mw_ready;
  // Slice s_ready (flopped not-full): replaces the slave READY inputs in
  // the arbiter so both directions terminate in flops. VALID is the MSB
  // of each channel vector (axi4_defs.svh field order).
  logic [1:0] ar_sr, aw_sr, w_sr;
  logic [8:0] mr_sr, mb_sr;
  // AW slice occupancy per slave (slice output VALID): a new AW is only
  // accepted into an empty slice, so at most one address is ever outstanding
  // ahead of the drain-side FSM advance. AR needs no gate (push-side advance
  // leaves Address immediately); W/R/B stream through their FIFOs in order.
  logic [1:0] aw_out_v;

  assign {mar[8], mar[7], mar[6], mar[5], mar[4], mar[3], mar[2], mar[1], mar[0]} = {
    m8_ar, m7_ar, m6_ar, m5_ar, m4_ar, m3_ar, m2_ar, m1_ar, m0_ar
  };
  assign {maw[8], maw[7], maw[6], maw[5], maw[4], maw[3], maw[2], maw[1], maw[0]} = {
    m8_aw, m7_aw, m6_aw, m5_aw, m4_aw, m3_aw, m2_aw, m1_aw, m0_aw
  };
  assign {mw[8], mw[7], mw[6], mw[5], mw[4], mw[3], mw[2], mw[1], mw[0]} = {
    m8_w, m7_w, m6_w, m5_w, m4_w, m3_w, m2_w, m1_w, m0_w
  };
  assign {sr[1], sr[0]} = {s1_r, s0_r};
  assign {sb[1], sb[0]} = {s1_b, s0_b};
  assign {s1_ar, s0_ar} = {sar[1], sar[0]};
  assign {s1_aw, s0_aw} = {saw[1], saw[0]};
  assign {s1_w, s0_w} = {sw[1], sw[0]};
  assign {s1_r_ready, s0_r_ready} = sr_ready;
  assign {s1_b_ready, s0_b_ready} = sb_ready;
  assign {m8_r, m7_r, m6_r, m5_r, m4_r, m3_r, m2_r, m1_r, m0_r} = {
    mr[8], mr[7], mr[6], mr[5], mr[4], mr[3], mr[2], mr[1], mr[0]
  };
  assign {m8_b, m7_b, m6_b, m5_b, m4_b, m3_b, m2_b, m1_b, m0_b} = {
    mb[8], mb[7], mb[6], mb[5], mb[4], mb[3], mb[2], mb[1], mb[0]
  };
  assign {m8_ar_ready, m7_ar_ready, m6_ar_ready, m5_ar_ready, m4_ar_ready,
          m3_ar_ready, m2_ar_ready, m1_ar_ready, m0_ar_ready} = mar_ready;
  assign {m8_aw_ready, m7_aw_ready, m6_aw_ready, m5_aw_ready, m4_aw_ready,
          m3_aw_ready, m2_aw_ready, m1_aw_ready, m0_aw_ready} = maw_ready;
  assign {m8_w_ready, m7_w_ready, m6_w_ready, m5_w_ready, m4_w_ready,
          m3_w_ready, m2_w_ready, m1_w_ready, m0_w_ready} = mw_ready;

  function automatic logic [3:0] next_master(input logic [3:0] m);
    next_master = m == 4'd8 ? 4'd0 : m + 4'd1;
  endfunction

  function automatic logic [3:0] first_one(input logic [8:0] bits);
    if (bits[0]) first_one = 4'd0;
    else if (bits[1]) first_one = 4'd1;
    else if (bits[2]) first_one = 4'd2;
    else if (bits[3]) first_one = 4'd3;
    else if (bits[4]) first_one = 4'd4;
    else if (bits[5]) first_one = 4'd5;
    else if (bits[6]) first_one = 4'd6;
    else if (bits[7]) first_one = 4'd7;
    else if (bits[8]) first_one = 4'd8;
    else first_one = NO_OWNER;
  endfunction

  function automatic logic [3:0] pick(input logic [8:0] req, input logic [3:0] first);
    logic [8:0] mask, masked;
    case (first)
      4'd0: mask = 9'b111111111;
      4'd1: mask = 9'b111111110;
      4'd2: mask = 9'b111111100;
      4'd3: mask = 9'b111111000;
      4'd4: mask = 9'b111110000;
      4'd5: mask = 9'b111100000;
      4'd6: mask = 9'b111000000;
      4'd7: mask = 9'b110000000;
      4'd8: mask = 9'b100000000;
      default: mask = 9'b111111111;
    endcase
    masked = req & mask;
    pick = (|masked) ? first_one(masked) : first_one(req);
  endfunction

  always_comb begin
    r_reserved = '0;
    w_reserved = '0;
    for (int s = 0; s < 2; s++) begin
      if (rd[s] != Idle) r_reserved[ro[s]] = 1'b1;
      if (wr[s] != Idle) w_reserved[wo[s]] = 1'b1;
    end
  end

  for (genvar m = 0; m < 9; m++) begin : g_decode
    axi4_ar_t ar;
    assign ar = mar[m];
    axi4_aw_t aw;
    assign aw = maw[m];
    // Routing uses only VALID and the decoded address region.
    logic unused_decode_fields;
    assign unused_decode_fields = ^{ar.id, ar.addr[24:0], ar.len, ar.size, ar.burst, ar.prot,
                                    aw.id, aw.addr[24:0], aw.len, aw.size, aw.burst, aw.prot};
    logic ar_sdram;
    assign ar_sdram = ar.addr[31:25] == 7'd8;
    logic aw_sdram;
    assign aw_sdram = aw.addr[31:25] == 7'd8;
    assign ar_req[0][m] = ar.valid && ar_sdram;
    assign ar_req[1][m] = ar.valid && !ar_sdram;
    assign aw_req[0][m] = aw.valid && aw_sdram;
    assign aw_req[1][m] = aw.valid && !aw_sdram;
  end

`ifdef ROCO_SOC_RAM_FORMAL
  `include "checks/common/axi_ram_burst.svh"
axi4_aw_t f_saw0;
  axi4_ar_t f_sar0;
  axi4_aw_t f_maw0;
  axi4_ar_t f_mar0;
  axi4_w_t f_sw0;
  assign f_saw0 = saw[0];
  assign f_sar0 = sar[0];
  assign f_maw0 = maw[wo[0]];
  assign f_mar0 = mar[ro[0]];
  assign f_sw0 = sw[0];
  assign f_ram_wphase = wr[0] == Data;
  assign f_ram_wowner = wo[0];
  // The slave-side slices can only hold requests that the crossbar granted:
  // a valid AW/AR from any master must remain an aligned SDRAM burst.
  always_ff @(posedge clk) begin
    if (!rst) begin
      if (wr[0] == Address && aw_sr[0] && !aw_out_v[0] && f_maw0.valid)
        assume (ram_burst(f_maw0.addr, f_maw0.len, f_maw0.size, f_maw0.burst));
      if (rd[0] == Address && ar_sr[0] && f_mar0.valid)
        assume (ram_burst(f_mar0.addr, f_mar0.len, f_mar0.size, f_mar0.burst));
      if (f_saw0.valid) begin
        assume (ram_burst(f_saw0.addr, f_saw0.len, f_saw0.size, f_saw0.burst));
      end
      if (f_sar0.valid) begin
        assume (ram_burst(f_sar0.addr, f_sar0.len, f_sar0.size, f_sar0.burst));
      end
      // A write transaction starts with an empty data slice; stale W data
      // from the previous response must not be attributed to the new AW.
      if (wr[0] == Address) assume (!f_sw0.valid);
      if (f_sw0.valid) assume (wr[0] == Data);
    end
  end
  always_ff @(posedge clk) begin
    if (!rst) begin
      if (rd[0] != Idle && rd[1] != Idle) assert (ro[0] != ro[1]);
      if (wr[0] != Idle && wr[1] != Idle) assert (wo[0] != wo[1]);
    end
  end
`endif

`ifdef ROCO_SOC_DC_CLIENT_FORMAL
  assign f_ram_read_d = rd[0] == Data && ro[0] == 1;
  assign f_ram_read_i = rd[0] == Data && ro[0] == 0;
  assign f_ram_read_d1 = rd[0] == Data && ro[0] == 6;
  assign f_ram_read_i1 = rd[0] == Data && ro[0] == 5;
`endif

  for (genvar s = 0; s < 2; s++) begin : g_slave
    // Break the path from a master's request decode through the full
    // round-robin encoder. Recheck the selected live request before locking
    // an owner; a stale snapshot must not reserve the wrong slave.
    always_ff @(posedge clk or posedge rst) begin
      if (rst) begin
        ar_req_q[s] <= '0;
        aw_req_q[s] <= '0;
      end else begin
        ar_req_q[s] <= ar_req[s];
        aw_req_q[s] <= aw_req[s];
      end
    end
    assign r_pick[s] = pick(ar_req_q[s] & ~r_reserved, rr[s]);
    assign w_pick[s] = pick(aw_req_q[s] & ~w_reserved, rw[s]);

`ifdef ROCO_SOC_RAM_FORMAL
    // Induction must not invent an owner outside the master array.
    // m4/m8 are MMIO-only (peripheral slave); m3/m7 are PTW reads.
    always_ff @(posedge clk) begin
      if (!rst) begin
        if (rd[s] != Idle) begin
          assume (ro[s] < 9);
          if (s == 0) assume (ro[s] != 4 && ro[s] != 8);
          if (s == 1) assume (ro[s] == 4 || ro[s] == 8);
        end
        if (wr[s] != Idle) begin
          assume (wo[s] < 9);
          if (s == 0) assume (wo[s] == 1 || wo[s] == 2 || wo[s] == 6);
          if (s == 1) assume (wo[s] == 4 || wo[s] == 8);
        end
      end
    end
`endif

    // Lock the owner before asserting downstream VALID, including while
    // READY is low. The originating master holds the address payload.
    axi4_ar_t ar;
    assign ar = rd[s] == Address ? mar[ro[s]] : '0;
    // Gate the AW mux on slice-empty, exactly like maw_ready: otherwise a
    // master holding VALID would push ghost beats into a non-empty slice
    // that the arbiter never granted.
    axi4_aw_t aw;
    assign aw = (wr[s] == Address && aw_sr[s] && !aw_out_v[s]) ? maw[wo[s]] : '0;
    axi4_w_t w;
    assign w = wr[s] == Data ? mw[wo[s]] : '0;
    axi4_r_t r;
    assign r = sr[s];
    axi4_b_t b;
    assign b = sb[s];
    logic unused_response_fields;
    assign unused_response_fields = ^{r.id, r.data, r.resp, b.id, b.resp};
    // Slave-side slices register the 9:1 owner muxes (AR/AW/W); R/B are
    // sliced per master in g_return to keep beat->owner pairing.
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
    logic [1:0] aw_slice_count;
    logic [1:0] ar_slice_count;
`endif
    axi4_register_slice #(
        .WIDTH($bits(m0_ar))
    ) u_ar_slice (
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
        .f_entries(ar_slice_count),
        .f_slot0(),
`endif
        .clk(clk),
        .rst(rst),
        .s_data(ar),
        .s_ready(ar_sr[s]),
        .m_data(sar[s]),
        .m_ready(sar_ready[s])
    );
    axi4_register_slice #(
        .WIDTH($bits(m0_aw))
    ) u_aw_slice (
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
        .f_entries(aw_slice_count),
        .f_tail(),
`endif
        .clk(clk),
        .rst(rst),
        .s_data(aw),
        .s_ready(aw_sr[s]),
        .m_data(saw[s]),
        .m_ready(saw_ready[s])
    );
    // Slave-side handshake uses the slice DRAIN (not push) for AW/W so the
    // slave always observes AW before W. AR stays push-side: R has no such
    // ordering constraint and the earlier advance shortens miss latency.
    logic w_out_v, w_out_last;
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
    logic [1:0] slice_count;
    axi4_w_t slice_tail;
    if (s == 0) begin
      assign f_w_entries = slice_count;
      assign f_w_tail = slice_tail;
      assign f_ram_rd_data = rd[0] == Data;
      assign f_ram_wr_phase = wr[0];
      assign f_ram_ar_count0 = ar_slice_count;
    end
`endif
    assign aw_out_v[s] = saw[s][$bits(m0_aw)-1];
    assign w_out_v = sw[s][$bits(m0_w)-1];
    assign w_out_last = sw[s][0];
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
    // Slice beats belong to the matching write phase.  The AW slice holds
    // at most one address until its owner advances to Data; the terminal W
    // beat cannot have a queued successor.
    if (s == 0) begin : g_s0_wr_check
      always_ff @(posedge clk) begin
        if (!rst) begin
          assert (aw_slice_count <= 2'd1);
          if (aw_out_v[s]) assert (wr[s] == Address);
          if (w_out_v) assert (wr[s] == Data);
          if (w_out_v && w_out_last) assert (slice_count == 2'd1);
        end
      end
    end
    if (s == 0) begin : g_s0_ar_check
      always_ff @(posedge clk) begin
        if (!rst) begin
          assert (ar_slice_count <= 2'd1);
          if (sar[s][$bits(m0_ar)-1]) assert (rd[s] == Data);
          if (rd[s] == Address || rd[s] == Idle) assert (ar_slice_count == 2'd0);
          if (rd[s] == Data && r.valid) assert (ar_slice_count == 2'd0);
        end
      end
    end
`endif
    axi4_register_slice #(
        .WIDTH($bits(m0_w))
    ) u_w_slice (
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
        .f_entries(slice_count),
        .f_tail(slice_tail),
`endif
        .clk(clk),
        .rst(rst),
        .s_data(w),
        .s_ready(w_sr[s]),
        .m_data(sw[s]),
        .m_ready(sw_ready[s])
    );
    assign sr_ready[s] = rd[s] == Data && mr_sr[ro[s]];
    assign sb_ready[s] = wr[s] == Response && mb_sr[wo[s]];

    always_ff @(posedge clk or posedge rst) begin
      if (rst) begin
        rd[s] <= Idle;
        wr[s] <= Idle;
        ro[s] <= '0;
        wo[s] <= '0;
        rr[s] <= '0;
        rw[s] <= '0;
      end else begin
        case (rd[s])
          Idle:
          if (r_pick[s] != NO_OWNER && ar_req[s][r_pick[s]]) begin
            ro[s] <= r_pick[s];
            rd[s] <= Address;
          end
          Address:
          if (ar.valid && ar_sr[s]) begin
            rr[s] <= next_master(ro[s]);
            rd[s] <= Data;
          end
          Data: if (r.valid && r.last && sr_ready[s]) rd[s] <= Idle;
          default: rd[s] <= Idle;
        endcase
        case (wr[s])
          Idle:
          if (w_pick[s] != NO_OWNER && aw_req[s][w_pick[s]]) begin
            wo[s] <= w_pick[s];
            wr[s] <= Address;
          end
          Address:
          if (aw_out_v[s] && saw_ready[s]) begin
            rw[s] <= next_master(wo[s]);
            wr[s] <= Data;
          end
          Data: if (w_out_v && w_out_last && sw_ready[s]) wr[s] <= Response;
          Response: if (b.valid && sb_ready[s]) wr[s] <= Idle;
          default: wr[s] <= Idle;
        endcase
      end
    end
  end

  for (genvar m = 0; m < 9; m++) begin : g_return
    localparam logic [3:0] Master = 4'(m);
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
    logic [1:0] response_count;
    if (m == 2) begin : g_boot_response
      always_ff @(posedge clk) begin
        if (!rst) begin
          // The boot master only targets SDRAM, and it cannot issue a
          // second request before consuming the first response.
          assert (wr[1] == Idle || wo[1] != Master);
          assert (response_count <= 1);
          if (response_count != 0) begin
            assert (m2_b_ready);
            assert (wr[0] == Idle || wo[0] != Master);
          end
          if (wr[0] == Response && wo[0] == Master) assert (m2_b_ready);
        end
      end
    end
`endif
    logic r0;
    assign r0 = ro[0] == Master;
    logic r1;
    assign r1 = ro[1] == Master;
    logic w0;
    assign w0 = wo[0] == Master;
    logic w1;
    assign w1 = wo[1] == Master;
    assign mar_ready[m] = (r0 && rd[0] == Address && ar_sr[0]) ||
                          (r1 && rd[1] == Address && ar_sr[1]);
    assign maw_ready[m] = (w0 && wr[0] == Address && aw_sr[0] && !aw_out_v[0]) ||
                          (w1 && wr[1] == Address && aw_sr[1] && !aw_out_v[1]);
    assign mw_ready[m] = (w0 && wr[0] == Data && w_sr[0]) || (w1 && wr[1] == Data && w_sr[1]);
    // Per-master return slices: the 2:1 slave mux stays combinational
    // (small) and the slice registers both the beat and the READY return,
    // so in-flight beats can never misroute when the owner advances.
    axi4_register_slice #(
        .WIDTH($bits(m0_r))
    ) u_r_slice (
        .clk(clk),
        .rst(rst),
        .s_data((r0 && rd[0] == Data) ? sr[0] : (r1 && rd[1] == Data) ? sr[1] : '0),
        .s_ready(mr_sr[m]),
        .m_data(mr[m]),
`ifdef ROCO_SOC_MMIO_FORMAL
        .f_count(f_r_count[m]),
        .f_head(f_r_head[m]),
`endif
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
        .f_entries(f_r_count[m]),
        .f_slot0(f_r_slot0[m]),
`endif
        .m_ready(mrr[m])
    );
    axi4_register_slice #(
        .WIDTH($bits(m0_b))
    ) u_b_slice (
        .clk(clk),
        .rst(rst),
        .s_data((w0 && wr[0] == Response) ? sb[0] : (w1 && wr[1] == Response) ? sb[1] : '0),
        .s_ready(mb_sr[m]),
        .m_data(mb[m]),
`ifdef ROCO_SOC_MMIO_FORMAL
        .f_count(f_b_count[m]),
        .f_head(f_b_head[m]),
`endif
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
        .f_entries(response_count),
`endif
        .m_ready(mbr[m])
    );
  end
endmodule : axi4_xbar
