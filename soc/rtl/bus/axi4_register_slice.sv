/// @file axi4_register_slice.sv
/// @brief Two-entry AXI channel register slice.
///
/// @details
/// A 2-deep FIFO on `{VALID, payload}`. VALID is the MSB of the channel
/// vector, matching the `axi4_defs.svh` field order where `valid` is
/// declared first. READY is flopped as well, so combinational paths are
/// cut in both directions while sustaining one beat per cycle. Each slice
/// adds one cycle of forward latency.
///
/// The crossbar places slices on its slave AR/AW/W ports and per-master
/// R/B returns, so the 9:1 owner muxes and the CDC/APB READY returns
/// terminate in flops instead of spanning both harts and the fabric in
/// one cycle.
///
/// @see axi4_xbar

`default_nettype none

/// @brief Generic skid buffer for one AXI channel.
///
/// @details
/// `m_data` is gated to zero while the FIFO is empty, because `e0` keeps
/// its last beat after drain and its embedded VALID would otherwise read
/// as a phantom beat downstream.
module axi4_register_slice #(
    /// `$bits(channel)`, including the VALID bit as the MSB.
    parameter int WIDTH = 8
) (
  input logic clk,  ///< Channel clock.
  input logic rst,  ///< Asynchronous, active-high reset.
  input logic [WIDTH-1:0] s_data,  ///< `{valid, payload}` from upstream.
  output logic s_ready,  ///< Upstream may push; low only when full.
  output logic [WIDTH-1:0] m_data,  ///< `{valid, payload}` downstream.
`ifdef ROCO_SOC_MMIO_FORMAL
  output logic [1:0] f_count,  ///< Formal FIFO occupancy.
  output logic [WIDTH-1:0] f_head,  ///< Formal head payload (valid when count != 0).
`endif
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
  output logic [1:0] f_entries,  ///< Occupancy observed by the memory checker.
  output logic [WIDTH-1:0] f_tail,  ///< Second payload when both slots are full.
  output logic [WIDTH-1:0] f_slot0,  ///< Head payload of the FIFO.
`endif
  input logic m_ready  ///< Downstream accepts the current beat.
);

  logic [WIDTH-1:0] e0, e1;
  logic [1:0] count;
`ifdef ROCO_SOC_SDRAM_MEMORY_FORMAL
  assign f_entries = count;
  assign f_tail = e1;
  assign f_slot0 = e0;
  // Local slice invariants: occupancy never exceeds the two entries and
  // occupied slots hold valid beats.  These keep the memory composition's
  // FIFO observations sound under induction.
  always_ff @(posedge clk) begin
    if (!rst) begin
      assert (count <= 2'd2);
      if (count != 0) assert (e0[WIDTH-1]);
      if (count == 2) assert (e1[WIDTH-1]);
    end
  end
`endif
  logic push, pop;
  logic valid_out;

  assign valid_out = (count != 2'd0);
  assign s_ready = (count != 2'd2);
  // Gate the payload on empty: e0 keeps its last beat after drain and its
  // embedded VALID bit would otherwise read as a phantom beat downstream.
  assign m_data = valid_out ? e0 : '0;
`ifdef ROCO_SOC_MMIO_FORMAL
  assign f_count = count;
  assign f_head = e0;
`endif
  assign push = s_data[WIDTH-1] && s_ready;
  assign pop = valid_out && m_ready;

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      count <= 2'd0;
      e0 <= '0;
      e1 <= '0;
    end else begin
      case ({
        push, pop
      })
        2'b10: begin
          if (count == 2'd0) e0 <= s_data;
          else e1 <= s_data;
          count <= count + 2'd1;
        end
        2'b01: begin
          if (count == 2'd2) e0 <= e1;
          count <= count - 2'd1;
        end
        2'b11: begin
          if (count == 2'd2) begin
            e0 <= e1;
            e1 <= s_data;
          end else begin
            e0 <= s_data;
          end
        end
        default: begin
        end
      endcase
    end
  end

endmodule : axi4_register_slice
