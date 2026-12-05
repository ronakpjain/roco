/// @file axi4_apb_bridge.sv
/// @brief Single-transfer AXI4-to-APB4 bridge.
///
/// @details
/// Bridges the peripheral window. Narrow transfers retain their AXI byte
/// lanes while APB sees a word-aligned address. Bursts and oversized
/// transfers are rejected with SLVERR and completed on the AXI side
/// without any APB activity.
///
/// Reads and writes are arbitrated with a toggling preference so neither
/// side can starve. APB setup and access phases are the standard two-cycle
/// sequence; the response is held until the AXI master accepts it.
///
/// @see roco_apb_peripherals

`include "axi4_defs.svh"
`default_nettype none

/// @brief AXI4 slave front end for the APB peripheral bus.
///
/// @details
/// Only `len == 0` (single beat), FIXED/INCR bursts, and 8/16/32-bit
/// aligned transfers are supported. An unsupported request returns SLVERR
/// without asserting `psel`.
module axi4_apb_bridge (
  input logic clk,  ///< AXI/APB clock.
  input logic rst,  ///< Asynchronous, active-high reset.
`ifdef ROCO_SOC_MMIO_FORMAL
  output logic [2:0] f_apb_state,  ///< Formal bridge phase.
`endif
  /// @name AXI4 read channel
  /// @{
  input axi4_ar_t ar,  ///< Read address.
  output logic ar_ready,  ///< Read address accepted.
  output axi4_r_t r,  ///< Read data and response.
  input logic r_ready,  ///< Read data accepted.
  /// @}
  /// @name AXI4 write channels
  /// @{
  input axi4_aw_t aw,  ///< Write address.
  output logic aw_ready,  ///< Write address accepted.
  input axi4_w_t w,  ///< Write data.
  output logic w_ready,  ///< Write data accepted.
  output axi4_b_t b,  ///< Write response.
  input logic b_ready,  ///< Write response accepted.
  /// @}
  /// @name APB4 master port
  /// @{
  output logic psel,  ///< Peripheral select.
  output logic penable,  ///< Access phase enable.
  output logic pwrite,  ///< Transfer is a write.
  output logic [31:0] paddr,  ///< Word-aligned peripheral address.
  output logic [31:0] pwdata,  ///< Write data.
  output logic [3:0] pstrb,  ///< Write byte strobes.
  output logic [2:0] pprot,  ///< Protection attributes.
  input logic pready,  ///< Peripheral completed the access.
  input logic pslverr,  ///< Peripheral reported an error.
  input logic [31:0] prdata  ///< Read data.
  /// @}
);
  typedef enum logic [2:0] {
    Idle,
    AcceptRead,
    AcceptWrite,
    WriteData,
    Setup,
    Access,
    ReadReply,
    WriteReply
  } state_t;
  state_t state;
`ifdef ROCO_SOC_MMIO_FORMAL
  assign f_apb_state = state;
`endif
  logic prefer_write, error_q;
  logic [3:0] id_q;
  logic [7:0] remaining;
  logic [31:0] read_q;
  axi4_r_t r_payload;
  axi4_b_t b_payload;

  function automatic logic supported(input logic [1:0] low, input logic [2:0] size,
                                     input logic [7:0] len, input logic [1:0] burst);
    supported = len == 0 && (burst == `AXI4_BURST_FIXED || burst == `AXI4_BURST_INCR) &&
                (size == 0 || (size == 1 && !low[0]) || (size == 2 && low == 0));
  endfunction

  assign ar_ready = state == AcceptRead;
  assign aw_ready = state == AcceptWrite;
  assign w_ready = state == WriteData;
  assign psel = state == Setup || state == Access;
  assign penable = state == Access;
  assign r = r_payload;
  assign b = b_payload;
  assign r_payload.valid = state == ReadReply;
  assign r_payload.id = id_q;
  assign r_payload.resp = error_q ? `AXI4_RESP_SLVERR : `AXI4_RESP_OKAY;
  assign r_payload.last = remaining == 0;
  assign r_payload.data = read_q;
  assign b_payload.valid = state == WriteReply;
  assign b_payload.id = id_q;
  assign b_payload.resp = error_q ? `AXI4_RESP_SLVERR : `AXI4_RESP_OKAY;

  // The single-beat input contract is assumed by the SoC composition and by the
  // bridge-invariant unit job.  The invariant job proves the internal state
  // relations; the SoC job takes them as contracts after that discharge.
