/// @file roco_soc_coherence_hub.sv
/// @brief Serializes exclusive data-cache fills between the two harts.
///
/// @details
/// A clean D-cache line is still owned exclusively, so a store never needs
/// a separate upgrade. The hub grants one line fill at a time, probes the
/// peer cache first, and waits for a dirty peer line to write back before
/// the owner is allowed to fetch it. Victim and probe writebacks bypass the
/// hub: the AXI ordering guarantees that a later fill cannot overtake an
/// accepted writeback.
///
/// @note The owner is selected round-robin but hart0 wins ties while the
/// round-robin bit is clear. The SETTLE state is a fixed delay that lets
/// the owner's registered RAM read land before another probe starts; it
/// never waits on CPU progress.
///
/// @see roco_soc
/// @see dcache

`default_nettype none

/// @brief Two-hart exclusive-fill coherence controller.
///
/// @details
/// `snoop*_valid` is asserted during probe and sample. The peer returns
/// `snoop_dirty` in the sample cycle; a dirty line moves the FSM to the
/// writeback phase before the grant. All handshake outputs are registered
/// or derived from the registered state and owner.
module roco_soc_coherence_hub (
  input logic clk,  ///< SoC clock.
  input logic rst,  ///< Asynchronous, active-high reset.
  /// @name Fill requests
  /// @{
  input logic need0_fill,  ///< Hart0 D-cache requests a line fill.
  input logic need1_fill,  ///< Hart1 D-cache requests a line fill.
  input logic [22:0] miss_line0,  ///< Hart0 line base being fetched.
  input logic [22:0] miss_line1,  ///< Hart1 line base being fetched.
  /// @}
  /// @name Handshake and probe results
  /// @{
  input logic owner_accept,  ///< Current owner's fill request was accepted.
  input logic owner_rlast,  ///< Current owner received its final fill beat.
  input logic peer_dirty,  ///< Peer reports a dirty copy of the line.
  input logic peer_wb_done,  ///< Peer finished the requested writeback.
  /// @}
  /// @name Controller state and grants
  /// @{
  output logic [2:0] hub_state,  ///< Current FSM state.
  output logic hub_owner,  ///< Selected fill owner; 0 = hart0, 1 = hart1.
  output logic [22:0] hub_addr,  ///< Line base being probed or filled.
  output logic grant0_fill,  ///< Hart0 may issue its fill request.
  output logic grant1_fill,  ///< Hart1 may issue its fill request.
  /// @}
  /// @name Cache probe controls
  /// @{
  output logic snoop0_valid,  ///< Probe hart0's D-cache.
  output logic snoop1_valid,  ///< Probe hart1's D-cache.
  output logic invalidate0,  ///< Invalidate hart0's clean matching line.
  output logic invalidate1,  ///< Invalidate hart1's clean matching line.
  output logic writeback0,  ///< Request a dirty writeback from hart0.
  output logic writeback1  ///< Request a dirty writeback from hart1.
  /// @}
);

  localparam logic [2:0] H_IDLE   = 3'd0;
  localparam logic [2:0] H_PROBE  = 3'd1;
  localparam logic [2:0] H_SAMPLE = 3'd2;
  localparam logic [2:0] H_FLUSH  = 3'd3;
  localparam logic [2:0] H_GRANT  = 3'd4;
  localparam logic [2:0] H_FILL   = 3'd5;
  localparam logic [2:0] H_SETTLE = 3'd6;

  logic hub_rr;

  assign grant0_fill = hub_state == H_GRANT && !hub_owner;
  assign grant1_fill = hub_state == H_GRANT && hub_owner;

  // A probe is visible for both the tag-check and dirty-decision cycles.
  assign snoop0_valid = hub_owner && (hub_state == H_PROBE || hub_state == H_SAMPLE);
  assign snoop1_valid = !hub_owner && (hub_state == H_PROBE || hub_state == H_SAMPLE);
  assign invalidate0 = hub_owner && hub_state == H_SAMPLE;
  assign invalidate1 = !hub_owner && hub_state == H_SAMPLE;
  assign writeback0 = hub_owner && hub_state == H_FLUSH;
  assign writeback1 = !hub_owner && hub_state == H_FLUSH;

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      hub_state <= H_IDLE;
      hub_owner <= 1'b0;
      hub_addr <= '0;
      hub_rr <= 1'b0;
    end else begin
      case (hub_state)
        H_IDLE: begin
          // Hart0 wins while hub_rr is clear; the loser is served next.
          if (need0_fill || need1_fill) begin
            if (need0_fill && (!need1_fill || !hub_rr)) begin
              hub_owner <= 1'b0;
              hub_addr <= miss_line0;
            end else begin
              hub_owner <= 1'b1;
              hub_addr <= miss_line1;
            end
            hub_state <= H_PROBE;
          end
        end
        H_PROBE: hub_state <= H_SAMPLE;
        H_SAMPLE: begin
          if (peer_dirty) hub_state <= H_FLUSH;
          else hub_state <= H_GRANT;
        end
        H_FLUSH: begin
          if (peer_wb_done) hub_state <= H_PROBE;
        end
        H_GRANT: if (owner_accept) hub_state <= H_FILL;
        H_FILL: if (owner_rlast) hub_state <= H_SETTLE;
        H_SETTLE: begin
          hub_rr <= !hub_owner;
          hub_state <= H_IDLE;
        end
        default: hub_state <= H_IDLE;
      endcase
    end
  end

endmodule : roco_soc_coherence_hub
