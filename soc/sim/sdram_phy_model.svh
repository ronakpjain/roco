// Shared SDRAM testbench interconnect. Time unit: ns.
logic device_clk;
wire [12:0] pin_a;
wire [1:0] pin_ba, pin_dqm;
wire pin_cs_n, pin_ras_n, pin_cas_n, pin_we_n, pin_oe;
wire [15:0] pin_tx;
wire [37:0] decoded = {
  sd_a, sd_ba, sd_dqm, sd_cs_n, sd_ras_n, sd_cas_n, sd_we_n, sd_dq_oe, sd_dq_out
};
logic [37:0] launch_q, launched;
assign {pin_a, pin_ba, pin_dqm, pin_cs_n, pin_ras_n, pin_cas_n, pin_we_n, pin_oe, pin_tx} =
      IO_REG ? launched : decoded;
if (IO_REG) begin : g_phy
  // Model the pad FFs, forwarded clock offset and CL3 maximum tAC.
  // 48 MHz forwards at 4/12 of a cycle; 96 MHz at 3.125/6 of a cycle.
  localparam realtime OFFSET = (CLK_HZ == 48_000_000 ? 1.0 / 3 : 25.0 / 48) * 1.0e9 / CLK_HZ;
  // Explicit generator, not a delayed assign: at 96 MHz OFFSET exceeds
  // the half period, and inertial delay would swallow clock edges.
  // Set and clear run in independent processes so neither can skip a
  // clock edge while waiting out OFFSET.
  initial begin
    device_clk = 1'b0;
    forever begin
      @(posedge clk);
      #(OFFSET) device_clk = 1'b1;
    end
  end
  initial begin
    forever begin
      @(negedge clk);
      #(OFFSET) device_clk = 1'b0;
    end
  end
  wire [15:0] delayed_rx;
  assign #5 delayed_rx = dq_bus;
  always @(posedge clk) begin
    launch_q <= rst ? {21'h1fffff, 17'b0} : decoded;
    launched <= rst ? {21'h1fffff, 17'b0} : launch_q;
  end
  // The DQ input registers are clocked by the forwarded clock, as in
  // roco_top. They still present each beat to the controller on the
  // same clk_mem cycle as the previous unshifted capture.
  always @(posedge device_clk) sd_dq_in <= delayed_rx;
end else begin : g_direct
  assign device_clk = clk;
  assign sd_dq_in = dq_bus;
end
always @(posedge device_clk) begin
  if (!rst && pin_oe && model_dq_oe) $fatal(1, "DQ bus contention");
end
assign dq_bus = pin_oe ? pin_tx : (model_dq_oe ? model_dq_out : 16'hzzzz);
