// Included in the real SoC for soc-control. Reset is the only
// environmental constraint; subsequent resets and pin inputs are free.
initial assume (rst);
logic f_soc_past_valid;
logic f_soc_apb_access, f_soc_exit_write;
logic f_soc_mmio_commit;
logic [31:0] f_soc_strobe_mask;
initial f_soc_past_valid = 1'b0;
assign f_soc_apb_access = psel && penable && pready;
assign f_soc_exit_write = f_soc_apb_access && pwrite && paddr[15:0] == 16'h1000;
// Either hart may own the committed MMIO transaction.
assign f_soc_mmio_commit = (dmem0_req && !dmem0_in_sdram && mmio0_done) ||
                           (dmem1_req && !dmem1_in_sdram && mmio1_done);
for (genvar i = 0; i < 4; i++) begin : gen_soc_strobe_mask
  assign f_soc_strobe_mask[8*i+:8] = {8{pstrb[i]}};
end

always_ff @(posedge clk) begin
  f_soc_past_valid <= 1'b1;
  // Pin the induction boundary to a real reset state: require the cycle
  // before the first post-initial step to have been reset.  This is the
  // same one-time constraint as `initial assume(rst)`, which only applies
  // to the basecase.
  if (f_soc_past_valid && !$past(f_soc_past_valid)) assume ($past(rst));
  if (!rst) begin
    assert (!penable || psel);
    if (uart_tx_valid && !boot_tx_valid) begin
      assert (f_soc_apb_access && pwrite && paddr[15:0] == 0 && pstrb[0]);
      assert (uart_tx_ready && uart_tx_data == pwdata[7:0]);
    end
    if (uart_rx_ready && !boot_rx_ready) begin
      assert (f_soc_apb_access && !pwrite && paddr[15:0] == 0 && uart_rx_valid);
    end
    if (boot_restart) begin
      assert (f_soc_mmio_commit);
      assert (pwrite && paddr[15:0] == 16'h0108 && |pstrb);
    end
    if (halted || core0_rst) assert (!trace0_valid);
    cover (f_soc_apb_access);
    cover (uart_tx_valid && !boot_tx_valid);
    cover (f_soc_exit_write);
    cover (halted);
    cover (core0_rst && !boot_cache_maintenance);
    cover (!core0_rst);
  end
  if (f_soc_past_valid && !rst && !$past(rst)) begin
    assert (core0_rst == (boot_cache_maintenance || !$past(boot_done_eff)));
    if ($past(psel && (!penable || !pready))) begin
      assert (psel && penable);
      assert ($stable({paddr, pwrite, pwdata, pstrb}));
    end
    if ($past(f_soc_apb_access)) assert (!psel);
    if ($past(boot_restart)) begin
      assert (!halted && exit_code == 0);
    end else begin
      if ($past(f_soc_exit_write)) begin
        assert (exit_code == (($past(exit_code) & ~$past(f_soc_strobe_mask)) |
                              ($past(pwdata) & $past(f_soc_strobe_mask))));
      end else assert ($stable(exit_code));
      if (halted && !$past(halted)) begin
        assert ($past(f_soc_mmio_commit));
        assert ($past(pwrite && paddr[15:0] == 16'h1000 && |pstrb));
      end
      if ($past(halted)) assert (halted);
    end
  end
end
