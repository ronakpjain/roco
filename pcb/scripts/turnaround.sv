// Observe the existing controller testbench without changing its bus timing.
`timescale 1ns / 1ps
module turnaround;
  wire tx = tb_sdram_ctrl.pin_oe;
  wire rx = tb_sdram_ctrl.model_dq_oe;
  realtime tx_end = -1, rx_end = -1;
  realtime to_read = 1e9, to_write = 1e9;
  bit tx_seen, rx_seen;
  integer reads = 0, writes = 0;

  always @(negedge tx) if (tx_seen) tx_end = $realtime;
  always @(negedge rx) if (rx_seen) rx_end = $realtime;
  always @(posedge tx) begin
    if (rx) $fatal(1, "FPGA enabled while SDRAM driving");
    if (rx_end >= 0) begin
      if ($realtime - rx_end < to_write) to_write = $realtime - rx_end;
      writes = writes + 1;
      rx_end = -1;
    end
    tx_seen = 1;
  end
  always @(posedge rx) begin
    if (tx) $fatal(1, "SDRAM enabled while FPGA driving");
    if (tx_end >= 0) begin
      if ($realtime - tx_end < to_read) to_read = $realtime - tx_end;
      reads = reads + 1;
      tx_end = -1;
    end
    rx_seen = 1;
  end
  final begin
    // W9825G6KH-6I: CL3 tHZ max 5 ns; tLZ min 0 ns. The remaining
    // intervals must cover FPGA OE timing, trace skew and uncertainty.
    $display("DQ: %0d W->R min %.3f ns; %0d R->W min %.3f ns before tHZ",
             reads, to_read, writes, to_write);
    if (reads == 0 || writes == 0 || to_read <= 0 || to_write <= 5)
      $fatal(1, "Insufficient DQ turnaround coverage or gap");
  end
endmodule
