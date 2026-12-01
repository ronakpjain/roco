/// @file axi4_sdram_adapter.sv
/// @brief AXI4 slave adapter for the SDRAM controller.
///
/// @details
/// Supports aligned 32-bit INCR bursts of up to 16 beats within one SDRAM
/// row. The SDRAM controller cannot backpressure, so the adapter captures
/// its read burst into a 16-word buffer and exposes only the words that
/// have already arrived. Unsupported requests complete with SLVERR without
/// touching SDRAM.
///
/// A write is complete from the client's point of view at the final W
/// beat, but the controller may still be draining the second halfword.
/// WriteDrain waits for controller completion before returning B.
///
/// @see sdram_ctrl
/// @see axi_cdc_bridge

`include "axi4_defs.svh"
`default_nettype none

/// @brief Burst-buffering AXI4 slave for the SDRAM controller.
///
/// @details
/// A request is supported only in the SDRAM region when it is 32-bit,
/// word-aligned, INCR, shorter than 16 beats, and fully contained in one
/// 256-word row.
module axi4_sdram_adapter (
  input logic clk,  ///< Fabric clock.
  input logic rst,  ///< Asynchronous, active-high reset.
  /// @name AXI4 slave ports
  /// @{
  input axi4_ar_t ar,  ///< Read address.
  output logic ar_ready,  ///< Read address accepted.
  output axi4_r_t r,  ///< Read data and response.
  input logic r_ready,  ///< Read data accepted.
  input axi4_aw_t aw,  ///< Write address.
  output logic aw_ready,  ///< Write address accepted.
  input axi4_w_t w,  ///< Write data.
  output logic w_ready,  ///< Write data accepted.
  output axi4_b_t b,  ///< Write response.
  input logic b_ready,  ///< Write response accepted.
  /// @}
  /// @name SDRAM controller request port
  /// @{
  output logic req_valid,  ///< Controller request is valid.
  input logic req_ready,  ///< Controller accepted or completed.
  output logic req_we,  ///< Request is a write.
  output logic [22:0] req_word_addr,  ///< Word address in SDRAM.
  output logic [3:0] req_len,  ///< Number of beats minus one.
  /// @}
  /// @name SDRAM controller write port
  /// @{
  output logic wvalid,  ///< Write beat is valid.
  input logic wready,  ///< Controller accepted the beat.
  output logic [31:0] wdata,  ///< Write data.
  output logic [3:0] wbe,  ///< Write byte enables.
  /// @}
`ifdef ROCO_SOC_DC_CLIENT_FORMAL
  /// @name Formal verification hooks
  /// @{
  output logic [8:0] f_read_left,
`endif
`ifdef ROCO_SDRAM_ADAPTER_FORMAL
  input logic [3:0] f_watch,
  output logic [5:0] f_phase,
  output logic [4:0] f_captured,
  output logic [7:0] f_beat,
  f_len,
  output logic [3:0] f_id,
  output logic [22:0] f_addr,
  output logic f_write,
  f_error,
  output logic [31:0] f_read_word,
`endif
  /// @}
  /// @name SDRAM controller read port
  /// @{
  input logic rvalid,  ///< Read word is valid.
  input logic [31:0] rdata  ///< Read word.
  /// @}
);
  typedef enum logic [2:0] {
    Idle,
    Issue,
    Read,
    Write,
    WriteDrain,
    Reply
  } state_t;
  state_t state;
  logic prefer_write, write_q, error_q;
  logic [3:0] id_q;
  logic [7:0] len_q, beat;
  logic [22:0] addr_q;
  logic [4:0] captured;
  logic [31:0] read_buf[16];
  axi4_r_t r_payload;
  axi4_b_t b_payload;

  // Protection metadata and WLAST do not drive the adapter; AWLEN sets the beat count.
  logic unused_axi_fields;
  assign unused_axi_fields = ^{ar.prot, aw.prot, w.last};

  function automatic logic supported(input logic [6:0] region, input logic [9:0] row_offset,
                                     input logic [7:0] len, input logic [2:0] size,
                                     input logic [1:0] burst);
    supported = region == 7'd8 && row_offset[1:0] == 0 && size == 3'd2 &&
                burst == `AXI4_BURST_INCR && len < 8'd16 &&
                ({1'b0, row_offset[9:2]} + {1'b0, len} < 9'd256);
  endfunction

  logic ar_supported, aw_supported;
  assign ar_supported = supported(ar.addr[31:25], ar.addr[9:0], ar.len, ar.size, ar.burst);
  assign aw_supported = supported(aw.addr[31:25], aw.addr[9:0], aw.len, aw.size, aw.burst);

  assign ar_ready = state == Idle && (!aw.valid || !prefer_write);
  assign aw_ready = state == Idle && (!ar.valid || prefer_write);
  assign req_valid = state == Issue;
  assign req_we = write_q;
  assign req_word_addr = addr_q;
  assign req_len = len_q[3:0];
  assign wvalid = state == Write && !error_q && w.valid;
  assign w_ready = state == Write && (error_q || wready);
  assign wdata = w.data;
  assign wbe = w.strb;
  assign r = r_payload;
  assign b = b_payload;
  assign r_payload.valid = state == Read && (error_q || {1'b0, beat} < {4'b0, captured});
  assign r_payload.id = id_q;
  assign r_payload.resp = error_q ? `AXI4_RESP_SLVERR : `AXI4_RESP_OKAY;
  assign r_payload.last = beat == len_q;
  assign r_payload.data = error_q ? '0 : read_buf[beat[3:0]];
  assign b_payload.valid = state == Reply;
  assign b_payload.id = id_q;
  assign b_payload.resp = error_q ? `AXI4_RESP_SLVERR : `AXI4_RESP_OKAY;
`ifdef ROCO_SOC_DC_CLIENT_FORMAL
  assign f_read_left = !write_q && (state == Issue || state == Read) ?
                       {1'b0, len_q} - {1'b0, beat} + 9'd1 : 9'd0;
