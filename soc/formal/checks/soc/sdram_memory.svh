// This single-step composition advances both clocks together, as in
// tb_soc's single-clock mode. Both external resets come from reset_request.
// Independent reset release requires a separate multi-clock harness.
always_comb assume (rst_mem == rst);
axi4_ar_t ar;
assign ar = mem_ram_ar;
axi4_aw_t aw;
assign aw = mem_ram_aw;
axi4_w_t w;
assign w = mem_ram_w;
axi4_r_t r;
assign r = mem_ram_r;
axi4_b_t b;
assign b = mem_ram_b;
logic ar_ready;
assign ar_ready = mem_ram_arready;
logic aw_ready;
assign aw_ready = mem_ram_awready;
logic w_ready;
assign w_ready = mem_ram_wready;
logic r_ready;
assign r_ready = mem_ram_rready;
logic b_ready;
assign b_ready = mem_ram_bready;
logic req_valid;
assign req_valid = c_req;
logic req_ready;
assign req_ready = c_ready;
logic req_we;
assign req_we = c_we;
logic wvalid;
assign wvalid = c_wvalid;
logic wready;
assign wready = c_wready;
logic rvalid;
assign rvalid = c_rvalid;
logic [22:0] req_word_addr;
assign req_word_addr = c_word_addr;
logic [3:0] req_len;
assign req_len = c_len;
logic [3:0] wbe;
assign wbe = c_wbe;
logic [31:0] wdata;
assign wdata = c_wdata;
logic [31:0] rdata;
assign rdata = c_rdata;
logic [12:0] sd_a;
assign sd_a = sdram_a;
logic [1:0] sd_dqm;
assign sd_dqm = sdram_dqm;
logic [15:0] sd_dq_out;
assign sd_dq_out = sdram_dq_out;
logic sd_cs_n;
assign sd_cs_n = sdram_cs_n;
logic sd_ras_n;
assign sd_ras_n = sdram_ras_n;
logic sd_cas_n;
assign sd_cas_n = sdram_cas_n;
logic sd_we_n;
assign sd_we_n = sdram_we_n;
logic sd_dq_oe;
assign sd_dq_oe = sdram_dq_oe;
logic [15:0] sd_dq_in;
always_comb assume (sdram_dq_in == sd_dq_in);
`include "checks/mem/sdram_memory.svh"
`ifdef ROCO_SOC_RETIRE_COVER
// Concrete external memory choices for the three pipeline witnesses: the
// reset instruction is either NOP (normal retirement) or zero (illegal trap).
// No internal CPU, cache or bus signal is constrained.
always_comb begin
  assume (cell_addr == 23'd0);
`ifdef ROCO_SOC_ISA_MEMORY_FORMAL
  // Also witness all nine base-ISA effect families. Operands are x0, so
  // these one-instruction programs need no internal register initialization.
  assume (initial_cell == 32'd0 || initial_cell == 32'h00700093 ||
          initial_cell == 32'h000000b3 || initial_cell == 32'h100000b7 ||
          initial_cell == 32'h00000097 || initial_cell == 32'h004000ef ||
          initial_cell == 32'h000000e7 || initial_cell == 32'h00000263 ||
          initial_cell == 32'h00002083 || initial_cell == 32'h00002023);
`else
  assume (initial_cell == 32'h00000013 || initial_cell == 32'd0);
`endif
  assume (other_halfword == 16'd0);
end
`endif
`include "checks/bus/axi_sdram.svh"
assign f_watch = cell_addr[3:0] - base[5:2];

// AW and W each have a separate one-entry toggle channel. The crossbar
// may have sent AW while the adapter is still servicing a read.
logic aw_waiting, w_waiting, ar_waiting;
axi4_aw_t saved_aw;
axi4_w_t saved_w;
axi4_ar_t saved_ar;
wire send_aw = ram_aw.valid && ram_awready;
wire send_w = ram_w.valid && ram_wready;
wire send_ar = ram_ar.valid && ram_arready;
wire [8:0] slave_left = active && writing ? length - transferred : 9'd0;
always_ff @(posedge clk) begin
  if (rst) begin
    aw_waiting <= 0;
    w_waiting <= 0;
    ar_waiting <= 0;
  end else begin
    if (send_aw) begin
      assert (!aw_waiting && slave_left == 0 && !w_waiting && f_ram_write_left == 0);
      saved_aw <= ram_aw;
      aw_waiting <= 1;
    end
    if (aw.valid) assert (aw_waiting && aw == saved_aw);
    if (aw_fire) aw_waiting <= 0;
    if (send_ar) begin
      assert (!ar_waiting);
      saved_ar <= ram_ar;
      ar_waiting <= 1;
    end
    if (ar.valid) assert (ar_waiting && ar == saved_ar);
    if (ar_fire) ar_waiting <= 0;
    if (send_w) begin
      assert (!w_waiting && f_ram_write_left != 0);
      assert (ram_w.last == (f_ram_write_left == 1));
      saved_w <= ram_w;
      w_waiting <= 1;
    end
    if (w.valid) assert (w_waiting && w == saved_w);
    if (w_fire) w_waiting <= 0;
    if (aw_waiting) begin
      assert (slave_left == 0);
      assert (saved_aw.valid && legal_burst(
          saved_aw.addr, saved_aw.len, saved_aw.size, saved_aw.burst
      ));
      assert (f_ram_wr_phase == 2'd2 || f_ram_wr_phase == 2'd3);
      assert (!b.valid && !b_waiting && !ram_b.valid);
    end
    if (ar_waiting) begin
      assert (saved_ar.valid && legal_burst(
          saved_ar.addr, saved_ar.len, saved_ar.size, saved_ar.burst
      ));
      assert (!ram_r.valid);
    end
    assert (9'(f_ram_write_left) + 9'(w_waiting) ==
            (aw_waiting ? 9'(saved_aw.len) + 9'd1 : slave_left));
  end
end

`ifdef ROCO_SOC_DCACHE_MEMORY_FORMAL
// The two independent native-port scoreboards name the same in-flight
// beat. This connects cache writeback history to the fabric memory copy.
always_ff @(posedge clk) begin
  if (!rst && !cache_rst) begin
    assert (f_d_write_left == f_dc_write_left);
    assert (f_dc_read_left == f_dc_cache_read_left);
    if (!core0_rst) begin
      assert ((f_dc_checker_pending && !f_dc_checker_abandoned) == f_dc_pending);
      if (f_dc_pending) assert (f_dc_checker_cpu_word == f_dc_word);
    end
    if (f_d_write_left != 0)
      assert (f_dc_memory_active && f_dc_memory_write && f_dc_beat_word == dc_write_word);
    if (f_dc_read_left != 0)
      assert (f_dc_memory_active && !f_dc_memory_write && f_dc_beat_word == dc_read_word);
  end
end
`endif

logic [22:0] dc_write_word, dc1_write_word, boot_write_word;
logic [31:0] native_cell;
logic dc_write_fire, dc1_write_fire, boot_write_fire;
assign dc_write_fire = dc0_mem_wvalid && dc0_mem_wready;
assign dc1_write_fire = dc1_mem_wvalid && dc1_mem_wready;
assign boot_write_fire = boot_mem_wvalid && boot_mem_wready;

// The crossbar's two-entry W slice precedes the bridge's single W slot.
// Preserve every accepted native beat until it reaches the adapter.
typedef struct packed {
  logic [22:0] addr;
  logic [31:0] data;
  logic [3:0] mask;
} native_beat_t;
native_beat_t incoming, oldest, second, third;
logic [1:0] queued;
logic [2:0] boot_slot;
wire [22:0] next_word = aw_waiting ? saved_aw.addr[24:2] : base[24:2] + 23'(transferred);
wire [22:0] slice_word = next_word + 23'(w_waiting);
wire native_fire = dc_write_fire || dc1_write_fire || boot_write_fire;
assign incoming = boot_write_fire ? {boot_write_word, boot_mem_wdata, boot_mem_wbe} :
                  dc1_write_fire ? {dc1_write_word, dc1_mem_wdata, dc1_mem_wbe} :
                                   {dc_write_word, dc0_mem_wdata, dc0_mem_wbe};
function automatic [31:0] apply_beat(input logic [31:0] prior, input native_beat_t payload,
                                     input logic [22:0] address);
  apply_beat = payload.addr != address ?
      prior : {overlay(prior[31:16], payload.data[31:16], payload.mask[3:2]),
               overlay(prior[15:0], payload.data[15:0], payload.mask[1:0])};
endfunction
logic [31:0] after_first, after_second, after_third;
assign after_first = queued >= 1 ? apply_beat(axi_cell, oldest, cell_addr) : axi_cell;
assign after_second = queued >= 2 ? apply_beat(after_first, second, cell_addr) : after_first;
assign after_third = queued == 3 ? apply_beat(after_second, third, cell_addr) : after_second;
always_ff @(posedge clk) begin
  if (rst) begin
    {dc_write_word, dc1_write_word, boot_write_word, queued, boot_slot} <= '0;
    native_cell <= initial_cell;
  end else begin
    if (dc0_mem_req && dc0_mem_ready && dc0_mem_we) dc_write_word <= dc0_mem_word_addr;
    if (dc1_mem_req && dc1_mem_ready && dc1_mem_we) dc1_write_word <= dc1_mem_word_addr;
    if (boot_mem_req && boot_mem_ready) boot_write_word <= boot_mem_word_addr;
    assert ($onehot0({dc_write_fire, dc1_write_fire, boot_write_fire}));
    assert ($onehot0({f_ram_write_is_d0, f_ram_write_is_d1, f_ram_write_is_boot}));
    if (aw_waiting)
      assert (saved_aw.valid &&
              saved_aw.addr[24:2] + 23'(queued) ==
              (f_ram_write_is_boot ? boot_write_word :
               f_ram_write_is_d1 ? dc1_write_word : dc_write_word));
    if (ram_aw.valid) begin
      assert (f_ram_wowner == 4'd1 || f_ram_wowner == 4'd2 || f_ram_wowner == 4'd6);
      assert (ram_aw.addr[24:2] ==
              (f_ram_wowner == 4'd2 ? boot_write_word :
               f_ram_wowner == 4'd6 ? dc1_write_word : dc_write_word));
      assert (ram_aw.len ==
              8'(f_ram_wowner == 4'd2 ? boot_axi_rem :
                 f_ram_wowner == 4'd6 ? dc1_axi_rem : dc0_axi_rem));
      assert (ram_aw.len == (f_ram_wowner == 4'd2 ? 8'd0 : 8'd7));
    end
    if (aw_waiting || f_ram_write_left != 0 || f_w_entries != 0 ||
        w_waiting || (active && writing)) begin
      if ((f_ram_write_is_boot ? boot_axi_state :
           f_ram_write_is_d1 ? dc1_axi_state : dc0_axi_state) == 2'd2) begin
        assert ((f_ram_write_is_boot ? boot_write_word :
                 f_ram_write_is_d1 ? dc1_write_word : dc_write_word) >=
                (aw_waiting ? saved_aw.addr[24:2] : base[24:2]));
        assert ((f_ram_write_is_boot ? boot_write_word :
                 f_ram_write_is_d1 ? dc1_write_word : dc_write_word) -
                (aw_waiting ? saved_aw.addr[24:2] : base[24:2]) <=
                (aw_waiting ? {15'd0, saved_aw.len} :
                 8'(length - 9'd1)));
        assert (8'(f_ram_write_is_boot ? boot_axi_rem :
                   f_ram_write_is_d1 ? dc1_axi_rem : dc0_axi_rem) ==
                (aw_waiting ? saved_aw.len : 8'(length - 9'd1)) -
                8'((f_ram_write_is_boot ? boot_write_word :
                    f_ram_write_is_d1 ? dc1_write_word : dc_write_word) -
                   (aw_waiting ? saved_aw.addr[24:2] : base[24:2])));
      end
    end
    if ((aw_waiting || (active && writing)) && f_ram_write_left == 0 && f_w_entries == 0)
      assert (f_ram_wr_phase == 2'd3);
    if (aw_waiting || f_ram_write_left != 0 || f_w_entries != 0 || w_waiting) begin
      assert ((f_ram_write_is_boot && f_ram_wowner == 4'd2) ||
              (f_ram_write_is_d1 && f_ram_wowner == 4'd6) ||
              (f_ram_write_is_d0 && f_ram_wowner == 4'd1));
    end
    if (active && writing) begin
      assert (!aw_waiting);
      assert (!b_waiting && !ram_b.valid);
      assert (f_ram_wr_phase == 2'd2 || f_ram_wr_phase == 2'd3);
      assert ((f_ram_write_is_boot && f_ram_wowner == 4'd2) ||
              (f_ram_write_is_d1 && f_ram_wowner == 4'd6) ||
              (f_ram_write_is_d0 && f_ram_wowner == 4'd1));
    end
    // Tie the independent queue to the physical FIFO and toggle slot.
    // These relations also hold while either interface is backpressured.
    assert (f_w_entries <= 2 && queued == f_w_entries + 2'(w_waiting));
    if (queued != 0) assert (!b.valid && !b_waiting && !ram_b.valid);
    assert (ram_w.valid == (f_w_entries != 0));
    assert (5'(f_w_entries) <= f_ram_write_left);
    if (w_waiting) assert (oldest == {next_word, saved_w.data, saved_w.strb});
    if (f_w_entries != 0) begin
      assert ((w_waiting ? second : oldest) == {slice_word, ram_w.data, ram_w.strb});
      assert (ram_w.last == (f_ram_write_left == 1));
    end
    if (f_w_entries == 2) begin
      assert (f_w_tail.valid && f_w_tail.last == (f_ram_write_left == 2));
      assert ((w_waiting ? third : second) == {slice_word + 23'd1, f_w_tail.data, f_w_tail.strb});
    end
    if (f_ram_write_left != 0) begin
      assert (f_ram_wphase && (aw_waiting || (active && writing && supported && !final_w)));
      assert (slice_word + 23'(f_w_entries) ==
              (f_ram_write_is_boot ? boot_write_word :
               f_ram_write_is_d1 ? dc1_write_word : dc_write_word));
    end
    if (dc_write_fire) dc_write_word <= dc_write_word + 23'd1;
    if (dc1_write_fire) dc1_write_word <= dc1_write_word + 23'd1;
    if (boot_write_fire) boot_write_word <= boot_write_word + 23'd1;
    if (w_fire) begin
      assert (queued != 0 && active && writing && supported && !final_w);
      assert (oldest == {base[24:2] + 23'(transferred), w.data, w.strb});
      oldest <= second;
      second <= third;
      boot_slot <= {1'b0, boot_slot[2:1]};
    end
    if (native_fire) begin
      native_cell <= apply_beat(native_cell, incoming, cell_addr);
      case (queued - 2'(w_fire))
        0: begin
          oldest <= incoming;
          boot_slot[0] <= boot_write_fire;
        end
        1: begin
          second <= incoming;
          boot_slot[1] <= boot_write_fire;
        end
        2: begin
          third <= incoming;
          boot_slot[2] <= boot_write_fire;
        end
        default: assert (0);
      endcase
    end
    queued <= queued + 2'(native_fire) - 2'(w_fire);
    // No boot transaction can remain in the write pipeline once its master
    // is idle; boot release therefore implies no racing core/boot accesses.
    // A boot transfer is a single beat. Tie its tag to the live owner
    // even during an arbitrarily long stall, not just at acceptance.
    if (queued != 0) begin
      assert (boot_slot[0] == f_ram_write_is_boot);
      if (queued >= 2) assert (!boot_slot[1] && !boot_slot[0]);
      if (queued == 3) assert (!boot_slot[2]);
      if (boot_slot[0]) assert (boot_axi_state == 2'd3);
    end
    if (aw_waiting || (active && writing) || queued != 0) begin
      if (f_ram_write_is_boot) begin
        assert (boot_axi_state == 2'd2 || boot_axi_state == 2'd3);
        assert (!boot_b.valid);
      end
    end
    assert (boot_axi_busy == (boot_axi_state != 2'd0));
    if (!core0_rst) assert (boot_axi_state == 2'd0);
    assert (native_cell == after_third);
    if (b_fire) assert (queued == 0);
  end
end

// Track the single read beat in the CDC slot and the watched-beat stage.
logic [22:0] dc_read_word, ic_read_word;
always_ff @(posedge clk) begin
  if (!rst) begin
    if (ram_ar.valid || ar_waiting) begin
      assert (!r_waiting && f_ram_r_m0_count == 0 && f_ram_r_m1_count == 0 &&
              !watch_i && !watch_d && !ic0_mem_rvalid && !dc0_mem_rvalid);
    end
    if (ram_ar.valid && f_ram_read_i) assert (ram_ar.len == 3 && ram_ar.addr[24:2] == ic_read_word);
    if (ram_ar.valid && f_ram_read_d) assert (ram_ar.len == 7 && ram_ar.addr[24:2] == dc_read_word);
    if (ar_waiting && f_ram_read_i)
      assert (saved_ar.len == 3 && saved_ar.addr[24:2] == ic_read_word);
    if (ar_waiting && f_ram_read_d)
      assert (saved_ar.len == 7 && saved_ar.addr[24:2] == dc_read_word);
  end
end
logic watch_d, watch_i;
logic [31:0] snapshot_d, snapshot_i;
always_ff @(posedge clk) begin
  if (rst) begin
    b_waiting <= 1'b0;
  end else begin
    if (mem_ram_b.valid && mem_ram_bready) begin
      assert (!b_waiting);
      saved_b <= mem_ram_b;
      b_waiting <= 1'b1;
    end
    if (ram_b.valid) assert (b_waiting && ram_b == saved_b);
    if (ram_b.valid && ram_bready) b_waiting <= 1'b0;
  end
end
always_ff @(posedge clk) begin
  if (rst) begin
    r_waiting <= 1'b0;
  end else begin
    if (mem_ram_r.valid && mem_ram_rready) begin
      assert (!r_waiting);
      saved_r <= mem_ram_r;
      saved_r_word <= base[24:2] + 23'(transferred);
      r_waiting <= 1'b1;
    end
    if (ram_r.valid) assert (r_waiting && ram_r == saved_r);
    if (ram_r.valid && ram_rready) r_waiting <= 1'b0;
  end
end
always_ff @(posedge clk) begin
  if (!rst) begin
    if (b_waiting || mem_ram_b.valid || ram_b.valid) assert (f_ram_wr_phase == 2'd3);
    if (active) assert (supported);
    if (active && !writing) assert (!ar_waiting);
    if (aw_waiting || f_ram_write_left != 0 || f_w_entries != 0 ||
        w_waiting || (active && writing)) begin
      assert (!(dc0_mem_req && dc0_mem_ready && dc0_mem_we));
      assert (!(dc1_mem_req && dc1_mem_ready && dc1_mem_we));
      assert (!(boot_mem_req && boot_mem_ready));
    end
    if (ram_ar.valid || ar_waiting || r_waiting ||
        f_ram_r_m0_count != 0 || f_ram_r_m1_count != 0 ||
        (active && !writing)) begin
      assert (!(ic0_mem_req && ic0_mem_ready));
      assert (!(dc0_mem_req && dc0_mem_ready && !dc0_mem_we));
    end
    if (active && !writing && supported) assert (f_ram_rd_data && f_ram_ar_count0 == 2'd0);
    if (ar_waiting || r_waiting || ram_r.valid) assert (f_ram_rd_data && f_ram_ar_count0 == 2'd0);
    assert (f_ram_r_m0_count <= 2'd1);
    assert (f_ram_r_m1_count <= 2'd1);
    assert (!(f_ram_r_m0_count != 0 && f_ram_r_m1_count != 0));
    if (r_waiting) assert (!mem_ram_rready && saved_r.valid);
    if (f_ram_read_i) assert (ic0_axi_state == 2'd1);
    if (f_ram_read_d) assert (dc0_axi_state == 2'd1);
    if (f_ram_r_m0_count != 0)
      assert (f_ram_r_m0_head == saved_r &&
              saved_r.valid && ic0_mem_rvalid &&
              saved_r_word == ic_read_word);
    if (f_ram_r_m1_count != 0)
      assert (f_ram_r_m1_head == saved_r &&
              saved_r.valid && dc0_mem_rvalid &&
              saved_r_word == dc_read_word);
    if (r_waiting && f_ram_read_i) begin
      assert (saved_r_word == ic_read_word);
      assert (watch_i == (saved_r_word == cell_addr));
      if (watch_i) assert (saved_r.data == snapshot_i);
    end
    if (r_waiting && f_ram_read_d) begin
      assert (saved_r_word == dc_read_word);
      assert (watch_d == (saved_r_word == cell_addr));
      if (watch_d) assert (saved_r.data == snapshot_d);
    end
    if (f_ram_r_m0_count != 0) begin
      assert (watch_i == (saved_r_word == cell_addr));
      if (watch_i) assert (f_ram_r_m0_head.data == snapshot_i);
    end
    if (f_ram_r_m1_count != 0) begin
      assert (watch_d == (saved_r_word == cell_addr));
      if (watch_d) assert (f_ram_r_m1_head.data == snapshot_d);
    end
    if (watch_i) assert ((r_waiting && f_ram_read_i) || f_ram_r_m0_count != 0);
    if (watch_d) assert ((r_waiting && f_ram_read_d) || f_ram_r_m1_count != 0);
    if (active && !writing && supported && f_ram_read_i) begin
      assert (length == 9'd4);
      if (r_waiting || f_ram_r_m0_count != 0)
        assert (ic_read_word == base[24:2] + 23'(transferred) - 23'd1);
        else assert (ic_read_word == base[24:2] + 23'(transferred));
    end
    if (active && !writing && supported && f_ram_read_d) begin
      assert (length == 9'd8);
      if (r_waiting || f_ram_r_m1_count != 0)
        assert (dc_read_word == base[24:2] + 23'(transferred) - 23'd1);
        else assert (dc_read_word == base[24:2] + 23'(transferred));
`ifdef ROCO_SOC_DCACHE_MEMORY_FORMAL
      assert (base[24:2] == dc0_miss_line);
`endif
    end
`ifdef ROCO_SOC_DCACHE_MEMORY_FORMAL
    if (dc0_mem_req && dc0_mem_ready && !dc0_mem_we) assert (dc0_mem_word_addr == dc0_miss_line);
    if (r_waiting && f_ram_read_d) begin
      assert (saved_r.last == (saved_r_word == dc0_miss_line + 23'd7));
      assert (saved_r_word == dc0_miss_line + (23'd8 - 23'(f_dc_cache_read_left)));
    end
    if (f_ram_r_m1_count != 0) begin
      assert (saved_r.last == (saved_r_word == dc0_miss_line + 23'd7));
      assert (saved_r_word == dc0_miss_line + (23'd8 - 23'(f_dc_cache_read_left)));
      assert (f_ram_r_m1_head.last == (f_dc_cache_read_left == 5'd1));
    end
`endif
  end
end
always_ff @(posedge clk) begin
  if (rst) begin
    {dc_read_word, ic_read_word, watch_d, watch_i} <= '0;
  end else begin
    assert (!(watch_i && watch_d));
    if (watch_i) assert (ic_read_word == cell_addr);
    if (watch_d) assert (dc_read_word == cell_addr);
    if (watch_i || watch_d) assert (!mem_ram_rready);
    if (watch_i && r_waiting) begin
      assert (!ic0_mem_rvalid);
      assert (saved_r.data == snapshot_i && saved_r.resp == `AXI4_RESP_OKAY);
    end
    if (watch_d && r_waiting) begin
      assert (!dc0_mem_rvalid);
      assert (saved_r.data == snapshot_d && saved_r.resp == `AXI4_RESP_OKAY);
    end
    if (watch_i && !r_waiting) begin
      assert (ic0_mem_rvalid);
      assert (f_ram_r_m0_count == 2'd1);
      assert (f_ram_r_m0_head.valid &&
              f_ram_r_m0_head.resp == `AXI4_RESP_OKAY &&
              f_ram_r_m0_head.data == snapshot_i);
    end
    if (watch_d && !r_waiting) begin
      assert (dc0_mem_rvalid);
      assert (f_ram_r_m1_count == 2'd1);
      assert (f_ram_r_m1_head.valid &&
              f_ram_r_m1_head.resp == `AXI4_RESP_OKAY &&
              f_ram_r_m1_head.data == snapshot_d);
    end
    cover (pin_read);
    cover (pin_write);
    cover (f_ram_read_i);
    cover (f_ram_read_d);
    cover (ic_read_word == cell_addr && ic0_mem_rvalid);
    cover (dc_read_word == cell_addr && dc0_mem_rvalid);
    if (dc0_mem_req && dc0_mem_ready && !dc0_mem_we) dc_read_word <= dc0_mem_word_addr;
    if (ic0_mem_req && ic0_mem_ready) ic_read_word <= ic0_mem_word_addr;
    // Ownership spans the AR/R slices and CDC delay. Check the burst at
    // adapter acceptance and retain the watched response until delivery.
    if (ar_fire && f_ram_read_d) begin
      assert (ar.len == 7 && ar.addr[24:2] == dc_read_word);
    end
    if (ar_fire && f_ram_read_i) begin
      assert (ar.len == 3 && ar.addr[24:2] == ic_read_word);
    end
    if (r_fire && base[24:2] + 23'(transferred) == cell_addr) begin
      if (f_ram_read_d) begin
        assert (!watch_d && supported && r.data == axi_cell);
        watch_d <= 1;
        snapshot_d <= axi_cell;
      end
      if (f_ram_read_i) begin
        assert (!watch_i && supported && r.data == axi_cell);
        watch_i <= 1;
        snapshot_i <= axi_cell;
      end
    end
    if (dc0_mem_rvalid) begin
      if (dc_read_word == cell_addr) begin
        assert (watch_d && dc0_mem_rdata == snapshot_d);
        watch_d <= 0;
      end
      dc_read_word <= dc_read_word + 23'd1;
    end
    if (ic0_mem_rvalid) begin
      if (ic_read_word == cell_addr) begin
        assert (watch_i && ic0_mem_rdata == snapshot_i);
        watch_i <= 0;
      end
      ic_read_word <= ic_read_word + 23'd1;
    end
  end
end