`ifdef ROCO_APB_BRIDGE_INVARIANT_FORMAL
  `define APB_BRIDGE_INPUT_CHECK assume
  `define APB_BRIDGE_STATE_CHECK assert
`elsif ROCO_SOC_MMIO_FORMAL
  `define APB_BRIDGE_INPUT_CHECK assume
  `define APB_BRIDGE_STATE_CHECK assume
`endif
`ifdef APB_BRIDGE_STATE_CHECK
  always_ff @(posedge clk) begin
    if (!rst) begin
      if (ar.valid) begin
        `APB_BRIDGE_INPUT_CHECK(ar.len == 0);
        `APB_BRIDGE_INPUT_CHECK(ar.addr[1:0] == 2'b00);
        `APB_BRIDGE_INPUT_CHECK(ar.addr[31:25] != 7'd8);
      end
      if (aw.valid) begin
        `APB_BRIDGE_INPUT_CHECK(aw.len == 0);
        `APB_BRIDGE_INPUT_CHECK(aw.addr[1:0] == 2'b00);
        `APB_BRIDGE_INPUT_CHECK(aw.addr[31:25] != 7'd8);
      end
      if (state != Idle && state != AcceptRead && state != AcceptWrite)
        `APB_BRIDGE_STATE_CHECK(remaining == 0);
      if (state == WriteData || state == WriteReply) `APB_BRIDGE_STATE_CHECK(pwrite);
      if (state == ReadReply) `APB_BRIDGE_STATE_CHECK(!pwrite);
      `APB_BRIDGE_STATE_CHECK(paddr[1:0] == 2'b00);
      `APB_BRIDGE_STATE_CHECK(paddr[31:25] != 7'd8);
    end
  end
  `undef APB_BRIDGE_INPUT_CHECK
  `undef APB_BRIDGE_STATE_CHECK
`endif

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      state <= Idle;
      prefer_write <= 1'b0;
      error_q <= 1'b0;
      id_q <= '0;
      remaining <= '0;
      read_q <= '0;
      paddr <= '0;
      pprot <= '0;
      pwrite <= 1'b0;
      pwdata <= '0;
      pstrb <= '0;
    end else begin
      case (state)
        Idle: begin
          if (aw.valid && (!ar.valid || prefer_write)) state <= AcceptWrite;
          else if (ar.valid) state <= AcceptRead;
        end
        AcceptRead:
        if (ar.valid) begin
          prefer_write <= 1'b1;
          id_q <= ar.id;
          paddr <= {ar.addr[31:2], 2'b00};
          pprot <= ar.prot;
          pwrite <= 1'b0;
          pstrb <= '0;
          read_q <= '0;
          remaining <= ar.len;
          error_q <= !supported(ar.addr[1:0], ar.size, ar.len, ar.burst);
          if (supported(ar.addr[1:0], ar.size, ar.len, ar.burst)) state <= Setup;
          else state <= ReadReply;
        end
        AcceptWrite:
        if (aw.valid) begin
          prefer_write <= 1'b0;
          id_q <= aw.id;
          paddr <= {aw.addr[31:2], 2'b00};
          pprot <= aw.prot;
          pwrite <= 1'b1;
          remaining <= aw.len;
          error_q <= !supported(aw.addr[1:0], aw.size, aw.len, aw.burst);
          state <= WriteData;
        end
        WriteData:
        if (w.valid) begin
          if (remaining == 0) begin
            pwdata <= w.data;
            pstrb <= w.strb;
            error_q <= error_q || !w.last;
            if (error_q || !w.last) state <= WriteReply;
            else state <= Setup;
          end else remaining <= remaining - 8'd1;
        end
        Setup: state <= Access;
        Access:
        if (pready) begin
          error_q <= pslverr;
          read_q <= prdata;
          if (pwrite) state <= WriteReply;
          else state <= ReadReply;
        end
        ReadReply:
        if (r_ready) begin
          if (remaining == 0) state <= Idle;
          else remaining <= remaining - 8'd1;
        end
        WriteReply: if (b_ready) state <= Idle;
        default: state <= Idle;
      endcase
    end
  end
endmodule : axi4_apb_bridge
