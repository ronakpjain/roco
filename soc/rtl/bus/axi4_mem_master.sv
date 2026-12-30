/// @file axi4_mem_master.sv
/// @brief Adapter from a cache/boot memory port to AXI4.
///
/// @details
/// The client holds its request through address acceptance and consumes
/// read data without backpressure. A read burst is forwarded beat by beat
/// with `rlast` from the AXI response. The client considers writes done on
/// the final W beat, so the port stays reserved until B; otherwise the next
/// transaction could overtake the write response.
///
/// All transactions are 32-bit INCR bursts with an explicit `len` count.
/// A non-OKAY read response is converted to zero data.
///
/// @see axi4_xbar
/// @see dcache
/// @see icache

`include "axi4_defs.svh"
`default_nettype none

/// @brief One-outstanding-transaction AXI4 memory master.
///
/// @details
/// `ready` is asserted only in Idle and is qualified by the selected
/// address-channel ready, so the client sees acceptance at the same edge
/// that the address handshake completes.
module axi4_mem_master (
  input logic clk,  ///< Fabric clock.
  input logic rst,  ///< Asynchronous, active-high reset.
  /// @name Client request and write data
  /// @{
  input logic req,  ///< Start a read or write transaction.
  input logic we,  ///< Transaction is a write.
  input logic [31:0] addr,  ///< Byte address.
  input logic [3:0] len,  ///< Number of beats minus one.
  output logic ready,  ///< Request accepted this cycle.
  output logic busy,  ///< A transaction is active.
  input logic wvalid,  ///< Write beat is valid.
  output logic wready,  ///< Write beat accepted.
  input logic [31:0] wdata,  ///< Write data.
  input logic [3:0] wbe,  ///< Write byte enables.
  /// @}
  /// @name Client read response and completion
  /// @{
  output logic rvalid,  ///< Read beat is valid.
  output logic [31:0] rdata,  ///< Read data, zero on error.
  output logic rlast,  ///< Final read beat.
  output logic write_done,  ///< Write response received.
  /// @}
`ifdef ROCO_SOC_RAM_FORMAL
  /// @name Formal verification hook
  /// @{
  output logic [4:0] f_write_left,
  /// @}
`endif
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
  output logic [1:0] f_state,  ///< Transaction FSM state.
  output logic [3:0] f_remaining,  ///< Write beats remaining minus one.
`endif
  /// @name AXI4 master ports
  /// @{
  output axi4_ar_t ar,  ///< Read address.
  input logic ar_ready,  ///< Read address accepted.
  input axi4_r_t r,  ///< Read data.
  output logic r_ready,  ///< Read data accepted.
  output axi4_aw_t aw,  ///< Write address.
  input logic aw_ready,  ///< Write address accepted.
  output axi4_w_t w,  ///< Write data.
  input logic w_ready,  ///< Write data accepted.
  input axi4_b_t b,  ///< Write response.
  output logic b_ready  ///< Write response accepted.
  /// @}
);
  typedef enum logic [1:0] {
    Idle,
    Read,
    Write,
    Reply
  } state_t;
  state_t state;
  logic [3:0] remaining;
  axi4_ar_t ar_payload;
  axi4_aw_t aw_payload;
  axi4_w_t w_payload;
  assign ar = ar_payload;
  assign aw = aw_payload;
  assign w = w_payload;
  assign ar_payload = {
    state == Idle && req && !we, 4'd0, addr, 4'd0, len, 3'd2, `AXI4_BURST_INCR, 3'd0
  };
  assign aw_payload = {
    state == Idle && req && we, 4'd0, addr, 4'd0, len, 3'd2, `AXI4_BURST_INCR, 3'd0
  };
  assign w_payload = {state == Write && wvalid, wdata, wbe, remaining == 0};
  assign ready = state == Idle && (we ? aw_ready : ar_ready);
  assign busy = state != Idle;
  assign wready = state == Write && w_ready;
  assign r_ready = state == Read;
  logic unused_response_fields;
  assign unused_response_fields = ^{r.id, b.id, b.resp};

  assign rvalid = state == Read && r.valid;
  assign rdata = r.resp == `AXI4_RESP_OKAY ? r.data : 32'd0;
  assign rlast = r.last;
  assign b_ready = state == Reply;
  assign write_done = state == Reply && b.valid;
`ifdef ROCO_SOC_RAM_FORMAL
  assign f_write_left = state == Write ? 5'(remaining) + 5'd1 : 5'd0;
`endif
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
  assign f_state = state;
  assign f_remaining = remaining;
`endif

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      state <= Idle;
      remaining <= '0;
    end else begin
      case (state)
        Idle:
        if (req && ready) begin
          remaining <= len;
          if (we) state <= Write;
          else state <= Read;
        end
        Read: if (rvalid && rlast) state <= Idle;
        Write:
        if (wvalid && wready) begin
          if (remaining == 0) state <= Reply;
          else remaining <= remaining - 4'd1;
        end
        Reply: if (write_done) state <= Idle;
        default: state <= Idle;
      endcase
    end
  end
endmodule : axi4_mem_master
