// Shared SDRAM testbench interconnect. Time unit: ns.
wire device_clk;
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
  localparam realtime OFFSET = (CLK_HZ == 48_000_000 ? 1.0 / 3 : 0.25) * 1.0e9 / CLK_HZ;
  assign #(OFFSET) device_clk = clk;
  wire [15:0] delayed_rx;
  assign #5 delayed_rx = dq_bus;
  always @(posedge clk) begin
    launch_q <= rst ? {21'h1fffff, 17'b0} : decoded;
    launched <= rst ? {21'h1fffff, 17'b0} : launch_q;
    sd_dq_in <= delayed_rx;
  end
end else begin : g_direct
  assign device_clk = clk;
  assign sd_dq_in = dq_bus;
end
always @(posedge device_clk) begin
  if (!rst && pin_oe && model_dq_oe) $fatal(1, "DQ bus contention");
end
assign dq_bus = pin_oe ? pin_tx : (model_dq_oe ? model_dq_out : 16'hzzzz);