`endif

`ifdef ROCO_SDRAM_ADAPTER_FORMAL
  assign f_phase = {
    state == Reply,
    state == WriteDrain,
    state == Write,
    state == Read,
    state == Issue,
    state == Idle
  };
  assign f_captured = captured;
  assign f_beat = beat;
  assign f_len = len_q;
  assign f_id = id_q;
  assign f_addr = addr_q;
  assign f_write = write_q;
  assign f_error = error_q;
  assign f_read_word = read_buf[f_watch];
`endif

  // The controller can send a whole burst while AXI RREADY is low. Keep
  // all 16 words and expose only entries that have already been written.
  always_ff @(posedge clk) begin
    if (state == Read && !error_q && rvalid) read_buf[captured[3:0]] <= rdata;
  end

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      state <= Idle;
      prefer_write <= 1'b0;
      write_q <= 1'b0;
      error_q <= 1'b0;
      id_q <= '0;
      len_q <= '0;
      beat <= '0;
      addr_q <= '0;
      captured <= '0;
    end else begin
      case (state)
        Idle: begin
          beat <= '0;
          captured <= '0;
          if (ar.valid && ar_ready) begin
            prefer_write <= 1'b1;
            write_q <= 1'b0;
            id_q <= ar.id;
            len_q <= ar.len;
            addr_q <= ar.addr[24:2];
            error_q <= !ar_supported;
            if (ar_supported) state <= Issue;
            else state <= Read;
          end else if (aw.valid && aw_ready) begin
            prefer_write <= 1'b0;
            write_q <= 1'b1;
            id_q <= aw.id;
            len_q <= aw.len;
            addr_q <= aw.addr[24:2];
            error_q <= !aw_supported;
            if (aw_supported) state <= Issue;
            else state <= Write;
          end
        end
        Issue:
        if (req_ready) begin
          if (write_q) state <= Write;
          else state <= Read;
        end
        Read: begin
          if (rvalid && !error_q) captured <= captured + 5'd1;
          if (r_payload.valid && r_ready) begin
            if (r_payload.last) state <= Idle;
            else beat <= beat + 8'd1;
          end
        end
        Write:
        if (w.valid && w_ready) begin
          if (beat != len_q) beat <= beat + 8'd1;
          else if (error_q) state <= Reply;
          else state <= WriteDrain;
        end
        // A controller W handshake accepts a 32-bit word before its
        // second halfword reaches SDRAM. Wait for controller completion.
        WriteDrain: if (req_ready) state <= Reply;
        Reply: if (b_ready) state <= Idle;
        default: state <= Idle;
      endcase
    end
  end
endmodule : axi4_sdram_adapter
