/// @file roco_cpu_counters.sv
/// @brief Free-running mcycle and minstret counters.
///
/// @details
/// `mcycle` increments every core cycle. `minstret` increments when a
/// retired instruction is reported, excluding internal vector element
/// commits. Software writes to either counter take priority over the
/// same-cycle increment.
///
/// The counter write and retire events are retimed by one cycle. The decode
/// interlock drains those events before a younger `minstret` read, so a
/// read starts at the counter flops rather than the MEM ready path.
///
/// @note This block owns all writes to `mcycle`, `mcycleh`, `minstret`, and
/// `minstreth`. The CSR file only reads the registered values.
///
/// @see roco_cpu_csr
/// @see roco_cpu_scoreboard

`default_nettype none

/// @brief 64-bit cycle and retired-instruction counters.
///
/// @details
/// `retire` and the software write request are captured one cycle ahead to
/// preserve write-over-increment priority without putting the wide counter
/// increments and the write data on the same control path.
module roco_cpu_counters (
  input logic clk,  ///< Core clock.
  input logic rst,  ///< Asynchronous, active-high reset.
  input logic retire,  ///< One instruction retired this cycle.
  input logic wr_en,  ///< Software CSR write this cycle.
  input logic [11:0] wr_addr,  ///< CSR write address.
  input logic [31:0] wr_data,  ///< CSR write data.
  output logic [31:0] mcycle_lo,  ///< Low half of the cycle counter.
  output logic [31:0] mcycle_hi,  ///< High half of the cycle counter.
  output logic [31:0] minstret_lo,  ///< Low half of the retire counter.
  output logic [31:0] minstret_hi  ///< High half of the retire counter.
);

  logic retire_event_q;
  logic [1:0] instret_write_q;
  logic [31:0] instret_wdata_q;

  always_ff @(posedge clk) instret_wdata_q <= wr_data;
  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      retire_event_q <= 1'b0;
      instret_write_q <= '0;
    end else begin
      retire_event_q <= retire;
      instret_write_q <= {wr_en && (wr_addr == 12'hb82), wr_en && (wr_addr == 12'hb02)};
    end
  end

  always_ff @(posedge clk or posedge rst) begin
    if (rst) begin
      mcycle_lo <= '0;
      mcycle_hi <= '0;
      minstret_lo <= '0;
      minstret_hi <= '0;
    end else begin
      mcycle_lo <= mcycle_lo + 32'd1;
      if (mcycle_lo == 32'hFFFF_FFFF) begin
        mcycle_hi <= mcycle_hi + 32'd1;
      end
      if (retire_event_q) begin
        minstret_lo <= minstret_lo + 32'd1;
        if (minstret_lo == 32'hFFFF_FFFF) begin
          minstret_hi <= minstret_hi + 32'd1;
        end
      end

      if (instret_write_q[0]) minstret_lo <= instret_wdata_q;
      if (instret_write_q[1]) minstret_hi <= instret_wdata_q;
      if (wr_en && (wr_addr == 12'hB00)) mcycle_lo <= wr_data;
      if (wr_en && (wr_addr == 12'hB80)) mcycle_hi <= wr_data;
    end
  end

endmodule : roco_cpu_counters
