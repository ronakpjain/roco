// Peripheral-window phase contract between the crossbar, the APB bridge and the
// MMIO AXI masters.
//
// The SoC MMIO checker observes the real CPU, crossbar and bridge.  This
// smaller composition proves the relations that the full checker consumes as a
// discharged contract: while the bridge selects a peripheral (APB setup or
// access), the crossbar's peripheral read/write owner FSM must still be in a
// live phase, the owner must be one of the two MMIO masters, and a live phase
// must still agree with that master's transaction state.
//
// Only the peripheral path is enabled: m4/m8 are the real single-outstanding
// MMIO masters (as in the SoC) and every other master is idle.  The APB side is
// a free but protocol-correct slave, so the contract is proved for every
// peripheral response timing.
`include "axi4_defs.svh"
`default_nettype none

module soc_mmio_phase (
  input logic clk
);
  logic rst = 1'b1;
  always @(posedge clk) rst <= 1'b0;

  localparam logic [1:0] XR_IDLE = 2'd0, XR_DATA = 2'd2, XR_RESP = 2'd3;
  localparam logic [1:0] MM_IDLE = 2'd0, MM_READ = 2'd1, MM_WRITE = 2'd2, MM_REPLY = 2'd3;

  // Free MMIO master clients 4 and 8.  The SoC ties wvalid high and uses
  // len == 0 for every MMIO access.
  (* anyseq *) logic m4_req, m4_we, m8_req, m8_we;
  (* anyseq *) logic [31:0] m4_addr, m4_wdata, m8_addr, m8_wdata;
  (* anyseq *) logic [3:0] m4_wbe, m8_wbe;
  axi4_ar_t m4_ar, m8_ar;
  axi4_aw_t m4_aw, m8_aw;
  axi4_w_t m4_w, m8_w;
  axi4_r_t m4_r, m8_r;
  axi4_b_t m4_b, m8_b;
  logic m4_ar_ready, m4_aw_ready, m4_w_ready;
  logic m8_ar_ready, m8_aw_ready, m8_w_ready;
  logic m4_r_ready, m4_b_ready, m8_r_ready, m8_b_ready;
  logic m4_ready, m4_wready, m4_rvalid, m4_rlast, m4_write_done;
  logic m8_ready, m8_wready, m8_rvalid, m8_rlast, m8_write_done;
  logic [31:0] m4_rdata, m8_rdata;

  // The same boundary reconstruction used by checks/soc/mmio.svh.
  logic [1:0] m4_state, m8_state;
  always_comb begin
    m4_state = m4_r_ready ? MM_READ : m4_b_ready ? MM_REPLY : m4_w.valid ? MM_WRITE : MM_IDLE;
    m8_state = m8_r_ready ? MM_READ : m8_b_ready ? MM_REPLY : m8_w.valid ? MM_WRITE : MM_IDLE;
  end

  // Peripheral slave 1 is the real APB bridge.
  axi4_ar_t s1_ar;
  logic s1_ar_ready;
  axi4_aw_t s1_aw;
  logic s1_aw_ready;
  axi4_w_t s1_w;
  logic s1_w_ready;
  axi4_r_t s1_r;
  logic s1_r_ready;
  axi4_b_t s1_b;
  logic s1_b_ready;
  logic psel, penable, pwrite;
  logic [31:0] paddr, pwdata;
  logic [3:0] pstrb;
  logic [2:0] pprot;
  (* anyseq *) logic pready, pslverr;
  (* anyseq *) logic [31:0] prdata;

  logic [3:0] periph_read_owner, periph_write_owner;
  logic [1:0] periph_rd_phase, periph_wr_phase;
  logic [1:0] unused_m4_r_count, unused_m8_r_count;
  logic [1:0] unused_m4_b_count, unused_m8_b_count;
  logic [39:0] unused_m4_r_head, unused_m8_r_head;
  logic [6:0] unused_m4_b_head, unused_m8_b_head;

  axi4_xbar dut (
      .clk(clk),
      .rst(rst),
      .f_periph_read_owner(periph_read_owner),
      .f_periph_write_owner(periph_write_owner),
      .f_periph_rd_phase(periph_rd_phase),
      .f_periph_wr_phase(periph_wr_phase),
      .f_m4_r_count(unused_m4_r_count),
      .f_m8_r_count(unused_m8_r_count),
      .f_m4_b_count(unused_m4_b_count),
      .f_m8_b_count(unused_m8_b_count),
      .f_m4_r_head(unused_m4_r_head),
      .f_m8_r_head(unused_m8_r_head),
      .f_m4_b_head(unused_m4_b_head),
      .f_m8_b_head(unused_m8_b_head),
      // All non-MMIO masters are idle in this peripheral-only composition.
      .m0_ar('0),
      .m0_ar_ready(),
      .m0_aw('0),
      .m0_aw_ready(),
      .m0_w('0),
      .m0_w_ready(),
      .m0_b_ready(1'b1),
      .m0_b(),
      .m0_r_ready(1'b1),
      .m0_r(),
      .m1_ar('0),
      .m1_ar_ready(),
      .m1_aw('0),
      .m1_aw_ready(),
      .m1_w('0),
      .m1_w_ready(),
      .m1_b_ready(1'b1),
      .m1_b(),
      .m1_r_ready(1'b1),
      .m1_r(),
      .m2_ar('0),
      .m2_ar_ready(),
      .m2_aw('0),
      .m2_aw_ready(),
      .m2_w('0),
      .m2_w_ready(),
      .m2_b_ready(1'b1),
      .m2_b(),
      .m2_r_ready(1'b1),
      .m2_r(),
      .m3_ar('0),
      .m3_ar_ready(),
      .m3_aw('0),
      .m3_aw_ready(),
      .m3_w('0),
      .m3_w_ready(),
      .m3_b_ready(1'b1),
      .m3_b(),
      .m3_r_ready(1'b1),
      .m3_r(),
      .m4_ar(m4_ar),
      .m4_ar_ready(m4_ar_ready),
      .m4_aw(m4_aw),
      .m4_aw_ready(m4_aw_ready),
      .m4_w(m4_w),
      .m4_w_ready(m4_w_ready),
      .m4_b_ready(m4_b_ready),
      .m4_b(m4_b),
      .m4_r_ready(m4_r_ready),
      .m4_r(m4_r),
      .m5_ar('0),
      .m5_ar_ready(),
      .m5_aw('0),
      .m5_aw_ready(),
      .m5_w('0),
      .m5_w_ready(),
      .m5_b_ready(1'b1),
      .m5_b(),
      .m5_r_ready(1'b1),
      .m5_r(),
      .m6_ar('0),
      .m6_ar_ready(),
      .m6_aw('0),
      .m6_aw_ready(),
      .m6_w('0),
      .m6_w_ready(),
      .m6_b_ready(1'b1),
      .m6_b(),
      .m6_r_ready(1'b1),
      .m6_r(),
      .m7_ar('0),
      .m7_ar_ready(),
      .m7_aw('0),
      .m7_aw_ready(),
      .m7_w('0),
      .m7_w_ready(),
      .m7_b_ready(1'b1),
      .m7_b(),
      .m7_r_ready(1'b1),
      .m7_r(),
      .m8_ar(m8_ar),
      .m8_ar_ready(m8_ar_ready),
      .m8_aw(m8_aw),
      .m8_aw_ready(m8_aw_ready),
      .m8_w(m8_w),
      .m8_w_ready(m8_w_ready),
      .m8_b_ready(m8_b_ready),
      .m8_b(m8_b),
      .m8_r_ready(m8_r_ready),
      .m8_r(m8_r),
      // SDRAM slave 0 is idle; it cannot affect the peripheral FSM.
      .s0_ar(),
      .s0_ar_ready(1'b1),
      .s0_aw(),
      .s0_aw_ready(1'b1),
      .s0_w(),
      .s0_w_ready(1'b1),
      .s0_b_ready(),
      .s0_b('0),
      .s0_r_ready(),
      .s0_r('0),
      .s1_ar(s1_ar),
      .s1_ar_ready(s1_ar_ready),
      .s1_aw(s1_aw),
      .s1_aw_ready(s1_aw_ready),
      .s1_w(s1_w),
      .s1_w_ready(s1_w_ready),
      .s1_b_ready(s1_b_ready),
      .s1_b(s1_b),
      .s1_r_ready(s1_r_ready),
      .s1_r(s1_r)
  );

  axi4_apb_bridge bridge (
      .clk(clk),
      .rst(rst),
      .f_apb_state(),
      .ar(s1_ar),
      .ar_ready(s1_ar_ready),
      .r(s1_r),
      .r_ready(s1_r_ready),
      .aw(s1_aw),
      .aw_ready(s1_aw_ready),
      .w(s1_w),
      .w_ready(s1_w_ready),
      .b(s1_b),
      .b_ready(s1_b_ready),
      .psel(psel),
      .penable(penable),
      .pwrite(pwrite),
      .paddr(paddr),
      .pwdata(pwdata),
      .pstrb(pstrb),
      .pprot(pprot),
      .pready(pready),
      .pslverr(pslverr),
      .prdata(prdata)
  );

  axi4_mem_master u_m4_axi (
      .clk(clk),
      .rst(rst),
      .req(m4_req),
      .we(m4_we),
      .addr(m4_addr),
      .len(4'd0),
      .ready(m4_ready),
      .wvalid(1'b1),
      .wready(m4_wready),
      .wdata(m4_wdata),
      .wbe(m4_wbe),
      .rvalid(m4_rvalid),
      .rdata(m4_rdata),
      .rlast(m4_rlast),
      .write_done(m4_write_done),
      .ar(m4_ar),
      .ar_ready(m4_ar_ready),
      .r(m4_r),
      .r_ready(m4_r_ready),
      .aw(m4_aw),
      .aw_ready(m4_aw_ready),
      .w(m4_w),
      .w_ready(m4_w_ready),
      .b(m4_b),
      .b_ready(m4_b_ready)
  );

  axi4_mem_master u_m8_axi (
      .clk(clk),
      .rst(rst),
      .req(m8_req),
      .we(m8_we),
      .addr(m8_addr),
      .len(4'd0),
      .ready(m8_ready),
      .wvalid(1'b1),
      .wready(m8_wready),
      .wdata(m8_wdata),
      .wbe(m8_wbe),
      .rvalid(m8_rvalid),
      .rdata(m8_rdata),
      .rlast(m8_rlast),
      .write_done(m8_write_done),
      .ar(m8_ar),
      .ar_ready(m8_ar_ready),
      .r(m8_r),
      .r_ready(m8_r_ready),
      .aw(m8_aw),
      .aw_ready(m8_aw_ready),
      .w(m8_w),
      .w_ready(m8_w_ready),
      .b(m8_b),
      .b_ready(m8_b_ready)
  );

  // Client protocol: hold a request until accepted and hold write data until
  // the corresponding W handshake.  This is the CPU-side contract the real
  // MMIO channel provides.
  always_ff @(posedge clk) begin
    if (!rst) begin
      assume (m4_addr[31:25] != 7'd8);
      assume (m8_addr[31:25] != 7'd8);
      // The CPU holds the MMIO request and its attributes until the master
      // consumes the response. This is the SoC caller contract.
      if ($past(
              m4_req && !m4_ready
          ) || $past(
              m4_req && m4_ready
          ) || $past(
              m4_state == MM_READ || m4_state == MM_REPLY || m4_w.valid
          ))
        assume ($stable({m4_req, m4_we, m4_addr}));
      if ($past(m4_w.valid && !m4_wready)) assume ($stable({m4_wdata, m4_wbe}));
      if ($past(
              m8_req && !m8_ready
          ) || $past(
              m8_req && m8_ready
          ) || $past(
              m8_state == MM_READ || m8_state == MM_REPLY || m8_w.valid
          ))
        assume ($stable({m8_req, m8_we, m8_addr}));
      if ($past(m8_w.valid && !m8_wready)) assume ($stable({m8_wdata, m8_wbe}));

      // The contract consumed by `soc-mmio prove`.
      if (psel && !pwrite) begin
        assert (periph_rd_phase != XR_IDLE);
        assert (periph_read_owner == 4'd4 || periph_read_owner == 4'd8);
      end
      if (psel && pwrite) begin
        assert (periph_wr_phase != XR_IDLE);
        assert (periph_write_owner == 4'd4 || periph_write_owner == 4'd8);
      end
      if (periph_rd_phase == XR_DATA && periph_read_owner == 4'd4) assert (m4_state == MM_READ);
      if (periph_rd_phase == XR_DATA && periph_read_owner == 4'd8) assert (m8_state == MM_READ);
      if (periph_wr_phase == XR_RESP && periph_write_owner == 4'd4) assert (m4_state == MM_REPLY);
      if (periph_wr_phase == XR_RESP && periph_write_owner == 4'd8) assert (m8_state == MM_REPLY);

      // The request-context relation consumed by `soc-mmio prove`.
      if (m4_r_ready) assert (m4_req && !m4_we && m4_addr[31:25] != 7'd8);
      if (m4_b_ready) assert (m4_req && m4_we && m4_addr[31:25] != 7'd8);
      if (m8_r_ready) assert (m8_req && !m8_we && m8_addr[31:25] != 7'd8);
      if (m8_b_ready) assert (m8_req && m8_we && m8_addr[31:25] != 7'd8);
    end
  end
endmodule
`default_nettype wire
